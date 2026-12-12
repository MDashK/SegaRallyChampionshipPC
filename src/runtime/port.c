/* port.c - the port's own settings and options menu.
 *
 * The PC game keeps its options in a window menu bar and two dialogs (Game
 * Effects, Change Control) that a full-screen game never shows. On the
 * game's main menu, Backspace (Select on the Vita, Back on a pad) opens a
 * panel over the paused game instead, in pages: DISPLAY (window, widescreen,
 * the Game Effects switches - the game's own flags), AUDIO (music and effect
 * volumes), CONTROLS (the keyboard keys - the game's own key table, as the
 * Change Control dialog sets it) and ABOUT. Settings live in RALLY_PORT.INI
 * in the game folder; keys and the controller in the game's RALLY.INI.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "rally.h"
void d3d_frame_counts(unsigned *tex, unsigned *flat);   /* dx_d3d.c */
#include "render.h"
#include "audio.h"
#include "vfs.h"
#include "win.h"
#include "port.h"
int d3d_sky_seen(void);   /* dx_d3d.c */

#define INI "RALLY_PORT.INI"
#define GAME_INI "RALLY.INI"
#define G32(va) MEM32(IMG(va))
#define G16(va) (*(uint16_t *)(uintptr_t)IMG(va))

/* game state used here (RALLYD3D.EXE) */
#define GAME_MODE       0x005747D8u   /* the main loop's mode (FUN_004787a0, table 0x5747E8) */
#define MODE_ATTRACT    1u            /* SEGA logo, attract race, title */
#define MODE_RACE       3u
#define MODE_MAIN_MENU  11u
#define RACE_SKY_LOADED 0x00574DC4u   /* a course's scrolling sky is loaded: a race on screen */
#define GAME_EFFECTS    0x00574E38u   /* int[7]: the Game Effects dialog's switches */
#define GAME_KMH        0x00849174u   /* 1 km/h, 0 MPH (menu Settings > Speed) */
#define DEVICE_P1       0x0123A380u   /* ushort: player 1's controller (0 keyboard, 1 pad 1, ...) */
#define KEYS_P1_KBD     0x01239DF0u   /* player 1, keyboard: ushort type (2 custom), key000..key009 */
#define CMD_EXIT_GAME   0x9C44u

#define DRAW_LEVELS 3                 /* draw distance: NORMAL (the original), FAR, FARTHEST */
port_cfg_t g_port = { 1, 0, -1, 2 };
static int s_menu_vk = 0x08;          /* the key that opens the menu (Backspace) */

static uint32_t mode(void) { return G32(GAME_MODE); }
static int in_main_menu(void) { return mode() == MODE_MAIN_MENU; }

/* ---- keys -------------------------------------------------------------------- */
/* the game's keyboard actions: key000..key008 of [InputDevice1P] (key007 /
 * key008 repeat accelerate / brake and follow them) */
static const struct { const char *name; int index; int def; } s_act[] = {
    { "ACCELERATE", 4, 0x58 }, { "BRAKE", 5, 0x5A }, { "STEER LEFT", 2, 0x25 }, { "STEER RIGHT", 3, 0x27 },
    { "SHIFT UP", 0, 0x26 }, { "SHIFT DOWN", 1, 0x28 }, { "CHANGE VIEW", 6, 0x43 },
};
#define NACT (int)(sizeof s_act / sizeof s_act[0])

static int game_key(int index) { return G16(KEYS_P1_KBD + 2u + 2u * (uint32_t)index); }

/* The keys and the controller changed in the options menu: the game builds
 * its live tables (0x84D510 device class, 0x84D520 keys and pad slots) from
 * the INI copy at INI load (0x4070E0, from 0x407760; and on its Change
 * Control dialog's OK, not reached in the port): rebuilt when the menu
 * closes, so the change works at once. */
static int s_controls_dirty;
/* Windows: player 1's controller sends keys (plat_pad_keys) - not with
 * KEYBOARD ONLY (the controller is player 2's). Changed only when the menu
 * closes: the d-pad works the menu by keys or by the POV (pad_input) for the
 * whole time it is open (a d-pad press on CONTROLLER toggled it twice). */
#if !defined(RALLY_CONSOLE)
static int s_padkeys_on = 1;
#endif

static void game_key_set(int index, int vk)
{
    char k[16], v[16];
    G16(KEYS_P1_KBD + 2u + 2u * (uint32_t)index) = (uint16_t)vk;
    snprintf(k, sizeof k, "key%03d", index);
    snprintf(v, sizeof v, "%x", vk);
    ini_put_string("InputDevice1P", k, v, GAME_INI);
}

static void act_set(int a, int vk)
{
    int i = s_act[a].index, old = game_key(i);
    s_controls_dirty = 1;
    if (G16(KEYS_P1_KBD) != 2) {               /* a preset: make it custom (as the dialog does) */
        G16(KEYS_P1_KBD) = 2;
        ini_put_string("InputDevice1P", "DeviceType0", "2", GAME_INI);
    }
    game_key_set(i, vk);
    if ((i == 4 || i == 5) && game_key(i + 3) == old) game_key_set(i + 3, vk);
}

void port_key_name(int vk, char *out, int n)
{
    static const struct { int vk; const char *s; } names[] = {
        { 0x26, "UP" }, { 0x28, "DOWN" }, { 0x25, "LEFT" }, { 0x27, "RIGHT" }, { 0x0D, "ENTER" },
        { 0x1B, "ESC" }, { 0x08, "BACKSPACE" }, { 0x09, "TAB" }, { 0x20, "SPACE" }, { 0x10, "SHIFT" },
        { 0x11, "CTRL" }, { 0x12, "ALT" }, { 0xA0, "LEFT SHIFT" }, { 0xA1, "RIGHT SHIFT" },
        { 0xA2, "LEFT CTRL" }, { 0xA3, "RIGHT CTRL" }, { 0xA4, "LEFT ALT" }, { 0xA5, "RIGHT ALT" },
        { 0x2D, "INSERT" }, { 0x2E, "DELETE" }, { 0x24, "HOME" }, { 0x23, "END" }, { 0x21, "PAGE UP" },
        { 0x22, "PAGE DOWN" }, { 0x14, "CAPS LOCK" }, { 0xBC, "," }, { 0xBE, "." }, { 0xBD, "-" },
        { 0xBB, "+" }, { 0xBF, "/" }, { 0xDE, "'" }, { 0x6A, "NUM *" }, { 0x6B, "NUM +" },
        { 0x6D, "NUM -" }, { 0x6E, "NUM ." }, { 0x6F, "NUM /" },
    };
    unsigned i;
    if (n <= 0) return;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (names[i].vk == vk) { snprintf(out, (size_t)n, "%s", names[i].s); return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) snprintf(out, (size_t)n, "%c", vk);
    else if (vk >= 0x70 && vk <= 0x87) snprintf(out, (size_t)n, "F%d", vk - 0x70 + 1);
    else if (vk >= 0x60 && vk <= 0x69) snprintf(out, (size_t)n, "NUM %d", vk - 0x60);
    else if (vk == 0) snprintf(out, (size_t)n, "NONE");
    else snprintf(out, (size_t)n, "KEY %d", vk);
}

/* keys held when the menu closed: hidden from the game until let go (the
 * Enter that picked BACK must not also pick the main menu's item) */
