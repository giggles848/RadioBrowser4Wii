#define _GNU_SOURCE 1
/* RadioBrowser4Wii: internet radio. Stations come from the Radio Browser community database. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <unistd.h>
#include <grrlib.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include <wiiuse/wpad.h>
#include <ogc/conf.h>
#include <ogc/system.h>
#include <ogc/mutex.h>
#include <ogc/lwp_watchdog.h>
#include <wiikeyboard/keyboard.h>
#include "assets.h"
#include "selfupdate.h"
#include "sfx.h"
#include "audio.h"
#include "pads.h"
#include "net.h"
#include "store.h"
#include "api.h"
#include "radio.h"
#include "music.h"
#include "icon.h"
#include "utext.h"

#define RGB(r, g, b) RGBA(r, g, b, 255)
#define C_BG     RGB(7, 9, 13)          /* behind the panels */
#define C_CARD   RGB(22, 27, 37)        /* panels */
#define C_BTN    RGB(38, 45, 60)        /* buttons on a panel */
#define C_SEL    RGB(36, 52, 77)        /* the playing station and the tile */
#define C_DARK   RGB(0, 0, 0)           /* bottom bars, text on a lit button */
#define C_TEXT   RGB(232, 236, 242)     /* not pure white, which blooms on a CRT */
#define C_DIM    RGB(160, 172, 192)
#define C_ACC    RGB(62, 166, 255)      /* highlights */
#define C_LOGO   C_ACC                 /* the name on the About screen */
#define C_RED    RGB(214, 62, 46)       /* errors */

static float W = 640, OFX = 0;
static float LM = 32, RM = 608, CX = 320;
#define CWD (RM - LM)
static float mx = 0, my = 0;
static int pad_x(void) { return set_padx >= 0 ? set_padx : 0; }
static int pad_y(void) { return set_pady >= 0 ? set_pady : 0; }
static void fit_apply(int px_, int py_) { mx = W * px_ / 100.0f; my = 480.0f * py_ / 100.0f; }
static void apply_view(void)
{
    Mtx44 p;
    guOrtho(p, -my, 480 + my, -mx, W + mx, 0, 1000);
    GX_LoadProjectionMtx(p, GX_ORTHOGRAPHIC);
}

#include "ui_core.h"

/* ------------------------------------------------------------------ icons */
enum { I_SEARCH, I_BACK, I_REFRESH, I_GEAR, I_INFO, I_WARN, I_WIFI, I_HOUR, I_BKSP, I_SHIFT, I_X, I_PLAY, I_STOP, I_PREV, I_NEXT, I_STAR, I_VOL, I_RADIO, I_TRASH, I_PLUS, I_LEFT, I_RIGHT, I_MINUS, I_NOTE, I_NOTE2, I_NOTE3, I_DOWN, I_OK, I_COUNT };
static GRRLIB_texImg *IC[I_COUNT], *T_cursor, *T_title;
static GRRLIB_texImg *ld(const unsigned char *d) { return GRRLIB_LoadTexturePNG(d); }
/* GRRLIB places a picture by the top left corner of its scaled size and turns it about that corner, so the
   corner is worked out from where the middle has to end up. */
static void icon_c(int i, float cx, float cy, float size, u32 col, float deg)
{
    if (!IC[i]) return;
    float s = size / IC[i]->w, a = deg * 3.14159265f / 180, h = size / 2;
    GRRLIB_DrawImg(floorf(X(cx) - h * (cosf(a) - sinf(a)) + 0.5f), floorf(cy - h * (sinf(a) + cosf(a)) + 0.5f), IC[i], deg, s, s, col);
}
/* Button hints use the real Wii Remote pictures (Xelu, CC0) for A, B, 1, 2, + and -, the rest stays text. */
enum { G_A, G_B, G_ONE, G_TWO, G_PLUS, G_MINUS, G_HOME, G_DPAD, G_UP, G_DOWN, G_LEFT, G_RIGHT, G_COUNT };
static GRRLIB_texImg *WGL[G_COUNT];
static int glyph_word(const char *w)
{
    static const struct { const char *n; int g; } M[] = { { "A", G_A }, { "B", G_B }, { "1", G_ONE }, { "2", G_TWO }, { "+", G_PLUS }, { "-", G_MINUS }, { "Up", G_UP }, { "Down", G_DOWN }, { "Left", G_LEFT }, { "Right", G_RIGHT }, { "D-pad", G_DPAD } };
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(w, M[i].n)) return M[i].g;
    return -1;
}
static void keyrun(const char *l, float x, float y, int sz, u32 col, const char *anchor)
{
    struct { int g; char t[80]; float w, gap; } sg[24]; int n = 0; float gs = (float)sz + 13;
    const char *p = l;
    while (*p && n < 23) {
        int sp = 0; while (*p == ' ') { sp++; p++; } if (!*p) break;
        char wd[40]; int k = 0; while (*p && *p != ' ' && k < 39) wd[k++] = *p++; wd[k] = 0;
        int g = glyph_word(wd);
        if (g >= 0) { sg[n].g = g; sg[n].t[0] = 0; sg[n].w = gs; sg[n].gap = n ? (sp >= 2 ? 22.0f : 6.0f) : 0; n++; }
        else if (n && sg[n - 1].g < 0 && sp < 2) { size_t cl = strlen(sg[n - 1].t); snprintf(sg[n - 1].t + cl, sizeof sg[0].t - cl, " %s", wd); }
        else { sg[n].g = -1; snprintf(sg[n].t, sizeof sg[0].t, "%s", wd); sg[n].gap = n ? (sp >= 2 ? 22.0f : 6.0f) : 0; n++; }
    }
    float tot = 0; for (int i = 0; i < n; i++) { if (sg[i].g < 0) sg[i].w = tw(F_SEMI, sz, sg[i].t); tot += sg[i].w + sg[i].gap; }
    float cx = anchor[0] == 'r' ? x - tot : anchor[0] == 'm' ? x - tot / 2 : x;
    for (int i = 0; i < n; i++) {
        cx += sg[i].gap;
        if (sg[i].g >= 0) { if (WGL[sg[i].g]) circ(cx + gs / 2, y, gs / 2 - 1, C_TEXT); if (WGL[sg[i].g]) GRRLIB_DrawImg(floorf(X(cx)), floorf(y - gs / 2), WGL[sg[i].g], 0, gs / WGL[sg[i].g]->w, gs / WGL[sg[i].g]->w, RGBA(255, 255, 255, 255)); }
        else text(F_SEMI, sz, sg[i].t, cx, y, col, "lm");
        cx += sg[i].w;
    }
}

