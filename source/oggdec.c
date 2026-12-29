#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ogg/ogg.h>
#include <tremor/ivorbiscodec.h>
#include <opus/opus.h>
#include <libavcodec/avcodec.h>
#include "oggdec.h"

#define PEND 16384                     /* stereo frames one packet can turn into */
enum { NONE, VORBIS, OPUS, FLAC };

struct OggDec {
    ogg_sync_state sync; ogg_stream_state stream; int has_stream, serial;
    int kind, headers, playing;        /* headers: header packets read; playing: sound has started */
    vorbis_info vi; vorbis_comment vc; vorbis_dsp_state vd; vorbis_block vb; int vorbis_ready;
    OpusDecoder *opus; int skip;
    AVCodecContext *flac; AVPacket *packet; AVFrame *frame;
    short pend[PEND * 2]; int pend_pos, pend_len, rate;
    char title[256]; int new_title;
};

static unsigned le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

/* The comment list shared by all three formats: vendor, count, then NAME=value entries. */
static void comments(OggDec *o, const unsigned char *p, long n)
{
    char artist[120] = "", title[120] = "";
    if (n < 8) return;
    unsigned long at = 4 + (unsigned long)le32(p);
    if (at + 4 > (unsigned long)n) return;
    unsigned count = le32(p + at); at += 4;
    for (unsigned i = 0; i < count && at + 4 <= (unsigned long)n; i++) {
        unsigned long len = le32(p + at); at += 4;
        if (len > (unsigned long)n - at) break;
        const char *s = (const char *)p + at;
        if (len > 7 && !strncasecmp(s, "ARTIST=", 7)) snprintf(artist, sizeof artist, "%.*s", (int)(len - 7 > 119 ? 119 : len - 7), s + 7);
        if (len > 6 && !strncasecmp(s, "TITLE=", 6))  snprintf(title, sizeof title, "%.*s", (int)(len - 6 > 119 ? 119 : len - 6), s + 6);
        at += len;
    }
    if (!title[0]) return;
    snprintf(o->title, sizeof o->title, "%s%s%s", artist, artist[0] ? " - " : "", title);
    o->new_title = 1;
}

static void codec_close(OggDec *o)
{
    if (o->vorbis_ready) { vorbis_block_clear(&o->vb); vorbis_dsp_clear(&o->vd); o->vorbis_ready = 0; }
    if (o->kind == VORBIS) { vorbis_comment_clear(&o->vc); vorbis_info_clear(&o->vi); }
    if (o->opus) { opus_decoder_destroy(o->opus); o->opus = NULL; }
    avcodec_free_context(&o->flac);
    o->kind = NONE; o->headers = 0; o->playing = 0; o->skip = 0;
}

OggDec *ogg_new(void)
{
    OggDec *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    ogg_sync_init(&o->sync);
    o->packet = av_packet_alloc(); o->frame = av_frame_alloc();
    if (!o->packet || !o->frame) { ogg_free(o); return NULL; }
    return o;
}

void ogg_free(OggDec *o)
{
    if (!o) return;
    codec_close(o);
    if (o->has_stream) ogg_stream_clear(&o->stream);
    ogg_sync_clear(&o->sync);
    av_packet_free(&o->packet); av_frame_free(&o->frame);
    free(o);
}

int ogg_write(OggDec *o, const unsigned char *p, size_t n)
{
    char *to = ogg_sync_buffer(&o->sync, (long)n);
    if (!to) return -1;
    memcpy(to, p, n);
    return ogg_sync_wrote(&o->sync, (long)n);
}

/* First packet of a stream: see which codec it is. Other kinds of stream (video, say) are left alone. */
static int identify(OggDec *o, ogg_packet *op)
{
    const unsigned char *p = op->packet;
    if (op->bytes >= 30 && !memcmp(p, "\001vorbis", 7)) {
        vorbis_info_init(&o->vi); vorbis_comment_init(&o->vc); o->kind = VORBIS;
        if (vorbis_synthesis_headerin(&o->vi, &o->vc, op)) { codec_close(o); return 0; }
    } else if (op->bytes >= 19 && !memcmp(p, "OpusHead", 8)) {
        int err;
        if (p[18] != 0) return 0;                       /* surround layouts are not supported */
        o->opus = opus_decoder_create(48000, 2, &err);
        if (!o->opus) return 0;
        o->skip = p[10] | p[11] << 8;
        opus_decoder_ctl(o->opus, OPUS_SET_GAIN((int16_t)(p[16] | p[17] << 8)));
        o->kind = OPUS;
    } else if (op->bytes >= 51 && !memcmp(p, "\177FLAC", 5)) {
        const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_FLAC);
        if (!c || !(o->flac = avcodec_alloc_context3(c))) return 0;
        o->flac->extradata = av_mallocz(34 + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!o->flac->extradata) return 0;
        memcpy(o->flac->extradata, p + 17, 34); o->flac->extradata_size = 34;
        if (avcodec_open2(o->flac, c, NULL) < 0) { avcodec_free_context(&o->flac); return 0; }
        o->kind = FLAC;
    } else return 0;
    o->headers = 1;
    return 1;
}

