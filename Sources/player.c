/*
 * InGameMusic3DS - MP3 player that runs inside games (Luma3DS 3GX plugin)
 *
 * Why CSND: the game owns the DSP, so a plugin can't use NDSP. CSND is the
 * system sound service that applets (and CTRPF's own menu sounds) use to play
 * on top of a running game.
 *
 * How it streams: two CSND channels (left/right) loop over a small ring
 * buffer each. The player thread decodes MP3 frames (minimp3) and keeps the
 * ring filled ahead of the playback position. CSND can't report where it is,
 * so the position is worked out from the system clock and the exact rate the
 * CSND timer runs at.
 */
#include <3ds.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "csvc.h"
#include "ncsnd.h"
#include "player.h"

#define MINIMP3_ONLY_MP3
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define RING        16384                 /* samples per channel (~0.37 s at 44.1 kHz) */
#define FILL        (RING * 3 / 4)        /* keep this much decoded ahead */
#define IN_SIZE     (16 * 1024)
#define CSND_CLOCK  67045884.0            /* 0x3FEC3FC: CSND timer base */
#define APP_DIR     "/3ds/InGameMusic3DS"
#define CACHE_FILE  "/3ds/3DStify/library.txt"   /* song list from the 3DStify app, if installed */
#define SETTINGS    APP_DIR "/settings.txt"
#define MAX_SONGS   4000

typedef struct { char *path; char *name; } Song;

/* ---------------------------------------------------- shared with the UI */
static Song  *songs;              /* sorted by name; old lists are kept (never freed) */
static volatile int  nsongs = 0;
static volatile bool ready = false;
static volatile int  cur = -1;
static volatile bool playing = false;
static volatile int  volume = 80;
static volatile bool shuffle = false;
static volatile int  game_vol = 30;          /* game sound while music plays, % */
static volatile int  duck_state = 0;         /* 0 looking, 1 working, -1 not available */
static volatile double elapsed_s = 0, duration_s = 0;

static volatile int  rq_toggle, rq_next, rq_prev, rq_rescan, rq_vol, rq_settings, rq_reorder;
static volatile int  rq_play = -1;
static volatile bool quit = false;

static LightLock notice_lock;
static char notice[96];
static volatile bool notice_new = false;

/* ------------------------------------------------------- player thread */
static Thread thread;
static FS_Archive sdmc;
static bool fs_ok = false, snd_ok = false;
static u32 chL = 0, chR = 0;

static s16 *ringL, *ringR, *tmp;
static u32 paL, paR;

static Handle file = 0;
static u64 fpos, fsize;
static mp3dec_t dec;
static u8 in[IN_SIZE];
static int in_len, in_pos;
static bool feof_;
static mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
static int pend_n, pend_off, pend_ch, frame_hz, frame_kbps;

static int  rate = 0;                  /* rate the channels run at */
static bool hw_on = false;
static double hw_rate = 44100;
static u64  t0;
static u64  written = 0, base = 0;     /* samples written / played before t0 */
static u64  song_start = 0;            /* where the current song began in the ring timeline */
static int  *order;
static int  qpos = 0;
static bool draining = false;          /* next song has another sample rate */
static u64  drain_at = 0;
static bool queued = false;            /* next song is already in the ring */
static u64  switch_at = 0;
static int  queued_song = -1;
static double open_dur = 0, queued_dur = 0;  /* estimated length of the opened / queued song */

static void say(const char *fmt, const char *s) {
    LightLock_Lock(&notice_lock);
    snprintf(notice, sizeof notice, fmt, s ? s : "");
    notice_new = true;
    LightLock_Unlock(&notice_lock);
}

/* ---------------------------------------------------------- file helpers */

static bool path16(const char *utf8, u16 *out, size_t cap) {
    ssize_t n = utf8_to_utf16(out, (const u8 *)utf8, cap - 1);
    if (n < 0 || (size_t)n >= cap) return false;
    out[n] = 0;
    return true;
}

