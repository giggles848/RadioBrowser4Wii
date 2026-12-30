/* The Radio Browser community database (https://www.radio-browser.info): addresses and JSON. */
#ifndef API_H
#define API_H
#include <stddef.h>
#include <stdbool.h>

#define MAX_STATIONS 100
#define MAX_COUNTRIES 260

typedef struct {
    char uuid[40];             /* empty for a link the user added */
    char name[72];             /* Latin-1, ready to draw */
    char url[400];
    char country[4];           /* two letter code */
    char region[40];
    char tags[80];
    char icon[256];            /* address of the station's logo, empty if it has none */
    int  bitrate, clicks, votes;
} Station;

typedef struct { char name[48]; char code[4]; int count; } Country;

enum { Q_POPULAR, Q_VOTED, Q_NAME, Q_TAG, Q_REGION, Q_COUNTRY };

/* Only MP3 stations that passed the last online check are asked for. */
void api_search_url(const char *server, int kind, const char *arg, char *out, size_t n);
int  api_parse_stations(const char *json, Station *out, int max);     /* count, or -1 if it is not a list */
int  api_parse_saved(const char *json, Station *out, int max);        /* the app's own favorites and links files */
int  api_parse_countries(const char *json, Country *out, int max);
int  api_parse_servers(const char *json, char out[][64], int max);
#endif
