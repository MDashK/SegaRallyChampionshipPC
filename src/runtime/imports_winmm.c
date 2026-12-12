/* imports_winmm.c - WINMM for the game: the clock, joysticks, RIFF files
 * (mmio) and the CD audio (MCI), played from the game folder's BGM\NN.mp3.
 *
 * The CD's track 1 is data; tracks 2..N are the music. Positions given to
 * the game are MSF values with the track number as the minute, so a play
 * "from track k to track k+1" maps back to the file NN.mp3. Notifications
 * (MM_MCINOTIFY) follow Windows: SUCCESSFUL when a track ends, ABORTED when
 * a play with a pending notification is stopped, SUPERSEDED when it is
 * replaced by another play - the game counts them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"
#include "port.h"
#include "vfs.h"
#include "win.h"
#include "audio.h"

static void w_timeGetTime(void) { g_eax = (uint32_t)(plat_time_us() / 1000u); SHIM_RET(0); }

/* ---- joysticks ---------------------------------------------------------------- */
#define JOYERR_UNPLUGGED 167u
#define JOYERR_PARMS 165u

static void w_joyGetNumDevs(void) { g_eax = 16; SHIM_RET(0); }

static void w_joyGetDevCapsA(void)
{
    uint32_t id = ARG(0);
    uint8_t *c = ARGP(uint8_t *, 1);
    PlatJoy j;
    if (id >= 16) { g_eax = JOYERR_PARMS; SHIM_RET(3); return; }
    plat_joy((int)id, &j);
    if (!j.present) { g_eax = JOYERR_UNPLUGGED; SHIM_RET(3); return; }
    memset(c, 0, ARG(2) < 404 ? ARG(2) : 404);
    {
        uint32_t *u = (uint32_t *)(c + 36);
        *(uint16_t *)c = 1; *(uint16_t *)(c + 2) = 1;
        strcpy((char *)c + 4, "Game pad");
        u[0] = 0; u[1] = 65535; u[2] = 0; u[3] = 65535; u[4] = 0; u[5] = 65535;   /* x y z ranges */
        u[6] = 12;                     /* buttons */
        u[7] = 10; u[8] = 1000;        /* period */
        u[9] = 0; u[10] = 65535; u[11] = 0; u[12] = 65535; u[13] = 0; u[14] = 65535;   /* r u v */
        u[15] = 0x1 | 0x2 | 0x10 | 0x20;   /* JOYCAPS_HASZ, HASR, HASPOV, POV4DIR */
        u[16] = 6; u[17] = 4; u[18] = 32;  /* max axes, axes, max buttons */
    }
    g_eax = 0;
    SHIM_RET(3);
}

/* Buttons pressed between two of the game's reads (once a frame): seen at
 * every message pump, kept until the next joyGetPosEx of that joystick, so
 * a tap shorter than a frame is not lost (the Xbox 360's presses). */
static uint32_t s_joy_latch[2];

void joy_latch_pump(void)
{
    int i;
    if (menu_is_open()) {          /* the port's options menu: its presses are not the game's (the game, paused, */
        s_joy_latch[0] = s_joy_latch[1] = 0;   /* got the A that changed an option when the menu closed) */
        return;
    }
    for (i = 0; i < 2; i++) {
        PlatJoy j;
        plat_joy(i, &j);
        if (j.present) s_joy_latch[i] |= j.buttons;
    }
}

