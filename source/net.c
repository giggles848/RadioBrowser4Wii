/* HTTPS client for the Wii: libogc sockets + mbed TLS (TLS 1.2). Certificates are always verified against the
   embedded Mozilla root list. There is no switch that turns verification off. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#define MBEDTLS_ERR_NET_SEND_FAILED -0x004E
#define MBEDTLS_ERR_NET_RECV_FAILED -0x004C
static int has_chunked(const char *l) { for (; *l && *l != 13; l++) if (!strncasecmp(l, "chunked", 7)) return 1; return 0; }
#include <network.h>
#include <poll.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/mutex.h>
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/sha256.h"
#include "mbedtls/error.h"
#include "mbedtls/platform_time.h"
#include "net.h"
#include "hls.h"
#include "store.h"
#include "demux.h"

extern const unsigned char cacert_pem[];
extern const unsigned int cacert_pem_len;

#define IO_TIMEOUT_MS 20000

/* ---- entropy: the Wii exposes no simple hardware RNG to homebrew, so this mixes timer ticks and event timing ---- */
static u64 pool[8]; static u32 pool_i;
void net_entropy_feed(u64 v) { pool[pool_i++ & 7] ^= (v * 0x9E3779B97F4A7C15ULL) ^ gettime(); }
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    net_entropy_feed(gettime());
    unsigned char h[32]; u64 mix[10];
    memcpy(mix, pool, sizeof pool); mix[8] = gettime(); mix[9] = (u64)(u32)time(NULL);
    mbedtls_sha256((unsigned char *)mix, sizeof mix, h, 0);
    size_t n = len < 32 ? len : 32; memcpy(output, h, n); *olen = n;
    return 0;
}
mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)ticks_to_millisecs(gettime()); }

static mbedtls_x509_crt cacert; static mbedtls_entropy_context entropy; static mbedtls_ctr_drbg_context drbg;
static mbedtls_ssl_config conf; static bool ready; static int ca_ok; char diag[160]; int diag_n;
int net_ca_count(void) { return ca_ok; }

static void fmt_mbed(char *err, size_t n, const char *what, int ret)
{
    char b[96]; mbedtls_strerror(ret, b, sizeof b); snprintf(err, n, "%s: %s (-0x%04X)", what, b, -ret);
}

static mutex_t rng_mx, dns_mx, setup_mx, sess_mx; static bool locks_ok; static volatile int streaming;
void net_locks_init(void)
{
    if (locks_ok) return;
    LWP_MutexInit(&rng_mx, false); LWP_MutexInit(&dns_mx, false); LWP_MutexInit(&setup_mx, false); LWP_MutexInit(&sess_mx, false);
    locks_ok = true;
}
static int locked_random(void *p, unsigned char *out, size_t n)
{
    LWP_MutexLock(rng_mx); int r = mbedtls_ctr_drbg_random(p, out, n); LWP_MutexUnlock(rng_mx); return r;
}

static int setup_inner(char *err, size_t errlen);
int net_setup(char *err, size_t errlen)
{
    LWP_MutexLock(setup_mx); int r = setup_inner(err, errlen); LWP_MutexUnlock(setup_mx); return r;
}
static int setup_inner(char *err, size_t errlen)
{
    if (ready) return 0;
    s32 r; int tries = 0;
    do { r = net_init(); if (r == -11) usleep(100000); } while (r == -11 && ++tries < 100);     /* -11 = not ready yet */
    if (r < 0) { snprintf(err, errlen, "Wii network start failed (%d). Check Wii Settings.", (int)r); return -101; }
    time_t now = time(NULL); struct tm *tm = gmtime(&now);
    if (!tm || tm->tm_year + 1900 < 2024) { snprintf(err, errlen, "The Wii clock looks wrong (year %d). Set it in Wii Settings.", tm ? tm->tm_year + 1900 : 0); return -104; }
    mbedtls_x509_crt_init(&cacert); mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&drbg); mbedtls_ssl_config_init(&conf);
    r = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"rbwii", 5);
    if (r) { fmt_mbed(err, errlen, "random seed", r); return -104; }
    r = mbedtls_x509_crt_parse(&cacert, cacert_pem, cacert_pem_len);      /* returns the number of certs it skipped */
    if (r < 0) { fmt_mbed(err, errlen, "CA list", r); return -104; }
    { int n = 0; for (mbedtls_x509_crt *c = &cacert; c && c->version; c = c->next) n++; ca_ok = n; }
    r = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (r) { fmt_mbed(err, errlen, "TLS config", r); return -104; }
    { static const uint16_t groups[] = { 23, 24, 25, 0 };          /* secp256r1, secp384r1, secp521r1 */
      mbedtls_ssl_conf_groups(&conf, groups); }
    { static const int suites[] = { MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256, MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, 0 };      /* AES-128-GCM first: fastest in software on the Wii's CPU */
      mbedtls_ssl_conf_ciphersuites(&conf, suites); }
    mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2); mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
    diag_n = snprintf(diag, sizeof diag, "tls diag: cfg=%u ctx=%u hs=%u ciphers=%p", (unsigned)sizeof(mbedtls_ssl_config), (unsigned)sizeof(mbedtls_ssl_context), 0u, (const void *)mbedtls_ssl_list_ciphersuites());
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);
    mbedtls_ssl_conf_rng(&conf, locked_random, &drbg);
    mbedtls_ssl_conf_read_timeout(&conf, IO_TIMEOUT_MS);
    ready = true; return 0;
}

