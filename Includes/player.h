#pragma once
/*
 * InGameMusic3DS - MP3 playback inside games
 * The player runs on its own thread; these calls just post requests to it.
 */
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

bool        mp_init(void);                 /* starts the player thread (loads the song list) */
void        mp_exit(void);                 /* stops sound; call when the game closes */

void        mp_toggle(void);               /* play / pause */
void        mp_next(void);
void        mp_prev(void);
void        mp_play_index(int i);          /* index into the sorted list */

bool        mp_is_playing(void);
bool        mp_is_ready(void);             /* song list loaded */
int         mp_count(void);
const char *mp_name(int i);                /* "Title - Artist", sorted A-Z */
int         mp_current(void);              /* -1 = none */

void        mp_set_volume(int percent);    /* 0..100 */
int         mp_volume(void);
void        mp_set_shuffle(bool on);
bool        mp_shuffle(void);
void        mp_rescan(void);

/* returns true once after the playing song changes (or an error happens),
 * with a short message for an on-screen notification */
bool        mp_take_notice(char *out, size_t n);

#ifdef __cplusplus
}
#endif
