/* Ogg streams: Vorbis, Opus and FLAC, fed a piece at a time. Plain C with no console code. */
#ifndef OGGDEC_H
#define OGGDEC_H
#include <stddef.h>

typedef struct OggDec OggDec;

OggDec *ogg_new(void);
void ogg_free(OggDec *o);
int  ogg_write(OggDec *o, const unsigned char *p, size_t n);        /* 0 on success */
/* Stereo frames written, 0 when more data is needed, -1 on an error. */
int  ogg_read(OggDec *o, short *out, int max, int *rate);
/* The song line from the newest comment header. Returns 1 once for each new one. */
int  ogg_title(OggDec *o, char *out, size_t n);
#endif