/* ------------------------------------------------------------------ small helpers */
static void screen_fill(u32 c) { GRRLIB_Rectangle(-mx - 4, -my - 4, W + 2 * mx + 8, 480 + 2 * my + 8, c, true); }
static u32 mixc(u32 a, u32 b, float t)
{
    u32 r = 0; for (int k = 0; k < 3; k++) { int sh = 24 - 8 * k; float va = (a >> sh) & 255, vb = (b >> sh) & 255; r |= (u32)(va + (vb - va) * t) << sh; }
    return r | 255;
}
#define WRAP_BYTES 200
static int wrap_lines(char lines[][WRAP_BYTES], int maxl, int f, int sz, const char *s, float maxw)
{
    int n = 0; const char *p = s;
    while (*p && n < maxl) {
        size_t len = strlen(p), take = len < WRAP_BYTES ? len : utext_cut(p, WRAP_BYTES - 1);
        for (;;) {
            snprintf(lines[n], WRAP_BYTES, "%.*s", (int)take, p);
            if (tw(f, sz, lines[n]) <= maxw && (take == len || p[take] == ' ')) break;
            size_t sp = take;                               /* back to the last space, or one character */
            while (sp > 0 && p[--sp] != ' ') {}
            if (sp == 0) {
                while (take > 1 && tw(f, sz, lines[n]) > maxw) { take = utext_cut(p, take - 1); snprintf(lines[n], WRAP_BYTES, "%.*s", (int)take, p); }
                break;
            }
            take = sp;
        }
        if (!take) break;
        p += take; while (*p == ' ') p++;
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------ app state */
enum { S_LIST, S_KEYB, S_SETTINGS, S_ABOUT, S_FIT, S_TITLE, S_UPDATE, S_CHECK };
enum { T_POPULAR, T_VOTED, T_GENRES, T_COUNTRIES, T_FAVS, T_SEARCH };
#define Q_COUNTRIES 100
static int scr = S_CHECK, tab = T_POPULAR;
static bool running = true; static int exit_kind; static bool menu_open, exit_confirm;
static char toast[90]; static int toast_t;
static void say(const char *m) { snprintf(toast, sizeof toast, "%s", m); toast_t = 150; }
static void on_power(void) { exit_kind = 1; running = false; }
static void on_reset(u32 irq, void *ctx) { (void)irq; (void)ctx; exit_kind = 0; running = false; }
static void on_wpad_power(s32 chan) { (void)chan; exit_kind = 1; running = false; }
static int app_t, rumble_t, last_scr = -1, fade_t;
static u32 last_hover;

static Station results[MAX_STATIONS]; static int nresults;
static Country countries[MAX_COUNTRIES]; static int ncountries;
static int page, peek = -1, genre = -1, country = -1, cpage;
static char query[200]; static int query_kind = Q_NAME;

static Station now; static bool have_now;               /* the station last chosen */
static Station queue[MAX_STATIONS]; static int nqueue, qi;     /* the list it came from, for previous and next */

/* ------------------------------------------------------------------ the database, asked in the background */
typedef struct { int kind; char arg[200]; } Req;
static mutex_t api_mx; static lwp_t api_th; static bool api_live; static volatile bool api_quit, api_busy;
static Req want_req, got_req; static volatile int want_n, got_n, seen_n;
static char *got_body; static char got_err[160];
static char click_uuid[40];
static char servers[12][64]; static int nservers, server_i; static bool listed;

/* The logo of the station that is playing: asked for by the main loop, fetched and unpacked in the background. */
static char logo_url[256]; static volatile int logo_want_n, logo_got_n; static bool logo_got_ok;
static unsigned char logo_px[ICON_SIDE * ICON_SIDE * 4];

static void pick_servers(void)                        /* the service asks apps to spread their requests over its servers */
{
    u8 *body = NULL; size_t n; char err[120];
    if (http_get("https://all.api.radio-browser.info/json/servers", 64 * 1024, &body, &n, NULL, err, sizeof err) == 0 && body) {
        nservers = api_parse_servers((char *)body, servers, 8); if (nservers < 0) nservers = 0;
        listed = nservers > 0;
    }
    free(body);
    int found = nservers;
    static const char *spare[] = { "de1.api.radio-browser.info", "de2.api.radio-browser.info", "fi1.api.radio-browser.info" };
    for (int i = 0; i < 3; i++) {                     /* tried as well, in case the listed ones are down */
        bool have = false;
        for (int k = 0; k < nservers; k++) if (!strcmp(servers[k], spare[i])) have = true;
        if (!have) snprintf(servers[nservers++], 64, "%s", spare[i]);
    }
    server_i = (int)(gettime() % (u64)(found ? found : nservers));
}
/* the app's own update, looked for once at start-up on the same background thread as the station lists */
static Release newer; static volatile bool check_done, have_newer, self_want, self_over;
static bool self_busy, self_done, self_stop;
static volatile int self_phase, self_rc; static volatile long long self_got, self_total; static char self_err[160];
static void self_dl(size_t got, double total) { self_got = (long long)got; self_total = total > 0 ? (long long)total : 0; }
static void self_sha(long long done, long long total) { self_got = done; self_total = total; }
static void self_unz(int done, int total) { self_got = done; self_total = total; }

static void *api_thread(void *arg)
{
    (void)arg; int done = 0, logo_done = 0;
    static unsigned char px_new[ICON_SIDE * ICON_SIDE * 4];
    while (!api_quit) {
        LWP_MutexLock(api_mx);
        Req r = want_req; int n = want_n; char click[40]; memcpy(click, click_uuid, sizeof click); click_uuid[0] = 0;
        char pic_url[256]; int pic_n = logo_want_n; memcpy(pic_url, logo_url, sizeof pic_url);
        LWP_MutexUnlock(api_mx);
        if (!check_done) {                            /* first of all, so the start-up screen is short */
            api_busy = true;
            char e[120];
            if (net_setup(e, sizeof e) == 0) have_newer = selfupdate_check(&newer);
            check_done = true; api_busy = false;
            continue;
        }
        if (self_want) {
            self_want = false; api_busy = true;
            self_rc = selfupdate_install(&newer, &self_phase, self_dl, self_sha, self_unz, self_err, sizeof self_err);
            self_over = true; api_busy = false;
            continue;
        }
        if (n == done && !click[0] && pic_n != logo_done) {          /* lists go first, a logo can wait */
            logo_done = pic_n;
            api_busy = true;
            char err[120]; u8 *pic = NULL; size_t len = 0; bool ok = false;
            if (pic_url[0] && net_setup(err, sizeof err) == 0) {
                HttpReq q; memset(&q, 0, sizeof q); q.method = "GET"; q.url = pic_url; q.max_bytes = 512 * 1024; q.out = &pic; q.outlen = &len; q.err = err; q.errlen = sizeof err; q.quick = true;
                ok = http_do(&q) == 0 && icon_decode(pic, len, px_new);
            }
            free(pic);
            LWP_MutexLock(api_mx);
            if (ok) memcpy(logo_px, px_new, sizeof logo_px);
            logo_got_ok = ok; logo_got_n = pic_n;
            LWP_MutexUnlock(api_mx);
            api_busy = false;
            continue;
        }
        if (n == done && !click[0]) { usleep(30000); continue; }
        api_busy = true;
        char err[160] = ""; u8 *body = NULL; size_t len = 0;
        if (net_setup(err, sizeof err) == 0) {
            if (!listed) pick_servers();
            if (click[0]) {                           /* counts a listen, which is what "Popular" is sorted by */
                char url[200]; u8 *b = NULL; size_t l; char e2[80];
                snprintf(url, sizeof url, "https://%s/json/url/%s", servers[server_i], click);
                http_get(url, 16 * 1024, &b, &l, NULL, e2, sizeof e2); free(b);
            }
            if (n != done) for (int t = 0; t < nservers && t < 4 && !api_quit; t++) {
                char url[600];
                if (r.kind == Q_COUNTRIES) snprintf(url, sizeof url, "https://%s/json/countries", servers[server_i]);
                else api_search_url(servers[server_i], r.kind, r.arg, url, sizeof url);
                if (http_get(url, 1024 * 1024, &body, &len, NULL, err, sizeof err) == 0) break;
                free(body); body = NULL; server_i = (server_i + 1) % nservers;
            }
        }
        if (n != done) {
            done = n;
            LWP_MutexLock(api_mx);
            free(got_body); got_body = (char *)body; got_req = r; got_n = n; snprintf(got_err, sizeof got_err, "%s", err);
            LWP_MutexUnlock(api_mx);
        } else free(body);
        api_busy = false;
    }
    return NULL;
}
static bool loading, load_failed; static char load_err[160];
static void ask(int kind, const char *arg)
{
    LWP_MutexLock(api_mx);
    want_req.kind = kind; snprintf(want_req.arg, sizeof want_req.arg, "%s", arg ? arg : ""); want_n++;
    LWP_MutexUnlock(api_mx);
    loading = true; load_failed = false; page = 0; peek = -1;
    if (kind != Q_COUNTRIES) nresults = 0;
}
static void api_collect(void)
{
    if (got_n == seen_n) return;
    LWP_MutexLock(api_mx);
    seen_n = got_n;
    char *body = got_body; got_body = NULL; int kind = got_req.kind; bool current = got_n == want_n;
    snprintf(load_err, sizeof load_err, "%s", got_err);
    LWP_MutexUnlock(api_mx);
    if (current) {
        int n = -1;
        if (body) {
            if (kind == Q_COUNTRIES) { n = api_parse_countries(body, countries, MAX_COUNTRIES); if (n >= 0) ncountries = n; }
            else { n = api_parse_stations(body, results, MAX_STATIONS); if (n >= 0) nresults = n; }
            if (n < 0) snprintf(load_err, sizeof load_err, "The database sent something unexpected");
        }
        load_failed = n < 0; loading = false;
    }
    free(body);
}

static const char *GENRE[] = { "pop", "rock", "news", "talk", "jazz", "classical", "country", "hip hop", "dance", "electronic", "oldies", "80s",
                               "90s", "latin", "reggaeton", "metal", "indie", "blues", "soul", "reggae", "ambient", "lofi", "sports", "christian" };
#define NGENRE ((int)(sizeof GENRE / sizeof GENRE[0]))

static void load_tab(void)                            /* fetches whatever the open tab shows */
{
    page = 0; peek = -1; load_failed = false; loading = false;
    if (tab == T_POPULAR) ask(Q_POPULAR, NULL);
    else if (tab == T_VOTED) ask(Q_VOTED, NULL);
    else if (tab == T_GENRES && genre >= 0) ask(Q_TAG, GENRE[genre]);
    else if (tab == T_COUNTRIES) { if (country >= 0) ask(Q_COUNTRY, countries[country].code); else if (!ncountries) ask(Q_COUNTRIES, NULL); }
    else if (tab == T_SEARCH) ask(query_kind, query);
}

static GRRLIB_texImg *T_logo; static bool logo_ready, logo_full;   /* full: a solid picture that covers the whole tile */
/* How much of a pixel lies inside a tile with corners of radius 12, from 0 to 1. */
static float corner(int x, int y)
{
    float px = x + 0.5f, py = y + 0.5f, r = 12;
    float dx = px < r ? r - px : px > ICON_SIDE - r ? px - (ICON_SIDE - r) : 0;
    float dy = py < r ? r - py : py > ICON_SIDE - r ? py - (ICON_SIDE - r) : 0;
    float in = r + 0.5f - sqrtf(dx * dx + dy * dy);
    return in < 0 ? 0 : in > 1 ? 1 : in;
}
static void logo_update(void)                         /* once a frame */
{
    static char asked[256]; static int seen;
    const char *want = have_now ? now.icon : "";
    if (strcmp(want, asked)) {
        snprintf(asked, sizeof asked, "%s", want); logo_ready = false;
        LWP_MutexLock(api_mx); memcpy(logo_url, asked, sizeof logo_url); logo_want_n++; LWP_MutexUnlock(api_mx);
    }
    if (logo_got_n == seen) return;
    LWP_MutexLock(api_mx);
    seen = logo_got_n;
    if (seen == logo_want_n && logo_got_ok) {
        if (!T_logo) T_logo = GRRLIB_CreateEmptyTexture(ICON_SIDE, ICON_SIDE);
        if (T_logo) {
            const int m = ICON_SIDE / 2, e = ICON_SIDE - 1;
            const int side[4] = { m, e * ICON_SIDE + m, m * ICON_SIDE, m * ICON_SIDE + e };     /* middle of each edge */
            logo_full = true;
            for (int i = 0; i < 4; i++) if (logo_px[side[i] * 4 + 3] < 250) logo_full = false;
            for (int y = 0; y < ICON_SIDE; y++)
                for (int x = 0; x < ICON_SIDE; x++) { const unsigned char *p = logo_px + (y * ICON_SIDE + x) * 4; GRRLIB_SetPixelTotexImg(x, y, T_logo, RGBA(p[0], p[1], p[2], (int)(p[3] * corner(x, y) + 0.5f))); }
            GRRLIB_FlushTex(T_logo); GX_InvalidateTexAll();
            logo_ready = true;
        }
    }
    LWP_MutexUnlock(api_mx);
}

#include "saver.h"

static void play_current(void)
{
    music_want(false);
    radio_play(now.url);
    if (now.uuid[0]) { LWP_MutexLock(api_mx); memcpy(click_uuid, now.uuid, sizeof click_uuid); LWP_MutexUnlock(api_mx); }
}
static void choose(const Station *list, int n, int i)
{
    if (n > MAX_STATIONS) n = MAX_STATIONS;
    memmove(queue, list, (size_t)n * sizeof *queue); nqueue = n; qi = i;
    now = queue[i]; have_now = true;
    play_current();
}
static void step_station(int d)
{
    if (nqueue < 2) return;
    qi = (qi + d + nqueue) % nqueue; now = queue[qi];
    play_current(); sfx_note(SFX_PAGE);
}
static const char *current_list(const Station **l, int *n)     /* returns a heading for the list */
{
    if (tab == T_FAVS) { *l = favs; *n = nfavs; return "Favorites"; }
    *l = results; *n = nresults; return "";
}
static void volume_step(int d)
{
    int v = set_volume + d; if (v < 0 || v > 5) return;
    set_volume = v; audio_music_volume(v); settings_save(); sfx_note(SFX_TOGGLE);
    char m[16]; snprintf(m, sizeof m, "Volume %d", v); say(m);
}
static void favorite(const Station *s)
{
    bool on = fav_toggle(s); say(on ? "Added to favorites" : "Removed from favorites");
    if (!store_ok()) say("No SD card: favorites will not be saved");
    sfx_note(SFX_TOGGLE);
}

/* ------------------------------------------------------------------ widgets */
static bool button(float x, float y, float w, float h, const char *label, int ic, bool lit)
{
    bool hv = hit(x, y, w, h);
    u32 fill = hv ? C_TEXT : lit ? C_ACC : C_CARD, tc = hv || lit ? C_DARK : C_TEXT;
    rrect(x, y, w, h, 8, fill);
    float cy = y + h / 2;
    if (ic >= 0 && label[0]) { float tot = tw(F_BOLD, 15, label) + 24; icon_c(ic, x + (w - tot) / 2 + 8, cy, 16, tc, 0); text(F_BOLD, 15, label, x + (w - tot) / 2 + 24, cy, tc, "lm"); }
    else if (ic >= 0) icon_c(ic, x + w / 2, cy, h * 0.55f, tc, 0);
    else text(F_BOLD, 15, label, x + w / 2, cy, tc, "mm");
    return click(x, y, w, h);
}
static float button_w(const char *label, bool ic) { return tw(F_BOLD, 15, label) + 28 + (ic ? 24 : 0); }
static void band(float y, float h, u32 c) { GRRLIB_Rectangle(-mx - 4, y, W + 2 * mx + 8, h, c, true); }
static void footer(void) { band(442, 42 + my, C_DARK); }
static void hint(const char *l) { footer(); keyrun(l, CX, 459, 14, C_TEXT, "mm"); }
/* Leftmost and rightmost lit pixel of a string, measured from where the string starts. */
static void ink(int f, int sz, const char *s, int *left, int *right)
{
    int pen = 0; *left = 9999; *right = 0;
    for (; *s; s++) {
        const Glyph *g = get_glyph(f, sz, (unsigned char)*s);
        if (g->w) { if (pen + g->left < *left) *left = pen + g->left; if (pen + g->left + g->w > *right) *right = pen + g->left + g->w; }
        pen += g->adv;
    }
}

/* The name is in three fonts. The parts are spaced by their lit pixels, so the 4 has the same gap on both sides. */
static void logo(float x, float y, int sz)
{
    static const struct { int f; const char *s; u32 col; } part[3] = { { F_LOGO, "RadioBrowser", C_LOGO }, { F_FOUR, "4", C_LOGO }, { F_WII, "Wii", C_LOGO } };
    float base = y + sz * 0.35f;                       /* one baseline for all three */
    float end = 0;
    for (int i = 0; i < 3; i++) {
        int n = part[i].f == F_WII ? sz + 6 : part[i].f == F_FOUR ? sz + 1 : sz, l, r;
        ink(part[i].f, n, part[i].s, &l, &r);
        float at = i ? end + 9 - l : x;
        text(part[i].f, n, part[i].s, at + 2, base + 2, C_DARK, "ls");
        text(part[i].f, n, part[i].s, at, base, part[i].col, "ls");
        end = at + r;
    }
}
/* header of the screens without the player: back button and title, over a thin amber line */
static void topbar(const char *title, bool *back)
{
    bool b = button(LM, 18, 40, 40, "", I_BACK, false);
    text(F_BOLD, 24, title, LM + 54, 38, C_TEXT, "lm");
    if (back) *back = b;
}
static void spinner(float cx, float cy, float r, u32 col, u32 bg)
{
    const int N = 10; int head = (app_t / 4) % N;
    for (int i = 0; i < N; i++) {
        float a = i * 2.0f * 3.14159265f / N, t = 1.0f - ((head - i + N) % N) / (float)(N - 1) * 0.88f;
        circ(cx + sinf(a) * r, cy - cosf(a) * r, r * (0.1f + 0.08f * t), mixc(bg, col, t));
    }
}
static void card(float x, float y, float w, float h) { rrect(x, y, w, h, 14, C_ACC); rrect(x + 3, y + 3, w - 6, h - 6, 12, C_BG); }

/* ------------------------------------------------------------------ screen fit */
static int fit_px = 0, fit_py = 0;
static void fit_leave(bool save)
{
    if (save) { set_padx = fit_px; set_pady = fit_py; settings_save(); }
    fit_apply(pad_x(), pad_y()); apply_view(); scr = S_SETTINGS; sfx_note(save ? SFX_TOGGLE : SFX_BACK);
}
static bool step_btn(float cx, float cy, bool plus)
{
    bool hv = hit(cx - 18, cy - 18, 36, 36); rrect(cx - 18, cy - 18, 36, 36, 8, hv ? C_ACC : C_CARD);
    text(F_BOLD, 24, plus ? "+" : "-", cx, cy - 1, hv ? C_DARK : C_TEXT, "mm"); return click(cx - 18, cy - 18, 36, 36);
}
static void s_fit(void)
{
    bool ch = false;
    if (pressed & WPAD_BUTTON_RIGHT) { if (fit_px < 15) fit_px++; ch = true; }
    if (pressed & WPAD_BUTTON_LEFT) { if (fit_px > 0) fit_px--; ch = true; }
    if (pressed & WPAD_BUTTON_UP) { if (fit_py < 15) fit_py++; ch = true; }
    if (pressed & WPAD_BUTTON_DOWN) { if (fit_py > 0) fit_py--; ch = true; }
    if (pressed & WPAD_BUTTON_B) { fit_leave(false); return; }
    float l = -mx - OFX, r = W + mx - OFX, t = -my, b = 480 + my;       /* the white frame sits on the real edges of the picture */
    GRRLIB_Rectangle(X(l), t, r - l, 6, C_TEXT, true); GRRLIB_Rectangle(X(l), b - 6, r - l, 6, C_TEXT, true);
    GRRLIB_Rectangle(X(l), t, 6, b - t, C_TEXT, true); GRRLIB_Rectangle(X(r) - 6, t, 6, b - t, C_TEXT, true);
    text(F_BOLD, 26, "Adjust screen size", CX, 130, C_TEXT, "mm");
    text(F_SEMI, 15, "Adjust until the whole white frame is visible.", CX, 180, C_TEXT, "mm");
    char v[8];
    text(F_BOLD, 18, "Left and right", CX - 148, 250, C_TEXT, "lm"); snprintf(v, sizeof v, "%d%%", fit_px);
    if (step_btn(CX + 64, 250, false) && fit_px > 0) { fit_px--; ch = true; }
    text(F_BOLD, 22, v, CX + 112, 250, C_TEXT, "mm");
    if (step_btn(CX + 160, 250, true) && fit_px < 15) { fit_px++; ch = true; }
    text(F_BOLD, 18, "Top and bottom", CX - 148, 302, C_TEXT, "lm"); snprintf(v, sizeof v, "%d%%", fit_py);
    if (step_btn(CX + 64, 302, false) && fit_py > 0) { fit_py--; ch = true; }
    text(F_BOLD, 22, v, CX + 112, 302, C_TEXT, "mm");
    if (step_btn(CX + 160, 302, true) && fit_py < 15) { fit_py++; ch = true; }
    if (button(CX - 168, 354, 160, 38, "Reset", -1, false)) { fit_px = fit_py = 0; ch = true; }
    if (button(CX + 8, 354, 160, 38, "Done", -1, false)) { fit_leave(true); return; }
    if (ch) { fit_apply(fit_px, fit_py); apply_view(); sfx_note(SFX_PAGE); }
    hint("A Select   B Cancel");
}
/* ------------------------------------------------------------------ on-screen keyboard, for searching */
static char kb_buf[200]; static bool kb_shift;
static void kb_open(void) { snprintf(kb_buf, sizeof kb_buf, "%s", query); kb_shift = false; scr = S_KEYB; }
static void kb_finish(void)
{
    if (!kb_buf[0]) { scr = S_LIST; return; }
    snprintf(query, sizeof query, "%s", kb_buf); tab = T_SEARCH; scr = S_LIST; load_tab(); sfx_note(SFX_PAGE);
}
static void kb_add(char c)
{
    size_t l = strlen(kb_buf), max = sizeof query - 1;
    char u[5]; int k = utext_put(u, (unsigned char)c);        /* a USB keyboard can send Latin-1 letters */
    if (l + k <= max) { memcpy(kb_buf + l, u, k); kb_buf[l + k] = 0; sfx_note(SFX_KEY); }
}
static void kb_del(void) { size_t l = strlen(kb_buf); if (l) { kb_buf[utext_cut(kb_buf, l - 1)] = 0; sfx_note(SFX_BACK); } }
static void tail_fit(char *out, size_t n, int f, int sz, const char *s, float maxw) { while (*s && tw(f, sz, s) > maxw) utext_next(&s); snprintf(out, n, "%s", s); }
static void s_keyb(void)
{
    static const char *KR[5] = { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm", "-_.'&" };
    bool bk = false; topbar("Search", &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_LIST; sfx_note(SFX_BACK); return; }
    for (int i = 0; i < kq_n; i++) {
        u16 c = kq[i];
        if (c == KS_BackSpace) kb_del();
        else if (c == KS_Return || c == KS_KP_Enter) { kb_finish(); return; }
        else if (c >= 32 && c < 127) kb_add((char)c);
    }
    {
        static const char *SM[3] = { "Name", "Genre", "State" }; static const int SK[3] = { Q_NAME, Q_TAG, Q_REGION };
        float all = tw(F_SEMI, 14, "Search by") + 12 - 8; for (int i = 0; i < 3; i++) all += button_w(SM[i], false) + 8;
        float x = CX - all / 2; text(F_SEMI, 14, "Search by", x, 92, C_TEXT, "lm"); x += tw(F_SEMI, 14, "Search by") + 12;
        for (int i = 0; i < 3; i++) { float w = button_w(SM[i], false); if (button(x, 78, w, 30, SM[i], -1, query_kind == SK[i])) { query_kind = SK[i]; sfx_note(SFX_TOGGLE); } x += w + 8; }
    }
    rrect(LM, 148, CWD, 3, 0, C_TEXT);
    char shown[210], t[210]; snprintf(shown, sizeof shown, "%s%s", kb_buf, (app_t / 30) % 2 ? "|" : " ");
    tail_fit(t, sizeof t, F_BOLD, 20, shown, CWD); text(F_BOLD, 20, t, CX, 130, C_TEXT, "mm");
    bool phys_shift = kbd_shift_down();
    float gap = 7, kw = (CWD - 9 * gap) / 10, kh = 34, y0 = 170;
    for (int r = 0; r < 5; r++) {
        const char *row = KR[r];
        float off = (10 - (int)strlen(row)) * (kw + gap) / 2;      /* every row of keys is centered */
        for (int c = 0; row[c]; c++) {
            float x = LM + off + c * (kw + gap), y = y0 + r * 41; bool hv = hit(x, y, kw, kh), lk = kbd_lit_ch(row[c]);
            char ch[2] = { row[c], 0 }; if ((kb_shift || phys_shift) && isalpha((unsigned char)ch[0])) ch[0] = (char)toupper((unsigned char)ch[0]);
            rrect(x, y, kw, kh, 5, hv || lk ? C_ACC : C_BTN);
            text(F_BOLD, 18, ch, x + kw / 2, y + kh / 2, hv || lk ? C_DARK : C_TEXT, "mm");
            if (click(x, y, kw, kh)) kb_add(ch[0]);
        }
    }
    float y = y0 + 5 * 41 + 4, x = CX - (100 + 8 + 140 + 8 + 112 + 8 + 130) / 2;
    if (button(x, y, 100, 36, "Shift", I_SHIFT, kb_shift || phys_shift)) kb_shift = !kb_shift; x += 108;
    { if (button(x, y, 140, 36, "Space", -1, kbd_lit_sym(' ', 0))) kb_add(' '); x += 148; }
    if (button(x, y, 112, 36, "Delete", I_BKSP, kbd_lit_sym(KS_BackSpace, 0)) || (pressed & WPAD_BUTTON_MINUS)) kb_del();
    x += 120;
    if (button(x, y, 130, 36, "Search", I_SEARCH, false) || (pressed & WPAD_BUTTON_PLUS)) kb_finish();
    hint(kbd_seen ? "Type on the keyboard   Enter Done   Esc Cancel" : "A Type   - Delete   + Done   B Cancel");
}

/* ------------------------------------------------------------------ main screen: side rail, station list, now playing card, bottom bar */
#define TOP_Y 16
#define PANE_H 362
static float row_y0, row_h, row_step;          /* set each frame by the list, to sit in the middle of its panel */
#define ROW_Y row_y0
#define ROW_H row_h
#define ROW_STEP row_step
#define PER_PAGE 6

static void toggle_play(void)
{
    RadioInfo ri; radio_info(&ri);
    if (ri.state != R_IDLE && ri.state != R_FAILED) radio_stop(); else play_current();
    sfx_note(SFX_SELECT);
}
/* Until it is picked in Settings, the clock is 24 hour on European consoles and 12 hour elsewhere. */
static bool clock_24h(void) { return set_clock24 >= 0 ? set_clock24 == 1 : CONF_GetRegion() == CONF_REGION_EU; }
static float rail_w(void) { return W > 700 ? 64 : 56; }
static float list_x(void) { return LM + rail_w() + 10; }
static float list_w(void) { return W > 700 ? 300 : 204; }

/* A button that is only an icon. A fill of 0 leaves it see-through until it is pointed at. */
static bool icon_btn(float x, float y, float w, float h, float r, int ic, float size, u32 fill)
{
    bool hv = hit(x, y, w, h);
    if (hv) rrect(x, y, w, h, r, C_TEXT); else if (fill) rrect(x, y, w, h, r, fill);
    icon_c(ic, x + w / 2, y + h / 2, size, hv ? C_DARK : C_TEXT, 0);
    return click(x, y, w, h);
}
static void set_tab(int t)
{
    if (t == tab) { if (t == T_GENRES && genre >= 0) genre = -1; else if (t == T_COUNTRIES && country >= 0) country = -1; else return; }
    else tab = t;
    load_tab(); sfx_note(SFX_PAGE);
}
static void rail(void)
{
    float w = rail_w(), x = LM;
    time_t now_s = time(NULL); struct tm *tmv = localtime(&now_s);
    if (tmv) {
        char t[12]; int h = tmv->tm_hour % 12;
        if (clock_24h()) { snprintf(t, sizeof t, "%d:%02d", tmv->tm_hour, tmv->tm_min); text(F_BOLD, 18, t, x + w / 2, TOP_Y + 14, C_TEXT, "mm"); }
        else {
            const char *half = tmv->tm_hour < 12 ? "AM" : "PM";
            snprintf(t, sizeof t, "%d:%02d", h ? h : 12, tmv->tm_min);
            float tx = x + (w - tw(F_BOLD, 17, t) - 2 - tw(F_BOLD, 11, half)) / 2;
            text(F_BOLD, 17, t, tx, TOP_Y + 14, C_TEXT, "lm");
            text(F_BOLD, 11, half, tx + tw(F_BOLD, 17, t) + 2, TOP_Y + 16, C_DIM, "lm");
        }
    }
    float b = w - 8, bx = x + 4;
    if (icon_btn(bx, TOP_Y + 54, b, 52, 24, I_RADIO, 28, tab != T_FAVS ? C_BTN : 0) && tab == T_FAVS) set_tab(T_POPULAR);
    if (icon_btn(bx, TOP_Y + 139, b, 52, 24, I_STAR, 28, tab == T_FAVS ? C_BTN : 0)) set_tab(T_FAVS);
    if (icon_btn(bx, TOP_Y + 225, b, 52, 24, I_SEARCH, 28, 0) || (pressed & WPAD_BUTTON_1)) { kb_open(); sfx_note(SFX_PAGE); }
    if (icon_btn(bx, TOP_Y + 310, b, 52, 24, I_GEAR, 28, 0)) { scr = S_SETTINGS; sfx_note(SFX_PAGE); }
}

/* What goes on the square tile: a short call sign such as 93Q as it is, otherwise the first letter of up to three words. */
static void initials(const char *name, char *out)     /* out holds 16 bytes */
{
    int k = 0, o = 0; const char *p = name;
    while (*p == ' ') p++;
    size_t first = strcspn(p, " ");
    if (first >= 2 && first <= 5 && strcspn(p, "0123456789") < first) { snprintf(out, 8, "%.*s", (int)first, p); return; }
    while (*p && k < 3) {
        const char *q = p; unsigned c = utext_next(&q);
        if (c >= 128 || isalnum((int)c)) { o += utext_put(out + o, c < 128 ? (unsigned)toupper((int)c) : c); k++; }
        while (*p && *p != ' ' && *p != '-') p++;
        while (*p == ' ' || *p == '-') p++;
    }
    out[o] = 0;
}
static void place_line(const Station *s, char *out, size_t n)
{
    if (!s->uuid[0]) snprintf(out, n, "%s", s->url);
    else snprintf(out, n, "%s%s%s", s->region, s->region[0] && s->country[0] ? ", " : "", s->country);
}
static void now_card(void)
{
    float x = list_x() + list_w() + 12, w = RM - x, cx = x + w / 2, y = TOP_Y, room = w - 24;
    rrect(x, y, w, PANE_H, 14, C_CARD);
    if (!have_now) {                                    /* the tile and its caption sit in the middle of the card */
        rrect(cx - 52, y + 102, 104, 104, 12, C_SEL);
        icon_c(I_RADIO, cx, y + 154, 52, C_TEXT, 0);
        text(F_BOLD, 22, "Nothing playing", cx, y + 244, C_TEXT, "mm");
        return;
    }
    if (!logo_ready || !logo_full) rrect(cx - 52, y + 18, 104, 104, 12, logo_ready ? C_TEXT : C_SEL);   /* many see-through logos are dark, so they sit on a light tile */
    RadioInfo ri; radio_info(&ri);
    bool active = ri.state != R_IDLE && ri.state != R_FAILED;
    char f[400], ini[16]; initials(now.name, ini);
    if (logo_ready) GRRLIB_DrawImg(floorf(X(cx)) - ICON_SIDE / 2, y + 18, T_logo, 0, 1, 1, RGBA(255, 255, 255, 255));
    else if (ini[0]) text(F_BOLD, strlen(ini) > 3 ? 30 : 38, ini, cx, y + 70, C_TEXT, "mm"); else icon_c(I_RADIO, cx, y + 70, 52, C_TEXT, 0);
    if (icon_btn(x + w - 48, y + 8, 40, 40, 10, I_STAR, 22, fav_find(&now) >= 0 ? C_ACC : C_BTN)) favorite(&now);

    char l[2][WRAP_BYTES]; int n = 0;
    const char *dash = ri.state == R_PLAYING ? strstr(ri.title, " - ") : NULL;
    bool has_song = ri.state == R_PLAYING && ri.title[0];
    if (dash && dash > ri.title && dash[3]) {          /* "Band - Song": the song large, the band under it */
        char band_name[256]; snprintf(band_name, sizeof band_name, "%.*s", (int)(dash - ri.title), ri.title);
        fit(f, sizeof f, F_BOLD, 22, dash + 3, room); text(F_BOLD, 22, f, cx, y + 186,   /* the pair sits midway between the logo and the buttons */ C_TEXT, "mm");
        fit(f, sizeof f, F_SEMI, 19, band_name, room); text(F_SEMI, 19, f, cx, y + 216, C_DIM, "mm");
    } else if (has_song) {
        n = wrap_lines(l, 2, F_BOLD, 18, ri.title, room);
        for (int i = 0; i < n; i++) { fit(f, sizeof f, F_BOLD, 18, l[i], room); text(F_BOLD, 18, f, cx, y + 201 - (n - 1) * 12 + i * 24, C_TEXT, "mm"); }
    } else {
        char pl[420]; place_line(&now, pl, sizeof pl);
        float top = y + (ri.state == R_PLAYING ? 187 : ri.state == R_FAILED ? 166 : 172);      /* room is left below for a status line */
        fit(f, sizeof f, F_BOLD, 22, now.name, room); text(F_BOLD, 22, f, cx, top, C_TEXT, "mm");
        fit(f, sizeof f, F_SEMI, 14, pl, room); text(F_SEMI, 14, f, cx, top + 27, C_DIM, "mm");
    }
    if (ri.state == R_CONNECTING || ri.state == R_BUFFERING) {
        char m[40]; if (ri.state == R_BUFFERING) snprintf(m, sizeof m, "Buffering %d%%", ri.buffered); else snprintf(m, sizeof m, "Connecting");
        float mw = tw(F_SEMI, 15, m);
        spinner(cx - mw / 2 - 14, y + 240, 9, C_ACC, C_CARD); text(F_SEMI, 15, m, cx + 6, y + 240, C_TEXT, "mm");
    } else if (ri.state == R_FAILED) {
        text(F_BOLD, 14, "Could not play this station", cx, y + 222, C_RED, "mm");
        n = wrap_lines(l, 2, F_SEMI, 12, ri.error, room);
        for (int i = 0; i < n; i++) { fit(f, sizeof f, F_SEMI, 12, l[i], room); text(F_SEMI, 12, f, cx, y + 240 + i * 16, C_TEXT, "mm"); }
    } else if (ri.state != R_PLAYING) text(F_SEMI, 15, "Stopped", cx, y + 240, C_DIM, "mm");

    float cy = y + PANE_H - 50,     /* the same space below the buttons as above the tile */ gap = W > 700 ? 104 : 88;
    if (icon_btn(cx - gap - 28, cy - 28, 56, 56, 28, I_PREV, 30, 0)) step_station(-1);
    if (icon_btn(cx - 32, cy - 32, 64, 64, 32, active ? I_STOP : I_PLAY, 30, C_BTN)) toggle_play();
    if (icon_btn(cx + gap - 28, cy - 28, 56, 56, 28, I_NEXT, 30, 0)) step_station(1);
}

/* ------------------------------------------------------------------ the list rows and the other lists */
static void station_row(const Station *l, int n, int i, int k)
{
    const Station *s = &l[i]; float x = list_x() + 8, y = ROW_Y + k * ROW_STEP, w = list_w() - 16;
    bool hv = hit(x, y, w, ROW_H), playing = have_now && !strcmp(now.url, s->url);
    if (hv) peek = i;
    if (hv || playing) rrect(x, y, w, ROW_H, 9, hv ? C_TEXT : C_SEL);
    u32 tc = hv ? C_DARK : C_TEXT;
    float room = w - 24;
    if (playing) { circ(x + w - 14, y + ROW_H / 2, 5, C_ACC); room -= 16; }
    if (tab != T_FAVS && fav_find(s) >= 0) { icon_c(I_STAR, x + w - (playing ? 34 : 16), y + ROW_H / 2, 14, hv ? C_DARK : C_ACC, 0); room -= 20; }
    char f[80]; fit(f, sizeof f, F_BOLD, 16, s->name, room); text(F_BOLD, 16, f, x + 12, y + ROW_H / 2, tc, "lm");
    if (click(x, y, w, ROW_H)) { choose(l, n, i); sfx_note(SFX_SELECT); }
}
static void pager(float cx, int *pg, int pages)
{
    int d = 0; float y = TOP_Y + PANE_H - 40;
    if (pages > 1) {
        char s[24]; snprintf(s, sizeof s, "%d/%d", *pg + 1, pages);
        for (int side = -1; side <= 1; side += 2) {
            float x = cx + side * 52 - 20; bool en = side < 0 ? *pg > 0 : *pg + 1 < pages;
            if (en && hit(x, y, 40, 36)) rrect(x, y, 40, 36, 8, C_BTN);
            icon_c(side < 0 ? I_LEFT : I_RIGHT, x + 20, y + 18, 20, en ? C_TEXT : C_BTN, 0);
            if (click(x, y, 40, 36)) d = side;
        }
        text(F_BOLD, 14, s, cx, y + 18, C_DIM, "mm");
    }
    if (pressed & WPAD_BUTTON_PLUS) d = 1;
    if (pressed & WPAD_BUTTON_MINUS) d = -1;
    if (d && *pg + d >= 0 && *pg + d < pages) { *pg += d; sfx_note(SFX_PAGE); }
}
/* the sections, spread across the whole width */
static void bottom_bar(void)
{
    band(384, 96 + my, C_DARK);
    static const char *TN[4] = { "Popular", "Voted", "Genres", "Countries" };
    static const int TI[4] = { T_POPULAR, T_VOTED, T_GENRES, T_COUNTRIES };
    float x0 = LM, seg = (RM - x0) / 4; int sz = 16;
    for (int i = 0; i < 4; i++) {
        float x = x0 + i * seg; bool hv = hit(x, 389, seg, 46), on = TI[i] == tab;
        if (hv) rrect(x + 1, 393, seg - 2, 38, 8, C_TEXT);
        text(F_BOLD, sz, TN[i], x + seg / 2, 412, hv ? C_DARK : on ? C_TEXT : C_DIM, "mm");
        if (on) rrect(x + 8, 431, seg - 16, 3, 0, C_ACC);
        if (click(x, 389, seg, 46)) set_tab(TI[i]);
    }
}
/* genres and countries take the room of the list and the card together */
static void genre_grid(void)
{
    float x0 = list_x(), aw = RM - x0, gap = 8, w = (aw - 16 - 3 * gap) / 4, h = 46;
    rrect(x0, TOP_Y, aw, PANE_H, 14, C_CARD);
    for (int i = 0; i < NGENRE; i++) {
        float x = x0 + 8 + (i % 4) * (w + gap), y = TOP_Y + (PANE_H - (6 * h + 5 * 6)) / 2 + (i / 4) * (h + 6); bool hv = hit(x, y, w, h);
        char t[24]; snprintf(t, sizeof t, "%s", GENRE[i]); t[0] = (char)toupper((unsigned char)t[0]);
        rrect(x, y, w, h, 9, hv ? C_TEXT : C_BTN); text(F_BOLD, 15, t, x + w / 2, y + h / 2, hv ? C_DARK : C_TEXT, "mm");
        if (click(x, y, w, h)) { genre = i; load_tab(); sfx_note(SFX_SELECT); return; }
    }
    hint("A Open   1 Search   Left Right Station   Up Down Volume");
}
static void country_list(void)
{
    int rows = 6, per = rows * 2, pages = ncountries ? (ncountries + per - 1) / per : 1; if (cpage >= pages) cpage = 0;
    float x0 = list_x(), aw = RM - x0, gap = 8, w = (aw - 16 - gap) / 2, h = 46;
    rrect(x0, TOP_Y, aw, PANE_H, 14, C_CARD);
    for (int k = 0; k < per && cpage * per + k < ncountries; k++) {
        int i = cpage * per + k; const Country *c = &countries[i];
        float x = x0 + 8 + (k / rows) * (w + gap), y = TOP_Y + 10 + (k % rows) * (h + 6); bool hv = hit(x, y, w, h);
        rrect(x, y, w, h, 9, hv ? C_TEXT : C_BTN);
        char num[16]; snprintf(num, sizeof num, "%d", c->count);
        text(F_SEMI, 13, num, x + w - 12, y + h / 2, hv ? C_DARK : C_DIM, "rm");
        char t[60]; fit(t, sizeof t, F_BOLD, 15, c->name, w - 76); text(F_BOLD, 15, t, x + 12, y + h / 2, hv ? C_DARK : C_TEXT, "lm");
        if (click(x, y, w, h)) { country = i; load_tab(); sfx_note(SFX_SELECT); return; }
    }
    hint("A Open   + - Page   1 Search");
    pager(x0 + aw / 2, &cpage, pages);
}
/* A heading, a line or two under it and room for a button, together in the middle of the list panel. Returns where the button goes. */
static float message(const char *l1, const char *l2, bool with_button)
{
    float w = list_w(), cx = list_x() + w / 2;
    char lines[5][WRAP_BYTES]; int n = wrap_lines(lines, 5, F_SEMI, 14, l2, w - 24);
    float tall = 22 + (n ? 12 + n * 20 : 0) + (with_button ? 56 : 0), y = TOP_Y + (PANE_H - tall) / 2;
    text(F_BOLD, 18, l1, cx, y + 11, C_TEXT, "mm");
    for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], cx, y + 44 + i * 20, C_DIM, "mm");
    return y + tall - 40;
}
static void s_list(void)
{
    rail(); if (scr != S_LIST) return;
    bottom_bar();
    if (pressed & WPAD_BUTTON_B) {
        if (tab == T_GENRES && genre >= 0) { genre = -1; load_tab(); sfx_note(SFX_BACK); return; }
        if (tab == T_COUNTRIES && country >= 0) { country = -1; load_tab(); sfx_note(SFX_BACK); return; }
        if (tab == T_SEARCH) { tab = T_POPULAR; load_tab(); sfx_note(SFX_BACK); return; }
    }
    /* with the remote pointing at the screen, the D-pad is free for the player */
    if (last_ir_ok && !kbd_nav_on && have_now) {
        if (pressed & WPAD_BUTTON_LEFT) step_station(-1);
        if (pressed & WPAD_BUTTON_RIGHT) step_station(1);
        if (pressed & WPAD_BUTTON_UP) volume_step(1);
        if (pressed & WPAD_BUTTON_DOWN) volume_step(-1);
    }
    bool picker = (tab == T_GENRES && genre < 0) || (tab == T_COUNTRIES && country < 0);
    if (picker && !loading && !load_failed) { if (tab == T_GENRES) genre_grid(); else country_list(); return; }

    now_card();
    float lx = list_x(), lw = list_w();
    rrect(lx, TOP_Y, lw, PANE_H, 14, C_CARD);
    char head[120] = "";
    if (tab == T_GENRES && genre >= 0) { snprintf(head, sizeof head, "%s", GENRE[genre]); head[0] = (char)toupper((unsigned char)head[0]); }
    else if (tab == T_COUNTRIES && country >= 0) snprintf(head, sizeof head, "%s", countries[country].name);
    else if (tab == T_SEARCH) snprintf(head, sizeof head, "\"%s\"", query);
    if (head[0]) { char f[120]; fit(f, sizeof f, F_BOLD, 16, head, lw - 36); text(F_BOLD, 16, f, lx + lw / 2, TOP_Y + 20, C_DIM, "mm"); }
    row_h = head[0] ? 44 : 46; row_step = head[0] ? 47 : 52;
    row_y0 = TOP_Y + (head[0] ? 34 : 10);

    if (loading) { spinner(lx + lw / 2, TOP_Y + PANE_H / 2 - 20, 22, C_ACC, C_CARD); text(F_BOLD, 16, "Loading", lx + lw / 2, TOP_Y + PANE_H / 2 + 32, C_TEXT, "mm"); hint("1 Search"); return; }
    if (load_failed && tab != T_FAVS) {
        float by = message("Could not load the list", load_err, true);
        if (button(lx + lw / 2 - 80, by, 160, 40, "Try again", I_REFRESH, false)) { load_tab(); return; }
        hint("A Select   1 Search"); return;
    }

    const Station *l; int n; current_list(&l, &n);
    int total = n, pages = total ? (total + PER_PAGE - 1) / PER_PAGE : 1; if (page >= pages) page = pages - 1;
    peek = -1;
    if (total == 0) {
        message(tab == T_FAVS ? "No favorites yet" : "No stations found", tab == T_FAVS ? "Point at a station and press 2 to keep it here." : "", false);
    } else {
        for (int k = 0; k < PER_PAGE && page * PER_PAGE + k < total; k++) {
            int i = page * PER_PAGE + k;
            current_list(&l, &n); if (i >= n) break;
            station_row(l, n, i, k);
            if (scr != S_LIST) return;
        }
        if ((pressed & WPAD_BUTTON_2) && peek >= 0) { current_list(&l, &n); if (peek < n) { Station s = l[peek]; favorite(&s); } }
    }
    if (tab == T_GENRES) hint("A Play   2 Favorite   + - Page   B Genres");
    else if (tab == T_COUNTRIES) hint("A Play   2 Favorite   + - Page   B Countries");
    else if (tab == T_SEARCH) hint("A Play   2 Favorite   + - Page   B Back");
    else hint("A Play   2 Favorite   + - Page   1 Search");
    pager(lx + lw / 2, &page, pages);
}

static void settings_row(float y, const char *label) { rrect(LM, y, CWD, 40, 9, C_CARD); text(F_BOLD, 17, label, LM + 16, y + 20, C_TEXT, "lm"); }
static bool row_btn(float y, const char *label, int style) { float bw = 96; bool hv = hit(RM - bw - 8, y + 5, bw, 30); rrect(RM - bw - 8, y + 5, bw, 30, 8, hv ? C_TEXT : style ? C_ACC : C_DARK); text(F_BOLD, 15, label, RM - bw / 2 - 8, y + 20, hv || style ? C_DARK : C_TEXT, "mm"); return click(RM - bw - 8, y + 5, bw, 30); }
static void s_settings(void)
{
    bool bk = false; topbar("Settings", &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_LIST; sfx_note(SFX_BACK); return; }
    float y = 74;
    settings_row(y, "Click sounds");
    if (row_btn(y, set_clicks ? "On" : "Off", set_clicks ? 1 : 0)) { set_clicks = !set_clicks; sfx_enable(set_clicks); settings_save(); sfx_note(SFX_TOGGLE); }
    y += 45; settings_row(y, "Menu music");
    if (row_btn(y, set_music ? "On" : "Off", set_music ? 1 : 0)) { set_music = !set_music; settings_save(); sfx_note(SFX_TOGGLE); }
    y += 45; settings_row(y, "Vibration");
    if (row_btn(y, set_rumble ? "On" : "Off", set_rumble ? 1 : 0)) { set_rumble = !set_rumble; settings_save(); sfx_note(SFX_TOGGLE); }
    y += 45; settings_row(y, "Clock");
    if (row_btn(y, clock_24h() ? "24 hour" : "12 hour", 0)) { set_clock24 = !clock_24h(); settings_save(); sfx_note(SFX_TOGGLE); }
    y += 45; settings_row(y, "Screensaver");
    char wait[12]; snprintf(wait, sizeof wait, "%d min", set_saver);
    if (row_btn(y, set_saver ? wait : "Off", 0)) {            /* Off, 1, 5, 10, 30, then Off again */
        set_saver = set_saver == 0 ? 1 : set_saver == 1 ? 5 : set_saver == 5 ? 10 : set_saver == 10 ? 30 : 0;
        settings_save(); sfx_note(SFX_TOGGLE);
    }
    y += 45; settings_row(y, "Screensaver style");
    if (row_btn(y, set_saver_style ? "Notes" : "Visualizer", 0)) { set_saver_style = !set_saver_style; settings_save(); sfx_note(SFX_TOGGLE); }
    y += 45; settings_row(y, "Screen size");
    if (row_btn(y, "Adjust", 0)) { fit_px = pad_x(); fit_py = pad_y(); scr = S_FIT; sfx_note(SFX_PAGE); }
    y += 45; settings_row(y, "About and credits");
    if (row_btn(y, "Open", 0)) { scr = S_ABOUT; sfx_note(SFX_PAGE); }
    hint("A Select   B Back");
}
static void s_about(void)
{
    static const char *P[] = {
        "Unofficial app. Stations come from radio-browser.info.",
        "Fonts: Pacifico, Dosis, Alfa Slab One, Nunito and Noto. Icons: Phosphor Icons. Button pictures: Xelu. Hand cursor: drmr, Wii Homebrew Cursors. Sounds: Keyboard Soundpack #1 by unicaegames.",
        "Music: \"Vibing Over Venus\" by Kevin MacLeod (incompetech.com). CC BY 4.0, creativecommons.org/licenses/by/4.0",
        "Code: libogc, libfat, GRRLIB, FFmpeg (LGPL 2.1), libogg, Tremor, Opus, FreeType, HarfBuzz, FriBidi (LGPL 2.1), libpng, libjpeg-turbo, zlib, jansson, Mbed TLS.",
        "Version " APP_VERSION " by giggles." };
    bool bk = false; topbar("About", &bk);
    logo(RM - 222, 38, 24);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_SETTINGS; sfx_note(SFX_BACK); return; }
    float y = 0;
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) { char lines[6][WRAP_BYTES]; y += 19 * wrap_lines(lines, 6, F_SEMI, 14, P[i], CWD) + 8; }
    y = 58 + (382 - (y - 8)) / 2 + 9;                   /* middle of the room between the title and the button hints */
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) {
        char lines[6][WRAP_BYTES]; int n = wrap_lines(lines, 6, F_SEMI, 14, P[i], CWD);
        for (int k = 0; k < n; k++) { text(F_SEMI, 14, lines[k], CX, y, C_TEXT, "mm"); y += 19; }
        y += 8;
    }
    hint("B Back");
}

