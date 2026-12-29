#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "hls.h"

/* A line in a playlist may be a full address, or one relative to the playlist's own address. */
static bool join(const char *base, const char *ref, size_t len, char *out)
{
    int k;
    const char *scheme = strstr(base, "://");
    if (!scheme) return false;
    if ((len > 7 && !strncasecmp(ref, "http://", 7)) || (len > 8 && !strncasecmp(ref, "https://", 8)))
        k = snprintf(out, HLS_URL, "%.*s", (int)len, ref);
    else if (len > 2 && ref[0] == '/' && ref[1] == '/')
        k = snprintf(out, HLS_URL, "%.*s:%.*s", (int)(scheme - base), base, (int)len, ref);
    else {
        const char *host_end = scheme + 3 + strcspn(scheme + 3, "/?"), *keep = host_end;
        if (ref[0] != '/') {
            for (const char *p = host_end, *q = base + strcspn(base, "?"); p < q; p++) if (*p == '/') keep = p + 1;
        }
        const char *gap = (ref[0] != '/' && keep == host_end) ? "/" : "";
        k = snprintf(out, HLS_URL, "%.*s%s%.*s", (int)(keep - base), base, gap, (int)len, ref);
    }
    return k > 0 && k < HLS_URL;
}

int hls_parse(const char *text, const char *base, HlsList *h)
{
    memset(h, 0, sizeof *h);
    if (!strncmp(text, "\xEF\xBB\xBF", 3)) text += 3;
    if (strncmp(text, "#EXTM3U", 7) || !strstr(text, "#EXT-X-")) return -1;
    bool want_variant = false; char title[128] = ""; int kbps = 0;
    for (const char *l = text; *l; ) {
        size_t len = strcspn(l, "\r\n");
        if (!strncmp(l, "#EXT-X-STREAM-INF:", 18)) {
            h->master = true; want_variant = true;
            const char *b = strstr(l, "BANDWIDTH="); kbps = b && b < l + len ? atoi(b + 10) / 1000 : 0;
        }
        else if (!strncmp(l, "#EXT-X-MEDIA-SEQUENCE:", 22)) h->first = strtoll(l + 22, NULL, 10);
        else if (!strncmp(l, "#EXT-X-TARGETDURATION:", 22)) h->target = atoi(l + 22);
        else if (!strncmp(l, "#EXT-X-ENDLIST", 14)) h->ended = true;
        else if (!strncmp(l, "#EXT-X-KEY:", 11)) { const char *m = strstr(l, "METHOD=NONE"); if (!m || m >= l + len) h->locked = true; }
        else if (!strncmp(l, "#EXT-X-MAP:", 11) || !strncmp(l, "#EXT-X-BYTERANGE:", 17)) h->locked = true;
        else if (!strncmp(l, "#EXTINF:", 8)) {
            /* some stations put the song after the length; lists of name="value" pairs are left out */
            const char *c = memchr(l, ',', len);
            title[0] = 0;
            if (c) {
                snprintf(title, sizeof title, "%.*s", (int)(l + len - c - 1), c + 1);
                if (strstr(title, "=\"")) title[0] = 0;
            }
        }
        else if (len && l[0] != '#') {
            if (h->master) {
                if (want_variant && !h->variant[0] && join(base, l, len, h->variant)) h->kbps = kbps;
                want_variant = false;
            } else {
                if (h->count == HLS_SEGMENTS) {        /* drop the oldest */
                    memmove(h->seg, h->seg + 1, sizeof h->seg[0] * (HLS_SEGMENTS - 1));
                    h->count--; h->first++;
                }
                HlsSegment *s = &h->seg[h->count];
                if (!join(base, l, len, s->url)) return -1;
                memcpy(s->title, title, sizeof s->title); title[0] = 0;
                h->count++;
            }
        }
        l += len; while (*l == '\r' || *l == '\n') l++;
    }
    return 0;
}

/* MPEG transport stream: 188 byte packets. The first table says where the second is, the second says which
   packets hold the sound. */
static size_t ts_audio(unsigned char *p, size_t n, const char **type)
{
    size_t out = 0; int map = -1, sound = -1;
    for (size_t at = 0; at + 188 <= n && p[at] == 0x47; at += 188) {
        unsigned char *k = p + at;
        int pid = ((k[1] & 0x1F) << 8) | k[2]; bool start = k[1] & 0x40;
        int off = 4;
        if (k[3] & 0x20) off += 1 + k[4];
        if (!(k[3] & 0x10) || off >= 188) continue;
        unsigned char *d = k + off; int len = 188 - off;
        if (pid == 0 || pid == map) {
            if (!start || 1 + d[0] >= len) continue;
            unsigned char *t = d + 1 + d[0]; int left = len - 1 - d[0];
            if (left < 12) continue;
            int end = 3 + (((t[1] & 0x0F) << 8) | t[2]) - 4;          /* without the checksum */
            if (end > left) end = left;
            if (pid == 0 && t[0] == 0) {
                for (int i = 8; i + 4 <= end; i += 4)
                    if (t[i] || t[i + 1]) { map = ((t[i + 2] & 0x1F) << 8) | t[i + 3]; break; }
            } else if (pid == map && t[0] == 2) {
                for (int i = 12 + (((t[10] & 0x0F) << 8) | t[11]); i + 5 <= end; i += 5 + (((t[i + 3] & 0x0F) << 8) | t[i + 4])) {
                    if (t[i] == 0x0F || t[i] == 0x03 || t[i] == 0x04) {
                        sound = ((t[i + 1] & 0x1F) << 8) | t[i + 2];
                        *type = t[i] == 0x0F ? "audio/aac" : "audio/mpeg";
                        break;
                    }
                }
            }
        } else if (pid == sound) {
            if (start) {                                               /* skip the packet header in front of the sound */
                if (len < 9 || d[0] || d[1] || d[2] != 1 || 9 + d[8] > len) continue;
                int skip = 9 + d[8]; d += skip; len -= skip;
            }
            memmove(p + out, d, (size_t)len); out += (size_t)len;      /* out is always behind the packet being read */
        }
    }
    return out;
}

size_t hls_audio(unsigned char *p, size_t n, const char **type)
{
    *type = "audio/aac";
    if (n >= 188 && p[0] == 0x47) return ts_audio(p, n, type);
    size_t at = 0;
    while (at + 10 <= n && !memcmp(p + at, "ID3", 3))                  /* timing tags in front of the sound */
        at += 10 + (((size_t)(p[at + 6] & 0x7F) << 21) | ((p[at + 7] & 0x7F) << 14) | ((p[at + 8] & 0x7F) << 7) | (p[at + 9] & 0x7F));
    if (at + 2 > n || p[at] != 0xFF || (p[at + 1] & 0xE0) != 0xE0) return 0;
    if ((p[at + 1] & 0xF6) != 0xF0) *type = "audio/mpeg";
    memmove(p, p + at, n - at);
    return n - at;
}