/* ---- connection: plain socket, optionally wrapped in TLS ---- */
#define RA_SZ 32768
typedef struct { s32 fd; bool tls; mbedtls_ssl_context ssl; u8 rb[4096]; int rpos, rlen; u8 *ra; int rapos, ralen; u64 deadline; } Conn;   /* ra: read-ahead, so TLS does not cost two IOS calls per few bytes */

static int bio_send2(void *ctx, const unsigned char *buf, size_t len)
{
    s32 r = net_send(((Conn *)ctx)->fd, buf, len, 0);
    return r < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)r;
}
static int bio_recv(void *ctx, unsigned char *buf, size_t len, uint32_t timeout)
{
    Conn *c = ctx;
    if (c->rapos >= c->ralen) {
        struct pollsd p = { c->fd, POLLIN, 0 };
        s32 pr = net_poll(&p, 1, timeout ? (s32)timeout : IO_TIMEOUT_MS);
        if (pr == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (pr < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
        if (!c->ra || len >= RA_SZ) { s32 r = net_recv(c->fd, buf, len, 0); return r < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : (int)r; }
        s32 r = net_recv(c->fd, c->ra, RA_SZ, 0);      /* take everything the socket has, up to 32 KB, in one go */
        if (r < 0) return MBEDTLS_ERR_NET_RECV_FAILED;
        if (r == 0) return 0;                          /* peer closed */
        c->rapos = 0; c->ralen = r;
    }
    size_t k = (size_t)(c->ralen - c->rapos); if (k > len) k = len;
    memcpy(buf, c->ra + c->rapos, k); c->rapos += (int)k;
    return (int)k;
}

volatile int net_cancel = 0;
static int raw_read(Conn *c, u8 *buf, size_t n)       /* >0 bytes, 0 = closed, <0 error */
{
    if (net_cancel || (c->deadline && gettime() > c->deadline)) return -1;
    if (c->tls) {
        for (;;) {
            int r = mbedtls_ssl_read(&c->ssl, buf, n);
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
            return r;
        }
    }
    struct pollsd p = { c->fd, POLLIN, 0 };
    s32 pr = net_poll(&p, 1, IO_TIMEOUT_MS);
    if (pr == 0) return -2;
    if (pr < 0) return -1;
    return net_recv(c->fd, buf, n, 0);
}
static int conn_write(Conn *c, const char *d, size_t n)
{
    while (n) {
        int r = c->tls ? mbedtls_ssl_write(&c->ssl, (const u8 *)d, n) : net_send(c->fd, d, n, 0);
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) continue;
        if (r <= 0) return -1;
        d += r; n -= r;
    }
    return 0;
}
static int rd_byte(Conn *c)
{
    if (c->rpos >= c->rlen) { int r = raw_read(c, c->rb, sizeof c->rb); if (r <= 0) return r == 0 ? -1 : -2; c->rlen = r; c->rpos = 0; }
    return c->rb[c->rpos++];
}
static int rd_bytes(Conn *c, u8 *dst, size_t n)        /* returns bytes read (may be short at close), <0 on error */
{
    size_t got = 0;
    while (got < n) {
        if (c->rpos < c->rlen) { size_t k = c->rlen - c->rpos; if (k > n - got) k = n - got; memcpy(dst + got, c->rb + c->rpos, k); c->rpos += k; got += k; continue; }
        int r = raw_read(c, dst + got, n - got);
        if (r == 0) break; if (r < 0) return r; got += r;
    }
    return (int)got;
}
static void conn_close(Conn *c)
{
    if (c->tls) { mbedtls_ssl_close_notify(&c->ssl); mbedtls_ssl_free(&c->ssl); }
    if (c->fd >= 0) net_close(c->fd);
    free(c->ra); c->ra = NULL;
}


/* ---- TLS session cache: a repeat visit to the same host skips the slow key exchange (the Wii's CPU needs about a second for it) ---- */
#define SESS_N 4
static struct { char host[96]; mbedtls_ssl_session s; bool used; } sess[SESS_N]; static int sess_next = 0;
static void sess_lock(void) { LWP_MutexLock(sess_mx); }
static void sess_unlock(void) { LWP_MutexUnlock(sess_mx); }
static void sess_load(mbedtls_ssl_context *ssl, const char *host)
{
    sess_lock();
    for (int i = 0; i < SESS_N; i++) if (sess[i].used && !strcmp(sess[i].host, host)) { mbedtls_ssl_set_session(ssl, &sess[i].s); break; }
    sess_unlock();
}
static void sess_save(mbedtls_ssl_context *ssl, const char *host)
{
    mbedtls_ssl_session ns; mbedtls_ssl_session_init(&ns);
    if (mbedtls_ssl_get_session(ssl, &ns) != 0) { mbedtls_ssl_session_free(&ns); return; }
    sess_lock();
    int k = -1; for (int i = 0; i < SESS_N; i++) if (sess[i].used && !strcmp(sess[i].host, host)) { k = i; break; }
    if (k < 0) { k = sess_next; sess_next = (sess_next + 1) % SESS_N; }
    if (sess[k].used) mbedtls_ssl_session_free(&sess[k].s);
    snprintf(sess[k].host, sizeof sess[k].host, "%s", host); sess[k].s = ns; sess[k].used = true;
    sess_unlock();
}

static void sess_clear(void)             /* forget saved TLS sessions, for example after a connection went bad */
{
    sess_lock();
    for (int i = 0; i < SESS_N; i++) if (sess[i].used) { mbedtls_ssl_session_free(&sess[i].s); sess[i].used = false; }
    sess_unlock();
}

static int conn_open(Conn *c, const char *host, int port, bool tls, char *err, size_t errlen)
{
    memset(c, 0, sizeof *c); c->fd = -1; c->tls = tls;
    u8 ip[4];
    LWP_MutexLock(dns_mx);                  /* the lookup returns a shared buffer */
    struct hostent *he = net_gethostbyname(host);
    bool found = he && he->h_addr_list && he->h_addr_list[0];
    if (found) memcpy(ip, he->h_addr_list[0], 4);
    LWP_MutexUnlock(dns_mx);
    if (!found) { snprintf(err, errlen, "Can't find %s (DNS failed)", host); return -102; }
    net_entropy_feed(gettime());
    c->fd = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (c->fd < 0) { snprintf(err, errlen, "No socket (%d)", (int)c->fd); return -102; }
    struct sockaddr_in sa; memset(&sa, 0, sizeof sa); sa.sin_len = 8; sa.sin_family = AF_INET; sa.sin_port = htons(port);
    memcpy(&sa.sin_addr, ip, 4);
    if (net_connect(c->fd, (struct sockaddr *)&sa, sizeof sa) < 0) { snprintf(err, errlen, "Could not connect to %s", host); net_close(c->fd); c->fd = -1; return -102; }
    net_entropy_feed(gettime());
    if (!tls) return 0;
    mbedtls_ssl_init(&c->ssl);
    int r = mbedtls_ssl_setup(&c->ssl, &conf);
    if (r) { fmt_mbed(err, errlen, "TLS setup", r); return -104; }
    mbedtls_ssl_set_hostname(&c->ssl, host); sess_load(&c->ssl, host);
    c->ra = malloc(RA_SZ); c->rapos = c->ralen = 0;
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send2, NULL, bio_recv);
    while ((r = mbedtls_ssl_handshake(&c->ssl)) != 0) {
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            char vb[160]; mbedtls_x509_crt_verify_info(vb, sizeof vb, "", mbedtls_ssl_get_verify_result(&c->ssl));
            for (char *p = vb; *p; p++) if (*p == '\n') *p = ' ';
            snprintf(err, errlen, "Certificate not trusted: %s", vb);
        } else if (r == MBEDTLS_ERR_SSL_TIMEOUT) snprintf(err, errlen, "TLS handshake timed out");
        else fmt_mbed(err, errlen, "TLS handshake", r);
        mbedtls_ssl_free(&c->ssl); net_close(c->fd); c->fd = -1; c->tls = false; free(c->ra); c->ra = NULL;
        return r == MBEDTLS_ERR_SSL_TIMEOUT ? -103 : -104;
    }
    sess_save(&c->ssl, host);
    return 0;
}