static void w_joyGetPosEx(void)
{
    uint32_t id = ARG(0), *ji = ARGP(uint32_t *, 1);
    PlatJoy j;
    if (id >= 16) { g_eax = JOYERR_PARMS; SHIM_RET(2); return; }
    plat_joy((int)id, &j);
    if (!j.present) { g_eax = JOYERR_UNPLUGGED; SHIM_RET(2); return; }
    if (id < 2) { j.buttons |= s_joy_latch[id]; s_joy_latch[id] = 0; }
    ji[2] = (uint32_t)(j.x + 32768); ji[3] = (uint32_t)(j.y + 32768); ji[4] = (uint32_t)(j.z + 32768);
    ji[5] = (uint32_t)(j.r + 32768); ji[6] = (uint32_t)(j.u + 32768); ji[7] = (uint32_t)(j.v + 32768);
    if (menu_is_open()) {                     /* the port's menu has the pad */
        j.x = j.y = j.z = j.r = j.u = j.v = 0;
        j.pov = -1;
        ji[2] = ji[3] = ji[4] = ji[5] = ji[6] = ji[7] = 32768;
    }
    j.buttons = port_joy_buttons((int)id, &j);
    ji[8] = j.buttons;
    {
        uint32_t b = j.buttons, n = 0;
        while (b) { n += b & 1; b >>= 1; }
        ji[9] = n;
    }
    ji[10] = j.pov < 0 ? 0xFFFFu : (uint32_t)j.pov;
    g_eax = 0;
    SHIM_RET(2);
}

/* ---- mmio: RIFF chunks ---------------------------------------------------------- */
#define FOURCC_RIFF 0x46464952u
#define FOURCC_LIST 0x5453494Cu

static void m_mmioOpenA(void)
{
    const char *name = ARGP(const char *, 0);
    uint32_t h = name ? vfs_open(name, 0x80000000u, 3) : 0xFFFFFFFFu;
    g_eax = h == 0xFFFFFFFFu ? 0 : h;
    if (!g_eax) rt_log("mmio: cannot open %s\n", name ? name : "(memory)");
    SHIM_RET(3);
}

static void m_mmioClose(void) { vfs_close(ARG(0)); g_eax = 0; SHIM_RET(2); }
static void m_mmioRead(void) { int32_t n = vfs_read(ARG(0), ARGP(void *, 1), ARG(2)); g_eax = (uint32_t)(n < 0 ? -1 : n); SHIM_RET(3); }

/* MMCKINFO: ckid, cksize, fccType, dwDataOffset, dwFlags */
static void m_mmioDescend(void)
{
    uint32_t h = ARG(0), *ck = ARGP(uint32_t *, 1), flags = ARG(3);
    const uint32_t *parent = ARGP(const uint32_t *, 2);
    uint32_t pos = vfs_seek(h, 0, 1);
    uint32_t end = parent ? parent[3] + parent[1] : vfs_size(h);
    for (;;) {
        uint32_t hdr[2], type = 0;
        int list;
        if (pos + 8 > end) break;
        vfs_seek(h, (int32_t)pos, 0);
        if (vfs_read(h, hdr, 8) != 8) break;
        list = hdr[0] == FOURCC_RIFF || hdr[0] == FOURCC_LIST;
        if (list) vfs_read(h, &type, 4);
        if (((flags & 0x20) && hdr[0] == FOURCC_RIFF && (!ck[2] || type == ck[2])) ||
            ((flags & 0x40) && hdr[0] == FOURCC_LIST && (!ck[2] || type == ck[2])) ||
            ((flags & 0x10) && hdr[0] == ck[0]) ||
            !(flags & 0x70)) {
            ck[0] = hdr[0];
            ck[1] = hdr[1];
            ck[2] = list ? type : 0;
            ck[3] = pos + 8;
            ck[4] = 0;
            vfs_seek(h, (int32_t)(pos + (list ? 12 : 8)), 0);
            g_eax = 0;
            SHIM_RET(4);
            return;
        }
        pos += 8 + hdr[1] + (hdr[1] & 1);
    }
    g_eax = 265;   /* MMIOERR_CHUNKNOTFOUND */
    SHIM_RET(4);
}

static void m_mmioAscend(void)
{
    const uint32_t *ck = ARGP(const uint32_t *, 1);
    vfs_seek(ARG(0), (int32_t)(ck[3] + ck[1] + (ck[1] & 1)), 0);
    g_eax = 0;
    SHIM_RET(3);
}