static char *read_text(const char *path, u32 *len_out) {
    u16 p[256];
    Handle h;
    if (!path16(path, p, 256)) return NULL;
    if (R_FAILED(FSUSER_OpenFile(&h, sdmc, fsMakePath(PATH_UTF16, p), FS_OPEN_READ, 0))) return NULL;
    u64 sz = 0;
    FSFILE_GetSize(h, &sz);
    if (sz == 0 || sz > 4 * 1024 * 1024) { FSFILE_Close(h); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    u32 got = 0;
    if (buf && R_FAILED(FSFILE_Read(h, &got, 0, buf, (u32)sz))) got = 0;
    FSFILE_Close(h);
    if (!buf) return NULL;
    buf[got] = 0;
    if (len_out) *len_out = got;
    return buf;
}

static void write_text(const char *path, const char *text) {
    u16 p[256];
    Handle h;
    if (!path16(path, p, 256)) return;
    if (R_FAILED(FSUSER_OpenFile(&h, sdmc, fsMakePath(PATH_UTF16, p), FS_OPEN_WRITE | FS_OPEN_CREATE, 0))) return;
    u32 n = (u32)strlen(text), done = 0;
    FSFILE_SetSize(h, 0);
    FSFILE_Write(h, &done, 0, text, n, FS_WRITE_FLUSH);
    FSFILE_Close(h);
}

static void load_settings(void) {
    char *t = read_text(SETTINGS, NULL);
    if (!t) return;
    char *v = strstr(t, "volume=");
    if (v) { int x = atoi(v + 7); if (x >= 0 && x <= 100) volume = x; }
    v = strstr(t, "shuffle=");
    if (v) shuffle = atoi(v + 8) != 0;
    v = strstr(t, "gamevolume=");
    if (v) { int x = atoi(v + 11); if (x >= 0 && x <= 100) game_vol = x; }
    free(t);
}

static void save_settings(void) {
    char t[96];
    snprintf(t, sizeof t, "volume=%d\nshuffle=%d\ngamevolume=%d\n", volume, shuffle ? 1 : 0, game_vol);
    write_text(SETTINGS, t);
}

/* -------------------------------------------------------------- library */

typedef struct { Song *v; int n, cap; } List;

static void list_add(List *L, const char *path, const char *name) {
    if (L->n >= MAX_SONGS) return;
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 128;
        Song *nv = (Song *)realloc(L->v, (size_t)nc * sizeof(Song));
        if (!nv) return;
        L->v = nv;
        L->cap = nc;
    }
    L->v[L->n].path = strdup(path);
    L->v[L->n].name = strdup(name);
    if (L->v[L->n].path && L->v[L->n].name) L->n++;
}

/* use the full 3DStify app's scan if it exists: it has real titles */
static bool load_app_cache(List *L) {
    char *t = read_text(CACHE_FILE, NULL);
    if (!t) return false;
    char *save = NULL;
    char *line = strtok_r(t, "\n", &save);
    if (!line || strncmp(line, "3DSTIFY-LIB", 11)) { free(t); return false; }
    while ((line = strtok_r(NULL, "\n", &save))) {
        if (line[0] == '#') continue;
        char *f[4] = { line, NULL, NULL, NULL };
        for (int k = 1; k < 4; k++) {
            char *tab = f[k - 1] ? strchr(f[k - 1], '\t') : NULL;
            if (!tab) break;
            *tab = 0;
            f[k] = tab + 1;
        }
        if (!f[2]) continue;
        char *p = f[0];
        if (!strncmp(p, "sdmc:", 5)) p += 5;
        char name[300];
        if (f[2][0] && strcmp(f[2], "Unknown Artist")) snprintf(name, sizeof name, "%s - %s", f[1], f[2]);
        else snprintf(name, sizeof name, "%s", f[1]);
        list_add(L, p, name);
    }
    free(t);
    return L->n > 0;
}

