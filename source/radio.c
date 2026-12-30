#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <gccore.h>
#include <ogc/mutex.h>
#include "audio.h"
#include "dec.h"
#include "net.h"
#include "radio.h"
#include "store.h"

#define RING (256 * 1024)
#define RETRIES 3

static u8 *ring; static int rpos, rlen;          /* guarded by mx */
static mutex_t mx; static lwp_t th; static bool th_live; static volatile bool quit;
static char want_url[400]; static volatile int want_gen, have_gen;   /* have_gen: what the network thread is on */
static volatile bool want_on;
static RadioInfo info;                           /* guarded by mx */
static char stream_type[64];                     /* guarded by mx */
static int audio_on; static volatile bool net_failed; static int retries, retry_wait, good_frames;
static u8 nstack[48 * 1024] ATTRIBUTE_ALIGN(32);

static void ring_reset(void) { LWP_MutexLock(mx); rpos = rlen = 0; LWP_MutexUnlock(mx); }

/* ---- network thread ---- */
static bool cb_stopped(void *ctx) { return quit || (int)(size_t)ctx != want_gen || !want_on; }
static void cb_head(void *ctx, const StreamHead *h)
{
    if (cb_stopped(ctx)) return;
    LWP_MutexLock(mx);
    text_clean(h->name, info.name, sizeof info.name); info.bitrate = h->bitrate; info.state = R_BUFFERING;
    snprintf(stream_type, sizeof stream_type, "%s", h->type);
    LWP_MutexUnlock(mx);
}
#include "title.h"
static void cb_title(void *ctx, const char *t)
{
    if (cb_stopped(ctx)) return;
    char song[256]; title_clean(t, song, sizeof song);
    LWP_MutexLock(mx); text_clean(song, info.title, sizeof info.title); LWP_MutexUnlock(mx);
}
static int cb_audio(void *ctx, const unsigned char *p, size_t n)
{
    while (n) {
        if (cb_stopped(ctx)) return 1;
        LWP_MutexLock(mx);
        size_t room = (size_t)(RING - rlen), k = n < room ? n : room;
        size_t w = (size_t)((rpos + rlen) % RING), first = k < RING - w ? k : RING - w;
        memcpy(ring + w, p, first); memcpy(ring, p + first, k - first); rlen += (int)k;
        LWP_MutexUnlock(mx);
        p += k; n -= k;
        if (n) usleep(20000);                   /* full: let the player catch up */
    }
    return 0;
}
static void *net_thread(void *arg)
{
    (void)arg;
    while (!quit) {
        int gen = want_gen;
        if (!want_on || gen == have_gen) { usleep(30000); continue; }
        have_gen = gen;
        char url[400], err[120] = "";
        LWP_MutexLock(mx); snprintf(url, sizeof url, "%s", want_url); LWP_MutexUnlock(mx);
        StreamCb cb = { (void *)(size_t)gen, cb_stopped, cb_head, cb_audio, cb_title };
        int r = net_stream(url, &cb, err, sizeof err);
        if (r < 0 && gen == want_gen && want_on) {
            LWP_MutexLock(mx); snprintf(info.error, sizeof info.error, "%s", err); LWP_MutexUnlock(mx);
            net_failed = true;
        }
    }
    return NULL;
}

/* ---- decoder, called from the audio thread ---- */
static size_t ring_pull(void *ctx, unsigned char *out, size_t max)
{
    (void)ctx;
    LWP_MutexLock(mx);
    int k = (int)max < rlen ? (int)max : rlen;
    int first = k < RING - rpos ? k : RING - rpos;
    memcpy(out, ring + rpos, (size_t)first); memcpy(out + first, ring, (size_t)(k - first));
    rpos = (rpos + k) % RING; rlen -= k;
    LWP_MutexUnlock(mx);
    return (size_t)k;
}
static int stream_decode(AudioSrc *s, s16 *out, int max, int *rate)
{
    int n = dec_read(s->ctx, out, max, rate);
    if (n > 0) good_frames++;
    char t[256];
    if (dec_title(s->ctx, t, sizeof t)) {
        LWP_MutexLock(mx); text_clean(t, info.title, sizeof info.title); LWP_MutexUnlock(mx);
    }
    return n;
}
static void stream_close(AudioSrc *s) { dec_close(s->ctx); }

