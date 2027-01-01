<p align="center"><img src="logo.png" alt="RadioBrowser4Wii" width="512"></p>

Internet radio for the Wii, using stations from [Radio Browser](https://www.radio-browser.info). Not made by the Radio Browser project.

## Features

- Popular and top voted stations, genres, countries and search.
- Favorites.
- Shows the station logo when there is one.
- Playing a station from the list counts as a listen on Radio Browser.
- Shows the song title when the station sends one.
- Menu music, which you can turn off.
- Screensaver for tube TVs: a rainbow visualizer or floating notes that move with the music.
- Wii Remote, Classic Controller, Wii U Pro Controller, GameCube controller or USB keyboard.

## Using it

1. Copy `apps/radiobrowser4wii` from `RadioBrowser4Wii.zip` into `apps` on your SD card.
2. Start it from the Homebrew Channel with the Wii connected to the internet.

## Controllers

| | Classic and Pro | GameCube |
| --- | --- | --- |
| Move the pointer | Left stick or D-pad | Control Stick or D-pad |
| Select, back | A, B | A, B |
| Wii Remote 1, 2 | X, Y | X, Y |
| Wii Remote -, + | L and R, or - and + | L and R |
| Wii Remote Up, Down | D-pad or right stick | D-pad or C Stick |
| Menu | HOME | START |

To pair a Wii U Pro Controller, press SYNC on the console, then SYNC on the controller.

## Building

Needs devkitPPC, libogc, GRRLIB and the libraries in `LIBS` in the Makefile.

```
python3 tools/embed.py   # after changing anything in data/
python3 tools/fonts.py   # fills fonts/, needs fontTools and the Noto font packages
make
```

The fonts folder goes next to boot.dol on the SD card. Without it, names in other writing systems show as "?".

The FFmpeg libraries are built with `libs/ffmpeg/build.sh` and `libs/ffmpeg/tx_trim.patch`.

## Music

"Vibing Over Venus" by Kevin MacLeod (incompetech.com), licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Converted to Ogg Vorbis and made louder.

## AI disclosure

Most of the app's code was written with the help of Claude, an AI assistant. Some of the documentation and on-screen text was also drafted with AI help.
