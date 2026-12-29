/* The background song, looped while no station is on. */
#ifndef MUSIC_H
#define MUSIC_H
#include <stdbool.h>
void music_want(bool on);          /* starts or stops the song; safe to call every frame */
#endif
