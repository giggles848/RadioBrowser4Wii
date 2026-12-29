# RadioBrowser4Wii

Internet radio for the Wii, using stations from [Radio Browser](https://www.radio-browser.info). Not made by the Radio Browser project.

![Popular stations](screenshots/1-popular.png)
![Search results](screenshots/2-search.png)
![Genres](screenshots/3-genres.png)
![Countries](screenshots/4-countries.png)
![Keyboard](screenshots/5-keyboard.png)

## Features

- Popular and top voted stations, genres, countries and search.
- Favorites and your own stream links.
- Shows the song title when the station sends one.
- Menu music, which you can turn off.
- Wii Remote or USB keyboard.

## Using it

1. Copy `apps/radiobrowser4wii` from `RadioBrowser4Wii.zip` into `apps` on your SD card.
2. Start it from the Homebrew Channel with the Wii connected to the internet.

## Building

Needs devkitPPC, libogc, GRRLIB and the libraries in `LIBS` in the Makefile.

```
python3 tools/embed.py   # after changing anything in data/
make
```

The FFmpeg libraries are built with `libs/ffmpeg/build.sh` and `libs/ffmpeg/tx_trim.patch`.

## Music

"Electrodoodle" by Kevin MacLeod (incompetech.com), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).

## AI disclosure

Most of the app's code was written with the help of Claude, an AI assistant. Some of the documentation and on-screen text was also drafted with AI help.