void url_encode(const char *in, char *out, size_t outlen)
{
    size_t o = 0;
    for (; *in && o + 4 < outlen; in++) {
        unsigned char ch = (unsigned char)*in;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~') out[o++] = ch;
        else o += snprintf(out + o, 4, "%%%02X", ch);
    }
    out[o] = 0;
}

static int parse_url(const char *url, bool *tls, char *host, size_t hl, int *port, char *path, size_t pl)
{
    const char *p;
    if (!strncasecmp(url, "https://", 8)) { *tls = true; p = url + 8; *port = 443; }
    else if (!strncasecmp(url, "http://", 7)) { *tls = false; p = url + 7; *port = 80; }
    else return -1;
    const char *slash = strchr(p, '/'); size_t hn = slash ? (size_t)(slash - p) : strlen(p);
    if (hn == 0 || hn >= hl) return -1;
    memcpy(host, p, hn); host[hn] = 0;
    char *colon = strchr(host, ':'); if (colon) { *port = atoi(colon + 1); *colon = 0; }
    snprintf(path, pl, "%s", slash ? slash : "/");
    return 0;
}


static int http_do_inner(HttpReq *q);
static mutex_t net_mx; static bool net_mx_ok;
static bool open_failed;              /* the last attempt failed while connecting, before anything was sent */
static void net_reset(void)           /* after a long idle time the Wii's network stack or an old TLS session can be dead: start both fresh */
{
    sess_clear();
    if (streaming) return;            /* restarting the network would cut off the radio */
    net_deinit();
    s32 r; int tries = 0;
    do { r = net_init(); if (r == -11) usleep(100000); } while (r == -11 && ++tries < 100);
}
int http_do(HttpReq *q)     /* one request at a time; radio streams use net_stream instead */
{
    if (!net_mx_ok) { LWP_MutexInit(&net_mx, true); net_mx_ok = true; }
    LWP_MutexLock(net_mx);
    open_failed = false;
    int r = http_do_inner(q);
    if (!q->quick && (r == -102 || r == -103 || r == -104)) {   /* a dead logo address must not restart the network */
        bool plain_get = !q->method || !strcmp(q->method, "GET");
        bool cert = q->err && (!strncmp(q->err, "Certificate", 11) || !strncmp(q->err, "The Wii clock", 13));
        if (!cert && !net_cancel && (open_failed || (plain_get && q->status == 0))) {     /* nothing reached the server, so trying again is safe */
            net_reset(); open_failed = false; r = http_do_inner(q);
        }
    }
    LWP_MutexUnlock(net_mx); return r;
}
static int http_do_inner(HttpReq *q)
{
    /* GitHub sends release downloads through a signed address close to 1000 characters long, and its reply header is
       close to 6 KB. These buffers are static because http_do allows one transfer at a time. */
    static char url[2048], path[1900], loc[2048], req[2600], hdr[16384];
    snprintf(url, sizeof url, "%s", q->url);
    char err0[4]; char *err = q->err ? q->err : err0; size_t errlen = q->err ? q->errlen : sizeof err0;
    if (q->out) *q->out = NULL; if (q->outlen) *q->outlen = 0; q->status = 0;
    char first_host[128]; int first_port = 0; { bool t0; char p0[8]; char tmp0[1900]; if (parse_url(url, &t0, first_host, sizeof first_host, &first_port, tmp0, sizeof tmp0)) first_host[0] = 0; (void)p0; }
    for (int hop = 0; hop < 6; hop++) {
        bool tls; char host[128]; int port;
        if (parse_url(url, &tls, host, sizeof host, &port, path, sizeof path)) { snprintf(err, errlen, "Bad address"); return -102; }
        bool same_host = tls && port == first_port && !strcasecmp(host, first_host);     /* the login header goes only to the first host, same port, and only over TLS (curl CVE-2018-1000007, CVE-2022-27776) */
        bool has_body = q->body_path || q->body_len;
        size_t blen = q->body_path ? 0 : q->body_len; FILE *bf = NULL;
        if (q->body_path) {
            bf = fopen(q->body_path, "rb"); if (!bf) { snprintf(err, errlen, "Cannot read the file to send"); return -401; }
            fseek(bf, 0, SEEK_END); blen = (size_t)ftell(bf); fseek(bf, 0, SEEK_SET);
        }
        Conn *c = calloc(1, sizeof *c); if (!c) { if (bf) fclose(bf); snprintf(err, errlen, "Out of memory"); return -601; }
        int rc = conn_open(c, host, port, tls, err, errlen);
        if (rc) { open_failed = true; free(c); if (bf) fclose(bf); return rc; }
        if (q->quick) c->deadline = gettime() + secs_to_ticks(8);
        int rl = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: RadioBrowser4Wii/" APP_VERSION " (Nintendo Wii homebrew)\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n",
                          q->method ? q->method : "GET", path, host);
        if (q->auth && same_host) rl += snprintf(req + rl, sizeof req - rl, "Authorization: %s\r\n", q->auth);
        if (q->extra_hdrs && same_host) rl += snprintf(req + rl, sizeof req - rl, "%s", q->extra_hdrs);
        if (has_body) { if (q->ctype) rl += snprintf(req + rl, sizeof req - rl, "Content-Type: %s\r\n", q->ctype); rl += snprintf(req + rl, sizeof req - rl, "Content-Length: %u\r\n", (unsigned)blen); }
        rl += snprintf(req + rl, sizeof req - rl, "\r\n");
        if (rl >= (int)sizeof req) { snprintf(err, errlen, "The request is too long"); conn_close(c); free(c); if (bf) fclose(bf); return -102; }   /* snprintf returns the untruncated length */
        if (conn_write(c, req, rl)) { snprintf(err, errlen, "Send failed"); conn_close(c); free(c); if (bf) fclose(bf); return -102; }
        if (has_body) {
            if (bf) {
                u8 *chunk = malloc(8192); size_t sent = 0; int bad = 0;
                if (!chunk) bad = 2;
                while (!bad && sent < blen) {
                    size_t n = fread(chunk, 1, 8192, bf); if (n == 0) { bad = 3; break; }
                    if (conn_write(c, (const char *)chunk, n)) { bad = 1; break; }
                    sent += n; if (q->prog) q->prog(sent, (double)blen);
                }
                free(chunk); fclose(bf); bf = NULL;
                if (bad) { snprintf(err, errlen, "The upload was interrupted"); conn_close(c); free(c); return -404; }
            } else if (q->body_len && conn_write(c, (const char *)q->body, q->body_len)) { snprintf(err, errlen, "Send failed"); conn_close(c); free(c); return -102; }
        }
        int hn = 0, st = 0;
        while (hn < (int)sizeof hdr - 1) {
            int b = rd_byte(c); if (b < 0) { snprintf(err, errlen, b == -2 ? "Timed out waiting for the server" : "Connection closed early"); conn_close(c); free(c); return b == -2 ? -103 : -102; }
            hdr[hn++] = (char)b; if (hn >= 4 && !memcmp(hdr + hn - 4, "\r\n\r\n", 4)) break;
        }
        hdr[hn] = 0;
        if (hn < 4 || memcmp(hdr + hn - 4, "\r\n\r\n", 4)) { snprintf(err, errlen, "The answer's header was too long"); conn_close(c); free(c); return -102; }
        if (sscanf(hdr, "HTTP/%*d.%*d %d", &st) != 1) { snprintf(err, errlen, "Not an HTTP answer"); conn_close(c); free(c); return -102; }
        q->status = st;
        long long clen = -1; bool chunked = false; loc[0] = 0;
        for (char *l = strstr(hdr, "\r\n"); l; l = strstr(l + 2, "\r\n")) {
            char *ln = l + 2;
            if (!strncasecmp(ln, "Content-Length:", 15)) { clen = strtoll(ln + 15, NULL, 10); if (clen < 0) clen = -1; }   /* long is 32 bits here: atol stops at 2 GiB */
            else if (!strncasecmp(ln, "Transfer-Encoding:", 18) && has_chunked(ln)) chunked = true;
            else if (!strncasecmp(ln, "Location:", 9)) { char *v = ln + 9; while (*v == ' ') v++; size_t k = strcspn(v, "\r\n"); if (k >= sizeof loc) k = sizeof loc - 1; memcpy(loc, v, k); loc[k] = 0; }
        }
        if (st >= 300 && st < 400 && loc[0] && !has_body) {
            conn_close(c); free(c);
            if (loc[0] == '/') { static char b[2048]; snprintf(b, sizeof b, "%s://%s%s", tls ? "https" : "http", host, loc); snprintf(url, sizeof url, "%s", b); }
            else snprintf(url, sizeof url, "%s", loc);
            continue;
        }
        bool ok = (st >= 200 && st < 300);
        bool want_body_on_error = q->keep_error_body && !ok;
        if (!ok && !want_body_on_error) {
            int code = (st == 429 || st == 503) ? -105 : (st == 401 || st == 403) ? -202 : (st == 404 || st == 410) ? -201 : -102;
            if (code == -105) snprintf(err, errlen, "The server is busy (HTTP %d). Try again in a minute.", st);
            else if (code == -202) snprintf(err, errlen, "Needs a signed-in account (HTTP %d)", st);
            else if (code == -201) snprintf(err, errlen, "Item not available (HTTP %d)", st);
            else snprintf(err, errlen, "Unexpected answer (HTTP %d)", st);
            conn_close(c); free(c); return code;
        }
        if (q->save_path && ok && clen >= 4294967295LL) { snprintf(err, errlen, "FAT32 cards cannot hold a file this big (4 GB limit)"); conn_close(c); free(c); return -402; }
        if (q->save_path == NULL && clen > 0 && (unsigned long long)clen > q->max_bytes) { snprintf(err, errlen, "File is %lld bytes, over the %u byte limit", clen, (unsigned)q->max_bytes); conn_close(c); free(c); return -601; }
        FILE *sf = NULL;
        if (q->save_path && ok) { sf = fopen(q->save_path, "wb"); if (!sf) { snprintf(err, errlen, "Cannot write to the SD card"); conn_close(c); free(c); return -401; } }
        size_t cap = (!sf && clen > 0) ? (size_t)clen + 1 : 65536, len = 0, total = 0; u8 *buf = sf ? malloc(65536) : malloc(cap);
        if (!buf) { snprintf(err, errlen, "Out of memory"); conn_close(c); free(c); if (sf) fclose(sf); return -601; }
        int fail = 0;
        #define SINK(ptr, n) do { if (sf) { if (fwrite((ptr), 1, (n), sf) != (size_t)(n)) { fail = 3; } } } while (0)
        if (chunked) {
            for (;;) {
                char ln[32]; int k = 0, b;
                while ((b = rd_byte(c)) >= 0 && b != '\n' && k < 30) if (b != '\r') ln[k++] = (char)b;
                if (b < 0) { fail = 1; break; }
                ln[k] = 0; long csz = strtol(ln, NULL, 16); if (csz <= 0) break;
                if (sf) {
                    long left = csz; while (left > 0 && !fail) { long w = left > 65536 ? 65536 : left; if (rd_bytes(c, buf, w) != w) { fail = 1; break; } SINK(buf, w); left -= w; total += w; if (q->prog) q->prog(total, -1.0); }
                    if (fail) break; rd_byte(c); rd_byte(c); continue;
                }
                if (len + csz + 1 > q->max_bytes + 1) { snprintf(err, errlen, "Answer too big"); fail = 2; break; }
                if (len + csz + 1 > cap) { while (len + csz + 1 > cap) cap *= 2; u8 *nb = realloc(buf, cap); if (!nb) { fail = 2; snprintf(err, errlen, "Out of memory"); break; } buf = nb; }
                if (rd_bytes(c, buf + len, csz) != csz) { fail = 1; break; }
                len += csz; rd_byte(c); rd_byte(c);
                if (q->prog) q->prog(len, -1.0);
            }
        } else if (sf) {
            for (;;) {
                if (clen >= 0 && (long long)total >= clen) break;
                size_t want = 65536; if (clen >= 0 && (long long)want > clen - (long long)total) want = (size_t)(clen - (long long)total);
                int r = rd_bytes(c, buf, want); if (r < 0) { fail = 1; break; } if (r == 0) break;
                SINK(buf, r); if (fail) break; total += r; if (q->prog) q->prog(total, (double)clen);
            }
            if (!fail && clen > 0 && (long long)total < clen) fail = 1;
        } else {
            for (;;) {
                if (clen > 0 && (long long)len >= clen) break;
                if (len + 1 >= cap) { if (len + 1 > q->max_bytes) { fail = 2; snprintf(err, errlen, "Answer too big"); break; } cap *= 2; u8 *nb = realloc(buf, cap); if (!nb) { fail = 2; snprintf(err, errlen, "Out of memory"); break; } buf = nb; }
                size_t want = cap - 1 - len; if (clen > 0 && (long long)want > clen - (long long)len) want = (size_t)(clen - (long long)len); if (want > 16384) want = 16384;
                int r = rd_bytes(c, buf + len, want);
                if (r < 0) { fail = 1; break; } if (r == 0) break;
                len += r; if (q->prog) q->prog(len, (double)clen);
            }
            if (!fail && clen > 0 && (long long)len < clen) fail = 1;
        }
        conn_close(c); free(c);
        if (sf) { fclose(sf); if (fail) remove(q->save_path); }
        if (fail) { if (fail == 1) snprintf(err, errlen, "The connection dropped after %u bytes", (unsigned)(sf ? total : len)); else if (fail == 3) snprintf(err, errlen, "The SD card is full or write failed"); free(buf); return fail == 1 ? -404 : fail == 3 ? -402 : -601; }
        if (sf) { free(buf); if (q->outlen) *q->outlen = total; return 0; }
        buf[len] = 0; if (q->out) *q->out = buf; else free(buf); if (q->outlen) *q->outlen = len;
        if (!ok) { snprintf(err, errlen, "HTTP %d", st); return -202 + (st == 401 || st == 403 ? 0 : 100); }
        return 0;
    }
    snprintf(err, errlen, "Too many redirects"); return -102;
}

