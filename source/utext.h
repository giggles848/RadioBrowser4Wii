/* Text in any writing system. UTF-8 goes in, a list of positioned FreeType glyphs comes out.
   Characters the app's own fonts lack come from the Noto fonts in the fonts folder on the SD card.
   FriBidi puts right-to-left text in order and HarfBuzz joins and stacks letters. */
#ifndef UTEXT_H
#define UTEXT_H
#include <stdbool.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#define UTEXT_MAX 256                      /* characters in one line; the rest is left off */
typedef struct { FT_Face face; unsigned glyph; short x, y; } UGlyph;

void utext_init(FT_Library lib, const char *folder);
unsigned utext_next(const char **s);       /* the next character, moving *s past it */
int utext_put(char *out, unsigned c);      /* writes one character as UTF-8, returns the bytes used */
size_t utext_cut(const char *s, size_t n); /* n, moved back so that it does not split a character */
/* Lays out s with the primary face at this pixel size. Returns the number of glyphs, sets the width.
   It leaves the faces it used set to that size. */
int utext_layout(FT_Face primary, int size, const char *s, UGlyph *out, int max, int *width);
#endif
