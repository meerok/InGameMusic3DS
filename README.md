# InGameMusic3DS by Meer

**Listen to your own MP3s while you play any 3DS game.**

A small Luma3DS game plugin (.3gx). It plays the MP3 files on your SD card in the background, on top of the game's own sound, and you control it with hotkeys without leaving the game.

[![Build](https://github.com/meerok/InGameMusic3DS/actions/workflows/build.yml/badge.svg)](https://github.com/meerok/InGameMusic3DS/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/meerok/InGameMusic3DS?label=download)](https://github.com/meerok/InGameMusic3DS/releases/latest)

## Install

You need **Luma3DS** with its plugin loader.

1. Download `InGameMusic3DS.3gx` from the [latest release](https://github.com/meerok/InGameMusic3DS/releases/latest).
2. Copy it to your SD card as `/luma/plugins/default.3gx`. That makes it load in every game.
   - To use it in one game only, put it in `/luma/plugins/<TitleID>/` instead (for example `/luma/plugins/0004000000055D00/`).
   - A game that has its own plugin in its TitleID folder loads that plugin instead of `default.3gx`.
3. Open the Rosalina menu (**L + D-Pad Down + SELECT**) and turn on **Plugin loader**.
4. Start a game. The screen flashes blue when the plugin loads.

## Adding music

Copy `.mp3` files **anywhere** on your SD card (for example `/Music/`). The first time a game starts, the plugin looks for them and shows how many it found.

If you use the [3DStify](https://github.com/meerok/Meer-3DStify) app, the plugin reuses its song list, with proper titles and artists, and skips the scan.

## Controls

Hold **L + R** in game and press:

| Button | Action |
|---|---|
| D-Pad Down | Play / pause |
| D-Pad Right | Next song |
| D-Pad Left | Previous song (or back to the start of the song) |
| D-Pad Up | Show what's playing |
| X / Y | Music volume up / down |

Press **SELECT** to open the plugin menu. From there you can pick a song from a list, turn shuffle on or off, set the volume and rescan the SD card. Shuffle and volume are remembered.

## Good to know

- The game's sound keeps playing. The console's volume slider changes both, and the plugin's volume setting only changes the music.
- Songs play back to back. Songs with the same sample rate play with no gap.
- The music keeps going in the HOME Menu. It stops when you close the game.
- MP3 decoding takes a little CPU. It runs on a spare core where the game allows it. A few very demanding games on an Old 3DS might slow down slightly.
- It uses the CSND sound service, so it can play on top of the game. The few games that use CSND themselves might not get along with it.
- Settings are saved in `/3ds/InGameMusic3DS/settings.txt`.

## Building

Every push to `main` is built by GitHub Actions with the [`pablomk7/libctrpf`](https://hub.docker.com/r/pablomk7/libctrpf) image, and the `.3gx` is attached to the latest release. To build locally, install devkitARM and [CTRPluginFramework](https://gitlab.com/thepixellizeross/ctrpluginframework) and run `make`.

## Credits

Made by **Meer**. Built with [CTRPluginFramework](https://gitlab.com/thepixellizeross/ctrpluginframework), [minimp3](https://github.com/lieff/minimp3) (public domain) and [libncsnd](https://github.com/PabloMK7/libncsnd) by PabloMK7.