int http_get(const char *url, size_t max_bytes, u8 **out, size_t *outlen, net_progress_fn prog, char *err, size_t errlen)
{
    HttpReq q; memset(&q, 0, sizeof q); q.method = "GET"; q.url = url; q.max_bytes = max_bytes; q.out = out; q.outlen = outlen; q.prog = prog; q.err = err; q.errlen = errlen;
    return http_do(&q);
}
int http_save(const char *url, const char *path, net_progress_fn prog, char *err, size_t errlen)
{
    HttpReq q; memset(&q, 0, sizeof q); q.method = "GET"; q.url = url; q.save_path = path; q.prog = prog; q.err = err; q.errlen = errlen;
    return http_do(&q);
}

/* ---- live streams: a connection that stays open until the caller stops it ---- */
static bool conn_waiting(Conn *c)          /* true if a read can go ahead without blocking */
{
    if (c->rpos < c->rlen) return true;
    if (c->tls && (mbedtls_ssl_get_bytes_avail(&c->ssl) || c->rapos < c->ralen)) return true;
    struct pollsd p = { c->fd, POLLIN, 0 };
    return net_poll(&p, 1, 100) != 0;      /* errors count as ready so that the read reports them */
}

/* Connects, asks for url and reads the reply header, following redirects. url (600 bytes) ends up holding the
   address that answered. Returns 0 with c open, 1 if stopped, -1 on failure. */