static uint8_t s_swallow[256];
static uint32_t s_joy_swallow[2];          /* per joystick: player 2's read must not clear player 1's */

int port_key_blocked(int vk)
{
    vk &= 0xFF;
    if (s_swallow[vk] && !plat_key_down(vk)) s_swallow[vk] = 0;
    return s_swallow[vk];
}

/* the buttons the game gets from joystick id (before the close-menu swallow) */
static uint32_t joy_bits(int id, const PlatJoy *j)
{
    uint32_t b = j->buttons;
    /* L / R shift gears, the same bits as up / down in the game's menus
     * (its joystick input: shift up = Up + R, shift down = Down + L): only
     * in a race (modes 3, 5, 7, as the game's own input test). Player 1's
     * d-pad sends arrow keys for the menus; player 2 has no keys (1P vs 2P:
     * the car list did not move), so its d-pad up / down (or the stick) are
     * those buttons outside a race. On Windows player 1's too: the arrow
     * keys move the menus only while SHIFT UP / DOWN are on them, and the
     * one controller is joystick 1 also when it is player 2's (player 1 on
     * the keyboard). The same bits from the keys and the pad are one press. */
    {
        uint32_t m = mode();
        if (m != 3 && m != 5 && m != 7) {
            b &= ~0x30u;
#if defined(RALLY_CONSOLE)
            if (id == 1)
#endif
            {
                int pov = j->pov;
                if ((pov >= 0 && (pov <= 4500 || pov >= 31500)) || j->y < -16384) b |= 0x20u;   /* up: R */
                else if ((pov >= 13500 && pov <= 22500) || j->y > 16384) b |= 0x10u;           /* down: L */
            }
        }
    }
#if !defined(RALLY_CONSOLE)
    (void)id;
#endif
    return b;
}

uint32_t port_joy_buttons(int id, const PlatJoy *j)
{
    uint32_t b;
    if (menu_is_open()) return 0;
    b = joy_bits(id, j);
    if (id < 0 || id > 1) return b;
    s_joy_swallow[id] &= b;
    return b & ~s_joy_swallow[id];
}

/* ---- settings ---------------------------------------------------------------- */
void port_save(void)
{
    char v[16];
    snprintf(v, sizeof v, "%d", g_port.window); ini_put_string("Port", "Window", v, INI);
    snprintf(v, sizeof v, "%d", g_port.wide); ini_put_string("Port", "Widescreen", v, INI);
    if (g_port.kmh >= 0) { snprintf(v, sizeof v, "%d", g_port.kmh); ini_put_string("Port", "Kmh", v, INI); }
    snprintf(v, sizeof v, "%d", g_bgm_volume); ini_put_string("Port", "BgmVolume", v, INI);
    snprintf(v, sizeof v, "%d", g_sfx_volume); ini_put_string("Port", "SfxVolume", v, INI);
    snprintf(v, sizeof v, "%d", s_menu_vk); ini_put_string("Port", "MenuKey", v, INI);
    snprintf(v, sizeof v, "%d", g_port.draw); ini_put_string("Port", "DrawDistance", v, INI);
}

/* The pad set-up of players 1 and 2, written to RALLY.INI before the game
 * reads it (0x407760). Device 1 ("a joystick", DeviceSelect=1) reads the
 * player's joystick (0x45B760: joystick 2 for player 2, or 1 when player 1
 * is on the keyboard) and the player's keyboard keys too (0x47DC30), so the
 * keys the pad's buttons also send must not drive. The pad table (key010..
 * key016, 0x8003 + n = button n + 1, see plat_vita.c, plat_x360.cpp,
 * plat_win.c: A B X Y LB RB Back Start on XInput): shift up (R), shift down
 * (L), accelerate (cross / A), brake (square / X), view (triangle / Y), then
 * the menus' confirm and back (Saturn A 0x400 / B 0x100: cross, circle / A,
 * B). The game has no joystick START for device 1: START sends Enter.
 * Consoles always select the pad. Windows selects it only in a RALLY.INI
 * without a choice (a new one: the game's default is the keyboard alone, and
 * an XInput controller was never read) and keeps the options menu's
 * CONTROLLER choice; a new RALLY.INI also gets the keys the README gives
 * (the game's own preset has accelerate / brake on Num 0 / Num 1). */
static void pad_table(void)
{
    static const uint16_t keys[10] = { 0x8008, 0x8007, 0x8003, 0x8005, 0x8006, 0x8003, 0x8004, 0, 0, 0 };
    static const char *const sect[2] = { "InputDevice1P", "InputDevice2P" };
    char k[16], v[16];
    int i, p;
    for (p = 0; p < 2; p++) {
#if defined(RALLY_CONSOLE)
        ini_put_string(sect[p], "DeviceSelect", "1", GAME_INI);
#else
        if (!ini_get_string(sect[p], "DeviceSelect", "", v, sizeof v, GAME_INI) || !v[0])
            ini_put_string(sect[p], "DeviceSelect", "1", GAME_INI);
        if (p == 0 && (!ini_get_string(sect[0], "DeviceType0", "", v, sizeof v, GAME_INI) || !v[0])) {
            static const uint16_t kbd[10] = { 0x26, 0x28, 0x25, 0x27, 0x58, 0x5A, 0x43, 0x58, 0x5A, 0 };
            ini_put_string(sect[0], "DeviceType0", "2", GAME_INI);
            for (i = 0; i < 10; i++) {
                snprintf(k, sizeof k, "key%03d", i);
                snprintf(v, sizeof v, "%x", kbd[i]);
                ini_put_string(sect[0], k, v, GAME_INI);
            }
        }
#endif
        ini_put_string(sect[p], "DeviceType1", "2", GAME_INI);
        for (i = 0; i < 10; i++) {
            snprintf(k, sizeof k, "key%03d", 10 + i);
            snprintf(v, sizeof v, "%x", keys[i]);
            ini_put_string(sect[p], k, v, GAME_INI);
        }
    }
#if !defined(RALLY_CONSOLE)
    s_padkeys_on = ini_get_int(sect[0], "DeviceSelect", 1, GAME_INI) != 0;   /* until the game has read it */
    plat_pad_keys(s_padkeys_on);
#endif
}

void port_init(void)
{
    g_port.window = ini_get_int("Port", "Window", 1, INI);
    g_port.wide = ini_get_int("Port", "Widescreen", 0, INI);
    g_port.kmh = ini_get_int("Port", "Kmh", -1, INI);
    g_bgm_volume = ini_get_int("Port", "BgmVolume", 100, INI);
    g_sfx_volume = ini_get_int("Port", "SfxVolume", 100, INI);
    s_menu_vk = ini_get_int("Port", "MenuKey", 0x08, INI);
    g_port.draw = ini_get_int("Port", "DrawDistance", 2, INI);
    if (g_port.draw < 0 || g_port.draw >= DRAW_LEVELS) g_port.draw = 2;
    if (g_bgm_volume < 0 || g_bgm_volume > 200) g_bgm_volume = 100;
    if (g_sfx_volume < 0 || g_sfx_volume > 200) g_sfx_volume = 100;
    if (s_menu_vk <= 0 || s_menu_vk > 254) s_menu_vk = 0x08;
#if defined(RALLY_CONSOLE)
    g_port.wide = 1;                       /* a 16:9 screen */
#endif
    pad_table();
    {   /* the course's sky drawn by Direct3D (a wrapping strip, carried on
         * past the 4:3 edges in widescreen). With no RALLY.INI (the converter
         * leaves none) the game's default is a 2D picture behind the 3D,
         * which can only be mirrored out (0x4CA27F: [0x573654]). A setting
         * already there is kept. */
        char v[16];
        if (!ini_get_string("User", "D3DBG", "", v, sizeof v, GAME_INI) || !v[0])
            ini_put_string("User", "D3DBG", "Enable", GAME_INI);
    }
    if (plat_has_window_modes()) plat_window_set(g_port.window, g_port.wide);
    rnd_set_wide(g_port.wide);
}