static void scan_dir(List *L, const char *dir, int depth) {
    if (depth > 6 || L->n >= MAX_SONGS || quit) return;
    u16 p[512];
    Handle dh;
    if (!path16(dir, p, 512)) return;
    if (R_FAILED(FSUSER_OpenDirectory(&dh, sdmc, fsMakePath(PATH_UTF16, p)))) return;
    FS_DirectoryEntry *ent = (FS_DirectoryEntry *)malloc(sizeof(FS_DirectoryEntry) * 8);
    char **subs = NULL;
    int nsub = 0;
    u32 got = 0;
    while (ent && R_SUCCEEDED(FSDIR_Read(dh, &got, 8, ent)) && got > 0) {
        for (u32 i = 0; i < got; i++) {
            char nm[300];
            ssize_t n = utf16_to_utf8((u8 *)nm, ent[i].name, sizeof nm - 1);
            if (n <= 0) continue;
            nm[n] = 0;
            if (nm[0] == '.') continue;
            char full[600];
            snprintf(full, sizeof full, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", nm);
            if (ent[i].attributes & FS_ATTRIBUTE_DIRECTORY) {
                if (depth == 0 && (!strcasecmp(nm, "Nintendo 3DS") || !strcasecmp(nm, "Nintendo DSiWare") ||
                                   !strcasecmp(nm, "luma") || !strcasecmp(nm, "gm9"))) continue;
                char **ns = (char **)realloc(subs, sizeof(char *) * (size_t)(nsub + 1));
                if (!ns) continue;
                subs = ns;
                subs[nsub] = strdup(full);
                if (subs[nsub]) nsub++;
            } else if (n > 4 && !strcasecmp(nm + n - 4, ".mp3")) {
                nm[n - 4] = 0;
                for (char *c = nm; *c; c++) if (*c == '_') *c = ' ';
                list_add(L, full, nm);
            }
        }
    }
    free(ent);
    FSDIR_Close(dh);
    for (int i = 0; i < nsub; i++) { scan_dir(L, subs[i], depth + 1); free(subs[i]); }
    free(subs);
}

static int cmp_song(const void *a, const void *b) {
    return strcasecmp(((const Song *)a)->name, ((const Song *)b)->name);
}

static void build_order(int first) {
    int n = nsongs;
    int *o = (int *)malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
    if (!o) return;
    for (int i = 0; i < n; i++) o[i] = i;
    if (shuffle) {
        for (int i = n - 1; i > 0; i--) { int j = rand() % (i + 1), t = o[i]; o[i] = o[j]; o[j] = t; }
    }
    qpos = 0;
    for (int i = 0; i < n; i++) if (o[i] == first) {
        if (shuffle) { o[i] = o[0]; o[0] = first; }
        else qpos = i;
        break;
    }
    free(order);
    order = o;
}

static void load_library(bool force_scan) {
    List L = { 0 };
    bool from_app = !force_scan && load_app_cache(&L);
    if (!from_app) {
        say("%s", "InGameMusic: looking for MP3s on your SD card...");
        scan_dir(&L, "/", 0);
    }
    if (L.n > 1) qsort(L.v, (size_t)L.n, sizeof(Song), cmp_song);
    songs = L.v;                 /* the previous list is intentionally kept alive */
    nsongs = L.n;
    cur = -1;
    build_order(0);
    ready = true;
    if (L.n) {
        char m[80];
        snprintf(m, sizeof m, "InGameMusic: %d songs ready. L+R+Down plays.", L.n);
        say("%s", m);
    } else {
        say("%s", "InGameMusic: no .mp3 files found on the SD card");
    }
}

/* ---------------------------------------------------------------- audio */

static double played(void) {
    if (!hw_on) return (double)base;
    return (double)base + (double)(svcGetSystemTick() - t0) * hw_rate / (double)SYSCLOCK_ARM11;
}

static void hw_stop(void) {
    if (!hw_on) return;
    base = (u64)played();
    if (base > written) base = written;
    ncsndStopSound(chL);
    ncsndStopSound(chR);
    hw_on = false;
}

static void hw_start(void) {
    u32 timer = (u32)(CSND_CLOCK / rate);
    if (timer < 0x42) timer = 0x42;
    if (timer > 0xFFFF) timer = 0xFFFF;
    hw_rate = CSND_CLOCK / timer;
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)ringL, RING * 2);
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)ringR, RING * 2);
    float v = volume / 100.0f;
    for (int k = 0; k < 2; k++) {
        ncsndSound s;
        ncsndInitializeSound(&s);
        s.isPhysAddr = true;
        s.sampleData = s.loopSampleData = (void *)(k ? paR : paL);
        s.totalSizeBytes = RING * 2;
        s.encoding = NCSND_ENCODING_PCM16;
        s.sampleRate = (u32)rate;
        s.loopPlayback = true;
        s.volume = v;
        s.pan = k ? 1.0f : -1.0f;
        ncsndPlaySound(k ? chR : chL, &s);
    }
    t0 = svcGetSystemTick();
    hw_on = true;
}