static int stream_open(Conn *c, char *url, bool icy, const StreamCb *cb, StreamHead *h, char *err, size_t errlen)
{
    char *path = malloc(600), *req = malloc(1024), *hdr = malloc(8192); int ret = -1;
    if (!path || !req || !hdr) { snprintf(err, errlen, "Out of memory"); goto done; }
    for (int hop = 0; hop < 6; hop++) {
        bool tls; char host[128]; int port;
        if (cb->stopped(cb->ctx)) { ret = 1; goto done; }
        if (parse_url(url, &tls, host, sizeof host, &port, path, 600)) { snprintf(err, errlen, "Bad address"); goto done; }
        if (conn_open(c, host, port, tls, err, errlen)) goto done;
        int rl = snprintf(req, 1024, "GET %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: RadioBrowser4Wii/" APP_VERSION " (Nintendo Wii homebrew)\r\n"
                          "Accept: */*\r\n%sConnection: close\r\n\r\n", path, host, port, icy ? "Icy-MetaData: 1\r\n" : "");
        if (rl >= 1024 || conn_write(c, req, rl)) { snprintf(err, errlen, "Send failed"); conn_close(c); goto done; }
        int hn = 0, idle = 0; bool full = false;
        while (hn < 8191) {
            if (cb->stopped(cb->ctx)) { conn_close(c); ret = 1; goto done; }
            if (!conn_waiting(c)) { if (++idle > 150) break; continue; }
            int b = rd_byte(c); if (b < 0) break;
            hdr[hn++] = (char)b;
            if ((hn >= 4 && !memcmp(hdr + hn - 4, "\r\n\r\n", 4)) || (hn >= 2 && !memcmp(hdr + hn - 2, "\n\n", 2))) { full = true; break; }
        }
        hdr[hn] = 0;
        if (!full || head_parse(hdr, h)) { snprintf(err, errlen, "The station did not answer"); conn_close(c); goto done; }
        if (h->status >= 300 && h->status < 400 && h->location[0]) {
            conn_close(c);
            if (h->location[0] == '/') { snprintf(req, 1024, "%s://%s:%d%s", tls ? "https" : "http", host, port, h->location); snprintf(url, 600, "%s", req); }
            else snprintf(url, 600, "%s", h->location);
            continue;
        }
        if (h->status != 200) { snprintf(err, errlen, "The station said no (HTTP %d)", h->status); conn_close(c); goto done; }
        ret = 0; goto done;
    }
    snprintf(err, errlen, "Too many redirects");
done:
    free(path); free(req); free(hdr);
    return ret;
}