/* ------------------------------------------------------------------ HOME menu, keyboard keys, main loop */
static void overlay(void)
{
    screen_fill(RGBA(10, 9, 8, 200));
    if (exit_confirm) {
        card(CX - 190, 150, 380, 180);
        text(F_BOLD, 24, "Exit to the Wii Menu?", CX, 190, C_TEXT, "mm");
        if (button(CX - 150, 250, 140, 42, "Yes", -1, false)) running = false;
        if (button(CX + 10, 250, 140, 42, "No", -1, false)) exit_confirm = false;
        return;
    }
    card(CX - 190, 130, 380, 220);
    text(F_BOLD, 24, "HOME Menu", CX, 166, C_TEXT, "mm");
    if (button(CX - 150, 210, 300, 42, "Back to Radio Browser", -1, false)) menu_open = false;
    if (button(CX - 150, 266, 300, 42, "Exit to Wii Menu", -1, false)) exit_confirm = true;
    if (kbd_seen) text(F_SEMI, 12, "Keyboard: Home opens or closes this menu, Esc goes back", CX, 332, C_DIM, "mm");
}
static int arrow_t[4];
static void kbd_nav(int dir)                          /* 0 up, 1 down, 2 left, 3 right: jump the pointer to the nearest widget that way */
{
    int cur = reg_cur ^ 1, n = reg_n[cur], base = menu_open ? reg_base[cur] : 0;
    float ox = px, oy = py, area = 1e9f;
    for (int i = base; i < n; i++) { Rect *r = &reg[cur][i]; if (px >= r->x && px < r->x + r->w && py >= r->y && py < r->y + r->h && r->w * r->h < area) { area = r->w * r->h; ox = r->x + r->w / 2; oy = r->y + r->h / 2; } }
    int bi = -1; float bs = 1e9f;
    for (int i = base; i < n; i++) {
        Rect *r = &reg[cur][i]; float cx = r->x + r->w / 2, cy = r->y + r->h / 2;
        if (ox >= r->x && ox < r->x + r->w && oy >= r->y && oy < r->y + r->h) continue;
        float along = dir == 0 ? oy - cy : dir == 1 ? cy - oy : dir == 2 ? ox - cx : cx - ox;
        float across = dir < 2 ? fmaxf(0, fmaxf(r->x - ox, ox - (r->x + r->w))) : fmaxf(0, fmaxf(r->y - oy, oy - (r->y + r->h)));
        if (along < 2) continue;
        float sc = along + 2.5f * across; if (sc < bs) { bs = sc; bi = i; }
    }
    if (bi < 0) return;
    Rect *r = &reg[cur][bi]; px = r->x + r->w / 2; py = r->y + r->h / 2; pvalid = true;
    kbd_nav_on = true; nav_ir_x = last_ir_ok ? last_ir_x : -9999; nav_ir_y = last_ir_ok ? last_ir_y : -9999;
    sfx_note(SFX_SELECT);
}
static void kbd_apply(void)                           /* keys that act like Wii Remote buttons */
{
    if (kbd_new) { kbd_new = false; say("Keyboard connected"); }
    for (int i = 0; i < 4; i++) {
        if (kbd_hold & ARROW_BTN[i]) { arrow_t[i]++; if ((kbd_press & ARROW_BTN[i]) || (arrow_t[i] > 18 && (arrow_t[i] - 18) % 5 == 0)) kbd_nav(i); }
        else arrow_t[i] = 0;
    }
    for (int i = 0; i < kq_n; i++) {
        u16 c = kq[i];
        if (c == KS_Escape) pressed |= WPAD_BUTTON_B;
        else if (c == KS_Home) pressed |= WPAD_BUTTON_HOME;
        else if (scr == S_KEYB) continue;
        else if (c == KS_BackSpace) pressed |= WPAD_BUTTON_B;
        else if (c == KS_Return || c == KS_KP_Enter) { pressed |= WPAD_BUTTON_A; clickA = true; }
        else if (c == KS_Prior) pressed |= WPAD_BUTTON_MINUS;
        else if (c == KS_Next) pressed |= WPAD_BUTTON_PLUS;
        else if (c == ' ' && scr == S_LIST) { if (have_now) toggle_play(); }
        else if (c == '/' && !menu_open && scr == S_LIST) { kb_open(); sfx_note(SFX_PAGE); kq_n = 0; return; }
    }
}