/* ---- MCI CD audio ------------------------------------------------------------------ */
#define MCI_DEV 1u
#define MM_MCINOTIFY 0x3B9u
#define MODE_STOP 0x20Du
#define MODE_PLAY 0x20Eu

static int s_ntracks;
static uint32_t s_fmt = 10;            /* MCI_FORMAT_TMSF */
static int s_track = 2;                 /* the current/last track */
static int s_playing;
static uint32_t s_notify_hwnd;          /* a play waiting to notify, 0 = none */

static int count_tracks(void)
{
    int k, last = 1;
    for (k = 2; k <= 99; k++) {
        char name[32], path[600];
        snprintf(name, sizeof name, "BGM\\%02d.mp3", k);
        if (vfs_map(name, path, sizeof path)) last = k;
    }
    rt_log("cdaudio: %d tracks (BGM\\02.mp3..%02d.mp3)\n", last, last);
    return last;
}

static void notify(uint32_t code)
{
    if (s_notify_hwnd) {
        rt_log("cdaudio: notify %s\n", code == 1 ? "successful" : code == 2 ? "superseded" : code == 4 ? "aborted" : "?");
        win_post(s_notify_hwnd, MM_MCINOTIFY, code, MCI_DEV);
    }
    s_notify_hwnd = 0;
}

static void track_ended(void)
{
    s_playing = 0;
    notify(1);   /* MCI_NOTIFY_SUCCESSFUL */
}

static void play_track(int k)
{
    char name[32], path[600];
    /* the end of the championship's credits (mode 72) changes the track
     * with no stop: the credits' song fades out first */
    int fade = s_playing && k != s_track && MEM32(IMG(0x005747D8u)) == 72;
    snprintf(name, sizeof name, "BGM\\%02d.mp3", k);
    s_track = k;
    if (k >= 2 && vfs_map(name, path, sizeof path) &&
        (fade ? audio_music_play_after_fade(path, track_ended, 1500) : audio_music_play(path, track_ended))) {
        s_playing = 1;
        rt_log("cdaudio: play track %d\n", k);
    } else {
        rt_log("cdaudio: track %d not available\n", k);
        s_playing = 0;
        notify(1);
    }
}

static void stop_music(void)
{
    audio_music_stop();
    s_playing = 0;
}

/* The game over jingle (CD track 16, a sound effect on the PC): the music
 * goes quiet, as when the CD played the jingle. No notification: the game
 * did not stop the track itself, and an abort would make it loop again. */
void rally_cd_jingle(void)
{
    rt_log("cdaudio: game over jingle%s\n", s_playing ? ": music stops" : "");
    if (!s_playing) return;
    s_notify_hwnd = 0;
    audio_music_fade_out(300);
    s_playing = 0;
}

/* positions: track k = MSF/TMSF value with k in the low byte */
static uint32_t pos_of_track(int k) { return (uint32_t)k; }

