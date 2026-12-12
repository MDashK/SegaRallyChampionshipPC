/* plat.h - the platform layer (Windows test build / PS Vita).
 *
 * Everything Win32/DirectX-shaped is portable runtime code; a platform only
 * supplies a window with a GL context, input, an audio stream, a clock and
 * threads. No Windows types cross this interface.
 */
#ifndef PLAT_H
#define PLAT_H
#include <stdint.h>

/* a console (PS Vita, Xbox 360): one fixed 16:9 screen, driven by its pad */
#if defined(__vita__) || defined(__XBOX360__)
#define RALLY_CONSOLE 1
#endif

/* lifecycle */
int  plat_init(void);                 /* window + GL context (hidden until plat_show) */
void plat_show(void);
const char *plat_data_dir(void);      /* game folder, with a trailing separator */
void plat_message(const char *title, const char *text);   /* tell the user (blocking) */

/* time */
uint64_t plat_time_us(void);          /* monotonic microseconds */
/* memory for the log: heap in use, and (Vita) free GPU / RAM pools, in KB */
void plat_mem_info(unsigned *heap_kb, unsigned *vram_free_kb, unsigned *ram_free_kb);
void plat_sleep_us(uint32_t us);
void plat_thread_start(void (*fn)(void *), void *arg);
/* counting semaphores (a worker thread's jobs) */
void *plat_sem_new(int initial);
void plat_sem_wait(void *sem);
void plat_sem_post(void *sem);

/* window (PC; the Vita has one fixed screen): 0..3 = 1x..4x of 480 lines,
 * 4 = borderless full screen; wide = 16:9 shape, else 4:3 */
#define PLAT_WIN_MODES 5
int  plat_has_window_modes(void);
int  plat_window_mode(void);
void plat_window_set(int mode, int wide);

/* video: the GL context is current after plat_init */
void plat_screen_size(int *w, int *h);
void plat_swap(void);
void plat_set_vsync(int on);

/* events: process the OS queue; returns 0 once the user asked to quit */
int  plat_pump(void);
int  plat_has_focus(void);
/* key events since the last call, as Windows virtual-key codes */
int  plat_key_event(int *vk, int *down);
/* the key's state now (GetAsyncKeyState); every platform maps player 1's pad
 * to keys too (d-pad = arrows, START = Enter, ...) */
int  plat_key_down(int vk);
#if !defined(RALLY_CONSOLE)
/* Windows: player 1's controller sends keys (off when player 1 is on the
 * keyboard alone and the controller is player 2's) */
void plat_pad_keys(int on);
#endif

/* the game pad (joyGetPosEx): axes -32768..32767, buttons bit i = button i+1 */
typedef struct PlatJoy {
    int present;
    int x, y, z, r, u, v;             /* z: throttle/brake axis, r/u/v spare */
    uint32_t buttons;
    int pov;                          /* hundredths of a degree, -1 = centred */
} PlatJoy;
void plat_joy(int index, PlatJoy *j);

/* audio: the platform pulls 44100 Hz stereo s16 from this callback */
typedef void (*PlatAudioCb)(int16_t *out, int frames);
void plat_audio_start(PlatAudioCb cb);
void plat_audio_lock(void);
void plat_audio_unlock(void);

#endif
