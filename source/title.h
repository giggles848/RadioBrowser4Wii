/* Some stations send a list of tags where the song line should be, for example
   title="Song",artist="Band",url="..." or Band - text="Song" song_spot="M" ...
   title_clean() turns those into "Band - Song" and copies anything else as it is. */
#include <stdio.h>
#include <string.h>

/* Finds key="value". The value may hold quotes, so it ends at a quote followed by a comma, a space or nothing. */
static const char *title_tag(const char *t, const char *key, int *len)
{
    const char *a = strstr(t, key);
    if (!a) return NULL;
    a += strlen(key);
    const char *b = a;
    while ((b = strchr(b, '"'))) {
        if (!b[1] || b[1] == ',') break;
        if (b[1] == ' ' && b[2 + strcspn(b + 2, "=\", ")] == '=') break;     /* another tag follows */
        b++;
    }
    *len = b ? (int)(b - a) : (int)strlen(a);
    return a;
}

static void title_clean(const char *t, char *out, size_t n)
{
    int sl = 0, al = 0;
    const char *song = title_tag(t, "title=\"", &sl);
    if (!song) song = title_tag(t, "text=\"", &sl);
    if (!song) { snprintf(out, n, "%s", t); return; }
    const char *artist = title_tag(t, "artist=\"", &al);
    if (!artist) {                              /* the band is written before the tags */
        const char *dash = strstr(t, " - ");
        if (dash && dash < song) { artist = t; al = (int)(dash - t); }
    }
    if (artist && al && sl) snprintf(out, n, "%.*s - %.*s", al, artist, sl, song);
    else if (sl) snprintf(out, n, "%.*s", sl, song);
    else snprintf(out, n, "%.*s", al, artist ? artist : "");
}
