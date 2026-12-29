/* HLS: a station sends a playlist that lists short audio files, and new files are added to the end as time goes on.
   This reads the playlist and gets plain AAC or MP3 out of each file. No console code, so it can be tried on a computer. */
#ifndef HLS_H
#define HLS_H
#include <stddef.h>
#include <stdbool.h>

#define HLS_URL 600
#define HLS_SEGMENTS 24                 /* only the newest ones are kept, which is all a live player needs */

typedef struct { char url[HLS_URL]; char title[128]; } HlsSegment;
typedef struct {
    bool master;                        /* a list of other playlists, one per quality */
    char variant[HLS_URL]; int kbps;    /* master only: the first one listed */
    bool locked;                        /* encrypted, or a file type that can't be played */
    bool ended;
    long long first;                    /* number of seg[0]; numbers go up by one for each new file */
    int target;                         /* longest file, in seconds */
    int count;
    HlsSegment seg[HLS_SEGMENTS];
} HlsList;

/* text is the playlist and base is the address it came from. Returns 0, or -1 if it is not an HLS playlist. */
int hls_parse(const char *text, const char *base, HlsList *out);

/* Turns a downloaded file into plain audio, in place. Returns the new length (0 if there is no audio in it)
   and sets *type to "audio/aac" or "audio/mpeg". */
size_t hls_audio(unsigned char *p, size_t n, const char **type);
#endif