/* One whole file (a playlist, or one piece of an HLS stream) into memory. */
typedef struct { u8 *p; size_t n, max; } Sink;
static int sink_add(void *ctx, const unsigned char *p, size_t n)
{
    Sink *s = ctx;
    if (n > s->max - s->n) return 1;
    memcpy(s->p + s->n, p, n); s->n += n;
    return 0;
}
static int stream_fetch(char *url, Sink *to, const StreamCb *cb, char *err, size_t errlen)
{
    Conn *c = calloc(1, sizeof *c); Demux *dm = calloc(1, sizeof *dm); u8 *buf = malloc(8192); StreamHead *h = malloc(sizeof *h);
    int ret = -1, idle = 0;
    to->n = 0;
    if (!c || !dm || !buf || !h) { snprintf(err, errlen, "Out of memory"); goto done; }
    ret = stream_open(c, url, false, cb, h, err, errlen);
    if (ret) goto done;
    demux_init(dm, h->chunked, 0); dm->ctx = to; dm->audio = sink_add; dm->title = NULL;
    for (;;) {
        if (cb->stopped(cb->ctx)) { ret = 1; break; }
        if (!conn_waiting(c)) { if (++idle > 150) { snprintf(err, errlen, "The station stopped sending"); ret = -1; break; } continue; }
        int r;
        if (c->rpos < c->rlen) { r = c->rlen - c->rpos; memcpy(buf, c->rb + c->rpos, r); c->rpos = c->rlen; }
        else r = raw_read(c, buf, 8192);
        if (r <= 0) break;                                /* the server closes the connection at the end */
        idle = 0;
        int d = demux_feed(dm, buf, (size_t)r);
        if (d > 0) break;
        if (d < 0) { snprintf(err, errlen, "The stream data was damaged"); ret = -1; break; }
    }
    conn_close(c);
done:
    free(c); free(dm); free(buf); free(h);
    return ret;
}

