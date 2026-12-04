/* port.h - the port's settings (RALLY_PORT.INI) and options menu. */
#ifndef PORT_H
#define PORT_H
#include <stdint.h>
#include "plat.h"

typedef struct {
    int window;     /* plat window mode (0..3 = 1x..4x, 4 = full screen) */
    int wide;       /* widescreen (16:9 picture, Hor+ 3D) */
    int kmh;        /* 1 km/h, 0 MPH, -1 = the game's default */
    int draw;       /* draw distance: 0 normal (as the original), 1 far, 2 farthest */
} port_cfg_t;
extern port_cfg_t g_port;

void port_init(void);
int  port_draw_extra(void);          /* course blocks drawn beyond the original's (draw distance) */
int  port_draw_wide_windows(void);   /* the command memory laid out for a longer draw distance */
void port_save(void);

void port_key_name(int vk, char *out, int n);   /* a key's name in the menu font */
int  port_key_blocked(int vk);      /* held when the menu closed: hidden from the game until let go */
uint32_t port_joy_buttons(int id, const PlatJoy *j);   /* the pad buttons the game may see */

int  menu_is_open(void);            /* also while waiting for a frame to open over */
int  menu_paused(void);             /* the menu is up: the game waits (hooks.c) */
int  menu_key(int vk, int down);    /* 1: the key belongs to the menu (Backspace on the main menu, all while open) */
void menu_on_present(void);         /* dx_ddraw.c, before each swap of a game frame */
void menu_tick(void);               /* user32 message pump: the pad, and the menu while it is up */
void joy_latch_pump(void);          /* imports_winmm.c: joystick buttons pressed between the game's reads */

/* ui_font.c */
float ui_text(float x, float y, const char *s, float scale, uint32_t argb);
float ui_text_width(const char *s, float scale);

#endif
