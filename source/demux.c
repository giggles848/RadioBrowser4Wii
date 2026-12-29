#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "demux.h"

static void value(const char *v, char *out, size_t n)
{
    while (*v == ' ' || *v == '\t') v++;
    size_t k = strcspn(v, "\r\n"); if (k >= n) k = n - 1;
    memcpy(out, v, k); out[k] = 0;
    while (k && out[k - 1] == ' ') out[--k] = 0;
}

int head_parse(const char *hdr, StreamHead *h)
{
    memset(h, 0, sizeof *h);
    if (!strncmp(hdr, "ICY ", 4)) h->status = atoi(hdr + 4);
    else if (!strncmp(hdr, "HTTP/", 5)) { const char *sp = strchr(hdr, ' '); h->status = sp ? atoi(sp + 1) : 0; }
    if (h->status < 100 || h->status > 599) return -1;
    for (const char *l = strchr(hdr, '\n'); l; l = strchr(l + 1, '\n')) {
        const char *ln = l + 1; char num[24];
        if (!strncasecmp(ln, "icy-metaint:", 12)) { value(ln + 12, num, sizeof num); long v = atol(num); h->metaint = v > 0 && v < 1000000 ? (int)v : 0; }
        else if (!strncasecmp(ln, "icy-br:", 7)) { value(ln + 7, num, sizeof num); int v = atoi(num); h->bitrate = v > 0 && v < 10000 ? v : 0; }
        else if (!strncasecmp(ln, "icy-name:", 9)) value(ln + 9, h->name, sizeof h->name);
        else if (!strncasecmp(ln, "location:", 9)) value(ln + 9, h->location, sizeof h->location);
        else if (!strncasecmp(ln, "transfer-encoding:", 18)) { char v[32]; value(ln + 18, v, sizeof v); h->chunked = strstr(v, "chunked") != NULL; }
        else if (!strncasecmp(ln, "content-type:", 13)) {
            value(ln + 13, h->type, sizeof h->type);
            h->type[strcspn(h->type, "; ")] = 0;
            for (char *p = h->type; *p; p++) *p = (char)tolower((unsigned char)*p);
        }
    }
    return 0;
}

void demux_init(Demux *d, bool chunked, int metaint)
{
    d->chunked = chunked; d->cstate = 0; d->cleft = 0; d->clen = 0; d->ended = false;
    d->metaint = metaint; d->audio_left = metaint; d->meta_left = 0; d->meta_len = 0;
}

static void meta_done(Demux *d)
{
    d->meta[d->meta_len] = 0;
    char *a = strstr(d->meta, "StreamTitle='");
    if (a && d->title) {
        a += 13;
        char *b = strstr(a, "';");              /* a title may hold an apostrophe, so look for the closing pair */
        if (!b) b = strrchr(a, '\'');
        if (b) *b = 0;
        d->title(d->ctx, a);
    }
}

/* audio and title blocks, after chunk framing has been removed */
static int body(Demux *d, const unsigned char *p, size_t n)
{
    if (!d->metaint) return n && d->audio(d->ctx, p, n) ? -1 : 0;
    while (n) {
        if (d->meta_left) {
            size_t k = n < (size_t)d->meta_left ? n : (size_t)d->meta_left;
            memcpy(d->meta + d->meta_len, p, k); d->meta_len += (int)k; d->meta_left -= (int)k; p += k; n -= k;
            if (!d->meta_left) { meta_done(d); d->audio_left = d->metaint; }
        } else if (d->audio_left) {
            size_t k = n < (size_t)d->audio_left ? n : (size_t)d->audio_left;
            if (d->audio(d->ctx, p, k)) return -1;
            d->audio_left -= (int)k; p += k; n -= k;
        } else {                                 /* length byte, in units of 16 */
            d->meta_left = *p++ * 16; n--; d->meta_len = 0;
            if (!d->meta_left) d->audio_left = d->metaint;
        }
    }
    return 0;
}

int demux_feed(Demux *d, const unsigned char *p, size_t n)
{
    if (!d->chunked) return body(d, p, n);
    while (n && !d->ended) {
        if (d->cstate == 0) {                    /* the size line */
            char c = (char)*p++; n--;
            if (c == '\n') {
                d->cline[d->clen] = 0; d->clen = 0;
                char *end; long v = strtol(d->cline, &end, 16);
                if (end == d->cline || v < 0 || v > 0x1000000) return -1;
                if (!v) { d->ended = true; break; }
                d->cleft = v; d->cstate = 1;
            } else if (c != '\r') { if (d->clen >= (int)sizeof d->cline - 1) return -1; d->cline[d->clen++] = c; }
        } else if (d->cstate == 1) {
            size_t k = n < (size_t)d->cleft ? n : (size_t)d->cleft;
            if (body(d, p, k)) return -1;
            d->cleft -= (long)k; p += k; n -= k;
            if (!d->cleft) d->cstate = 2;
        } else {                                 /* the line break after a chunk */
            char c = (char)*p++; n--;
            if (c == '\n') d->cstate = 0; else if (c != '\r') return -1;
        }
    }
    return d->ended ? 1 : 0;
}

static int utf8_next(const unsigned char **s)
{
    const unsigned char *p = *s; int c = *p++, n;
    if (c < 0x80) { *s = p; return c; }
    if ((c & 0xE0) == 0xC0 && c >= 0xC2) { c &= 31; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 15; n = 2; }
    else if ((c & 0xF8) == 0xF0 && c <= 0xF4) { c &= 7; n = 3; }
    else return -1;
    while (n--) { if ((*p & 0xC0) != 0x80) return -1; c = (c << 6) | (*p++ & 63); }
    *s = p; return c;
}

void text_latin(const char *in, char *out, size_t outlen)
{
    const unsigned char *s = (const unsigned char *)in; bool utf = true;
    for (const unsigned char *t = s; *t; ) if (utf8_next(&t) < 0) { utf = false; break; }
    size_t o = 0;
    while (*s && o + 4 < outlen) {
        int c = utf ? utf8_next(&s) : *s++;
        const char *rep = NULL;
        if (c == 0x2018 || c == 0x2019) c = '\'';
        else if (c == 0x201C || c == 0x201D) c = '"';
        else if (c == 0x2013 || c == 0x2014 || c == 0x2212) c = '-';
        else if (c == 0x2026) rep = "...";
        if (rep) { while (*rep) out[o++] = *rep++; continue; }
        if (c < 32 || (c >= 127 && c < 160)) c = ' ';
        else if (c > 255) c = '?';
        if (c == ' ' && (!o || out[o - 1] == ' ')) continue;
        out[o++] = (char)c;
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}

bool playlist_first(const char *body, char *out, size_t outlen)
{
    for (const char *l = body; l && *l; ) {
        const char *s = l; while (*s == ' ' || *s == '\t') s++;
        if (!strncasecmp(s, "File", 4)) { const char *e = s + 4; while (isdigit((unsigned char)*e)) e++; if (*e == '=') s = e + 1; }
        if (!strncasecmp(s, "http://", 7) || !strncasecmp(s, "https://", 8)) {
            size_t k = strcspn(s, "\r\n \t"); if (k >= outlen) return false;
            memcpy(out, s, k); out[k] = 0; return true;
        }
        l = strchr(l, '\n'); if (l) l++;
    }
    return false;
}
