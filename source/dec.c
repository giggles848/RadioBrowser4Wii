#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include "dec.h"
#include "oggdec.h"

#define IN_SIZE 8192
#define GIVE_UP (512 * 1024)          /* this many bytes without any sound means it is not audio */

struct Dec {
    DecPull pull; void *ctx;
    enum AVCodecID id;                /* AV_CODEC_ID_NONE until it is known */
    OggDec *ogg;                      /* used in place of the fields below for Ogg */
    AVCodecParserContext *parser; AVCodecContext *codec; AVPacket *packet; AVFrame *frame;
    unsigned char in[IN_SIZE + AV_INPUT_BUFFER_PADDING_SIZE]; int pos, len;
    int out_pos;                      /* samples of the current frame already handed out */
    size_t silent;                    /* bytes read since the last sound */
};

/* Length of the AAC (ADTS) frame that starts here, or 0 if this is not one. */
static int adts_length(const unsigned char *p)
{
    if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return 0;
    int n = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
    return n >= 7 ? n : 0;
}

/* Two AAC frames in a row mean AAC. MP3 headers can never pass that test. */
static enum AVCodecID guess(const unsigned char *p, int n)
{
    if (n >= 4 && !memcmp(p, "OggS", 4)) return AV_CODEC_ID_VORBIS;
    for (int i = 0; i + 7 < n; i++) {
        int k = adts_length(p + i);
        if (k && i + k + 7 < n && adts_length(p + i + k)) return AV_CODEC_ID_AAC;
    }
    return AV_CODEC_ID_MP3;
}

static int setup(Dec *d)
{
    if (d->id == AV_CODEC_ID_VORBIS) return (d->ogg = ogg_new()) ? 0 : -1;    /* stands for any Ogg stream */
    const AVCodec *c = avcodec_find_decoder(d->id);
    if (!c) return -1;
    d->parser = av_parser_init(d->id);
    d->codec = avcodec_alloc_context3(c);
    d->packet = av_packet_alloc(); d->frame = av_frame_alloc();
    if (!d->parser || !d->codec || !d->packet || !d->frame) return -1;
    return avcodec_open2(d->codec, c, NULL) < 0 ? -1 : 0;
}

Dec *dec_open(const char *type, DecPull pull, void *ctx)
{
    av_log_set_level(AV_LOG_QUIET);
    Dec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->pull = pull; d->ctx = ctx;
    if (strstr(type, "ogg") || strstr(type, "opus")) d->id = AV_CODEC_ID_VORBIS;
    else if (strstr(type, "aac")) d->id = AV_CODEC_ID_AAC;
    else if (strstr(type, "mpeg") || strstr(type, "mp3")) d->id = AV_CODEC_ID_MP3;
    else d->id = AV_CODEC_ID_NONE;
    if (d->id != AV_CODEC_ID_NONE && setup(d)) { dec_close(d); return NULL; }
    return d;
}

void dec_close(Dec *d)
{
    if (!d) return;
    ogg_free(d->ogg);
    if (d->parser) av_parser_close(d->parser);
    avcodec_free_context(&d->codec);
    av_packet_free(&d->packet);
    av_frame_free(&d->frame);
    free(d);
}

static short clip(float v)
{
    v *= 32768.0f;
    return (short)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
}

static short sample(const AVFrame *f, int channel, int i)
{
    int ch = f->ch_layout.nb_channels;
    if (channel >= ch) channel = 0;
    switch (f->format) {
    case AV_SAMPLE_FMT_FLTP: return clip(((const float *)f->extended_data[channel])[i]);
    case AV_SAMPLE_FMT_FLT:  return clip(((const float *)f->data[0])[i * ch + channel]);
    case AV_SAMPLE_FMT_S16P: return ((const int16_t *)f->extended_data[channel])[i];
    case AV_SAMPLE_FMT_S16:  return ((const int16_t *)f->data[0])[i * ch + channel];
    default: return 0;
    }
}

static int hand_out(Dec *d, short *out, int max, int *rate)
{
    int n = d->frame->nb_samples - d->out_pos;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        out[2 * i]     = sample(d->frame, 0, d->out_pos + i);
        out[2 * i + 1] = sample(d->frame, 1, d->out_pos + i);
    }
    d->out_pos += n;
    *rate = d->frame->sample_rate;
    return n;
}

static int read_ogg(Dec *d, short *out, int max, int *rate)
{
    for (int rounds = 0; rounds < 256; rounds++) {
        int n = ogg_read(d->ogg, out, max, rate);
        if (n < 0 || d->silent > GIVE_UP) return -1;
        if (n > 0) { d->silent = 0; return n; }
        size_t got = d->pull(d->ctx, d->in, IN_SIZE);
        if (!got) return -2;
        d->silent += got;
        if (ogg_write(d->ogg, d->in, got)) return -1;
    }
    return -2;
}

int dec_title(Dec *d, char *out, size_t n) { return d->ogg ? ogg_title(d->ogg, out, n) : 0; }

int dec_read(Dec *d, short *out, int max, int *rate)
{
    if (max <= 0) return -2;
    if (d->ogg) return read_ogg(d, out, max, rate);
    if (d->codec && d->out_pos < d->frame->nb_samples) return hand_out(d, out, max, rate);
    for (int rounds = 0; rounds < 256; rounds++) {
        if (d->silent > GIVE_UP) return -1;
        if (d->codec && avcodec_receive_frame(d->codec, d->frame) == 0) {
            d->out_pos = 0;
            if (d->frame->nb_samples <= 0) continue;
            d->silent = 0;
            return hand_out(d, out, max, rate);
        }
        /* before the codec is known, collect enough to tell */
        if (d->pos == d->len || !d->codec) {
            if (d->codec) d->pos = d->len = 0;
            size_t got = d->pull(d->ctx, d->in + d->len, (size_t)(IN_SIZE - d->len));
            d->len += (int)got;
            memset(d->in + d->len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            if (!d->codec) {
                if (d->len < IN_SIZE) return -2;
                d->id = guess(d->in, d->len);
                if (setup(d)) return -1;
                if (d->ogg) return ogg_write(d->ogg, d->in, (size_t)d->len) ? -1 : read_ogg(d, out, max, rate);
            } else if (!got) return -2;
        }
        unsigned char *data = NULL; int size = 0;
        int used = av_parser_parse2(d->parser, d->codec, &data, &size, d->in + d->pos, d->len - d->pos,
                                    AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (used < 0) return -1;
        d->pos += used; d->silent += (size_t)used;
        if (size <= 0) continue;
        d->packet->data = data; d->packet->size = size;
        avcodec_send_packet(d->codec, d->packet);          /* a damaged frame is skipped */
    }
    return -2;
}