/* once the game has set its own defaults: the settings it does not keep */
static void apply_game_settings(void)
{
    static int done;
    if (done) return;
    done = 1;
#if !defined(RALLY_CONSOLE)
    /* the controller the game took (it resets a DeviceSelect it cannot use to 0, 0x407760) */
    s_padkeys_on = G16(DEVICE_P1) != 0;
    plat_pad_keys(s_padkeys_on);
#endif
    if (g_port.kmh >= 0) G32(GAME_KMH) = (uint32_t)g_port.kmh;
}

/* ---- the Saturn renderer: view band and draw distance ------------------------- */
/* The view blocks (0xA7C500 / 0xA7CD00, one per SH-2 of the original) hold
 * at +0x18 / +0x1A half the screen band (320 x 240) in which the renderer
 * counts objects and vertices as visible (0x4DDCCC, 0x4DDF45, 0x4D69D0).
 * It is the 4:3 picture: in a Hor+ race the band grows with the picture, or
 * scenery and objects at the sides are left out. */
#define VIEW_BAND_X 320
static void view_band(void)
{
    static const uint32_t blk[2] = { 0x00A7C500u, 0x00A7CD00u };
    static uint16_t written = VIEW_BAND_X;
    float ext = rnd_wide_ext();
    uint16_t want = (uint16_t)(ext > 0 ? VIEW_BAND_X + (int)ext + 32 : VIEW_BAND_X);
    int b;
    for (b = 0; b < 2; b++) {
        uint16_t cur = G16(blk[b] + 0x18);
        if (cur == VIEW_BAND_X || cur == written) G16(blk[b] + 0x18) = want;   /* only the game's value or ours */
    }
    written = want;
}

/* The course renderer draws the course blocks it sees, nearest first, until
 * their polygons pass a budget (1500; run_lift.py patches the constant to a
 * call here): the budget is the draw distance. */
static const int s_draw_pct[DRAW_LEVELS] = { 100, 150, 200 };   /* NORMAL, FAR, FARTHEST */
static const int s_draw_extra[DRAW_LEVELS] = { 0, 2, 4 };
/* Each view block draws into a window of the command memory (hooks.c
 * rally_cmd_window); past its end a view draws nothing more and polygons
 * vanish. If a window came close to full in the last frame, one block less
 * is added from the next one on; with room again, one more (up to the
 * setting). */
uint32_t dd_flip_count(void);   /* dx_ddraw.c */
static int s_extra_cap = 99;
/* The championship's ending (its flag, 0x9EB10D bit 1, in mode 73): the
 * replay draws the credits into the same command memory after the course,
 * so it keeps the original draw distance (Vita: no credits with more). */
static int in_ending(void) { return mode() == 73 && (MEM8(IMG(0x009EB10Du)) & 2); }
static void draw_pressure(void)
{
    static const uint32_t vb[2] = { 0x00A7C500u, 0x00A7CD00u };
    static int calm;
    int b, tight = 0, roomy = 1;
    uint32_t m = mode();
    /* races, the attract race and the replays (mode 73) */
    if (m != MODE_RACE && m != 1 && m != 73) { s_extra_cap = 99; return; }
    for (b = 0; b < 2; b++) {
        int spare = (int)G16(vb[b] + 0x8A) - (int)G16(vb[b] + 0x88);
        if (spare < 300) tight = 1;
        if (spare < 900) roomy = 0;
    }
    if (tight && m == 73) {   /* a replay's command memory nearly full (the ending's credits vanished with it?) */
        static uint64_t told;
        if (plat_time_us() - told > 5000000) {
            told = plat_time_us();
            rt_log("draw: replay command memory nearly full (spare %d / %d), extra blocks %d\n",
                   (int)G16(vb[0] + 0x8A) - (int)G16(vb[0] + 0x88), (int)G16(vb[1] + 0x8A) - (int)G16(vb[1] + 0x88),
                   port_draw_extra());
        }
    }
    if (tight) { if (s_extra_cap > 0) s_extra_cap = (s_extra_cap > 4 ? 4 : s_extra_cap) - 1; calm = 0; }
    else if (roomy && ++calm >= 30 && s_extra_cap < 99) { s_extra_cap++; calm = 0; }
}

int port_draw_extra(void)
{
    static int env = -2;
    int want;
    if (env == -2) { const char *e = getenv("RALLY_DRAW"); env = e ? atoi(e) : -1; }   /* blocks (testing) */
    want = env >= 0 ? env : s_draw_extra[g_port.draw % DRAW_LEVELS];
    if (in_ending()) return 0;
    {   /* RALLY_DRAW_ALT=1: none every other frame (comparing, debug) */
        static int alt = -1;
        if (alt < 0) alt = getenv("RALLY_DRAW_ALT") != NULL;
        if (alt && (dd_flip_count() & 1)) return 0;
    }
    return want < s_extra_cap ? want : s_extra_cap;
}

/* the window layout: wide whenever the setting asks for more blocks */
int port_draw_wide_windows(void)
{
    static int env = -2;
    if (env == -2) { const char *e = getenv("RALLY_DRAW"); env = e ? atoi(e) : -1; }
    return (env >= 0 ? env : s_draw_extra[g_port.draw % DRAW_LEVELS]) > 0;
}
static int draw_pct(void)
{
    static int env = -2;
    if (env == -2) { const char *e = getenv("RALLY_BUDGET"); env = e ? atoi(e) : -1; }   /* percent (testing) */
    return env > 0 ? env : s_draw_pct[g_port.draw % DRAW_LEVELS];
}
/* (the course renderer calls this each frame it draws a course: course_seen) */
static uint64_t s_course_at;
uint32_t rally_poly_budget(uint32_t original)
{
    s_course_at = plat_time_us();
    if (in_ending()) return original;
    return original * (uint32_t)draw_pct() / 100u;
}
static int course_seen(void) { return s_course_at && plat_time_us() - s_course_at < 150000; }

/* The championship's ceremony (after the last stage's goal, before the
 * ending's replay: the drivers holding the trophy, the camera around the
 * car) draws the models of models\ending.md_, which nothing else loads; it
 * has no course or sky to tell it is 3D. Loading those models marks it,
 * loading another set (the replay's course) ends it (vfs.c). */
