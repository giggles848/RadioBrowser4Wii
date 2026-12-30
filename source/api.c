#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <jansson.h>
#include "api.h"
#include "demux.h"

/* typed text is Latin-1, the database wants percent-encoded UTF-8 */
static void enc(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (; *in && o + 7 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) && c < 128) out[o++] = (char)c;
        else if (c == '-' || c == '_' || c == '.') out[o++] = (char)c;
        else if (c < 128) o += (size_t)snprintf(out + o, 4, "%%%02X", c);
        else o += (size_t)snprintf(out + o, 7, "%%%02X%%%02X", 0xC0 | (c >> 6), 0x80 | (c & 63));
    }
    out[o] = 0;
}

void api_search_url(const char *server, int kind, const char *arg, char *out, size_t n)
{
    char a[200] = ""; if (arg) enc(arg, a, sizeof a);
    const char *key = kind == Q_NAME ? "name" : kind == Q_TAG ? "tag" : kind == Q_REGION ? "state" : kind == Q_COUNTRY ? "countrycode" : NULL;
    int k = snprintf(out, n, "https://%s/json/stations/search?hidebroken=true&order=%s&reverse=true&limit=%d",
                     server, kind == Q_VOTED ? "votes" : "clickcount", MAX_STATIONS);
    if (key && k > 0 && (size_t)k < n) snprintf(out + k, n - (size_t)k, "&%s=%s", key, a);
}

static const char *str(json_t *o, const char *k) { const char *s = json_string_value(json_object_get(o, k)); return s ? s : ""; }
static int num(json_t *o, const char *k) { json_t *v = json_object_get(o, k); return json_is_integer(v) ? (int)json_integer_value(v) : 0; }

static int parse_stations(const char *json, Station *out, int max, bool saved)
{
    json_error_t e; json_t *root = json_loads(json, 0, &e);
    if (!json_is_array(root)) { json_decref(root); return -1; }
    int n = 0; size_t i; json_t *o;
    json_array_foreach(root, i, o) {
        if (n >= max) break;
        const char *url = str(o, "url_resolved"); if (!url[0]) url = str(o, "url");
        if (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8)) continue;
        if (strlen(url) >= sizeof out->url || strpbrk(url, "\r\n ")) continue;
        const char *codec = str(o, "codec");
        if (!saved && strcasecmp(codec, "MP3") && strcasecmp(codec, "AAC") && strcasecmp(codec, "AAC+") && strcasecmp(codec, "OGG")) continue;
        Station *s = &out[n]; memset(s, 0, sizeof *s);
        text_latin(str(o, "name"), s->name, sizeof s->name);
        if (!s->name[0]) continue;
        snprintf(s->url, sizeof s->url, "%s", url);
        snprintf(s->uuid, sizeof s->uuid, "%s", str(o, "stationuuid"));
        snprintf(s->country, sizeof s->country, "%s", str(o, "countrycode"));
        text_latin(str(o, "state"), s->region, sizeof s->region);
        text_latin(str(o, "tags"), s->tags, sizeof s->tags);
        const char *icon = str(o, "favicon");
        bool plain = (!strncasecmp(icon, "http://", 7) || !strncasecmp(icon, "https://", 8)) && strlen(icon) < sizeof s->icon;
        for (const unsigned char *c = (const unsigned char *)icon; plain && *c; c++) if (*c <= ' ' || *c >= 127) plain = false;   /* nothing that could break the request */
        if (plain) snprintf(s->icon, sizeof s->icon, "%s", icon);
        s->bitrate = num(o, "bitrate"); s->clicks = num(o, "clickcount"); s->votes = num(o, "votes");
        n++;
    }
    json_decref(root);
    return n;
}

int api_parse_stations(const char *json, Station *out, int max) { return parse_stations(json, out, max, false); }
int api_parse_saved(const char *json, Station *out, int max) { return parse_stations(json, out, max, true); }

static int by_name(const void *a, const void *b) { return strcasecmp(((const Country *)a)->name, ((const Country *)b)->name); }

int api_parse_countries(const char *json, Country *out, int max)
{
    json_error_t e; json_t *root = json_loads(json, 0, &e);
    if (!json_is_array(root)) { json_decref(root); return -1; }
    int n = 0; size_t i; json_t *o;
    json_array_foreach(root, i, o) {
        if (n >= max) break;
        Country *c = &out[n]; memset(c, 0, sizeof *c);
        text_latin(str(o, "name"), c->name, sizeof c->name);
        snprintf(c->code, sizeof c->code, "%s", str(o, "iso_3166_1"));
        c->count = num(o, "stationcount");
        if (c->name[0] && strlen(c->code) == 2 && c->count > 0) n++;
    }
    json_decref(root);
    qsort(out, (size_t)n, sizeof *out, by_name);
    return n;
}

int api_parse_servers(const char *json, char out[][64], int max)
{
    json_error_t e; json_t *root = json_loads(json, 0, &e);
    if (!json_is_array(root)) { json_decref(root); return -1; }
    int n = 0; size_t i; json_t *o;
    json_array_foreach(root, i, o) {
        const char *s = str(o, "name"); size_t l = strlen(s);
        /* only names under the service's own domain are accepted */
        if (l < 24 || l >= 64 || strcmp(s + l - 23, ".api.radio-browser.info") || strpbrk(s, "/@:? ")) continue;
        bool dup = false; for (int k = 0; k < n; k++) if (!strcmp(out[k], s)) dup = true;
        if (!dup && n < max) snprintf(out[n++], 64, "%s", s);
    }
    json_decref(root);
    return n;
}
