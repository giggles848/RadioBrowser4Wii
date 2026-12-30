#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <jansson.h>
#ifndef HOST_TEST
#include <fat.h>
#endif
#include "store.h"

int set_clicks = 1, set_rumble = 1, set_padx = -1, set_pady = -1, set_volume = 4, set_music = 1, set_clock24 = -1;   /* -1: follow the console region */
Station favs[MAX_SAVED], links[MAX_SAVED];
int nfavs, nlinks;
static bool sd_ok;

static void save_list(const char *path, const Station *l, int n)
{
    if (!sd_ok) return;
    json_t *a = json_array();
    for (int i = 0; i < n; i++) {
        const Station *s = &l[i];
        char name[160], region[96], tags[180]; const char *src[3] = { s->name, s->region, s->tags }; char *dst[3] = { name, region, tags }; size_t cap[3] = { sizeof name, sizeof region, sizeof tags };
        for (int k = 0; k < 3; k++) {             /* Latin-1 back to UTF-8 for the file */
            size_t o = 0;
            for (const unsigned char *p = (const unsigned char *)src[k]; *p && o + 3 < cap[k]; p++) {
                if (*p < 128) dst[k][o++] = (char)*p; else { dst[k][o++] = (char)(0xC0 | (*p >> 6)); dst[k][o++] = (char)(0x80 | (*p & 63)); }
            }
            dst[k][o] = 0;
        }
        json_t *o = json_pack("{s:s,s:s,s:s,s:s,s:s,s:s,s:s,s:i}", "stationuuid", s->uuid, "name", name, "url", s->url, "countrycode", s->country, "state", region, "tags", tags, "favicon", s->icon, "bitrate", s->bitrate);
        if (o) json_array_append_new(a, o);
    }
    char tmp[300]; snprintf(tmp, sizeof tmp, "%s.new", path);
    if (json_dump_file(a, tmp, JSON_INDENT(1)) == 0) { remove(path); rename(tmp, path); }
    json_decref(a);
}

static int load_list(const char *path, Station *out, int max)
{
    FILE *f = fopen(path, "rb");
    if (!f) { char tmp[300]; snprintf(tmp, sizeof tmp, "%s.new", path); f = fopen(tmp, "rb"); }   /* saving was cut off between the two steps */
    if (!f) return 0;
    char *b = malloc(256 * 1024); if (!b) { fclose(f); return 0; }
    size_t n = fread(b, 1, 256 * 1024 - 1, f); b[n] = 0; fclose(f);
    int c = api_parse_saved(b, out, max); free(b);
    return c < 0 ? 0 : c;
}

bool store_init(void)
{
#ifndef HOST_TEST
    if (!fatInitDefault()) return false;
#endif
    mkdir(SD_ROOT "apps", 0777); mkdir(ROOT, 0777);
    struct stat st; sd_ok = stat(ROOT, &st) == 0;
    if (!sd_ok) return false;
    FILE *f = fopen(ROOT "/settings.txt", "r");
    if (f) {
        char ln[80]; int v;
        while (fgets(ln, sizeof ln, f)) {
            if (sscanf(ln, "clicks=%d", &v) == 1) set_clicks = v != 0;
            else if (sscanf(ln, "rumble=%d", &v) == 1) set_rumble = v != 0;
            else if (sscanf(ln, "music=%d", &v) == 1) set_music = v != 0;
            else if (sscanf(ln, "clock24=%d", &v) == 1 && (v == 0 || v == 1)) set_clock24 = v;
            else if (sscanf(ln, "volume=%d", &v) == 1 && v >= 0 && v <= 5) set_volume = v;
            else if (sscanf(ln, "marginx=%d", &v) == 1 && v >= 0 && v <= 15) set_padx = v;
            else if (sscanf(ln, "marginy=%d", &v) == 1 && v >= 0 && v <= 15) set_pady = v;
        }
        fclose(f);
    }
    nfavs = load_list(ROOT "/favorites.json", favs, MAX_SAVED);
    nlinks = load_list(ROOT "/links.json", links, MAX_SAVED);
    return true;
}
bool store_ok(void) { return sd_ok; }

void settings_save(void)
{
    if (!sd_ok) return;
    FILE *f = fopen(ROOT "/settings.txt", "w"); if (!f) return;
    fprintf(f, "clicks=%d\nrumble=%d\nvolume=%d\nmarginx=%d\nmarginy=%d\nmusic=%d\nclock24=%d\n", set_clicks, set_rumble, set_volume, set_padx < 0 ? 0 : set_padx, set_pady < 0 ? 0 : set_pady, set_music, set_clock24);
    fclose(f);
}

int fav_find(const Station *s)
{
    for (int i = 0; i < nfavs; i++) if (!strcmp(favs[i].url, s->url) || (s->uuid[0] && !strcmp(favs[i].uuid, s->uuid))) return i;
    return -1;
}
bool fav_toggle(const Station *s)
{
    Station copy = *s;                  /* s may point into the list that is about to move */
    int i = fav_find(&copy);
    if (i >= 0) { memmove(favs + i, favs + i + 1, (size_t)(nfavs - i - 1) * sizeof *favs); nfavs--; }
    else if (nfavs < MAX_SAVED) favs[nfavs++] = copy;
    save_list(ROOT "/favorites.json", favs, nfavs);
    return i < 0 && nfavs > 0 && fav_find(&copy) >= 0;
}

static void host_name(const char *url, char *out, size_t n)
{
    const char *p = strstr(url, "://"); p = p ? p + 3 : url;
    size_t k = strcspn(p, ":/?"); if (k >= n) k = n - 1;
    memcpy(out, p, k); out[k] = 0;
}
bool link_add(const char *url)
{
    Station s; memset(&s, 0, sizeof s);
    bool scheme = !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8);
    if (!url[0] || strchr(url, ' ') || nlinks >= MAX_SAVED) return false;
    if (!scheme && (strstr(url, "://") || !strchr(url, '.'))) return false;
    if (snprintf(s.url, sizeof s.url, "%s%s", scheme ? "" : "http://", url) >= (int)sizeof s.url) return false;
    host_name(s.url, s.name, sizeof s.name);
    if (!s.name[0]) return false;
    for (int i = 0; i < nlinks; i++) if (!strcmp(links[i].url, s.url)) return true;
    links[nlinks++] = s; save_list(ROOT "/links.json", links, nlinks);
    return true;
}
void link_remove(int i)
{
    if (i < 0 || i >= nlinks) return;
    memmove(links + i, links + i + 1, (size_t)(nlinks - i - 1) * sizeof *links); nlinks--;
    save_list(ROOT "/links.json", links, nlinks);
}
void link_rename(const char *url, const char *name)
{
    for (int i = 0; i < nlinks; i++) {
        char h[72]; host_name(links[i].url, h, sizeof h);
        if (!strcmp(links[i].url, url) && !strcmp(links[i].name, h) && name[0]) { snprintf(links[i].name, sizeof links[i].name, "%s", name); save_list(ROOT "/links.json", links, nlinks); }
    }
}
