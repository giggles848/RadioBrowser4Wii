/* Decoding for live streams: AAC and MP3 with FFmpeg, Ogg through oggdec.c. Plain C with no console code. */
#ifndef DEC_H
#define DEC_H
#include <stddef.h>

typedef struct Dec Dec;

/* Gives up to max new stream bytes, or 0 if none have arrived yet. */
typedef size_t (*DecPull)(void *ctx, unsigned char *out, size_t max);

/* type is the stream's Content-Type; "" or an unknown one is worked out from the data. */
Dec *dec_open(const char *type, DecPull pull, void *ctx);
/* Writes up to max stereo frames. Returns the number written, -2 to be called again when more has
   arrived, or -1 if the data is not sound that can be played. */
int  dec_read(Dec *d, short *out, int max, int *rate);
/* The song line carried inside an Ogg stream. Returns 1 once for each new one. */
int  dec_title(Dec *d, char *out, size_t n);
void dec_close(Dec *d);
#endif
