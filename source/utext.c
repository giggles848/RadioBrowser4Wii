#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <hb.h>
#include <hb-ft.h>
#include <fribidi.h>
#include "utext.h"
#include "fonttable.h"

static FT_Library library;
static char folder_path[128];
static FT_Face fallback[FALLBACK_FONTS];       /* opened the first time it is needed, then kept */
static bool tried[FALLBACK_FONTS];
typedef struct { FT_Face face; hb_font_t *hb; int size; } Shaper;
static Shaper shapers[FALLBACK_FONTS + 8];
static int nshapers;

void utext_init(FT_Library lib, const char *folder)
{
    library = lib;
    snprintf(folder_path, sizeof folder_path, "%s", folder);
}

unsigned utext_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    int more = 0;
    if (c >= 0xF0 && c <= 0xF4) { c &= 7; more = 3; }
    else if (c >= 0xE0 && c < 0xF0) { c &= 15; more = 2; }
    else if (c >= 0xC2 && c < 0xE0) { c &= 31; more = 1; }
    else if (c >= 0x80) c = 0xFFFD;            /* a stray or cut off byte */
    while (more--) {
        if ((*p & 0xC0) != 0x80) { c = 0xFFFD; break; }
        c = (c << 6) | (*p++ & 63);
    }
    *s = (const char *)p;
    return c;
}

int utext_put(char *out, unsigned c)
{
    if (c < 0x80) { out[0] = (char)c; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | c >> 6); out[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { out[0] = (char)(0xE0 | c >> 12); out[1] = (char)(0x80 | (c >> 6 & 63)); out[2] = (char)(0x80 | (c & 63)); return 3; }
    out[0] = (char)(0xF0 | c >> 18); out[1] = (char)(0x80 | (c >> 12 & 63)); out[2] = (char)(0x80 | (c >> 6 & 63)); out[3] = (char)(0x80 | (c & 63));
    return 4;
}

size_t utext_cut(const char *s, size_t n)
{
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

static FT_Face open_fallback(int i)
{
    if (!tried[i]) {
        char path[256];
        snprintf(path, sizeof path, "%s/%s", folder_path, FALLBACK_FILE[i]);
        tried[i] = true;
        if (FT_New_Face(library, path, 0, &fallback[i])) fallback[i] = NULL;
    }
    return fallback[i];
}

/* The face that has this character, or NULL. prev keeps accents and joiners with the letter before them. */
static FT_Face face_for(FT_Face primary, FT_Face prev, unsigned c)
{
    bool attaches = c == 0x200C || c == 0x200D || (c >= 0x300 && c < 0x370) || (c >= 0xFE00 && c <= 0xFE0F);
    if (prev && attaches && (c == 0x200C || c == 0x200D || FT_Get_Char_Index(prev, c))) return prev;
    if (FT_Get_Char_Index(primary, c)) return primary;
    if (prev && prev != primary && FT_Get_Char_Index(prev, c) && (c < 0x3000 || c >= 0xA000)) return prev;
    int lo = 0, hi = (int)(sizeof FALLBACK_RANGE / sizeof FALLBACK_RANGE[0]) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (c < FALLBACK_RANGE[m].lo) hi = m - 1;
        else if (c > FALLBACK_RANGE[m].hi) lo = m + 1;
        else {
            FT_Face f = open_fallback(FALLBACK_RANGE[m].font);
            return f && FT_Get_Char_Index(f, c) ? f : NULL;
        }
    }
    return NULL;
}

static hb_font_t *shaper(FT_Face face, int size)
{
    int i = 0;
    while (i < nshapers && shapers[i].face != face) i++;
    if (i == nshapers) {
        if (i == (int)(sizeof shapers / sizeof shapers[0])) return NULL;
        FT_Set_Pixel_Sizes(face, 0, size);
        shapers[i].face = face; shapers[i].size = size;
        shapers[i].hb = hb_ft_font_create_referenced(face);
        nshapers++;
    }
    FT_Set_Pixel_Sizes(face, 0, size);
    if (shapers[i].size != size) { shapers[i].size = size; hb_ft_font_changed(shapers[i].hb); }
    return shapers[i].hb;
}

int utext_layout(FT_Face primary, int size, const char *s, UGlyph *out, int max, int *width)
{
    static uint32_t text[UTEXT_MAX];
    static FT_Face face[UTEXT_MAX];
    static FriBidiCharType type[UTEXT_MAX];
    static FriBidiBracketType bracket[UTEXT_MAX];
    static FriBidiLevel level[UTEXT_MAX];
    static struct { int start, len, level; } run[UTEXT_MAX];
    int n = 0;
    FT_Face prev = NULL;
    while (*s && n < UTEXT_MAX) {
        unsigned c = utext_next(&s);
        FT_Face f = face_for(primary, prev, c);
        if (!f) {
            if (c == 0xFFFD || (c >= 0x1F000 && c < 0x20000) || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x200B && c <= 0x200F)) continue;   /* emoji and invisible marks are left out */
            c = '?'; f = primary;
        }
        text[n] = c; face[n] = f; prev = f; n++;
    }
    *width = 0;
    if (!n) return 0;

    FriBidiParType base = FRIBIDI_PAR_ON;
    fribidi_get_bidi_types(text, n, type);
    fribidi_get_bracket_types(text, n, type, bracket);
    if (!fribidi_get_par_embedding_levels_ex(type, bracket, n, &base, level)) memset(level, 0, n * sizeof level[0]);

    /* runs of one direction and one font, then put in the order they are seen (rule L2 of the bidi algorithm) */
    int runs = 0, top = 0;
    for (int i = 0; i < n; ) {
        int j = i + 1;
        while (j < n && level[j] == level[i] && face[j] == face[i]) j++;
        run[runs].start = i; run[runs].len = j - i; run[runs].level = level[i];
        if (level[i] > top) top = level[i];
        runs++; i = j;
    }
    for (int l = top; l >= 1; l--)
        for (int i = 0; i < runs; ) {
            if (run[i].level < l) { i++; continue; }
            int j = i;
            while (j < runs && run[j].level >= l) j++;
            for (int a = i, b = j - 1; a < b; a++, b--) { __typeof__(run[0]) t = run[a]; run[a] = run[b]; run[b] = t; }
            i = j;
        }

    hb_buffer_t *buf = hb_buffer_create();
    int count = 0;
    long pen = 0;                                  /* in 64ths of a pixel */
    for (int r = 0; r < runs; r++) {
        FT_Face f = face[run[r].start];
        hb_font_t *font = shaper(f, size);
        if (!font) continue;
        hb_buffer_reset(buf);
        hb_buffer_add_utf32(buf, text, n, run[r].start, run[r].len);
        hb_buffer_set_direction(buf, run[r].level & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_guess_segment_properties(buf);
        hb_shape(font, buf, NULL, 0);
        unsigned got = 0;
        hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &got);
        hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &got);
        for (unsigned k = 0; k < got && count < max; k++) {
            out[count].face = f; out[count].glyph = info[k].codepoint;
            out[count].x = (short)((pen + pos[k].x_offset + 32) >> 6);
            out[count].y = (short)((pos[k].y_offset + 32) >> 6);
            count++;
            pen += pos[k].x_advance;
        }
    }
    hb_buffer_destroy(buf);
    *width = (int)((pen + 32) >> 6);
    return count;
}
