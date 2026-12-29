/* Plays one live AAC, MP3 or Ogg stream: a network thread fills a ring buffer and the audio thread decodes from it. */
#ifndef RADIO_H
#define RADIO_H
#include <stdbool.h>
#include <stddef.h>

enum { R_IDLE, R_CONNECTING, R_BUFFERING, R_PLAYING, R_FAILED };
typedef struct {
    int state;
    int buffered;                   /* 0 to 100 while buffering */
    int bitrate;
    char name[96];                  /* what the station calls itself, Latin-1 */
    char title[128];                /* the song line it sends, Latin-1 */
    char error[120];
} RadioInfo;

void radio_init(void);
void radio_play(const char *url);
void radio_stop(void);
void radio_tick(void);              /* once a frame */
void radio_info(RadioInfo *out);
void radio_shutdown(void);
#endif