/* ------------------------------------------------------------------ waiting for the screensaver */
static bool saver_on;
static u64 last_input, last_frame;
static float saver_age;            /* seconds since the wait ran out */
#define SAVER_FADE 2.0f            /* seconds the screensaver takes to fade in over the app */

/* Runs right after the controllers are read. The press or movement that wakes the screen does nothing else. */
static void saver_check(void)
{
    static float ref_x = -9999, ref_y = -9999;
    if (!set_saver && !saver_on) { last_input = gettime(); return; }
    bool moved = false;
    if (last_ir_ok && fabsf(last_ir_x - ref_x) + fabsf(last_ir_y - ref_y) > 24) {   /* a resting remote jitters a little */
        moved = true; ref_x = last_ir_x; ref_y = last_ir_y;
    }
    bool used = moved || pressed || held || stick_x || stick_y || stick_scroll || kbd_press || kq_n;
    u64 now_t = gettime();
    if (!used) {
        if (!saver_on && set_saver && diff_sec(last_input, now_t) >= (u32)set_saver * 60) { saver_on = true; saver_age = 0; saver_start(); }
        return;
    }
    last_input = now_t;
    if (!saver_on) return;
    saver_on = false;
    pressed = held = 0; clickA = false; stick_scroll = 0; kbd_press = 0; kq_n = 0;
}

