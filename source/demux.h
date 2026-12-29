/* Byte-level parsing for internet radio streams. Plain C with no console code. */
#ifndef DEMUX_H
#define DEMUX_H
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    int status;                /* 200, 302, ... */
    int metaint;               /* audio bytes between title blocks, 0 = none */
    int bitrate;               /* kbit/s, 0 = not given */
    bool chunked;
    char type[64];             /* Content-Type in lower case, without parameters */
    char name[96];             /* icy-name */
    char location[512];
} StreamHead;

/* Reads a reply header (HTTP or the old "ICY 200 OK" form). Returns 0 on success. */
int  head_parse(const char *hdr, StreamHead *h);

typedef struct {
    /* chunked transfer coding */
    bool chunked; int cstate; long cleft; char cline[20]; int clen; bool ended;
    /* title blocks mixed into the audio */
    int metaint, audio_left, meta_left, meta_len; char meta[16 * 255 + 1];
    void *ctx;
    int  (*audio)(void *ctx, const unsigned char *p, size_t n);     /* nonzero stops the stream */
    void (*title)(void *ctx, const char *title);
} Demux;

void demux_init(Demux *d, bool chunked, int metaint);
/* Feeds raw bytes from the socket. Returns 0 to go on, 1 at the end of a chunked reply, -1 on bad data or stop. */
int  demux_feed(Demux *d, const unsigned char *p, size_t n);

/* UTF-8 to the single byte Latin-1 set the font code draws. Text that is not valid UTF-8 is taken as
   Latin-1 already. Control characters become spaces and unsupported letters become '?'. */
void text_latin(const char *in, char *out, size_t outlen);

/* First web address in an .m3u or .pls playlist. Returns false if there is none. */
bool playlist_first(const char *body, char *out, size_t outlen);
#endif