static void close_file(void) {
    if (file) { FSFILE_Close(file); file = 0; }
}

static void refill(void) {
    if (in_pos > 0) {
        memmove(in, in + in_pos, (size_t)(in_len - in_pos));
        in_len -= in_pos;
        in_pos = 0;
    }
    if (feof_ || in_len >= IN_SIZE) return;
    u32 got = 0;
    if (R_FAILED(FSFILE_Read(file, &got, fpos, in + in_len, (u32)(IN_SIZE - in_len))) || got == 0) { feof_ = true; return; }
    fpos += got;
    in_len += (int)got;
}

/* decode the next frame into pcm[]; false at the end of the file */
static bool next_frame(void) {
    for (int guard = 0; guard < 256; guard++) {
        if (in_len - in_pos < MAX_FRAME_SYNC_MATCHES * 1441 && !feof_) refill();
        if (in_pos >= in_len) return false;
        mp3dec_frame_info_t info;
        int n = mp3dec_decode_frame(&dec, in + in_pos, in_len - in_pos, pcm, &info);
        if (info.frame_bytes == 0) {
            if (feof_) return false;
            in_pos = in_len;                 /* nothing usable here: read on */
            continue;
        }
        in_pos += info.frame_bytes;
        if (n > 0) {
            pend_n = n;
            pend_off = 0;
            pend_ch = info.channels;
            frame_hz = info.hz;
            if (info.bitrate_kbps > 0 && frame_kbps == 0) frame_kbps = info.bitrate_kbps;
            return true;
        }
    }
    return false;
}

static bool open_song(int i) {
    close_file();
    if (i < 0 || i >= nsongs) return false;
    u16 p[512];
    if (!path16(songs[i].path, p, 512)) return false;
    if (R_FAILED(FSUSER_OpenFile(&file, sdmc, fsMakePath(PATH_UTF16, p), FS_OPEN_READ, 0))) { file = 0; return false; }
    fsize = 0;
    FSFILE_GetSize(file, &fsize);
    fpos = 0;
    u8 h[10];
    u32 got = 0;
    if (R_SUCCEEDED(FSFILE_Read(file, &got, 0, h, 10)) && got == 10 && !memcmp(h, "ID3", 3)) {
        u32 sz = (u32)((h[6] & 0x7F) << 21 | (h[7] & 0x7F) << 14 | (h[8] & 0x7F) << 7 | (h[9] & 0x7F));
        fpos = 10 + sz + ((h[5] & 0x10) ? 10 : 0);     /* skip the tag (and its cover art) */
    }
    mp3dec_init(&dec);
    frame_kbps = 0;
    in_len = in_pos = 0;
    feof_ = false;
    pend_n = 0;
    u64 audio_start = fpos;
    if (!next_frame()) return false;   /* also tells us the sample rate */
    open_dur = frame_kbps > 0 ? (double)(fsize - audio_start) * 8.0 / (frame_kbps * 1000.0) : 0;
    return true;
}

/* index of the song `step` places away in the play order */
static int order_song(int step) {
    if (!nsongs || !order) return -1;
    int q = ((qpos + step) % nsongs + nsongs) % nsongs;
    return order[q];
}