/* ------------------------------------------------------------------ title screen */
static float ramp(int from, int len) { float t = (app_t - from) / (float)len; return t < 0 ? 0 : t > 1 ? 1 : t; }
static float ease_out_back(float t) { const float c1 = 1.9f, c3 = c1 + 1; float u = t - 1; return 1 + c3 * u * u * u + c1 * u * u; }
#define FA(c, a) (((c) & 0xFFFFFF00u) | (u32)(a))
#define TITLE_KEYS (WPAD_BUTTON_A | WPAD_BUTTON_B | WPAD_BUTTON_1 | WPAD_BUTTON_2 | WPAD_BUTTON_PLUS)

/* The name pops out with a small overshoot once the start-up fade is nearly over. */
static void title_name(float top)
{
    float sc = ease_out_back(ramp(26, 26));
    if (!T_title || sc <= 0.02f) return;
    float w = T_title->w, h = T_title->h;
    GRRLIB_DrawImg(floorf(X(CX - w * sc / 2)), floorf(top + h / 2 - h * sc / 2), T_title, 0, sc, sc, 0xFFFFFFFF);
}
/* Before the title screen, while the background thread looks for a newer version. */
static void s_check(void)
{
    spinner(CX, 219, 24, C_ACC, C_BG);
    text(F_BOLD, 18, "Checking for updates", CX, 278, C_TEXT, "mm");
    if (check_done || !api_live) { scr = S_TITLE; app_t = 0; }     /* the title's opening runs from its start */
}
static void s_title(void)
{
    int al = (int)(255 * ramp(52, 16));
    title_name(70);
    text(F_BOLD, 18, "Listen to radio stations on your Wii!", CX, 282, FA(C_DIM, al), "mm");
    if (app_t >= 52 && (button(CX - 80, 320, 160, 44, "Press A", -1, false) || (pressed & TITLE_KEYS))) { scr = have_newer ? S_UPDATE : S_LIST; sfx_note(SFX_PAGE); }
    text(F_SEMI, 11, "Music: \"Vibing Over Venus\" Kevin MacLeod (incompetech.com)", CX, 400, FA(C_DIM, al), "mm");
    text(F_SEMI, 11, "Licensed under Creative Commons: By Attribution 4.0", CX, 416, FA(C_DIM, al), "mm");
    text(F_SEMI, 11, "https://creativecommons.org/licenses/by/4.0/", CX, 431, FA(C_DIM, al), "mm");
}