#define LIST_MAX (64 * 1024)
#define SEG_MAX (2 * 1024 * 1024)

static void hls_wait(const StreamCb *cb, int tenths) { while (tenths-- > 0 && !cb->stopped(cb->ctx)) usleep(100000); }

/* Plays an HLS station: reads the playlist, downloads each new piece in turn, and reads the playlist again for more. */
static int hls_stream(const char *start, const StreamCb *cb, char *err, size_t errlen)
{
    HlsList *h = malloc(sizeof *h); char *list = malloc(600), *url = malloc(600);
    Sink text = { malloc(LIST_MAX + 1), 0, LIST_MAX }, seg = { malloc(SEG_MAX), 0, SEG_MAX };
    int ret = -1, r, kbps = 0, fails = 0, quiet = 0; long long next = -1; bool told = false;
    if (!h || !list || !url || !text.p || !seg.p) { snprintf(err, errlen, "Out of memory"); goto done; }
    snprintf(list, 600, "%s", start);
    while (!cb->stopped(cb->ctx)) {
        snprintf(url, 600, "%s", list);
        r = stream_fetch(url, &text, cb, err, errlen);
        if (r > 0) break;
        if (r < 0) { if (++fails > 3) goto done; hls_wait(cb, 20); continue; }
        text.p[text.n] = 0;
        if (hls_parse((const char *)text.p, url, h)) { snprintf(err, errlen, "This kind of playlist is not supported"); goto done; }
        if (h->master) {
            if (!h->variant[0] || !strcmp(h->variant, list) || ++fails > 3) { snprintf(err, errlen, "This kind of playlist is not supported"); goto done; }
            kbps = h->kbps; snprintf(list, 600, "%s", h->variant); continue;
        }
        if (h->locked) { snprintf(err, errlen, "This kind of stream can't be played"); goto done; }
        fails = 0;
        long long end = h->first + h->count;
        if (next < 0 || next > end + 1) next = end - 3;    /* start near the newest; also if the numbering starts over */
        if (next < h->first) next = h->first;
        /* Some stations name a song only on the piece where it starts. Joining in the middle of one, the name
           is on a piece that is not played, so the newest one before the starting point is shown. */
        if (!told && cb->title)
            for (long long i = next - 1; i >= h->first; i--)
                if (h->seg[i - h->first].title[0]) { cb->title(cb->ctx, h->seg[i - h->first].title); break; }
        bool got = false;
        for (; next < end && !cb->stopped(cb->ctx); next++) {
            const HlsSegment *s = &h->seg[next - h->first];
            snprintf(url, 600, "%s", s->url);
            r = stream_fetch(url, &seg, cb, err, errlen);
            if (r > 0) break;
            if (r < 0) { if (++fails > 3) goto done; continue; }      /* skip a piece that can't be had */
            const char *type; size_t n = hls_audio(seg.p, seg.n, &type);
            if (!n) { snprintf(err, errlen, "This kind of stream can't be played"); goto done; }
            if (!told) {
                StreamHead *head = calloc(1, sizeof *head);
                if (!head) { snprintf(err, errlen, "Out of memory"); goto done; }
                snprintf(head->type, sizeof head->type, "%s", type); head->bitrate = kbps;
                if (cb->head) cb->head(cb->ctx, head);
                free(head); told = true;
            }
            if (cb->audio(cb->ctx, seg.p, n)) break;
            if (s->title[0] && cb->title) cb->title(cb->ctx, s->title);
            got = true; fails = 0;
        }
        if (h->ended && next >= end) { snprintf(err, errlen, "The stream ended"); goto done; }
        int step = h->target > 1 && h->target <= 30 ? h->target * 5 : 20;     /* half a piece, in tenths of a second */
        if (got) quiet = 0;
        else if ((quiet += step) > 600) { snprintf(err, errlen, "The station stopped sending"); goto done; }
        hls_wait(cb, step);
    }
    ret = 0;
done:
    if (ret && cb->stopped(cb->ctx)) ret = 0;
    free(h); free(list); free(url); free(text.p); free(seg.p);
    return ret;
}