static short clip16(int v) { return (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static int flac_sample(const AVFrame *f, int c, int i)
{
    int ch = f->ch_layout.nb_channels;
    if (c >= ch) c = 0;
    switch (f->format) {
    case AV_SAMPLE_FMT_S16:  return ((const int16_t *)f->data[0])[i * ch + c];
    case AV_SAMPLE_FMT_S16P: return ((const int16_t *)f->extended_data[c])[i];
    case AV_SAMPLE_FMT_S32:  return ((const int32_t *)f->data[0])[i * ch + c] >> 16;
    case AV_SAMPLE_FMT_S32P: return ((const int32_t *)f->extended_data[c])[i] >> 16;
    default: return 0;
    }
}

static void packet_in(OggDec *o, ogg_packet *op)
{
    if (o->kind == VORBIS) {
        if (o->headers < 3) {
            if (vorbis_synthesis_headerin(&o->vi, &o->vc, op)) { codec_close(o); return; }
            if (++o->headers == 2) comments(o, op->packet + 7, op->bytes - 7);
            if (o->headers == 3) {
                if (vorbis_synthesis_init(&o->vd, &o->vi)) { codec_close(o); return; }
                vorbis_block_init(&o->vd, &o->vb); o->vorbis_ready = 1;
            }
            return;
        }
        if (vorbis_synthesis(&o->vb, op) == 0) vorbis_synthesis_blockin(&o->vd, &o->vb);
    } else if (o->kind == OPUS) {
        if (op->bytes >= 8 && !memcmp(op->packet, "OpusTags", 8)) { comments(o, op->packet + 8, op->bytes - 8); return; }
        opus_int16 pcm[5760 * 2];                       /* 120 ms, the longest packet */
        int n = opus_decode(o->opus, op->packet, (opus_int32)op->bytes, pcm, 5760, 0);
        if (n <= 0) return;
        int from = o->skip < n ? o->skip : n; o->skip -= from;
        memcpy(o->pend, pcm + from * 2, (size_t)(n - from) * 4);
        o->pend_pos = 0; o->pend_len = n - from; o->rate = 48000;
    } else if (o->kind == FLAC) {
        if (op->bytes < 4) return;
        if (op->packet[0] != 0xFF) {                    /* metadata block */
            if ((op->packet[0] & 0x7F) == 4) comments(o, op->packet + 4, op->bytes - 4);
            return;
        }
        if (av_new_packet(o->packet, (int)op->bytes)) return;
        memcpy(o->packet->data, op->packet, (size_t)op->bytes);
        int sent = avcodec_send_packet(o->flac, o->packet);
        av_packet_unref(o->packet);
        if (sent || avcodec_receive_frame(o->flac, o->frame)) return;
        int n = o->frame->nb_samples > PEND ? PEND : o->frame->nb_samples;
        for (int i = 0; i < n; i++) {
            o->pend[2 * i]     = (short)flac_sample(o->frame, 0, i);
            o->pend[2 * i + 1] = (short)flac_sample(o->frame, 1, i);
        }
        o->pend_pos = 0; o->pend_len = n; o->rate = o->frame->sample_rate;
    }
}

/* Sound that has been decoded and not yet handed out. */
static int take(OggDec *o, short *out, int max)
{
    if (o->vorbis_ready) {
        ogg_int32_t **pcm; int n = vorbis_synthesis_pcmout(&o->vd, &pcm);
        if (n <= 0) return 0;
        if (n > max) n = max;
        int right = o->vi.channels > 1;
        for (int i = 0; i < n; i++) {
            out[2 * i] = clip16(pcm[0][i] >> 9);        /* Tremor's fixed point to 16 bits */
            out[2 * i + 1] = clip16(pcm[right][i] >> 9);
        }
        vorbis_synthesis_read(&o->vd, n);
        o->rate = (int)o->vi.rate;
        return n;
    }
    int n = o->pend_len - o->pend_pos;
    if (n > max) n = max;
    if (n <= 0) return 0;
    memcpy(out, o->pend + o->pend_pos * 2, (size_t)n * 4);
    o->pend_pos += n;
    return n;
}

int ogg_read(OggDec *o, short *out, int max, int *rate)
{
    for (;;) {
        int n = take(o, out, max);
        if (n > 0) { o->playing = 1; *rate = o->rate; return n; }
        ogg_packet op;
        if (o->has_stream) {
            int r = ogg_stream_packetout(&o->stream, &op);
            if (r == 1) { packet_in(o, &op); continue; }
            if (r < 0) continue;                        /* a gap in the data */
        }
        ogg_page page;
        int r = ogg_sync_pageout(&o->sync, &page);
        if (r == 0) return 0;
        if (r < 0) continue;
        int serial = ogg_page_serialno(&page);
        if (ogg_page_bos(&page)) {
            /* Stations start a new logical stream for every song. */
            if (o->playing) codec_close(o);
            if (o->kind != NONE) continue;              /* a second stream beside the one in use */
            if (o->has_stream) ogg_stream_clear(&o->stream);
            if (ogg_stream_init(&o->stream, serial)) { o->has_stream = 0; return -1; }
            o->has_stream = 1; o->serial = serial;
            ogg_stream_pagein(&o->stream, &page);
            if (ogg_stream_packetout(&o->stream, &op) == 1) identify(o, &op);
        } else if (o->has_stream && serial == o->serial && o->kind != NONE) {
            ogg_stream_pagein(&o->stream, &page);
        }
    }
}

int ogg_title(OggDec *o, char *out, size_t n)
{
    if (!o->new_title) return 0;
    o->new_title = 0;
    snprintf(out, n, "%s", o->title);
    return 1;
}