static void s_update(void)
{
    if (self_busy && self_over) {                                   /* finished */
        self_busy = self_over = false;
        if (!self_rc) self_done = true;
        else if (self_stop) say("Update stopped");
        else say(self_rc <= -700 || self_rc == -401 ? self_err : "The update couldn't be downloaded");
        sfx_note(SFX_PAGE);
    }
    float y = 110;
    card(CX - 240, y, 480, 220);
    icon_c(self_done ? I_OK : I_DOWN, CX, y + 48, 44, C_TEXT, 0);
    char t[60];
    if (self_done) snprintf(t, sizeof t, "Updated to %s", newer.version);
    else if (self_busy) snprintf(t, sizeof t, "%s", self_stop ? "Stopping..." : self_phase == 3 ? "Unpacking..." : self_phase == 2 ? "Checking the download..." : "Downloading...");
    else snprintf(t, sizeof t, "Version %s is out", newer.version);
    text(F_BOLD, 24, t, CX, y + 104, C_TEXT, "mm");
    if (self_done) {
        if (button(CX - 90, y + 150, 180, 40, "Exit", -1, false)) running = false;
        hint("A Select");
    } else if (self_busy) {
        float frac = self_total > 0 ? (float)self_got / self_total : 0; if (frac > 1) frac = 1;
        rrect(CX - 160, y + 128, 320, 10, 5, C_CARD); rrect(CX - 160, y + 128, fmaxf(10, 320 * frac), 10, 5, C_ACC);
        if (self_phase == 1 && !self_stop && (button(CX - 60, y + 158, 120, 40, "Cancel", -1, false) || (pressed & WPAD_BUTTON_B))) { self_stop = true; net_cancel = 1; }
        hint(self_phase == 1 ? "B Cancel" : "Working");
    } else {
        if (button(CX - 190, y + 150, 180, 40, "Update", -1, false)) {
            self_busy = true; self_stop = false; self_phase = 1; self_got = self_total = 0; net_cancel = 0; self_want = true; sfx_note(SFX_SELECT); return;
        }
        if (button(CX + 10, y + 150, 180, 40, "Not now", -1, false) || (pressed & WPAD_BUTTON_B)) { scr = S_LIST; sfx_note(SFX_BACK); }
        hint("A Select   B Not now");
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    GRRLIB_Init(); GRRLIB_SetBlend(GRRLIB_BLEND_ALPHA);
    bool sd = store_init();
    net_locks_init();
    sfx_init(); sfx_enable(set_clicks);
    radio_init();
    LWP_MutexInit(&api_mx, false);
    api_live = LWP_CreateThread(&api_th, api_thread, NULL, NULL, 64 * 1024, 60) == 0;
    kbd_on = KEYBOARD_Init(NULL) == 0;
    WPAD_Init(); SYS_SetPowerCallback(on_power); SYS_SetResetCallback(on_reset); WPAD_SetPowerButtonCallback(on_wpad_power);
    WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC_IR); WPAD_SetVRes(WPAD_CHAN_ALL, 640, 480);
    pads_init();
    if (CONF_GetAspectRatio() == CONF_ASPECT_16_9) { W = 854; LM = 43; RM = 811; CX = 427; }
    fit_apply(pad_x(), pad_y()); apply_view();
    FT_Init_FreeType(&ft);
    utext_init(ft, ROOT "/fonts");
    FT_New_Memory_Face(ft, Pacifico_Regular_ttf, Pacifico_Regular_ttf_size, 0, &faces[F_LOGO]);
    FT_New_Memory_Face(ft, Nunito_Bold_ttf, Nunito_Bold_ttf_size, 0, &faces[F_BOLD]);
    FT_New_Memory_Face(ft, Nunito_SemiBold_ttf, Nunito_SemiBold_ttf_size, 0, &faces[F_SEMI]);
    FT_New_Memory_Face(ft, Dosis_ttf, Dosis_ttf_size, 0, &faces[F_WII]);
    FT_New_Memory_Face(ft, AlfaSlabOne_ttf, AlfaSlabOne_ttf_size, 0, &faces[F_FOUR]);
    FT_Fixed weight = 700 << 16; FT_Set_Var_Design_Coordinates(faces[F_WII], 1, &weight);
    T_title = ld(title_logo_png);
    T_cursor = ld(cursor_png); if (T_cursor) GRRLIB_SetHandle(T_cursor, 24, 30);   /* turn about the fingertip */
    IC[I_SEARCH] = ld(ph_magnifying_glass_png); IC[I_BACK] = ld(ph_arrow_left_png); IC[I_REFRESH] = ld(ph_arrow_clockwise_png); IC[I_GEAR] = ld(ph_gear_png);
    IC[I_INFO] = ld(ph_info_png); IC[I_WARN] = ld(ph_warning_circle_png); IC[I_WIFI] = ld(ph_wifi_slash_png); IC[I_HOUR] = ld(ph_hourglass_png);
    IC[I_BKSP] = ld(ph_backspace_png); IC[I_SHIFT] = ld(ph_arrow_fat_up_png); IC[I_X] = ld(ph_x_circle_png); IC[I_PLAY] = ld(ph_play_png); IC[I_STOP] = ld(ph_stop_png);
    IC[I_PREV] = ld(ph_skip_back_png); IC[I_NEXT] = ld(ph_skip_forward_png); IC[I_STAR] = ld(ph_star_png); IC[I_VOL] = ld(ph_speaker_high_png);
    IC[I_DOWN] = ld(ph_download_simple_png); IC[I_OK] = ld(ph_check_circle_png); IC[I_RADIO] = ld(ph_radio_png); IC[I_TRASH] = ld(ph_trash_png); IC[I_PLUS] = ld(ph_plus_png); IC[I_LEFT] = ld(ph_caret_left_png); IC[I_RIGHT] = ld(ph_caret_right_png); IC[I_MINUS] = ld(ph_minus_png);
    WGL[G_A] = ld(wii_a_l_png); WGL[G_B] = ld(wii_b_l_png); WGL[G_ONE] = ld(wii_1_l_png); WGL[G_TWO] = ld(wii_2_l_png); WGL[G_PLUS] = ld(wii_plus_l_png); WGL[G_MINUS] = ld(wii_minus_l_png); WGL[G_HOME] = ld(wii_home_l_png); WGL[G_DPAD] = ld(wii_dpad_l_png);
    WGL[G_UP] = ld(wii_up_l_png); WGL[G_DOWN] = ld(wii_down_l_png); WGL[G_LEFT] = ld(wii_left_l_png); WGL[G_RIGHT] = ld(wii_right_l_png);
    if (!sd) say("No SD card: favorites will not be saved");
    load_tab();
    last_input = last_frame = gettime();
    while (running) {
        read_input(); saver_check(); kbd_apply();
        u64 frame_t = gettime();
        float dt = diff_usec(last_frame, frame_t) / 1000000.0f; last_frame = frame_t;
        if (dt > 0.1f) dt = 0.1f;
        if (ntc > MAXT - 60) tcache_purge();
        if (self_busy) pressed &= ~WPAD_BUTTON_HOME;
        if (pressed & WPAD_BUTTON_HOME) { if (menu_open && !exit_confirm) menu_open = false; else { menu_open = true; exit_confirm = false; } }
        screen_fill(C_BG);
        bool modal = menu_open; bool saveA = clickA; u32 saveP = pressed;
        if (modal) { clickA = false; pressed = 0; }
        api_collect();
        { RadioInfo ri; radio_info(&ri); music_want(set_music && (ri.state == R_IDLE || ri.state == R_FAILED)); }
        radio_tick();
        logo_update();
        if (saver_on) saver_age += dt;
        if (saver_on && saver_age >= SAVER_FADE) {
            for (int c = 0; c < WPAD_MAX_WIIMOTES; c++) WPAD_Rumble(c, 0);
            rumble_t = 0; toast_t = 0;
            saver_draw(dt, 1);
            GRRLIB_Render();
            continue;
        }
        switch (scr) {
        case S_CHECK: s_check(); break; case S_TITLE: s_title(); break; case S_LIST: s_list(); break; case S_KEYB: s_keyb(); break;
        case S_SETTINGS: s_settings(); break; case S_ABOUT: s_about(); break; case S_FIT: s_fit(); break; case S_UPDATE: s_update(); break;
        }
        if (modal) { reg_base[reg_cur] = reg_n[reg_cur]; clickA = saveA; pressed = saveP & ~WPAD_BUTTON_HOME; overlay(); if (pressed & WPAD_BUTTON_B) { if (exit_confirm) exit_confirm = false; else menu_open = false; } }
        if (sfx_kind >= 0 && set_clicks) sfx_play(sfx_kind);
        sfx_kind = -1; sfx_explicit = false;
        if (scr != last_scr) { if (last_scr >= 0) fade_t = 7; last_scr = scr; }
        if (fade_t > 0) { fade_t--; screen_fill((C_BG & 0xFFFFFF00) | (u32)(fade_t * fade_t * 255 / 49)); }
        if (toast_t > 0) {
            toast_t--; float w = tw(F_BOLD, 14, toast) + 36, in = toast_t > 140 ? (toast_t - 140) * 4.0f : toast_t < 8 ? (8 - toast_t) * 5.0f : 0;
            rrect(CX - w / 2, 340 + in, w, 32, 8, C_TEXT); text(F_BOLD, 14, toast, CX, 356 + in, C_DARK, "mm");
        }
        /* a short buzz when the pointer reaches a new button */
        if (hover_key && hover_key != last_hover && set_rumble && last_ir_ok && !kbd_nav_on && !pad_has_pointer) rumble_t = 4;
        last_hover = hover_key;
        for (int c = 0; c < WPAD_MAX_WIIMOTES; c++) WPAD_Rumble(c, rumble_t > 0);
        if (rumble_t > 0) rumble_t--;
        if (app_t < 30) screen_fill(RGBA(0, 0, 0, 255 - app_t * 255 / 30));
        app_t++;
        if (T_cursor && !kbd_nav_on) {      /* the hand: the fingertip is the hot spot and the hand turns around it */
            float th = pang * 3.14159265f / 180.0f, cs = cosf(th), sn = sinf(th);
            float tx = floorf(X(px)), ty = floorf(py);
            float cx = tx + 9 * cs - 26 * sn, cy = ty + 9 * sn + 26 * cs;
            GRRLIB_DrawImg(cx - 21, cy - 27, T_cursor, pang, 1, 1, RGBA(60, 0, 0, 80));
            GRRLIB_DrawImg(cx - 24, cy - 30, T_cursor, pang, 1, 1, RGBA(255, 255, 255, 255));
        }
        if (saver_on) saver_draw(dt, saver_age / SAVER_FADE);     /* fading in over the app */
        GRRLIB_Render();
    }
    for (int c = 0; c < WPAD_MAX_WIIMOTES; c++) WPAD_Rumble(c, 0);
    music_want(false);
    radio_shutdown(); audio_shutdown();
    api_quit = true; net_cancel = 1;
    for (int i = 0; i < 300 && api_live && api_busy; i++) usleep(10000);     /* up to 3 seconds for background work to stop */
    while (self_busy && !self_over) usleep(10000);                           /* an update that is writing files is waited for */
    WPAD_Shutdown();        /* no more remote input may arrive while memory is being freed */
    /* KEYBOARD_Deinit is not called: it waits for the keyboard thread, which sits in a blocking USB read until a key is pressed. */
    GRRLIB_Exit();
    SYS_ResetSystem(exit_kind ? SYS_POWEROFF : SYS_RETURNTOMENU, 0, 0);
    return 0;
}