static void w_mciSendCommandA(void)
{
    uint32_t dev = ARG(0), msg = ARG(1), flags = ARG(2), *p = ARGP(uint32_t *, 3);
    g_eax = 0;
    if (!s_ntracks) s_ntracks = count_tracks();
    switch (msg) {
    case 0x803:   /* MCI_OPEN */
        audio_init();
        if (p) p[1] = MCI_DEV;
        break;
    case 0x804:   /* MCI_CLOSE: a fade-out in progress goes on (the CD stopped first) */
        rt_log("cdaudio: close%s\n", s_playing ? " - music stops" : "");
        if (s_playing) stop_music();
        s_notify_hwnd = 0;
        break;
    case 0x806: { /* MCI_PLAY: callback, from, to */
        int k = s_track;
        if (flags & 4) k = (int)(p[1] & 0xFF);
        if (s_notify_hwnd) notify(2);   /* MCI_NOTIFY_SUPERSEDED */
        if (flags & 1) s_notify_hwnd = p[0];
        rt_log("cdaudio: play request track %d (flags 0x%X) at %u ms\n", k, flags, (unsigned)(plat_time_us() / 1000));
        /* no start position: on from where the CD stopped (the pause menu) */
        if (!(flags & 4) && k == s_track && audio_music_resume()) { s_playing = 1; rt_log("cdaudio: resume track %d\n", k); }
        else play_track(k);
        break;
    }
    case 0x807:   /* MCI_SEEK */
        rt_log("cdaudio: seek (flags 0x%X)\n", flags);
        stop_music();
        if (p && (flags & 8)) s_track = (int)(p[1] & 0xFF);
        break;
    case 0x808:   /* MCI_STOP */
    case 0x809:   /* MCI_PAUSE */
        rt_log("cdaudio: %s (flags 0x%X)%s\n", msg == 0x808 ? "stop" : "pause", flags, s_playing ? "" : " - nothing playing");
        /* In a race (modes 3, 5, 7: the pause menu) the CD stops where it
         * is, and a play without a start position goes on from there.
         * Leaving the car or course selection for the loading screen
         * (the game is already in mode 71 when it stops the CD) the music
         * fades out over 5 s (the PC version cut it to silence; 3 s was
         * still abrupt); elsewhere over 1.5 s. */
        if (s_playing) {
            uint32_t mode = MEM32(IMG(0x005747D8u));
            if (mode == 3 || mode == 5 || mode == 7) audio_music_pause();
            else audio_music_fade_out(mode == 15 || mode == 21 || mode == 71 ? 5000 : 1500);
            s_playing = 0;
        }
        notify(4);   /* MCI_NOTIFY_ABORTED */
        break;
    case 0x80D:   /* MCI_SET */
        if (p && (flags & 0x400)) s_fmt = p[1];
        break;
    case 0x814: { /* MCI_STATUS: callback, return, item, track */
        uint32_t item = p[2];
        int k = (flags & 0x10) ? (int)p[3] : s_track;
        switch (item) {
        case 1: p[1] = (flags & 0x10) ? 1u : (uint32_t)s_ntracks; break;   /* LENGTH */
        case 2: p[1] = (flags & 0x10) ? pos_of_track(k) : pos_of_track(s_track); break;   /* POSITION */
        case 3: p[1] = (uint32_t)s_ntracks; break;                          /* NUMBER_OF_TRACKS */
        case 4: p[1] = s_playing && audio_music_busy() ? MODE_PLAY : MODE_STOP; break;   /* MODE */
        case 5: case 7: p[1] = 1; break;                                     /* MEDIA_PRESENT, READY */
        case 6: p[1] = s_fmt; break;                                         /* TIME_FORMAT */
        case 8: p[1] = (uint32_t)s_track; break;                             /* CURRENT_TRACK */
        case 0x4001: p[1] = k >= 2 ? 1088u : 1089u; break;                   /* track type: audio/other */
        default: p[1] = 0; break;
        }
        break;
    }
    case 0x80B:   /* MCI_GETDEVCAPS */
        if (p) p[1] = 1;
        break;
    default:
        rt_log("cdaudio: MCI message 0x%X (flags 0x%X) ignored\n", msg, flags);
        break;
    }
    (void)dev;
    SHIM_RET(4);
}

static const rally_shim_t s_winmm[] = {
    { "WINMM", "timeGetTime", w_timeGetTime },
    { "WINMM", "joyGetNumDevs", w_joyGetNumDevs },
    { "WINMM", "joyGetDevCapsA", w_joyGetDevCapsA },
    { "WINMM", "joyGetPosEx", w_joyGetPosEx },
    { "WINMM", "mmioOpenA", m_mmioOpenA },
    { "WINMM", "mmioClose", m_mmioClose },
    { "WINMM", "mmioRead", m_mmioRead },
    { "WINMM", "mmioDescend", m_mmioDescend },
    { "WINMM", "mmioAscend", m_mmioAscend },
    { "WINMM", "mciSendCommandA", w_mciSendCommandA },
};

void imports_winmm_init(void)
{
    imports_register(s_winmm, (int)(sizeof s_winmm / sizeof s_winmm[0]));
}
