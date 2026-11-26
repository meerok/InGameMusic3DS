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

Copy `.mp3` files **anywhere** on your SD card (for example `/Music/`). The first time a game starts, the plugin looks for them and shows how many it found. After adding music, open the song list (SELECT, then Y) and press X to rescan.

If you use the [3DStify](https://github.com/meerok/Meer-3DStify) app, the plugin reuses its song list, with proper titles and artists, and skips the scan.

## Controls

### The music player: press SELECT

Press **SELECT** in any game to open the player. The game pauses while it's open.

- **Top screen:** what's playing, the artist, a progress bar, and your volume settings.
- **Touch screen:** big buttons for previous / play-pause / next, music volume, game sound, shuffle and the song list.

| Button | In the player |
|---|---|
| A | Play / pause |
| D-Pad Left / Right | Previous / next song |
| D-Pad Up / Down | Music volume |
| L / R | Game sound volume (see below) |
| X | Shuffle on / off |
| Y | Song list: scroll with the D-Pad or by dragging, tap or press A to play, X to rescan the SD card |
| B or SELECT | Close and go back to the game |

### Quick keys without opening the player

Hold **L + R** and press **D-Pad Down** to play or pause, **Right** for the next song or **Left** for the previous one.

## Game sound

By default the plugin turns the game's own sound down to 30% while your music plays, and turns it back up when you pause. Change this with **Game sound** in the player. 100% leaves the game alone.

This is experimental. It changes the game's master volume in the 3DS sound chip's settings, and only when it can find them safely. If a game sets up its audio differently, the player shows "n/a here" and the game's sound is left as it is.

## Good to know

- The console's volume slider changes both the music and the game.
- Songs play back to back. Songs with the same sample rate play with no gap.
- The music keeps going in the HOME Menu. It stops when you close the game.
- MP3 decoding takes a little CPU. It runs on a spare core where the game allows it. A few very demanding games on an Old 3DS might slow down slightly.
- It uses the CSND sound service, so it can play on top of the game. The few games that use CSND themselves might not get along with it.
- Settings are saved in `/3ds/InGameMusic3DS/settings.txt`.

## Building

Every push to `main` is built by GitHub Actions with the [`pablomk7/libctrpf`](https://hub.docker.com/r/pablomk7/libctrpf) image, and the `.3gx` is attached to the latest release. To build locally, install devkitARM and [CTRPluginFramework](https://gitlab.com/thepixellizeross/ctrpluginframework) and run `make`.

## Credits

Made by **Meer**. Built with [CTRPluginFramework](https://gitlab.com/thepixellizeross/ctrpluginframework), [minimp3](https://github.com/lieff/minimp3) (public domain) and [libncsnd](https://github.com/PabloMK7/libncsnd) by PabloMK7.