/* fill the ring with decoded audio up to FILL ahead of the play position */
static void feed(void) {
    double pl = played();
    if ((double)written < pl) written = (u64)pl + 1;       /* we fell behind: skip ahead */
    int budget = 6;                                         /* frames per pass: keep bursts short */
    while ((double)written - pl < FILL && budget > 0) {
        if (draining) {                                     /* silence until the old song has played out */
            u32 i = (u32)(written % RING);
            ringL[i] = ringR[i] = 0;
            u32 n = 1;
            while (n < 256 && (double)(written + n) - pl < FILL) { i = (u32)((written + n) % RING); ringL[i] = ringR[i] = 0; n++; }
            svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)ringL, RING * 2);
            svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)ringR, RING * 2);
            written += n;
            continue;
        }
        if (pend_n == 0) {
            budget--;
            if (next_frame()) continue;
            /* end of this song: line up the next one */
            int tries = 0, nx;
            do {
                qpos = (qpos + 1) % (nsongs ? nsongs : 1);
                if (qpos == 0 && shuffle) build_order(-1);
                nx = order_song(0);
            } while (!open_song(nx) && ++tries < 8);
            if (tries >= 8) { draining = true; drain_at = written; queued_song = -2; say("%s", "InGameMusic: couldn't open the next song"); continue; }
            queued_dur = open_dur;
            if (frame_hz == rate) { queued = true; switch_at = written; queued_song = nx; }
            else { draining = true; drain_at = written; queued_song = nx; }
            continue;
        }
        u32 wi = (u32)(written % RING);
        u32 n = (u32)(pend_n - pend_off);
        if (n > RING - wi) n = RING - wi;                   /* stop at the ring's end */
        const mp3d_sample_t *s = pcm + pend_off * pend_ch;
        if (pend_ch == 2) {
            for (u32 k = 0; k < n; k++) { ringL[wi + k] = s[2 * k]; ringR[wi + k] = s[2 * k + 1]; }
        } else {
            for (u32 k = 0; k < n; k++) ringL[wi + k] = ringR[wi + k] = s[k];
        }
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(ringL + wi), n * 2);
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(ringR + wi), n * 2);
        pend_off += (int)n;
        if (pend_off >= pend_n) pend_n = 0;
        written += n;
    }
}

/* put the unplayed audio at the start of the ring so CSND can restart there */
static void rotate(void) {
    u64 f = written > base ? written - base : 0;
    if (f > RING) f = RING;
    u32 start = (u32)(base % RING);
    for (int k = 0; k < 2; k++) {
        s16 *r = k ? ringR : ringL;
        for (u32 i = 0; i < f; i++) tmp[i] = r[(start + i) % RING];
        memcpy(r, tmp, (size_t)f * 2);
    }
    if (queued) switch_at = switch_at > base ? switch_at - base : 0;
    song_start = song_start > base ? song_start - base : 0;
    if (draining) drain_at = drain_at > base ? drain_at - base : 0;
    written = f;
    base = 0;
}

static void start_song(int i, bool announce) {
    hw_stop();
    queued = draining = false;
    written = base = song_start = 0;
    int tries = 0;
    while (!open_song(i) && ++tries < 8) {
        qpos = (qpos + 1) % (nsongs ? nsongs : 1);
        i = order_song(0);
    }
    if (tries >= 8 || i < 0) { playing = false; cur = -1; say("%s", "InGameMusic: couldn't open the MP3 files"); return; }
    cur = i;
    duration_s = open_dur;
    rate = frame_hz;
    feed();
    hw_start();
    playing = true;
    if (announce) say("Now playing: %s", songs[i].name);
}

static void set_pos_to(int song) {
    for (int k = 0; order && k < nsongs; k++) if (order[k] == song) { qpos = k; return; }
}


/* ------------------------------------------------- game sound (experimental)
 *
 * The game mixes its audio on the DSP. Its mix settings live in two DSP
 * shared-memory regions mapped into the game (0x1FF50000 / 0x1FF70000), and
 * one of them is the "DSP configuration" block holding the master volume of
 * the main mix. Its exact offset differs a little between DSP firmwares, so we
 * look for it by its shape (fields with narrow valid ranges) and only touch it
 * if exactly one match is found in both regions. Writing the volume and then
 * setting its dirty bit makes the DSP apply it.
 */
#define DSP_REGION0 0x1FF50000u
#define DSP_REGION1 0x1FF70000u
#define DSP_REGION_SIZE 0x8000u
#define DSPCFG_DIRTY_OK 0xFF01BFC0u     /* the only dirty bits this block has */