static int stream_inner(const char *start, const StreamCb *cb, char *err, size_t errlen)
{
    char *url = malloc(600), *hdr = malloc(8192); u8 *buf = malloc(8192);
    Demux *dm = calloc(1, sizeof *dm); Conn *c = calloc(1, sizeof *c); StreamHead h; int ret = -1;
    if (!url || !hdr || !buf || !dm || !c) { snprintf(err, errlen, "Out of memory"); goto done; }
    snprintf(url, 600, "%s", start);
    for (int hop = 0; hop < 6; hop++) {
        int r = stream_open(c, url, true, cb, &h, err, errlen);
        if (r) { ret = r > 0 ? 0 : -1; goto done; }
        const char *path = strstr(url, "://"); path = path ? strchr(path + 3, '/') : NULL; if (!path) path = "";
        int idle = 0;
        size_t pl = strcspn(path, "?");
        bool list = strstr(h.type, "mpegurl") || strstr(h.type, "scpls") || (pl > 4 && (!strncasecmp(path + pl - 4, ".m3u", 4) || !strncasecmp(path + pl - 4, ".pls", 4))) || (pl > 5 && !strncasecmp(path + pl - 5, ".m3u8", 5));
        if (list && !h.metaint) {
            int n = 0; idle = 0;
            while (n < 8191 && !cb->stopped(cb->ctx)) {
                if (!conn_waiting(c)) { if (++idle > 100) break; continue; }
                if (c->rpos < c->rlen) { r = c->rlen - c->rpos; if (r > 8191 - n) r = 8191 - n; memcpy(hdr + n, c->rb + c->rpos, r); c->rpos += r; }
                else r = raw_read(c, (u8 *)hdr + n, 8191 - n);
                if (r <= 0) break;
                n += r;
            }
            hdr[n] = 0; conn_close(c);
            if (strstr(hdr, "#EXT-X-")) { ret = hls_stream(url, cb, err, errlen); goto done; }
            if (!playlist_first(hdr, url, 600)) { snprintf(err, errlen, "This kind of playlist is not supported"); goto done; }
            continue;
        }
        if (strstr(h.type, "video/") || strstr(h.type, "mp4") || strstr(h.type, "flac") || strstr(h.type, "text/html")) {
            snprintf(err, errlen, "This kind of stream can't be played (%s)", h.type); conn_close(c); goto done;
        }
        if (cb->head) cb->head(cb->ctx, &h);
        demux_init(dm, h.chunked, h.metaint); dm->ctx = cb->ctx; dm->audio = cb->audio; dm->title = cb->title;
        idle = 0;
        for (;;) {
            if (cb->stopped(cb->ctx)) { ret = 0; break; }
            if (!conn_waiting(c)) { if (++idle > 150) { snprintf(err, errlen, "The station stopped sending"); break; } continue; }
            int r;
            if (c->rpos < c->rlen) { r = c->rlen - c->rpos; memcpy(buf, c->rb + c->rpos, r); c->rpos = c->rlen; }
            else r = raw_read(c, buf, 8192);
            if (r <= 0) { snprintf(err, errlen, "The connection dropped"); break; }
            idle = 0;
            int d = demux_feed(dm, buf, (size_t)r);
            if (d) { if (cb->stopped(cb->ctx)) ret = 0; else snprintf(err, errlen, d > 0 ? "The stream ended" : "The stream data was damaged"); break; }
        }
        conn_close(c); goto done;
    }
    snprintf(err, errlen, "Too many redirects");
done:
    free(url); free(hdr); free(buf); free(dm); free(c);
    return ret;
}

int net_stream(const char *url, const StreamCb *cb, char *err, size_t errlen)
{
    if (net_setup(err, errlen)) return -1;
    streaming = 1; int r = stream_inner(url, cb, err, errlen); streaming = 0;
    return r;
}
