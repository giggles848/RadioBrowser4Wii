/* The pictures come from addresses anyone can add to the station database, so every size and offset is checked
   before it is used. PNG and JPEG are read by libpng and libjpeg. ICO is a small box around either a PNG or a
   bitmap, and is unpacked here. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <setjmp.h>
#include <png.h>
#include <jpeglib.h>
#include "icon.h"

#define MAX_SIDE 1024             /* anything larger is refused rather than unpacked into memory */

typedef struct { int w, h; unsigned char *px; } Pic;      /* px is R G B A */

static bool read_png(const unsigned char *d, size_t n, Pic *p)
{
    png_image im; memset(&im, 0, sizeof im); im.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&im, d, n)) return false;
    if (im.width < 1 || im.height < 1 || im.width > MAX_SIDE || im.height > MAX_SIDE) { png_image_free(&im); return false; }
    im.format = PNG_FORMAT_RGBA;
    p->w = (int)im.width; p->h = (int)im.height; p->px = malloc(PNG_IMAGE_SIZE(im));
    if (!p->px || !png_image_finish_read(&im, NULL, p->px, 0, NULL)) { png_image_free(&im); free(p->px); p->px = NULL; return false; }
    return true;
}

typedef struct { struct jpeg_error_mgr base; jmp_buf back; } JpegErr;
static void jpeg_fail(j_common_ptr c) { longjmp(((JpegErr *)c->err)->back, 1); }   /* the default would end the app */
static void jpeg_quiet(j_common_ptr c) { (void)c; }

static bool read_jpeg(const unsigned char *d, size_t n, Pic *p)
{
    struct jpeg_decompress_struct c; JpegErr e;
    unsigned char *volatile px = NULL; unsigned char *volatile row = NULL;
    c.err = jpeg_std_error(&e.base); e.base.error_exit = jpeg_fail; e.base.output_message = jpeg_quiet;
    if (setjmp(e.back)) { jpeg_destroy_decompress(&c); free(px); free(row); return false; }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, (unsigned char *)d, n);
    jpeg_read_header(&c, TRUE);
    if (c.image_width > 4 * MAX_SIDE || c.image_height > 4 * MAX_SIDE) longjmp(e.back, 1);
    if (c.progressive_mode && (c.image_width > MAX_SIDE || c.image_height > MAX_SIDE)) longjmp(e.back, 1);   /* these are held whole in memory */
    c.out_color_space = JCS_RGB;
    c.scale_num = 1; c.scale_denom = 1;
    while (c.scale_denom < 8 && (c.image_width / c.scale_denom > 2 * ICON_SIDE || c.image_height / c.scale_denom > 2 * ICON_SIDE)) c.scale_denom *= 2;
    jpeg_start_decompress(&c);
    int w = (int)c.output_width, h = (int)c.output_height;
    if (w < 1 || h < 1 || w > MAX_SIDE || h > MAX_SIDE || c.output_components != 3) longjmp(e.back, 1);
    px = malloc((size_t)w * h * 4); row = malloc((size_t)w * 3);
    if (!px || !row) longjmp(e.back, 1);
    while (c.output_scanline < c.output_height) {
        int y = (int)c.output_scanline; unsigned char *r = row;
        jpeg_read_scanlines(&c, &r, 1);
        for (int x = 0; x < w; x++) { memcpy(px + (size_t)(y * w + x) * 4, r + x * 3, 3); px[(size_t)(y * w + x) * 4 + 3] = 255; }
    }
    jpeg_finish_decompress(&c); jpeg_destroy_decompress(&c); free(row);
    p->w = w; p->h = h; p->px = px;
    return true;
}

static uint32_t le16(const unsigned char *d) { return d[0] | d[1] << 8; }
static uint32_t le32(const unsigned char *d) { return le16(d) | le16(d + 2) << 16; }

/* The bitmap form inside an ICO: a 40 byte header, an optional palette, the rows from the bottom up, then a
   one bit mask that marks the see-through pixels. */
