#ifndef NET_H
#define NET_H
#include <gccore.h>
#include <stddef.h>
#include "demux.h"

typedef void (*net_progress_fn)(size_t got, double total);   /* total < 0 = unknown */

/* 0 on success. Starts the Wii network, loads the CA list, checks the clock. */
int  net_setup(char *err, size_t errlen);
/* GET url (http or https, follows redirects). Body is returned in *out (malloc'd, NUL-terminated). Returns 0 on success. */
int  http_get(const char *url, size_t max_bytes, u8 **out, size_t *outlen, net_progress_fn prog, char *err, size_t errlen);
typedef struct {
    const char *method, *url, *auth, *extra_hdrs, *ctype;   /* auth is the full header value, e.g. "LOW access:secret"; sent only to the first host */
    const u8 *body; size_t body_len; const char *body_path;  /* a memory body or a file on the SD card */
    size_t max_bytes; const char *save_path;                 /* answer to memory (max_bytes) or straight to a file */
    net_progress_fn prog; u8 **out; size_t *outlen;
    bool quick;                  /* for extras such as logos: one try, and give up after a few seconds */
    bool keep_error_body; int status; char *err; size_t errlen;
} HttpReq;
int http_do(HttpReq *q);
int http_save(const char *url, const char *path, net_progress_fn prog, char *err, size_t errlen);
void url_encode(const char *in, char *out, size_t outlen);
int  net_ca_count(void);
extern char diag[160];
extern volatile int net_cancel;   /* set to 1 to stop a transfer in progress */
void net_entropy_feed(u64 v);
void net_locks_init(void);       /* call once before any thread uses the network */
typedef struct {
    void *ctx;
    bool (*stopped)(void *ctx);
    void (*head)(void *ctx, const StreamHead *h);
    int  (*audio)(void *ctx, const unsigned char *p, size_t n);
    void (*title)(void *ctx, const char *title);
} StreamCb;
/* Plays out a live stream through the callbacks until it is stopped (returns 0) or fails (-1, reason in err). */
int  net_stream(const char *url, const StreamCb *cb, char *err, size_t errlen);
#endif