static void player_stop(void) { if (audio_on) { audio_music_stop(); audio_on = 0; } }

static void connect_now(void)
{
    player_stop();
    want_on = false;
    LWP_MutexLock(mx);
    info.state = R_CONNECTING; info.buffered = 0; info.title[0] = 0; info.error[0] = 0; rpos = rlen = 0;
    want_gen++;
    LWP_MutexUnlock(mx);
    net_failed = false; good_frames = 0; want_on = true;
}

void radio_init(void)
{
    LWP_MutexInit(&mx, false);
    ring = malloc(RING);
    th_live = ring && LWP_CreateThread(&th, net_thread, NULL, nstack, sizeof nstack, 70) == 0;
}
void radio_play(const char *url)
{
    LWP_MutexLock(mx); snprintf(want_url, sizeof want_url, "%s", url); info.name[0] = 0; info.bitrate = 0; LWP_MutexUnlock(mx);
    retries = 0; retry_wait = 0;
    if (!th_live) { LWP_MutexLock(mx); info.state = R_FAILED; snprintf(info.error, sizeof info.error, "Could not start the player"); LWP_MutexUnlock(mx); return; }
    connect_now();
}
void radio_stop(void)
{
    want_on = false; player_stop(); ring_reset();
    LWP_MutexLock(mx); info.state = R_IDLE; info.title[0] = 0; LWP_MutexUnlock(mx);
    retry_wait = 0;
}
static void fail_or_retry(const char *why)
{
    player_stop(); want_on = false;
    LWP_MutexLock(mx);
    if (!info.error[0]) snprintf(info.error, sizeof info.error, "%s", why);
    if (retries < RETRIES) { info.state = R_CONNECTING; retry_wait = 120; }
    else info.state = R_FAILED;
    LWP_MutexUnlock(mx);
}
void radio_tick(void)
{
    if (retry_wait > 0) { if (--retry_wait == 0) { retries++; connect_now(); } return; }
    if (!want_on) return;
    LWP_MutexLock(mx); int have = rlen, br = info.bitrate, st = info.state; LWP_MutexUnlock(mx);
    if (!audio_on) {
        /* about three seconds of sound before starting */
        int need = (br > 0 ? br : 128) * 1000 / 8 * 3; if (need < 16 * 1024) need = 16 * 1024; if (need > RING / 2) need = RING / 2;
        LWP_MutexLock(mx); if (st == R_BUFFERING) info.buffered = have >= need ? 100 : have * 100 / need; LWP_MutexUnlock(mx);
        if (have >= need || (net_failed && have > 16 * 1024)) {
            char type[64];
            LWP_MutexLock(mx); memcpy(type, stream_type, sizeof type); LWP_MutexUnlock(mx);
            Dec *d = dec_open(type, ring_pull, NULL);
            if (!d) { retries = RETRIES; fail_or_retry("Out of memory"); return; }
            AudioSrc src = { stream_decode, stream_close, d, -1, NULL };
            audio_music_volume(set_volume);
            if (!audio_music_start(&src)) { audio_music_stop(); dec_close(d); retries = RETRIES; fail_or_retry("Could not start the sound"); return; }
            audio_on = 1;
            LWP_MutexLock(mx); info.state = R_PLAYING; info.error[0] = 0; LWP_MutexUnlock(mx);
        } else if (net_failed) fail_or_retry("The station stopped sending");
    } else {
        if (good_frames > 1000) retries = 0;       /* it has been fine for a while */
        if (audio_done()) fail_or_retry(good_frames ? "The station stopped sending" : "This stream has no sound that can be played");
    }
}
void radio_info(RadioInfo *out) { LWP_MutexLock(mx); *out = info; LWP_MutexUnlock(mx); }
void radio_shutdown(void)
{
    quit = true; want_on = false; player_stop();
    /* a connect in progress can block for a long time, so the thread is not waited for */
    for (int i = 0; i < 100 && th_live; i++) usleep(2000);
}