static bool read_dib(const unsigned char *d, size_t n, Pic *p)
{
    if (n < 40 || le32(d) != 40 || le32(d + 16) != 0) return false;
    uint32_t w = le32(d + 4), h = le32(d + 8) / 2, bpp = le16(d + 14), used = le32(d + 32);
    if (w < 1 || h < 1 || w > 256 || h > 256 || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32)) return false;
    uint32_t colors = bpp <= 8 ? (used && used <= (1u << bpp) ? used : 1u << bpp) : 0;
    size_t row = (size_t)(w * bpp + 31) / 32 * 4, mrow = (size_t)(w + 31) / 32 * 4, start = 40 + colors * 4;
    if (start + row * h > n) return false;
    const unsigned char *pal = d + 40, *bits = d + start, *mask = start + row * h + mrow * h <= n ? bits + row * h : NULL;
    bool has_alpha = false;
    if (bpp == 32) for (size_t i = 3; i < row * h; i += 4) if (bits[i]) { has_alpha = true; break; }
    p->w = (int)w; p->h = (int)h; p->px = malloc((size_t)w * h * 4);
    if (!p->px) return false;
    for (uint32_t y = 0; y < h; y++) {
        const unsigned char *s = bits + row * (h - 1 - y);
        for (uint32_t x = 0; x < w; x++) {
            unsigned char *o = p->px + (size_t)(y * w + x) * 4; const unsigned char *c;
            if (bpp >= 24) c = s + x * (bpp / 8);
            else {
                uint32_t i = (s[x * bpp / 8] >> (8 - bpp - x * bpp % 8)) & ((1u << bpp) - 1);
                c = pal + (i < colors ? i : 0) * 4;
            }
            o[0] = c[2]; o[1] = c[1]; o[2] = c[0];                 /* stored blue first */
            if (has_alpha) o[3] = c[3];
            else o[3] = mask && (mask[mrow * (h - 1 - y) + x / 8] >> (7 - x % 8) & 1) ? 0 : 255;
        }
    }
    return true;
}

static bool read_any(const unsigned char *d, size_t n, Pic *p, bool in_ico);

static bool read_ico(const unsigned char *d, size_t n, Pic *p)
{
    uint32_t count = le16(d + 4), best = 0, at = 0, size = 0;
    for (uint32_t i = 0; i < count && 6 + (size_t)(i + 1) * 16 <= n; i++) {
        const unsigned char *e = d + 6 + i * 16;
        uint32_t w = e[0] ? e[0] : 256, score = w * 64 + le16(e + 6);          /* widest first, then most colors */
        uint32_t len = le32(e + 8), off = le32(e + 12);
        if (score > best && off < n && len <= n - off) { best = score; at = off; size = len; }
    }
    return size && read_any(d + at, size, p, true);
}

static bool read_any(const unsigned char *d, size_t n, Pic *p, bool in_ico)
{
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return read_png(d, n, p);
    if (in_ico) return read_dib(d, n, p);
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return read_jpeg(d, n, p);
    if (n >= 6 && !d[0] && !d[1] && d[2] == 1 && !d[3]) return read_ico(d, n, p);
    return false;
}

bool icon_decode(const unsigned char *data, size_t len, unsigned char *out)
{
    Pic p = { 0, 0, NULL };
    if (!data || !read_any(data, len, &p, false)) return false;
    int longest = p.w > p.h ? p.w : p.h;
    if (longest < 32) { free(p.px); return false; }               /* blown up to tile size it would be a blur */
    int dw = p.w * ICON_SIDE / longest, dh = p.h * ICON_SIDE / longest;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = (ICON_SIDE - dw) / 2, oy = (ICON_SIDE - dh) / 2;
    memset(out, 0, ICON_SIDE * ICON_SIDE * 4);
    /* Each new pixel is the average of the source area it covers, taken at 4 x 4 points with a smooth blend
       between neighbors, so it works for shrinking and for enlarging. Colors are weighted by how solid they are. */
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            float r = 0, g = 0, b = 0, a = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    float sx = (x + (i + 0.5f) / 4) * p.w / dw - 0.5f, sy = (y + (j + 0.5f) / 4) * p.h / dh - 0.5f;
                    if (sx < 0) sx = 0;
                    if (sy < 0) sy = 0;
                    int x0 = (int)sx, y0 = (int)sy, x1 = x0 + 1 < p.w ? x0 + 1 : x0, y1 = y0 + 1 < p.h ? y0 + 1 : y0;
                    float fx = sx - x0, fy = sy - y0;
                    const int at[4] = { y0 * p.w + x0, y0 * p.w + x1, y1 * p.w + x0, y1 * p.w + x1 };
                    const float part[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
                    for (int k = 0; k < 4; k++) {
                        const unsigned char *s = p.px + (size_t)at[k] * 4; float w = part[k] * s[3];
                        r += s[0] * w; g += s[1] * w; b += s[2] * w; a += w;
                    }
                }
            unsigned char *o = out + ((y + oy) * ICON_SIDE + x + ox) * 4;
            if (a > 0) { o[0] = (unsigned char)(r / a + 0.5f); o[1] = (unsigned char)(g / a + 0.5f); o[2] = (unsigned char)(b / a + 0.5f); o[3] = (unsigned char)(a / 16 + 0.5f); }
        }
    free(p.px);
    return true;
}
