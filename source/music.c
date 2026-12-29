#include <string.h>
#include <gccore.h>
#include "assets.h"
#include "audio.h"
#include "dec.h"
#include "music.h"
#include "store.h"

static size_t pos; static bool playing;

/* Going back to the start makes the decoder see a new Ogg stream, which loops the song. */
static size_t pull(void *ctx, unsigned char *out, size_t max)
{
    (void)ctx;
    size_t k = music_ogg_size - pos; if (k > max) k = max;
    memcpy(out, music_ogg + pos, k);
    pos += k; if (pos == music_ogg_size) pos = 0;
    return k;
}
static int decode(AudioSrc *s, s16 *out, int max, int *rate) { return dec_read(s->ctx, out, max, rate); }
static void shut(AudioSrc *s) { dec_close(s->ctx); }

void music_want(bool on)
{
    if (on == playing) return;
    if (!on) { audio_music_stop(); playing = false; return; }
    pos = 0;
    Dec *d = dec_open("application/ogg", pull, NULL);
    if (!d) return;
    AudioSrc src = { decode, shut, d, -1, NULL };
    audio_music_volume(set_volume);
    if (!audio_music_start(&src)) { audio_music_stop(); dec_close(d); return; }
    playing = true;
}
