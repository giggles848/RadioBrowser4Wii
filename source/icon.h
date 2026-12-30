/* Station logos: turns a downloaded PNG, JPEG or ICO picture into a small square. */
#ifndef ICON_H
#define ICON_H
#include <stdbool.h>
#include <stddef.h>

#define ICON_SIDE 104             /* a multiple of 4, as GX textures need */

/* Fills out (ICON_SIDE * ICON_SIDE pixels, R G B A bytes) with the picture, centered and with its shape kept.
   False if it is a kind of file that is not read here, is damaged, or is too small to look good. */
bool icon_decode(const unsigned char *data, size_t len, unsigned char *out);
#endif
