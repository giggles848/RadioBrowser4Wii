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

int set_clicks = 1, set_rumble = 1, set_padx = -1, set_pady = -1, set_volume = 4, set_music = 1, set_clock24 = -1, set_saver, set_saver_style;   /* -1: follow the console region */
Station favs[MAX_SAVED];
int nfavs;
static bool sd_ok;

static void save_list(const char *path, const Station *l, int n)
{
    if (!sd_ok) return;
    json_t *a = json_array();
    for (int i = 0; i < n; i++) {
        const Station *s = &l[i];
        json_t *o = json_pack("{s:s,s:s,s:s,s:s,s:s,s:s,s:s,s:i}", "stationuuid", s->uuid, "name", s->name, "url", s->url, "countrycode", s->country, "state", s->region, "tags", s->tags, "favicon", s->icon, "bitrate", s->bitrate);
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
            else if (sscanf(ln, "screensaver=%d", &v) == 1 && (v == 0 || v == 1 || v == 5 || v == 10 || v == 30)) set_saver = v;
            else if (sscanf(ln, "screensaver_style=%d", &v) == 1) set_saver_style = v != 0;
            else if (sscanf(ln, "volume=%d", &v) == 1 && v >= 0 && v <= 5) set_volume = v;
            else if (sscanf(ln, "marginx=%d", &v) == 1 && v >= 0 && v <= 15) set_padx = v;
            else if (sscanf(ln, "marginy=%d", &v) == 1 && v >= 0 && v <= 15) set_pady = v;
        }
        fclose(f);
    }
    nfavs = load_list(ROOT "/favorites.json", favs, MAX_SAVED);
    return true;
}
bool store_ok(void) { return sd_ok; }

void settings_save(void)
{
    if (!sd_ok) return;
    FILE *f = fopen(ROOT "/settings.txt", "w"); if (!f) return;
    fprintf(f, "clicks=%d\nrumble=%d\nvolume=%d\nmarginx=%d\nmarginy=%d\nmusic=%d\nclock24=%d\nscreensaver=%d\nscreensaver_style=%d\n", set_clicks, set_rumble, set_volume, set_padx < 0 ? 0 : set_padx, set_pady < 0 ? 0 : set_pady, set_music, set_clock24, set_saver, set_saver_style);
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