static int s_ceremony_models;
void port_file_opened(const char *path)
{
    static const char *const other[] = { "DESERT", "FOREST", "MOUNT", "LAKE", "SELECT", "STAFF" };
    const char *base = path, *p;
    size_t n = strlen(path), i;
    if (n < 4 || strcasecmp_portable(path + n - 4, ".MD_")) return;
    for (p = path; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
    if (!strcasecmp_portable(base, "ENDING.MD_")) { s_ceremony_models = 1; return; }
    for (i = 0; i < sizeof other / sizeof other[0]; i++)    /* a course's or a menu's models (not OBJECT: the cars) */
        if (!strncasecmp_portable(base, other[i], strlen(other[i]))) s_ceremony_models = 0;
}

/* ---- the menu ------------------------------------------------------------------ */
enum { K_BACK, K_TEXT, K_WINDOW, K_WIDE, K_DRAW, K_SPEED, K_FX, K_BGM, K_SFX, K_DEVICE, K_KEY, K_MENUKEY,
       K_KEYRESET, K_EXIT };
typedef struct { const char *label; int kind, arg; } item_t;

static const item_t s_display[] = {
#if !defined(RALLY_CONSOLE)
    { "WINDOW", K_WINDOW, 0 },
    { "WIDESCREEN", K_WIDE, 0 },
#endif
    { "DRAW DISTANCE", K_DRAW, 0 },
    { "SPEED", K_SPEED, 0 },
    { "BILINEAR FILTERING", K_FX, 0 }, { "FOG", K_FX, 1 }, { "PERSPECTIVE CORRECTION", K_FX, 2 },
    { "BACKGROUND", K_FX, 3 }, { "SCROLL OBJECTS", K_FX, 4 }, { "REFLECTIONS", K_FX, 5 },
    { "EXIT GAME", K_EXIT, 0 },
    { "BACK", K_BACK, 0 },
};
static const item_t s_audio[] = {
    { "MUSIC VOLUME", K_BGM, 0 }, { "EFFECTS VOLUME", K_SFX, 0 }, { "SOUND EFFECTS", K_FX, 6 },
    { "BACK", K_BACK, 0 },
};
#if !defined(RALLY_CONSOLE)
static const item_t s_controls[] = {
    { "CONTROLLER", K_DEVICE, 0 },
    { "ACCELERATE", K_KEY, 0 }, { "BRAKE", K_KEY, 1 }, { "STEER LEFT", K_KEY, 2 }, { "STEER RIGHT", K_KEY, 3 },
    { "SHIFT UP", K_KEY, 4 }, { "SHIFT DOWN", K_KEY, 5 }, { "CHANGE VIEW", K_KEY, 6 },
    { "OPTIONS MENU", K_MENUKEY, 0 }, { "RESET KEYS", K_KEYRESET, 0 }, { "BACK", K_BACK, 0 },
};
#endif
static const item_t s_about[] = {
    { "SEGA RALLY CHAMPIONSHIP PC", K_TEXT, 0 }, { "STATIC RECOMPILATION", K_TEXT, 0 },
    { "PORT BY MDASHK", K_TEXT, 0 }, { "AI ASSISTED BY CLAUDE", K_TEXT, 0 }, { "BACK", K_BACK, 0 },
};
#define N(a) (int)(sizeof a / sizeof a[0])
static const struct { const char *title; const item_t *it; int n; } s_page[] = {
    { "DISPLAY", s_display, N(s_display) },
    { "AUDIO", s_audio, N(s_audio) },
#if !defined(RALLY_CONSOLE)
    { "CONTROLS", s_controls, N(s_controls) },
#endif
    { "ABOUT", s_about, N(s_about) },
};
#define NPAGE N(s_page)
#define MAXROWS 11

static int s_open, s_want_open, s_sel, s_pg;
static int s_capture = -1;            /* CONTROLS: the item waiting for a key */
static uint64_t s_want_since, s_capture_at;

/* CONTROLS waits for a key for item index (-1: no more). On Windows the
 * controller sends no keys meanwhile: its X would be bound as PAGE DOWN
 * (B / Back cancel, pad_input). */
static void capture_set(int index)
{
    s_capture = index;
    if (index >= 0) s_capture_at = plat_time_us();
#if !defined(RALLY_CONSOLE)
    plat_pad_keys(index < 0 && s_padkeys_on);
#endif
}
static uint32_t s_pending_cmd;

int menu_is_open(void) { return s_open || s_want_open; }
int menu_paused(void) { return s_open; }

static const char *item_value(const item_t *it, char *buf, int n)
{
    static const char *const win[5] = { "1X", "2X", "3X", "4X", "FULL SCREEN" };
    buf[0] = 0;
    switch (it->kind) {
    case K_WINDOW: return win[plat_window_mode() % 5];
    case K_WIDE: return g_port.wide ? "ON" : "OFF";
    case K_DRAW: { static const char *const d[DRAW_LEVELS] = { "NORMAL", "FAR", "FARTHEST" }; return d[g_port.draw % DRAW_LEVELS]; }
    case K_SPEED: return G32(GAME_KMH) ? "KM/H" : "MPH";
    case K_FX: return G32(GAME_EFFECTS + 4u * (uint32_t)it->arg) ? "ON" : "OFF";
    case K_BGM: snprintf(buf, (size_t)n, "%d%%", g_bgm_volume); return buf;
    case K_SFX: snprintf(buf, (size_t)n, "%d%%", g_sfx_volume); return buf;
    case K_DEVICE: {
        int d = G16(DEVICE_P1);
        return d == 0 ? "KEYBOARD ONLY" : d == 1 ? "PAD + KEYBOARD" : "OTHER";
    }
    case K_KEY: case K_MENUKEY:
        if (s_capture >= 0 && &s_page[s_pg].it[s_capture] == it) return "PRESS A KEY";
        port_key_name(it->kind == K_MENUKEY ? s_menu_vk : game_key(s_act[it->arg].index), buf, n);
        return buf;
    }
    return "";
}

static void close_menu(void)
{
    int vk;
    PlatJoy j;
    s_open = 0;
    s_want_open = 0;
    capture_set(-1);
    port_save();
    for (vk = 1; vk < 255; vk++) if (plat_key_down(vk)) s_swallow[vk] = 1;
    for (vk = 0; vk < 2; vk++) {   /* what the game would get, the d-pad's up / down too */
        plat_joy(vk, &j);
        s_joy_swallow[vk] = j.present ? joy_bits(vk, &j) : 0;
    }
    if (s_controls_dirty) {
        s_controls_dirty = 0;
        guest_call(IMGC(0x004070E0u), 0, NULL);
        rt_log("port: controls rebuilt (player 1 device %u)\n", (unsigned)G16(DEVICE_P1));
#if !defined(RALLY_CONSOLE)
        s_padkeys_on = G16(DEVICE_P1) != 0;   /* KEYBOARD ONLY: the controller is player 2's (0x45B760) */
        plat_pad_keys(s_padkeys_on);
#endif
    }
    if (s_pending_cmd && win_main()) win_post(win_main(), WM_COMMAND, s_pending_cmd, 0);
    s_pending_cmd = 0;
}

static void change(const item_t *it, int dir)
{
    switch (it->kind) {
    case K_WINDOW:
        g_port.window = (plat_window_mode() + PLAT_WIN_MODES + dir) % PLAT_WIN_MODES;
        plat_window_set(g_port.window, g_port.wide);
        break;
    case K_WIDE:
        g_port.wide = !g_port.wide;
        if (plat_has_window_modes()) plat_window_set(plat_window_mode(), g_port.wide);
        rnd_set_wide(g_port.wide);
        break;
    case K_DRAW:
        g_port.draw = (g_port.draw + DRAW_LEVELS + dir) % DRAW_LEVELS;
        break;
    case K_SPEED:
        G32(GAME_KMH) = !G32(GAME_KMH);
        g_port.kmh = (int)G32(GAME_KMH);
        break;
    case K_FX: {
        uint32_t a = GAME_EFFECTS + 4u * (uint32_t)it->arg;
        G32(a) = !G32(a);
        break;
    }
    case K_BGM: case K_SFX: {
        int *p = it->kind == K_BGM ? &g_bgm_volume : &g_sfx_volume;
        *p += dir * 10;
        if (*p < 0) *p = 0;
        if (*p > 200) *p = 200;
        break;
    }
    case K_DEVICE: {
        int d = G16(DEVICE_P1) == 0 ? 1 : 0;
        G16(DEVICE_P1) = (uint16_t)d;
        ini_put_string("InputDevice1P", "DeviceSelect", d ? "1" : "0", GAME_INI);
        s_controls_dirty = 1;   /* applied when the menu closes */
        break;
    }
    }
}

static void activate(const item_t *it, int index)
{
    switch (it->kind) {
    case K_BACK: close_menu(); break;
    case K_EXIT:   /* as the window's close box (the Game menu's Exit is not taken on the main menu) */
        close_menu();
        if (win_main()) win_post(win_main(), WM_CLOSE, 0, 0);
        break;
    case K_KEY: case K_MENUKEY: capture_set(index); break;
    case K_KEYRESET: {
        int a;
        for (a = 0; a < NACT; a++) act_set(a, s_act[a].def);
        s_menu_vk = 0x08;
        break;
    }
    case K_TEXT: break;
    default: change(it, 1); break;
    }
}

static int selectable(int pg, int i) { return s_page[pg].it[i].kind != K_TEXT; }

static void open_menu(void)
{
    s_want_open = 1;
    s_want_since = plat_time_us();
    s_pg = 0;
    s_sel = 0;
    capture_set(-1);
}

/* a key event while the menu is up (or the key that opens it): 1 = used */
int menu_key(int vk, int down)
{
    int n;
    const item_t *it;
    if (s_capture >= 0 && s_open) {           /* CONTROLS: the key for the item */
        if (!down) return 1;
        if (vk != 0x1B) {
            it = &s_page[s_pg].it[s_capture];
            if (it->kind == K_MENUKEY) s_menu_vk = vk;
            else act_set(it->arg, vk);
        }
        capture_set(-1);
        return 1;
    }
    if (!s_open && !s_want_open) {
        if (vk != s_menu_vk || !in_main_menu()) return 0;
        if (down) open_menu();
        return 1;
    }
    if (!s_open) return 1;                    /* opening at the next frame */
    if (!down) return 1;
    n = s_page[s_pg].n;
    if (vk == s_menu_vk || vk == 0x1B) { close_menu(); return 1; }
    switch (vk) {
    case 0x26: do s_sel = (s_sel + n - 1) % n; while (!selectable(s_pg, s_sel)); break;   /* up */
    case 0x28: do s_sel = (s_sel + 1) % n; while (!selectable(s_pg, s_sel)); break;       /* down */
    case 0x21: case 0x22: case 0x09: case 'Q': case 'E':                               /* page */
        s_pg = (s_pg + NPAGE + ((vk == 0x21 || vk == 'Q') ? -1 : 1)) % NPAGE;
        n = s_page[s_pg].n;
        for (s_sel = 0; !selectable(s_pg, s_sel); s_sel++) {}
        break;
    case 0x25: case 0x27:                                                              /* left, right */
        it = &s_page[s_pg].it[s_sel];
        if (it->kind == K_BACK || it->kind == K_TEXT) {   /* on BACK: the next page */
            s_pg = (s_pg + NPAGE + (vk == 0x25 ? -1 : 1)) % NPAGE;
            s_sel = s_page[s_pg].n - 1;
        } else if (it->kind != K_KEY && it->kind != K_MENUKEY && it->kind != K_KEYRESET && it->kind != K_EXIT)
            change(it, vk == 0x25 ? -1 : 1);
        break;
    case 0x0D: case 0x20: activate(&s_page[s_pg].it[s_sel], s_sel); break;             /* enter, space */
    }
    return 1;
}

/* the pad (XInput Back / Vita Select opens; d-pad, A, B, LB / RB) */
static void pad_input(void)
{
    static uint32_t prev;
    static int prev_pov = -1;
    PlatJoy j;
    uint32_t b, pr;
    int pov, dir = -1;
    plat_joy(0, &j);
    b = j.present ? j.buttons : 0;
    pov = j.present ? j.pov : -1;
    pr = b & ~prev;
    if (pov != prev_pov && pov >= 0) dir = pov;
    prev = b;
    prev_pov = pov;
    if (s_capture >= 0) {                                  /* B / Back: no new key */
        if (pr & 0x42) capture_set(-1);
        return;
    }
    if (!s_open && !s_want_open) {
        if ((pr & 0x40) && in_main_menu()) open_menu();
        return;
    }
    if (!s_open) return;
    if (pr & 0x40) { close_menu(); return; }               /* Back */
    if (pr & 0x02) { close_menu(); return; }               /* B */
    if (pr & 0x01) menu_key(0x0D, 1);                      /* A */
    if (pr & 0x10) menu_key(0x21, 1);                      /* LB */
    if (pr & 0x20) menu_key(0x22, 1);                      /* RB */
    /* the d-pad sends arrow keys (on Windows not with KEYBOARD ONLY: the
     * controller is player 2's then, and still works this menu) */
#if defined(RALLY_CONSOLE)
    dir = -1;
#else
    if (s_padkeys_on) dir = -1;
#endif
    if (dir == 0) menu_key(0x26, 1);
    else if (dir == 18000) menu_key(0x28, 1);
    else if (dir == 27000) menu_key(0x25, 1);
    else if (dir == 9000) menu_key(0x27, 1);
}

static int font_scale(float avail_h, float rows)
{
    int s = (int)(avail_h / (rows * 11));
    return s < 1 ? 1 : s;
}

static void draw_panel(void)
{
    int ww, wh, i, n = s_page[s_pg].n;
    float scale, lh, pw, ph, px, py, y;
    char buf[32];
    rnd_window_size(&ww, &wh);
    scale = (float)font_scale(wh * 0.85f, MAXROWS + 4);
    lh = 11 * scale;
    pw = 44 * 6 * scale;
    ph = (MAXROWS + 4) * lh;
    if (pw > ww - 8) pw = (float)ww - 8;
    px = (ww - pw) / 2;
    py = (wh - ph) / 2;
    rnd_ui_quad(0, 0, 0, 0, 0, px, py, px + pw, py + ph, 0xC0101830u);
    rnd_ui_quad(0, 0, 0, 0, 0, px, py, px + pw, py + 2 * scale, 0xFFE0B020u);
    {   /* the page: title, Q / E (L / R), dots */
        const char *t = s_page[s_pg].title;
#if defined(__XBOX360__)
        const char *pl = "LB", *pr = "RB";
#elif defined(RALLY_CONSOLE)
        const char *pl = "L", *pr = "R";
#else
        const char *pl = "Q", *pr = "E";
#endif
        ui_text(px + (pw - ui_text_width(t, scale * 1.3f)) / 2, py + lh * 0.5f, t, scale * 1.3f, 0xFFFFFFFFu);
        ui_text(px + 8 * scale, py + lh * 0.6f, pl, scale, 0xA0FFFFFFu);
        ui_text(px + pw - 8 * scale - ui_text_width(pr, scale), py + lh * 0.6f, pr, scale, 0xA0FFFFFFu);
        for (i = 0; i < NPAGE; i++) {
            float cx = px + pw / 2 + (i - (NPAGE - 1) / 2.0f) * 8 * scale;
            rnd_ui_quad(0, 0, 0, 0, 0, cx - 2 * scale, py + lh * 1.75f, cx + 2 * scale, py + lh * 1.75f + 4 * scale,
                        i == s_pg ? 0xFFFFE020u : 0x80FFFFFFu);
        }
    }
    for (i = 0, y = py + lh * 3; i < n; i++, y += lh) {
        const item_t *it = &s_page[s_pg].it[i];
        const char *v;
        uint32_t col = i == s_sel ? 0xFFFFE060u : 0xFFD8D8D8u;
        if (it->kind == K_TEXT) {
            ui_text(px + (pw - ui_text_width(it->label, scale)) / 2, y, it->label, scale, 0xFFFFFFFFu);
            continue;
        }
        if (it->kind == K_BACK) y += lh * 0.5f;
        if (i == s_sel) rnd_ui_quad(0, 0, 0, 0, 0, px + 2 * scale, y - 2 * scale, px + pw - 2 * scale, y + 9 * scale, 0x60FFFFFFu);
        ui_text(px + 6 * scale, y, it->label, scale, col);
        v = item_value(it, buf, sizeof buf);
        if (v[0]) {
            char t[40];
            int arrows = i == s_sel && it->kind != K_KEY && it->kind != K_MENUKEY;
            snprintf(t, sizeof t, arrows ? "< %s >" : "%s", v);
            ui_text(px + pw - 6 * scale - ui_text_width(t, scale), y, t, scale, col);
        }
    }
}

/* on the main menu: which key opens the options, at the upper right (in the
 * black bar beside the 4:3 picture when there is one) */
static void draw_hint(void)
{
    int ww, wh, l, r, i;
    float scale, w = 0, y, x0, bw;
    char key[32];
    const char *lines[4];
    uint64_t t = plat_time_us() / 1000 % 2400;
    uint32_t a = (uint32_t)(t < 1200 ? t : 2400 - t), alpha = 0x90 + a * 0x6F / 1200;
#if defined(__XBOX360__)
    snprintf(key, sizeof key, "BACK");
#elif defined(RALLY_CONSOLE)
    snprintf(key, sizeof key, "SELECT");
#else
    port_key_name(s_menu_vk, key, sizeof key);
#endif
    /* short lines: the widest sets the scale (the Vita's bar is 117 pixels) */
    lines[0] = "PRESS"; lines[1] = key; lines[2] = "FOR"; lines[3] = "OPTIONS";
    rnd_window_size(&ww, &wh);
    rnd_side_bars(&l, &r);
    for (i = 0; i < 4; i++) { float tw = ui_text_width(lines[i], 1); if (tw > w) w = tw; }
    rnd_ui_begin();
    if (r >= w + 8) {                          /* in the bar */
        scale = (float)(int)((r - 8) / w);
        if (scale > wh / 240.0f) scale = (float)(int)(wh / 240.0f);
        if (scale < 1) scale = 1;
        x0 = (float)(ww - r);
        bw = (float)r;
        for (i = 0, y = 10 * scale; i < 4; i++, y += 10 * scale) {
            float tw = ui_text_width(lines[i], scale);
            ui_text(x0 + (bw - tw) / 2, y, lines[i], scale, (alpha << 24) | (i == 1 ? 0xFFE020u : 0xFFFFFFu));
        }
    } else {                                   /* over the picture's corner, one line */
        char one[64];
        float tw;
        snprintf(one, sizeof one, "%s: OPTIONS", key);
        scale = (float)(int)(wh / 480.0f);
        if (scale < 1) scale = 1;
        tw = ui_text_width(one, scale);
        ui_text(ww - r - tw - 6 * scale, 5 * scale, one, scale, (alpha << 24) | 0xFFFFFFu);
    }
    rnd_ui_end();
}

/* the DUMPNOW file (menu_on_present), looked for every 5 s off the game's thread */
static volatile int s_dumpnow;
static void dumpnow_watch(void *arg)
{
    char p[600];
    (void)arg;
    snprintf(p, sizeof p, "%sDUMPNOW", plat_data_dir());
    for (;;) {
        FILE *f;
        plat_sleep_us(5000000);
        f = fopen(p, "rb");
        if (f) { fclose(f); remove(p); s_dumpnow = 1; }
    }
}

/* the game shows a frame: the widescreen of the next ones; open the menu
 * over it if asked, else the hint (before the swap) */
void menu_on_present(void)
{
    uint32_t m = mode();
    apply_game_settings();
    {
        static uint32_t last = 0xFFFFFFFFu;
        if (m != last) {
            static int lb = -1;
            static unsigned lb_addr, lb_len;
            rt_log("game mode %u at %u ms\n", m, (unsigned)(plat_time_us() / 1000));
            last = m;
            if (lb < 0) {   /* RALLY_LOG_BYTES=address:count - those bytes at each mode change (debug) */
                const char *e = getenv("RALLY_LOG_BYTES");
                lb = e && sscanf(e, "%x:%x", &lb_addr, &lb_len) == 2;
            }
            if (lb) {
                char line[1200];
                unsigned i;
                int k = 0;
                for (i = 0; i < lb_len && i < 256; i++) {
                    if (i % 16 == 0) k += snprintf(line + k, sizeof line - k, "\n  %06X:", lb_addr + i);
                    k += snprintf(line + k, sizeof line - k, " %02X", MEM8(IMG(lb_addr + i)));
                }
                rt_log("bytes:%s\n", line);
            }
        }
    }
    /* Hor+ 3D only where a course is on screen (a race, the attract race,
     * replays, the ending's replay with the credits: its sky or the course
     * was drawn);
     * title, menus, car selection, ranking stay 4:3. The HUD goes to the
     * edges in a race. */
    if (getenv("RALLY_LOG_CMDS") && m == MODE_RACE) {   /* the view blocks' command windows filling up (debug) */
        static unsigned frames, full[2], peak[2], gpk[2];
        static uint64_t last;
        static const uint32_t vb[2] = { 0x00A7C500u, 0x00A7CD00u };
        int b;
        frames++;
        for (b = 0; b < 2; b++) {
            unsigned end = G16(vb[b] + 0x88), max = G16(vb[b] + 0x8A);
            if (end + 8 >= max) full[b]++;
            if (end > peak[b]) peak[b] = end;
            if (G16(vb[b] + 0x90) > gpk[b]) gpk[b] = G16(vb[b] + 0x90);
        }
        if (plat_time_us() - last > 1000000) {
            last = plat_time_us();
            rt_log("cmd windows: A peak %u/%u full %u, B peak %u/%u full %u (of %u frames); band %d; gouraud %u %u\n", peak[0], G16(0x00A7C58Au),
                   full[0], peak[1], G16(0x00A7CD8Au), full[1], frames, G16(0x00A7C518u), gpk[0], gpk[1]);
            frames = full[0] = full[1] = peak[0] = peak[1] = gpk[0] = gpk[1] = 0;
        }
    }
    {   /* RALLY_GOTO_MODE=seconds:mode - set the game mode once (debug: e.g. 73, the ending) */
        static int sec = -2, gm;
        if (sec == -2) {
            const char *e = getenv("RALLY_GOTO_MODE");
            sec = -1;
            if (e) sscanf(e, "%d:%d", &sec, &gm);
        }
        if (sec >= 0 && plat_time_us() >= (uint64_t)sec * 1000000u) {
            rt_log("debug: game mode %u -> %d\n", m, gm);
            G32(GAME_MODE) = (uint32_t)gm;
            sec = -1;
        }
    }
    {   /* RALLY_POKE8=seconds:address:bits - OR bits into a byte every frame
         * from then on (debug: e.g. 50:9EB10D:2, the championship won, to
         * reach the ending from the next race end) */
        static int sec = -2;
        static unsigned addr, bits;
        if (sec == -2) {
            const char *e = getenv("RALLY_POKE8");
            sec = -1;
            if (e) sscanf(e, "%d:%x:%x", &sec, &addr, &bits);
        }
        if (sec >= 0 && plat_time_us() >= (uint64_t)sec * 1000000u && addr)
            MEM8(IMG(addr)) |= (uint8_t)bits;
    }
    {   /* RALLY_SET8=seconds[-until]:address=value,... - set bytes every
         * frame from then on, or until then (debug: e.g. hold the race clock) */
        static int sec = -2, until = 0x7FFFFFFF, n;
        static unsigned addr[16], val[16];
        if (sec == -2) {
            const char *e = getenv("RALLY_SET8"), *p;
            sec = -1;
            if (e && sscanf(e, "%d-%d", &sec, &until) >= 1 && (p = strchr(e, ':')) != NULL)
                while (n < 16 && sscanf(p + 1, "%x=%x", &addr[n], &val[n]) == 2) {
                    n++;
                    if (!(p = strchr(p + 1, ','))) break;
                }
        }
        if (sec >= 0 && plat_time_us() >= (uint64_t)sec * 1000000u && plat_time_us() < (uint64_t)until * 1000000u) {
            int i;
            for (i = 0; i < n; i++) MEM8(IMG(addr[i])) = (uint8_t)val[i];
        }
    }
    {   /* the ending's flow, for the log: the result screens' dispatcher
         * (0x84D570), the credits flag (0x574A48, the sprite set 0x5749F0)
         * and, in modes 72/73, the script's state function (0xA4B11C) */
        static uint32_t d0 = 0xDEADBEEFu, c0 = 0xDEADBEEFu, s0 = 0xDEADBEEFu;
        uint32_t d = MEM32(IMG(0x0084D570u)), c = MEM16(IMG(0x00574A48u)), s = rally_va(MEM32(IMG(0x00A4B11Cu)));
        if (d != d0 || c != c0 || ((m == 72 || m == 73) && s != s0)) {
            if (m == 72 || m == 73 || c || c != c0)
                rt_log("ending: mode %u, dispatch 0x%X, credits %u (sprites %s), state 0x%08X\n", m, d, c,
                       MEM32(IMG(0x005749F0u)) ? "on" : "off", s);
            d0 = d; c0 = c; s0 = s;
        }
    }
    if (m == 73) {   /* the VDP1 command list (0xA6B100, walked as 0x463460 does): what a replay draws */
        static unsigned frames, n2, n4, n4g, nall;
        unsigned d3d_tex, d3d_flat;
        uint32_t p = IMG(0x00A6B100u), stack[16];
        int sp = 0, i;
        for (i = 0; i < 4000 && !(MEM16(p) & 0x8000); i++) {
            uint32_t c = MEM16(p), jm = c & 0x7000, next = p + 0x20, link = IMG(0x00A6B100u) + (MEM16(p + 2) & 0xFFFCu) * 8u;
            int draw = 1;
            switch (jm) {
            case 0x1000: if (!MEM16(p + 2)) { i = 4000; continue; } next = link; break;
            case 0x2000: if (sp < 16) stack[sp++] = p + 0x20; next = link; break;
            case 0x3000: next = sp ? stack[--sp] : p + 0x20; break;
            case 0x4000: draw = 0; break;
            case 0x5000: if (!MEM16(p + 2)) { i = 4000; continue; } draw = 0; next = link; break;
            case 0x6000: if (sp < 16) stack[sp++] = p + 0x20; draw = 0; next = link; break;
            case 0x7000: draw = 0; next = sp ? stack[--sp] : p + 0x20; break;
            }
            if (draw && !(c & 8)) {
                if (!(c & 4) && (c & 15) == 2) n2++;
                else if ((c & 4) && (c & 15) == 4) { if (MEM16(p + 4) & 0x100) n4g++; else n4++; }
            }
            nall++;
            p = next;
        }
        d3d_frame_counts(&d3d_tex, &d3d_flat);
        if (++frames >= 150) {
            rt_log("ending: VDP1 a frame: %u commands, %u sprites (2), %u polygons (4), %u gouraud (4); D3D draws %u textured, %u flat\n",
                   nall / frames, n2 / frames, n4 / frames, n4g / frames, d3d_tex / frames, d3d_flat / frames);
            frames = n2 = n4 = n4g = nall = 0;
            d3d_frame_counts(NULL, NULL);
        }
    }
    if (m == 72 || m == 73) {   /* the ending's staff roll (Saturn ending_main: its state 0xA7B120 = 0x060D0020,
                                 * page 0xA7B2C0, frames a page 0xA7B2C8); it pages on only while 0xA55B06 is 0
                                 * (0x46DA3F), bit 0x800 of 0xA55AA0 skips it; the pad words the game reads */
        static char last[200];
        char now[200];
        snprintf(now, sizeof now, "staff state 0x%08X, page %d, per page %d, hold %d, skip 0x%04X, pad 0x%04X/0x%04X",
                 rally_va(MEM32(IMG(0x00A7B120u))), (int)MEM32(IMG(0x00A7B2C0u)), (int)MEM32(IMG(0x00A7B2C8u)),
                 (int16_t)MEM16(IMG(0x00A55B06u)), MEM16(IMG(0x00A55AA0u)), MEM16(IMG(0x00A55A90u)), MEM16(IMG(0x00A55A94u)));
        if (strcmp(now, last)) { rt_log("ending: %s\n", now); strcpy(last, now); }
    }
    if (m == 73) {   /* the staff roll's end: 0x46DB0F fades the screen to black (0x40D033, 12 a step),
                      * 0x46DC23 holds it 60 frames, then the name entry. The CD is stopped only
                      * then (mode 72, the next track 0.4 s later): the music fades with the
                      * picture instead. */
        static uint32_t prev;
        uint32_t st = rally_va(MEM32(IMG(0x00A7B120u)));
        int end = st == 0x0046DB0Fu || st == 0x0046DC23u;
        if (end && prev != 0x0046DB0Fu && prev != 0x0046DC23u) {
            rt_log("ending: the roll fades out, the music with it\n");
            audio_music_fade_out(1500);
        }
        prev = st;
    }
    if (m == 72 || m == 73) {   /* the sprite pass's switches for the replay's HUD (0x489360), on change */
        static char last[160];
        char now[160];
        snprintf(now, sizeof now, "hud %u, 5930 %u, a28 %u, a38 %u, a3c %u, 5960 %u, 590e %u, a04 %u, a00 %u, flag %u",
                 MEM16(IMG(0x005749FCu)), MEM8(IMG(0x00A55930u)), MEM16(IMG(0x00574A28u)), MEM16(IMG(0x00574A38u)),
                 MEM16(IMG(0x00574A3Cu)), MEM16(IMG(0x00A55960u)), MEM8(IMG(0x00A5590Eu)), MEM16(IMG(0x00574A04u)),
                 MEM16(IMG(0x00574A00u)), MEM8(IMG(0x009EB10Du)));
        if (strcmp(now, last)) { rt_log("ending: %s\n", now); strcpy(last, now); }
    }
    {   /* a file DUMPNOW in the data folder (made by hand, e.g. in Vita3K's
         * ux0): the game's state, the last returns that went elsewhere and
         * the sampled functions to the log, then the file is removed. Looked
         * for by a thread of its own: on the Vita a file access from the
         * game's thread waits behind the race music's read (~0.2 s). */
        static int started;
        if (!started) { started = 1; plat_thread_start(dumpnow_watch, NULL); }
        if (s_dumpnow) {
            void ret_ring_dump(void);          /* rt_core.c */
            void perf_samples_now(void);       /* perf.c */
            s_dumpnow = 0;
            {
                rt_log("dump: mode %u, dispatch 0x%X, state 0x%08X, credits %u, hud %u, a38 %u, flag %u\n", m,
                       MEM32(IMG(0x0084D570u)), rally_va(MEM32(IMG(0x00A4B11Cu))), MEM16(IMG(0x00574A48u)),
                       MEM16(IMG(0x005749FCu)), MEM16(IMG(0x00574A38u)), MEM8(IMG(0x009EB10Du)));
                ret_ring_dump();
                perf_samples_now();
            }
        }
    }
    {   /* RALLY_SET_STATE=seconds:va - the script's state function
         * (0xA4B11C) set once (debug: 4C1270 starts the ending's credits) */
        static int sec = -2;
        static unsigned va;
        if (sec == -2) {
            const char *e = getenv("RALLY_SET_STATE");
            sec = -1;
            if (e) sscanf(e, "%d:%x", &sec, &va);
        }
        if (sec >= 0 && plat_time_us() >= (uint64_t)sec * 1000000u) {
            rt_log("debug: state 0x%08X -> 0x%08X\n", rally_va(MEM32(IMG(0x00A4B11Cu))), va);
            MEM32(IMG(0x00A4B11Cu)) = IMGC(va);
            sec = -1;
        }
    }
    {   /* RALLY_MEMSNAP=seconds:count, or a file MEMSNAP in the data folder
         * holding seconds:count (consoles) - from then on, once a second, the
         * image's data 0x570000..0xC00000 to memsnap_N.bin (debug) */
        static int sec = -2, count, done;
        static char dir[600];
        if (sec == -2) {
            const char *e = getenv("RALLY_MEMSNAP");
            char buf[32] = "";
            sec = -1;
            if (!e) {
                FILE *mf;
                snprintf(dir, sizeof dir, "%sMEMSNAP", plat_data_dir());
                mf = fopen(dir, "rb");
                dir[0] = 0;
                if (mf) {
                    size_t k = fread(buf, 1, sizeof buf - 1, mf);
                    buf[k] = 0;
                    fclose(mf);
                    e = buf;
                    snprintf(dir, sizeof dir, "%s", plat_data_dir());
                }
            }
            if (e) {   /* "seconds:count" (no sscanf: it would store native ints on the Xbox 360) */
                sec = atoi(e);
                e = strchr(e, ':');
                count = e ? atoi(e + 1) : 1;
            }
        }
        if (sec >= 0 && done < count && plat_time_us() >= (uint64_t)(sec + done) * 1000000u) {
            char name[700];
            FILE *f;
            snprintf(name, sizeof name, "%smemsnap_%d.bin", dir, done);
            f = fopen(name, "wb");
            if (f) { fwrite((void *)(uintptr_t)IMG(0x570000u), 1, 0xC00000u - 0x570000u, f); fclose(f); }
            rt_log("debug: %s, game mode %u\n", name, m);
            done++;
        }
    }
    if (m != 72 && m != 73) s_ceremony_models = 0;
    {   /* The time attack's ghost: the race records its input words from
         * [0xA55B80] (Saturn [0x060AAA5C]) = 0xB8A900, and the stored run
         * (DESERT.GST ...) is written from there. A record's replay points it
         * at the stored run instead and sets [0xA53D17] (0x060A8C17), which
         * makes the next race keep it; the return to the records screen
         * clears it. Left set (console test 8: a time attack after other
         * screens), the run went into the stored run and the file was
         * saved with what lay at 0xB8A900 (the attract demo's data): the
         * ghost then drove that. A race that is not a replay ([0xA55910] !=
         * 2) never keeps it. */
        static uint32_t last_start;
        static int last_flag = -1;
        int flag = MEM8(IMG(0x00A53D17u));
        uint32_t start = MEM32(IMG(0x00A55B80u));
        if (flag != last_flag || start != last_start) {
            rt_log("ghost: replay flag %d, recording from 0x%08X (mode %u)\n", flag, rally_va(start), m);
            last_flag = flag;
            last_start = start;
        }
        if (flag == 1 && MEM8(IMG(0x00A55910u)) != 2 && (m == 13 || m == 15 || m == 46 || m == 71)) {
            rt_log("ghost: the replay flag was left set for a race that records: cleared\n");
            MEM8(IMG(0x00A53D17u)) = 0;
            MEM32(IMG(0x00A55B80u)) = IMG(0x00B8A900u);
        }
    }
    {   /* The main menu's "Link Game" (item 3: network / serial play, not in
         * the port, and it crashed the Vita) is passed over: the cursor
         * ([0xA539A6], the last frame's at [0xA539A8]) and the menu's saved
         * choice ([0xA5397A], what the cursor comes back to) go on to Car
         * Settings going down, to 2 Player Battle going up. Only on the main
         * menu itself: in its sub-menus the saved choice is another item. */
        static int last = -1;
        if (m == MODE_MAIN_MENU) {
            int c = (int)G16(0x00A539A6u);
            if (c == 3 && (int)G16(0x00A5397Au) == 3) {
                int n = last == 4 ? 2 : 4;
                G16(0x00A539A6u) = (uint16_t)n;
                G16(0x00A539A8u) = (uint16_t)n;
                G16(0x00A5397Au) = (uint16_t)n;
                c = n;
            }
            last = c;
        } else last = -1;
    }
    rnd_frame_wide(g_port.wide && (m == MODE_RACE || d3d_sky_seen() || course_seen() || (m == MODE_ATTRACT && G32(RACE_SKY_LOADED)) ||
                                   s_ceremony_models),
                   m == MODE_RACE);
    view_band();
    draw_pressure();
    if (s_want_open) {
        rnd_capture();
        s_want_open = 0;
        s_open = 1;
        rt_log("menu: open\n");
    }
    if (!s_open && in_main_menu()) draw_hint();
}

/* every pump: the pad; while the menu is up (the game paused) draw it, ~60
 * times a second */
void menu_tick(void)
{
    static uint64_t last;
    uint64_t now = plat_time_us();
    pad_input();
    if (s_want_open && now - s_want_since > 200000) {   /* nothing presented meanwhile: open anyway */
        s_want_open = 0;
        s_open = 1;
    }
    if (s_capture >= 0 && now - s_capture_at > 6000000) capture_set(-1);   /* nothing pressed */
    if (!s_open || now - last < 16000) return;
    last = now;
    rnd_begin_frame();
    rnd_ui_begin();
    rnd_draw_capture(0xFF707070u);
    draw_panel();
    rnd_ui_end();
    plat_swap();
}