static u32  duck_off = 0;
static float game_master = 1.0f;          /* the game's own master volume */
static float duck_applied[2] = { -1, -1 };
static u64  duck_next_search = 0;
static int  duck_searches = 0;
static int  duck_rewrites = 0;
static u64  duck_window = 0;

static bool region_mapped(u32 addr, u32 size) {
    MemInfo mi;
    PageInfo pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) return false;
    if (mi.state == MEMSTATE_FREE || !(mi.perm & MEMPERM_READ) || !(mi.perm & MEMPERM_WRITE)) return false;
    return addr + size <= mi.base_addr + mi.size;
}

static inline u16 r16(u32 a) { return *(volatile u16 *)a; }
static inline void w16(u32 a, u16 v) { *(volatile u16 *)a = v; }

static float rfloat(u32 a) {
    u32 v = (u32)r16(a) | ((u32)r16(a + 2) << 16);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static void wfloat(u32 a, float f) {
    u32 v;
    memcpy(&v, &f, 4);
    w16(a, (u16)v);
    w16(a + 2, (u16)(v >> 16));
}

static bool vol_ok(float f) { return f == f && f >= 0.0f && f <= 2.0f; }

static bool looks_like_dspcfg(u32 a) {
    u32 dirty = (u32)r16(a) | ((u32)r16(a + 2) << 16);
    if (dirty & ~DSPCFG_DIRTY_OK) return false;
    if (!vol_ok(rfloat(a + 4)) || !vol_ok(rfloat(a + 8)) || !vol_ok(rfloat(a + 12))) return false;
    u16 bufs = r16(a + 16), fmt = r16(a + 22), clip = r16(a + 24), hp = r16(a + 26);
    return bufs >= 1 && bufs <= 8 && fmt <= 2 && clip <= 1 && hp <= 1;
}

static void duck_search(void) {
    if (!region_mapped(DSP_REGION0, DSP_REGION_SIZE) || !region_mapped(DSP_REGION1, DSP_REGION_SIZE)) {
        duck_state = -1;
        return;
    }
    u32 found = 0, count = 0;
    for (u32 off = 0; off + 196 <= DSP_REGION_SIZE; off += 2) {
        if (looks_like_dspcfg(DSP_REGION0 + off) && looks_like_dspcfg(DSP_REGION1 + off)) {
            found = off;
            if (++count > 1) break;
        }
    }
    if (count == 1) {
        duck_off = found;
        game_master = rfloat(DSP_REGION0 + found + 4);
        if (game_master <= 0.0f) game_master = 1.0f;
        duck_applied[0] = duck_applied[1] = -1;
        duck_state = 1;
    } else if (++duck_searches >= 30) {
        duck_state = -1;                  /* the game never set up audio the way we expect */
    }
}

static void duck_write(int r, float v) {
    u32 a = (r ? DSP_REGION1 : DSP_REGION0) + duck_off;
    wfloat(a + 4, v);
    w16(a + 2, r16(a + 2) | 0x0001);      /* master_volume_dirty (bit 16) */
    duck_applied[r] = v;
}

/* keep the game's master volume at the level we want; call often */
static void duck_update(bool force_restore) {
    if (duck_state == -1) return;
    u64 now = svcGetSystemTick();
    if (duck_state == 0) {
        if (force_restore) return;
        if (now >= duck_next_search) { duck_next_search = now + 2 * (u64)SYSCLOCK_ARM11; duck_search(); }
        if (duck_state != 1) return;
    }
    float target = game_master;
    if (!force_restore && playing && game_vol < 100) target = game_master * (game_vol / 100.0f);
    for (int r = 0; r < 2; r++) {
        u32 a = (r ? DSP_REGION1 : DSP_REGION0) + duck_off;
        float m = rfloat(a + 4);
        if (duck_applied[r] >= 0 && fabsf(m - duck_applied[r]) > 0.0001f) {
            /* the game wrote its own value: remember it as the game's volume */
            if (vol_ok(m)) game_master = m;
            if (now - duck_window > SYSCLOCK_ARM11) { duck_window = now; duck_rewrites = 0; }
            if (++duck_rewrites > 40) {   /* the game fights us every frame: give up cleanly */
                duck_write(0, game_master);
                duck_write(1, game_master);
                duck_state = -1;
                return;
            }
            duck_applied[r] = -1;
        }
        if (duck_applied[r] < 0 || fabsf(duck_applied[r] - target) > 0.0001f) duck_write(r, target);
    }
}

static void player_main(void *arg) {
    (void)arg;
    load_library(false);
    u64 last_check = svcGetSystemTick();
    while (!quit) {
        if (rq_rescan) {
            rq_rescan = 0;
            hw_stop();
            close_file();
            playing = false;
            ready = false;
            load_library(true);
        }
        if (rq_settings) { rq_settings = 0; save_settings(); }
        if (rq_reorder) {
            rq_reorder = 0;
            if (nsongs) build_order(cur >= 0 ? cur : 0);
        }
        if (rq_vol) {
            rq_vol = 0;
            if (hw_on) { ncsndSetVolume(chL, volume / 100.0f, -1.0f); ncsndSetVolume(chR, volume / 100.0f, 1.0f); }
        }
        if (rq_play >= 0) {
            int i = rq_play;
            rq_play = -1;
            if (i < nsongs) { build_order(i); set_pos_to(i); start_song(i, true); }
        }
        if (rq_next) { rq_next = 0; if (nsongs) { qpos = (qpos + 1) % nsongs; if (qpos == 0 && shuffle) build_order(-1); start_song(order_song(0), true); } }
        if (rq_prev) {
            rq_prev = 0;
            if (nsongs) {
                double secs = (played() - (double)song_start) / (rate ? rate : 44100);
                if (playing && cur >= 0 && secs > 3.0) start_song(cur, false);   /* restart the song */
                else { qpos = (qpos + nsongs - 1) % nsongs; start_song(order_song(0), true); }
            }
        }
        if (rq_toggle) {
            rq_toggle = 0;
            if (playing) { hw_stop(); playing = false; say("%s", "InGameMusic: paused"); }
            else if (cur >= 0 && file) { rotate(); feed(); hw_start(); playing = true; say("Playing: %s", songs[cur].name); }
            else if (nsongs) { start_song(order_song(0), true); }
        }

        if (playing) {
            double pl = played();
            if (queued && pl >= (double)switch_at) {            /* gapless hand-over to the next song */
                queued = false;
                cur = queued_song;
                song_start = switch_at;
                duration_s = queued_dur;
                say("Now playing: %s", songs[cur].name);
            }
            if (draining && pl >= (double)drain_at) {
                draining = false;
                if (queued_song >= 0) {                          /* different sample rate: restart CSND */
                    int nx = queued_song;
                    hw_stop();
                    written = base = song_start = 0;
                    cur = nx;
                    duration_s = queued_dur;
                    rate = frame_hz;
                    feed();
                    hw_start();
                    say("Now playing: %s", songs[nx].name);
                } else {
                    hw_stop();
                    playing = false;
                }
            }
            if (playing) feed();
            elapsed_s = rate ? (played() - (double)song_start) / rate : 0;
            /* if the console slept, CSND stopped on its own: pick up again */
            if (svcGetSystemTick() - last_check > SYSCLOCK_ARM11) {
                last_check = svcGetSystemTick();
                if (hw_on && !ncsndIsPlaying(chL)) {
                    hw_on = false;
                    base = written;            /* what was buffered is gone; carry on from here */
                    rotate();
                    feed();
                    hw_start();
                }
            }
        }
        duck_update(false);
        svcSleepThread(playing ? 4 * 1000000LL : 20 * 1000000LL);
    }
    /* the game is closing: put its volume back, stop our sound, and return so
     * mp_exit() can wait for this thread before the plugin's memory goes away */
    duck_update(true);
    hw_stop();
    close_file();
}

/* ------------------------------------------------------------------ API */

/* CSND reads straight from RAM, so each ring must be physically contiguous */
static s16 *alloc_contig(u32 bytes, u32 *pa_out) {
    for (int attempt = 0; attempt < 6; attempt++) {
        s16 *p = (s16 *)memalign(0x1000, bytes);
        if (!p) return NULL;
        u32 pa = svcConvertVAToPA(p, false);
        bool ok = pa != 0;
        for (u32 off = 0x1000; ok && off < bytes; off += 0x1000)
            if (svcConvertVAToPA((u8 *)p + off, false) != pa + off) ok = false;
        if (ok) { memset(p, 0, bytes); *pa_out = pa; return p; }
        /* keep the bad block allocated so the next try lands elsewhere */
    }
    return NULL;
}

bool mp_init(void) {
    LightLock_Init(&notice_lock);
    srand((unsigned)svcGetSystemTick());
    if (R_FAILED(fsInit())) { say("%s", "InGameMusic: SD card unavailable"); return false; }
    if (R_FAILED(FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) { say("%s", "InGameMusic: SD card unavailable"); return false; }
    fs_ok = true;
    FSUSER_CreateDirectory(sdmc, fsMakePath(PATH_ASCII, "/3ds"), 0);
    FSUSER_CreateDirectory(sdmc, fsMakePath(PATH_ASCII, APP_DIR), 0);
    load_settings();                   /* before the menu reads volume / shuffle */

    if (R_FAILED(ncsndInit(false))) { say("%s", "InGameMusic: sound service unavailable"); return false; }
    snd_ok = true;
    /* take the two highest free channels; CTRPF's menu sounds use low ones */
    int found = 0;
    for (int c = 31; c >= 0 && found < 2; c--)
        if (ncsndChannels & BIT(c)) { if (found == 0) chR = (u32)c; else chL = (u32)c; found++; }
    if (found < 2) { say("%s", "InGameMusic: no free sound channels"); return false; }

    ringL = alloc_contig(RING * 2, &paL);
    ringR = alloc_contig(RING * 2, &paR);
    tmp = (s16 *)malloc(RING * 2);
    if (!ringL || !ringR || !tmp) { say("%s", "InGameMusic: not enough memory"); return false; }

    /* core 2 (New 3DS) or core 1 keep decoding off the game's core when possible */
    const int cores[3] = { 2, 1, -2 };
    for (int k = 0; k < 3 && !thread; k++) thread = threadCreate(player_main, NULL, 64 * 1024, 0x19, cores[k], false);
    if (!thread) { say("%s", "InGameMusic: couldn't start"); return false; }
    return true;
}

void mp_exit(void) {
    quit = true;
    if (thread) {
        /* wait for the player thread to stop: if it were still running when
         * the game closes, it would touch freed plugin memory and crash */
        if (R_SUCCEEDED(threadJoin(thread, 2000000000ULL))) threadFree(thread);
        thread = NULL;
    }
    if (snd_ok) {                      /* belt and braces: nothing keeps looping */
        ncsndStopSound(chL);
        ncsndStopSound(chR);
    }
}

void mp_toggle(void) { rq_toggle = 1; }
void mp_next(void) { rq_next = 1; }
void mp_prev(void) { rq_prev = 1; }
void mp_play_index(int i) { rq_play = i; }
bool mp_is_playing(void) { return playing; }
bool mp_is_ready(void) { return ready; }
int  mp_count(void) { return ready ? nsongs : 0; }
const char *mp_name(int i) { return (ready && i >= 0 && i < nsongs) ? songs[i].name : ""; }
int  mp_current(void) { return cur; }

void mp_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    volume = percent;
    rq_vol = 1;
    rq_settings = 1;
}
int  mp_volume(void) { return volume; }

void mp_set_shuffle(bool on) {
    shuffle = on;
    rq_settings = 1;
    rq_reorder = 1;                    /* the new order starts after the current song */
}
bool mp_shuffle(void) { return shuffle; }

void mp_set_game_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    game_vol = percent;
    rq_settings = 1;
}
int    mp_game_volume(void) { return game_vol; }
int    mp_game_volume_state(void) { return duck_state; }
double mp_elapsed(void) { return playing || cur >= 0 ? elapsed_s : 0; }
double mp_duration(void) { return duration_s; }
void mp_rescan(void) { rq_rescan = 1; }

bool mp_take_notice(char *out, size_t n) {
    if (!notice_new) return false;
    LightLock_Lock(&notice_lock);
    snprintf(out, n, "%s", notice);
    notice_new = false;
    LightLock_Unlock(&notice_lock);
    return true;
}
