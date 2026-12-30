/* Settings, favorites and added links, all under apps/radiobrowser4wii on the SD card. */
#ifndef STORE_H
#define STORE_H
#include <stdbool.h>
#include "api.h"

#define APP_VERSION "0.1"        /* also in app/meta.xml */
#ifndef SD_ROOT
#define SD_ROOT "sd:/"
#endif
#define ROOT SD_ROOT "apps/radiobrowser4wii"

#define MAX_SAVED 100

bool store_init(void);                 /* mounts the SD card; false if there is none */
bool store_ok(void);
void settings_save(void);
extern int set_clicks, set_rumble, set_padx, set_pady, set_volume, set_music, set_clock24;

extern Station favs[MAX_SAVED], links[MAX_SAVED];
extern int nfavs, nlinks;
int  fav_find(const Station *s);       /* index, or -1 */
bool fav_toggle(const Station *s);     /* true if it is a favorite afterwards */
bool link_add(const char *url);        /* false if it is not a web address or the list is full */
void link_remove(int i);
void link_rename(const char *url, const char *name);   /* gives a new link the name the station sends */
#endif
