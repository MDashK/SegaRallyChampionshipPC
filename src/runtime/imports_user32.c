/* imports_user32.c - USER32 for the game: a small portable window manager.
 *
 * Windows, classes and the message queue are runtime data; window and
 * dialog procedures are the game's own code, called through guest_call().
 * Nothing is drawn by this file: the game runs full screen on DirectDraw,
 * which the runtime presents with GL. Keyboard events from the platform
 * become WM_KEYDOWN/WM_CHAR, so the game's accelerators (F-keys) and name
 * entry work as on Windows. Menus and dialogs exist as state: a modal
 * dialog is answered at once as if the user pressed Cancel.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rally.h"
#include "plat.h"
#include "res.h"
#include "win.h"
#include "audio.h"
#include "port.h"


static int s_scr_w = 640, s_scr_h = 480;
void win_screen_size(int *w, int *h) { *w = s_scr_w; *h = s_scr_h; }
void win_set_screen_size(int w, int h) { s_scr_w = w; s_scr_h = h; }

/* ---- classes and windows -------------------------------------------------- */
typedef struct {
    char name[64];
    uint32_t proc, menuname, style, atom;
} wclass_t;
#define MAX_CLASSES 16
static wclass_t s_classes[MAX_CLASSES];
static int s_nclasses;

#define MAX_ITEMS_LB 64
typedef struct {
    int used;
    uint32_t proc;              /* guest window procedure, 0 = built-in control */
    uint32_t dlgproc;           /* dialogs: the game's dialog procedure */
    int is_dialog, ended;
    uint32_t dlg_result;
    uint32_t style, exstyle, parent, id, menu, userdata, ctlclass;
    uint32_t dwl[3];            /* DWL_MSGRESULT, DWL_DLGPROC, DWL_USER */
    int x, y, w, h;
    int visible, enabled, invalid;
    int checked;
    int nitems, cursel, pos;    /* list/combo boxes, trackbars */
    uint32_t itemdata[MAX_ITEMS_LB];
    char itemtext[MAX_ITEMS_LB][48];
    char cls[64];
    char text[256];
} wnd_t;
#define MAX_WND 128
static wnd_t s_wnd[MAX_WND];
static uint32_t s_main, s_focus;

static wnd_t *wnd(uint32_t h)
{
    uint32_t i = (h - HWND_BASE) >> 4;
    if (h < HWND_BASE || (h & 15) || i >= MAX_WND || !s_wnd[i].used) return NULL;
    return &s_wnd[i];
}
static uint32_t hwnd_of(wnd_t *w) { return HWND_BASE + (uint32_t)(w - s_wnd) * 16u; }
uint32_t win_main(void) { return s_main; }

static wclass_t *find_class(uint32_t name)
{
    int i;
    for (i = 0; i < s_nclasses; i++) {
        if (name <= 0xFFFF) { if (s_classes[i].atom == name) return &s_classes[i]; }
        else if (!strcasecmp_portable(s_classes[i].name, (const char *)(uintptr_t)name)) return &s_classes[i];
    }
    return NULL;
}

/* ---- the message queue ----------------------------------------------------- */
typedef struct { uint32_t hwnd, msg, wp, lp, time, x, y; } msg_t;   /* MSG */
#define QSIZE 256
static msg_t s_q[QSIZE];
static int s_qhead, s_qn;
static int s_quit_posted;
static uint32_t s_quit_code;

static uint32_t now_ms(void) { return (uint32_t)(plat_time_us() / 1000u); }

void win_post(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp)
{
    msg_t *m;
    if (s_qn == QSIZE) { rt_log("user32: message queue full, dropping 0x%X\n", msg); return; }
    m = &s_q[(s_qhead + s_qn++) % QSIZE];
    m->hwnd = hwnd; m->msg = msg; m->wp = wp; m->lp = lp; m->time = now_ms(); m->x = m->y = 0;
}

static uint32_t def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
static uint32_t control_proc(wnd_t *w, uint32_t msg, uint32_t wp, uint32_t lp);

static uint32_t call_proc(uint32_t proc, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp)
{
    uint32_t a[4];
    a[0] = hwnd; a[1] = msg; a[2] = wp; a[3] = lp;
    return guest_call(proc, 4, a);
}

/* The keys' way in, for the log (the Xbox 360's START was not taken by the
 * attract demo on the console while Xenia's was): the events from the
 * platform, the key messages handed to the game, GetAsyncKeyState's answers.
 * The first ones only. */
static int s_keytrace = 150;
#define KEYTRACE(...) do { if (s_keytrace > 0) { s_keytrace--; rt_log(__VA_ARGS__); } } while (0)

uint32_t win_send(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp)
{
    wnd_t *w = wnd(hwnd);
    if (msg >= 0x100 && msg <= 0x105) {   /* WM_KEYDOWN .. WM_SYSKEYUP */
        uint32_t r;
        if (!w) { KEYTRACE("keys: msg 0x%X vk 0x%02X to 0x%X: no such window\n", msg, wp, hwnd); return 0; }
        r = w->is_dialog ? 0 : w->proc ? call_proc(w->proc, hwnd, msg, wp, lp) : control_proc(w, msg, wp, lp);
        if (!w->is_dialog) {
            KEYTRACE("keys: msg 0x%X vk 0x%02X to 0x%X (proc 0x%08X) -> %u, mode %u\n", msg, wp, hwnd,
                     rally_va(w->proc), r, MEM32(IMG(0x005747D8u)));
            return r;
        }
    }
    if (!w) return 0;
    if (w->is_dialog) {
        uint32_t r = w->dlgproc ? call_proc(w->dlgproc, hwnd, msg, wp, lp) : 0;
        if (msg == WM_INITDIALOG) return r;
        if (r) return w->dwl[0];
        return def_window_proc(hwnd, msg, wp, lp);
    }
    if (w->proc) return call_proc(w->proc, hwnd, msg, wp, lp);
    return control_proc(w, msg, wp, lp);
}

/* ---- timers ---------------------------------------------------------------- */
typedef struct { int used; uint32_t hwnd, id, period, proc, due; } timer_t_;
static timer_t_ s_timers[16];

/* ---- windows ---------------------------------------------------------------- */
static uint32_t s_cs[12];   /* CREATESTRUCTA */

static wnd_t *wnd_new(void)
{
    int i;
    for (i = 0; i < MAX_WND; i++)
        if (!s_wnd[i].used) {
            memset(&s_wnd[i], 0, sizeof s_wnd[i]);
            s_wnd[i].used = 1;
            s_wnd[i].enabled = 1;
            return &s_wnd[i];
        }
    rt_fatal("user32: too many windows");
    return NULL;
}

static void show(wnd_t *w, int on)
{
    int was = w->visible;
    w->visible = on;
    if (on && !was) {
        uint32_t h = hwnd_of(w);
        w->invalid = 1;
        win_send(h, WM_SHOWWINDOW, 1, 0);
        if (h == s_main) {
            /* the game counts itself active only on WM_ACTIVATEAPP with
             * itself in the foreground (GetForegroundWindow) */
            win_send(h, WM_ACTIVATEAPP, 1, 0);
            win_send(h, WM_ACTIVATE, 1, 0);
            s_focus = h;
            win_send(h, WM_SETFOCUS, 0, 0);
            plat_show();
        }
    }
}

static uint32_t create_window(uint32_t exstyle, uint32_t cls, uint32_t name, uint32_t style,
                              int x, int y, int cx, int cy, uint32_t parent, uint32_t menu, uint32_t param)
{
    wclass_t *c = find_class(cls);
    wnd_t *w = wnd_new();
    uint32_t h = hwnd_of(w);
    w->proc = c ? c->proc : 0;
    w->style = style & ~0x10000000u;     /* WS_VISIBLE: shown after WM_CREATE */
    w->exstyle = exstyle;
    w->parent = parent;
    if (style & 0x40000000u) w->id = menu; else w->menu = menu;   /* WS_CHILD: the menu is the id */
    w->x = x == (int)0x80000000 ? 0 : x;
    w->y = y == (int)0x80000000 ? 0 : y;
    w->w = cx == (int)0x80000000 ? s_scr_w : cx;
    w->h = cy == (int)0x80000000 ? s_scr_h : cy;
    if (cls > 0xFFFF) snprintf(w->cls, sizeof w->cls, "%s", (const char *)(uintptr_t)cls);
    else snprintf(w->cls, sizeof w->cls, "#%u", cls);
    if (name) snprintf(w->text, sizeof w->text, "%s", (const char *)(uintptr_t)name);
    if (!parent && !s_main && w->proc) s_main = h;
    if (w->proc) {
        s_cs[0] = param; s_cs[1] = IMG(0x400000); s_cs[2] = menu; s_cs[3] = parent;
        s_cs[4] = (uint32_t)w->h; s_cs[5] = (uint32_t)w->w; s_cs[6] = (uint32_t)w->y; s_cs[7] = (uint32_t)w->x;
        s_cs[8] = style; s_cs[9] = name; s_cs[10] = cls; s_cs[11] = exstyle;
        if (!win_send(h, WM_NCCREATE, 0, (uint32_t)(uintptr_t)s_cs) ||
            win_send(h, WM_CREATE, 0, (uint32_t)(uintptr_t)s_cs) == 0xFFFFFFFFu) {
            if (s_main == h) s_main = 0;
            w->used = 0;
            return 0;
        }
    }
    if (style & 0x10000000u) { w->style |= 0x10000000u; show(w, 1); }
    rt_log("user32: window %08X \"%s\" class %s\n", h, w->text, w->cls);
    return h;
}

static void destroy_window(uint32_t h)
{
    wnd_t *w = wnd(h);
    int i;
    if (!w) return;
    for (i = 0; i < MAX_WND; i++)
        if (s_wnd[i].used && s_wnd[i].parent == h) destroy_window(hwnd_of(&s_wnd[i]));
    for (i = 0; i < 16; i++)
        if (s_timers[i].used && s_timers[i].hwnd == h) s_timers[i].used = 0;
    win_send(h, WM_DESTROY, 0, 0);
    win_send(h, WM_NCDESTROY, 0, 0);
    w->used = 0;
    if (s_focus == h) s_focus = s_main;
    if (s_main == h) s_main = 0;
}

static uint32_t def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp)
{
    wnd_t *w = wnd(hwnd);
    switch (msg) {
    case WM_NCCREATE: return 1;
    case WM_CLOSE: destroy_window(hwnd); return 0;
    case WM_PAINT: if (w) w->invalid = 0; return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT:
        if (w) snprintf(w->text, sizeof w->text, "%s", lp ? (const char *)(uintptr_t)lp : "");
        return 1;
    case WM_GETTEXT:
        if (!w || !wp) return 0;
        snprintf((char *)(uintptr_t)lp, wp, "%s", w->text);
        return (uint32_t)strlen((char *)(uintptr_t)lp);
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == 0xF060) win_post(hwnd, WM_CLOSE, 0, 0);   /* SC_CLOSE */
        return 0;
    case WM_SETCURSOR: return 0;
    }
    return 0;
}

/* built-in controls (dialog items): buttons, list/combo boxes, edits, trackbars */
static uint32_t control_proc(wnd_t *w, uint32_t msg, uint32_t wp, uint32_t lp)
{
    switch (msg) {
    case 0x00F0: return (uint32_t)w->checked;                 /* BM_GETCHECK */
    case 0x00F1: w->checked = (int)wp; return 0;              /* BM_SETCHECK */
    case 0x0143: case 0x0180:                                 /* CB_/LB_ADDSTRING */
        if (w->nitems >= MAX_ITEMS_LB) return 0xFFFFFFFFu;
        snprintf(w->itemtext[w->nitems], sizeof w->itemtext[0], "%s", lp ? (const char *)(uintptr_t)lp : "");
        w->itemdata[w->nitems] = 0;
        return (uint32_t)w->nitems++;
    case 0x014B: case 0x0184: w->nitems = 0; w->cursel = -1; return 0;   /* RESETCONTENT */
    case 0x0146: case 0x018B: return (uint32_t)w->nitems;                /* GETCOUNT */
    case 0x014E: case 0x0186:                                            /* SETCURSEL */
        w->cursel = (int)wp < w->nitems ? (int)wp : -1;
        return w->cursel < 0 ? 0xFFFFFFFFu : (uint32_t)w->cursel;
    case 0x0147: case 0x0188: return (uint32_t)w->cursel;                /* GETCURSEL */
    case 0x0148: case 0x0189:                                            /* GETLBTEXT / GETTEXT */
        if ((int)wp < 0 || (int)wp >= w->nitems || !lp) return 0xFFFFFFFFu;
        strcpy((char *)(uintptr_t)lp, w->itemtext[wp]);
        return (uint32_t)strlen(w->itemtext[wp]);
    case 0x0150: case 0x0199:                                            /* GETITEMDATA */
        return (int)wp >= 0 && (int)wp < w->nitems ? w->itemdata[wp] : 0xFFFFFFFFu;
    case 0x0151: case 0x019A:                                            /* SETITEMDATA */
        if ((int)wp >= 0 && (int)wp < w->nitems) w->itemdata[wp] = lp;
        return 0;
    case 0x0400: return (uint32_t)w->pos;                                /* TBM_GETPOS */
    case 0x0405: w->pos = (int)lp; return 0;                             /* TBM_SETPOS */
    }
    return def_window_proc(hwnd_of(w), msg, wp, lp);
}

/* ---- dialog templates ------------------------------------------------------- */
static const uint8_t *sz_or_ord(const uint8_t *p, char *out, int n, uint32_t *ord)
{
    int k = 0;
    if (ord) *ord = 0;
    if (out && n) out[0] = 0;
    if (p[0] == 0xFF && p[1] == 0xFF) { if (ord) *ord = p[2] | (p[3] << 8); return p + 4; }
    while (p[0] | p[1]) {
        if (out && k < n - 1) out[k++] = (char)p[0];
        p += 2;
    }
    if (out && n) out[k] = 0;
    return p + 2;
}

static uint32_t create_dialog(uint32_t tmpl, uint32_t parent, uint32_t dlgproc, uint32_t param)
{
    const uint8_t *p = (const uint8_t *)(uintptr_t)tmpl;
    int ex = p[0] == 1 && p[1] == 0 && p[2] == 0xFF && p[3] == 0xFF;
    uint32_t style, exstyle, n, i, h;
    wnd_t *d;
    if (ex) {
        exstyle = *(const uint32_t *)(p + 8); style = *(const uint32_t *)(p + 12); n = *(const uint16_t *)(p + 16);
        p += 26;
    } else {
        style = *(const uint32_t *)p; exstyle = *(const uint32_t *)(p + 4); n = *(const uint16_t *)(p + 8);
        p += 18;
    }
    d = wnd_new();
    h = hwnd_of(d);
    d->is_dialog = 1;
    d->dlgproc = dlgproc;
    d->dwl[1] = dlgproc;
    d->style = style & ~0x10000000u;
    d->exstyle = exstyle;
    d->parent = parent;
    p = sz_or_ord(p, NULL, 0, NULL);                       /* menu */
    p = sz_or_ord(p, NULL, 0, NULL);                       /* class */
    p = sz_or_ord(p, d->text, sizeof d->text, NULL);       /* title */
    strcpy(d->cls, "#32770");
    if (style & 0x48) {                                    /* DS_SETFONT / DS_SHELLFONT */
        p += ex ? 6 : 2;
        p = sz_or_ord(p, NULL, 0, NULL);
    }
    for (i = 0; i < n; i++) {
        wnd_t *c;
        uint32_t ord;
        p = (const uint8_t *)(((uintptr_t)p + 3) & ~(uintptr_t)3);
        c = wnd_new();
        c->parent = h;
        if (ex) {
            c->exstyle = *(const uint32_t *)(p + 4); c->style = *(const uint32_t *)(p + 8);
            c->id = *(const uint32_t *)(p + 20);
            p += 24;
        } else {
            c->style = *(const uint32_t *)p; c->exstyle = *(const uint32_t *)(p + 4);
            c->id = *(const uint16_t *)(p + 16);
            p += 18;
        }
        c->visible = (c->style & 0x10000000u) != 0;
        c->cursel = -1;
        p = sz_or_ord(p, c->cls, sizeof c->cls, &ord);
        if (ord) { c->ctlclass = ord; snprintf(c->cls, sizeof c->cls, "#%u", ord); }
        p = sz_or_ord(p, c->text, sizeof c->text, NULL);
        p += 2 + *(const uint16_t *)p;                     /* creation data */
    }
    if (!wnd(h)) return 0;
    rt_log("user32: dialog %08X \"%s\" (%u controls)\n", h, d->text, n);
    if (win_send(h, WM_INITDIALOG, 0, param)) {}
    if (style & 0x10000000u) d->visible = 1;
    return h;
}

/* ---- menus ------------------------------------------------------------------- */
typedef struct { uint32_t id, flags, sub; char text[64]; } mitem_t;
#define MAX_MENU_ITEMS 48
typedef struct { int used, n; mitem_t it[MAX_MENU_ITEMS]; } menu_t;
#define MAX_MENUS 64
static menu_t s_menus[MAX_MENUS];

static menu_t *menu(uint32_t h)
{
    uint32_t i = (h - HMENU_BASE) >> 4;
    if (h < HMENU_BASE || i >= MAX_MENUS || !s_menus[i].used) return NULL;
    return &s_menus[i];
}

static uint32_t menu_new(void)
{
    int i;
    for (i = 0; i < MAX_MENUS; i++)
        if (!s_menus[i].used) {
            memset(&s_menus[i], 0, sizeof s_menus[i]);
            s_menus[i].used = 1;
            return HMENU_BASE + (uint32_t)i * 16u;
        }
    rt_log("user32: too many menus\n");
    return 0;
}

static const uint8_t *parse_menu(const uint8_t *p, uint32_t hm)
{
    menu_t *m = menu(hm);
    for (;;) {
        uint32_t flags = *(const uint16_t *)p, id = 0;
        mitem_t *it = m && m->n < MAX_MENU_ITEMS ? &m->it[m->n++] : NULL;
        p += 2;
        if (!(flags & 0x10)) { id = *(const uint16_t *)p; p += 2; }
        p = sz_or_ord(p, it ? it->text : NULL, it ? (int)sizeof it->text : 0, NULL);
        if (it) { it->id = id; it->flags = flags & ~0x80u; it->sub = 0; }
        if (flags & 0x10) {
            uint32_t sub = menu_new();
            if (it) it->sub = sub;
            p = parse_menu(p, sub);
        }
        if (flags & 0x80) break;                             /* MF_END */
    }
    return p;
}

uint32_t user_load_menu(const res_module_t *mod, uint32_t name)
{
    const uint8_t *p = res_find(mod, RT_MENU_, name, NULL);
    uint32_t hm;
    if (!p) { rt_log("user32: menu %u not found\n", name); return 0; }
    hm = menu_new();
    parse_menu(p + 4 + *(const uint16_t *)(p + 2), hm);
    return hm;
}

static void menu_free(uint32_t hm)
{
    menu_t *m = menu(hm);
    int i;
    if (!m) return;
    for (i = 0; i < m->n; i++) if (m->it[i].sub) menu_free(m->it[i].sub);
    m->used = 0;
}

/* the item by command id (searching submenus) or by position */
static mitem_t *menu_item(uint32_t hm, uint32_t idpos, uint32_t flags)
{
    menu_t *m = menu(hm);
    int i;
    if (!m) return NULL;
    if (flags & 0x400) return idpos < (uint32_t)m->n ? &m->it[idpos] : NULL;   /* MF_BYPOSITION */
    for (i = 0; i < m->n; i++) {
        mitem_t *r;
        if (!m->it[i].sub && m->it[i].id == idpos) return &m->it[i];
        if (m->it[i].sub && (r = menu_item(m->it[i].sub, idpos, flags)) != NULL) return r;
    }
    return NULL;
}

/* ---- accelerators ------------------------------------------------------------ */
static const uint8_t *s_accel[8];
static int s_naccel;

/* ---- the queue pump ------------------------------------------------------------ */
static int s_quit_sent;
static uint8_t s_async_pressed[256];   /* GetAsyncKeyState bit 0, see below */

static void pump(void)
{
    int vk, down;
    uint32_t target;
    audio_update();
    if (!plat_pump() && !s_quit_sent && s_main) {
        s_quit_sent = 1;
        win_post(s_main, WM_CLOSE, 0, 0);
    }
    target = s_focus ? s_focus : s_main;
    while (plat_key_event(&vk, &down)) {
        int alt = plat_key_down(0x12);
        if (menu_key(vk, down)) { KEYTRACE("keys: event vk 0x%02X %s: the port's menu\n", vk, down ? "down" : "up"); continue; }
        if (port_key_blocked(vk)) { KEYTRACE("keys: event vk 0x%02X %s: blocked\n", vk, down ? "down" : "up"); continue; }
        KEYTRACE("keys: event vk 0x%02X %s, to window 0x%X%s\n", vk, down ? "down" : "up", target, alt ? " (alt)" : "");
        if (down) s_async_pressed[vk & 0xFF] = 1;
        uint32_t lp = 1u | ((uint32_t)(vk & 0xFF) << 16);
        if (!target || vk == 0x12) continue;
        if (!down) lp |= 0xC0000000u;
        if (alt) {
            if (down) win_post(target, WM_SYSKEYDOWN, (uint32_t)vk, lp | 0x20000000u);
            continue;   /* WM_SYSKEYUP would pause the game */
        }
        win_post(target, down ? WM_KEYDOWN : WM_KEYUP, (uint32_t)vk, lp);
    }
    joy_latch_pump();
    menu_tick();
}

static int msg_match(const msg_t *m, uint32_t hwnd, uint32_t lo, uint32_t hi)
{
    if (hwnd && m->hwnd != hwnd) return 0;
    if ((lo || hi) && (m->msg < lo || m->msg > hi)) return 0;
    return 1;
}

static int peek(msg_t *out, uint32_t hwnd, uint32_t lo, uint32_t hi, int remove)
{
    int i;
    uint32_t t;
    pump();
    for (i = 0; i < s_qn; i++) {
        msg_t *m = &s_q[(s_qhead + i) % QSIZE];
        if (!msg_match(m, hwnd, lo, hi)) continue;
        *out = *m;
        if (remove) {
            int k;
            for (k = i; k > 0; k--) s_q[(s_qhead + k) % QSIZE] = s_q[(s_qhead + k - 1) % QSIZE];
            s_qhead = (s_qhead + 1) % QSIZE;
            s_qn--;
        }
        return 1;
    }
    if (s_quit_posted && (!(lo || hi) || (WM_QUIT >= lo && WM_QUIT <= hi))) {
        memset(out, 0, sizeof *out);
        out->msg = WM_QUIT;
        out->wp = s_quit_code;
        if (remove) s_quit_posted = 0;
        return 1;
    }
    t = now_ms();
    for (i = 0; i < 16; i++) {
        timer_t_ *tm = &s_timers[i];
        if (!tm->used || (int32_t)(t - tm->due) < 0) continue;
        if (hwnd && tm->hwnd != hwnd) continue;
        if ((lo || hi) && (WM_TIMER < lo || WM_TIMER > hi)) continue;
        memset(out, 0, sizeof *out);
        out->hwnd = tm->hwnd; out->msg = WM_TIMER; out->wp = tm->id; out->lp = tm->proc; out->time = t;
        if (remove) tm->due = t + (tm->period ? tm->period : 1);
        return 1;
    }
    if (!(lo || hi) || (WM_PAINT >= lo && WM_PAINT <= hi))
        for (i = 0; i < MAX_WND; i++) {
            wnd_t *w = &s_wnd[i];
            if (!w->used || !w->invalid || !w->visible || !w->proc) continue;
            if (hwnd && hwnd_of(w) != hwnd) continue;
            memset(out, 0, sizeof *out);
            out->hwnd = hwnd_of(w); out->msg = WM_PAINT; out->time = t;
            if (remove) w->invalid = 0;   /* validated here: the game's BeginPaint would */
            return 1;
        }
    return 0;
}

/* ---- the shims ------------------------------------------------------------------ */
static void u_PeekMessageA(void)
{
    msg_t m;
    int r = peek(&m, ARG(1), ARG(2), ARG(3), ARG(4) & 1);
    if (r) memcpy(ARGP(void *, 0), &m, sizeof m);
    g_eax = (uint32_t)r;
    SHIM_RET(5);
}

static void u_GetMessageA(void)
{
    msg_t m;
    while (!peek(&m, ARG(1), ARG(2), ARG(3), 1)) plat_sleep_us(1000);
    memcpy(ARGP(void *, 0), &m, sizeof m);
    g_eax = m.msg != WM_QUIT;
    SHIM_RET(4);
}

static void u_WaitMessage(void)
{
    msg_t m;
    while (!peek(&m, 0, 0, 0, 0)) plat_sleep_us(1000);
    g_eax = 1;
    SHIM_RET(0);
}

static char vk_to_char(int vk)
{
    int shift = plat_key_down(0x10);
    if (vk >= 'A' && vk <= 'Z') return (char)(shift ? vk : vk + 32);
    if (vk >= '0' && vk <= '9' && !shift) return (char)vk;
    if (vk >= 0x60 && vk <= 0x69) return (char)('0' + vk - 0x60);
    switch (vk) {
    case 0x20: return ' ';
    case 0x0D: return '\r';
    case 0x08: return 8;
    case 0x1B: return 27;
    case 0x09: return 9;
    case 0xBE: return '.';
    case 0xBD: return shift ? '_' : '-';
    }
    return 0;
}

static void u_TranslateMessage(void)
{
    const msg_t *m = ARGP(const msg_t *, 0);
    g_eax = 0;
    if (m->msg == WM_KEYDOWN) {
        char c = vk_to_char((int)m->wp);
        if (c) { win_post(m->hwnd, WM_CHAR, (uint8_t)c, m->lp); g_eax = 1; }
    }
    SHIM_RET(1);
}

static void u_DispatchMessageA(void)
{
    const msg_t *m = ARGP(const msg_t *, 0);
    msg_t c = *m;
    if (c.msg == WM_TIMER && c.lp) {
        uint32_t a[4];
        a[0] = c.hwnd; a[1] = WM_TIMER; a[2] = c.wp; a[3] = now_ms();
        guest_call(c.lp, 4, a);
        g_eax = 0;
    } else {
        g_eax = win_send(c.hwnd, c.msg, c.wp, c.lp);
    }
    SHIM_RET(1);
}

static void u_PostMessageA(void) { win_post(ARG(0), ARG(1), ARG(2), ARG(3)); g_eax = 1; SHIM_RET(4); }
static void u_SendMessageA(void) { g_eax = win_send(ARG(0), ARG(1), ARG(2), ARG(3)); SHIM_RET(4); }
static void u_PostQuitMessage(void) { s_quit_posted = 1; s_quit_code = ARG(0); SHIM_RET(1); }
static void u_DefWindowProcA(void) { g_eax = def_window_proc(ARG(0), ARG(1), ARG(2), ARG(3)); SHIM_RET(4); }

static void u_RegisterClassA(void)
{
    const uint32_t *wc = ARGP(const uint32_t *, 0);   /* WNDCLASSA */
    wclass_t *c;
    if (s_nclasses == MAX_CLASSES) { g_eax = 0; SHIM_RET(1); return; }
    c = &s_classes[s_nclasses++];
    c->style = wc[0];
    c->proc = wc[1];
    c->menuname = wc[8];
    snprintf(c->name, sizeof c->name, "%s", wc[9] > 0xFFFF ? (const char *)(uintptr_t)wc[9] : "?");
    c->atom = 0xC000u + (uint32_t)s_nclasses;
    rt_log("user32: class \"%s\" proc 0x%08X\n", c->name, c->proc);
    g_eax = c->atom;
    SHIM_RET(1);
}

static void u_CreateWindowExA(void)
{
    g_eax = create_window(ARG(0), ARG(1), ARG(2), ARG(3), (int)ARG(4), (int)ARG(5), (int)ARG(6), (int)ARG(7),
                          ARG(8), ARG(9), ARG(11));
    SHIM_RET(12);
}

static void u_DestroyWindow(void) { destroy_window(ARG(0)); g_eax = 1; SHIM_RET(1); }

static void u_ShowWindow(void)
{
    wnd_t *w = wnd(ARG(0));
    g_eax = w ? (uint32_t)w->visible : 0;
    if (w) show(w, ARG(1) != 0);
    SHIM_RET(2);
}

static void u_UpdateWindow(void)
{
    wnd_t *w = wnd(ARG(0));
    if (w && w->invalid && w->visible && w->proc) { w->invalid = 0; win_send(ARG(0), WM_PAINT, 0, 0); }
    g_eax = 1;
    SHIM_RET(1);
}

static void u_InvalidateRect(void) { wnd_t *w = wnd(ARG(0)); if (w) w->invalid = 1; g_eax = 1; SHIM_RET(3); }
static void u_EnableWindow(void)
{
    wnd_t *w = wnd(ARG(0));
    g_eax = w ? !w->enabled : 0;
    if (w) w->enabled = ARG(1) != 0;
    SHIM_RET(2);
}

static void u_SetFocus(void) { g_eax = s_focus; if (wnd(ARG(0))) s_focus = ARG(0); SHIM_RET(1); }
static void u_GetForegroundWindow(void) { g_eax = s_main; SHIM_RET(0); }
static void u_IsIconic(void) { g_eax = 0; SHIM_RET(1); }

static uint32_t *long_slot(wnd_t *w, int32_t idx)
{
    static uint32_t dummy;
    switch (idx) {
    case -4:  return w->is_dialog ? &w->dlgproc : &w->proc;   /* GWL_WNDPROC */
    case -12: return &w->id;
    case -16: return &w->style;
    case -20: return &w->exstyle;
    case -21: return &w->userdata;
    case 0: case 4: case 8: if (w->is_dialog) return &w->dwl[idx / 4]; break;
    }
    rt_log("user32: window long %d\n", idx);
    dummy = 0;
    return &dummy;
}

static void u_GetWindowLongA(void)
{
    wnd_t *w = wnd(ARG(0));
    g_eax = w ? *long_slot(w, (int32_t)ARG(1)) : 0;
    SHIM_RET(2);
}

static void u_SetWindowLongA(void)
{
    wnd_t *w = wnd(ARG(0));
    g_eax = 0;
    if (w) {
        uint32_t *s = long_slot(w, (int32_t)ARG(1));
        g_eax = *s;
        *s = ARG(2);
        if ((int32_t)ARG(1) == 4 && w->is_dialog) w->dlgproc = ARG(2);
    }
    SHIM_RET(3);
}

static void u_SetWindowPos(void)
{
    wnd_t *w = wnd(ARG(0));
    uint32_t f = ARG(6);
    if (w) {
        if (!(f & 2)) { w->x = (int)ARG(2); w->y = (int)ARG(3); }
        if (!(f & 1)) { w->w = (int)ARG(4); w->h = (int)ARG(5); }
        if (f & 0x40) show(w, 1);
        if (f & 0x80) w->visible = 0;
    }
    g_eax = 1;
    SHIM_RET(7);
}

static void put_rect(uint32_t p, int l, int t, int r, int b)
{
    int32_t *rc = (int32_t *)(uintptr_t)p;
    rc[0] = l; rc[1] = t; rc[2] = r; rc[3] = b;
}

static void u_GetWindowRect(void)
{
    wnd_t *w = wnd(ARG(0));
    if (w) put_rect(ARG(1), w->x, w->y, w->x + w->w, w->y + w->h);
    else put_rect(ARG(1), 0, 0, s_scr_w, s_scr_h);
    g_eax = 1;
    SHIM_RET(2);
}

static void u_GetClientRect(void)
{
    wnd_t *w = wnd(ARG(0));
    put_rect(ARG(1), 0, 0, w ? w->w : s_scr_w, w ? w->h : s_scr_h);
    g_eax = 1;
    SHIM_RET(2);
}

static void u_ClientToScreen(void)
{
    wnd_t *w = wnd(ARG(0));
    int32_t *pt = ARGP(int32_t *, 1);
    if (w) { pt[0] += w->x; pt[1] += w->y; }
    g_eax = 1;
    SHIM_RET(2);
}

static void u_AdjustWindowRectEx(void) { g_eax = 1; SHIM_RET(4); }   /* no frame: full screen */
static void u_SetRect(void) { put_rect(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4)); g_eax = 1; SHIM_RET(5); }
static void u_OffsetRect(void)
{
    int32_t *rc = ARGP(int32_t *, 0);
    rc[0] += (int32_t)ARG(1); rc[2] += (int32_t)ARG(1);
    rc[1] += (int32_t)ARG(2); rc[3] += (int32_t)ARG(2);
    g_eax = 1;
    SHIM_RET(3);
}

static void u_GetSystemMetrics(void)
{
    switch (ARG(0)) {
    case 0: g_eax = (uint32_t)s_scr_w; break;   /* SM_CXSCREEN */
    case 1: g_eax = (uint32_t)s_scr_h; break;   /* SM_CYSCREEN */
    case 4: case 15: g_eax = 19; break;         /* caption, menu */
    case 5: case 6: g_eax = 1; break;           /* borders */
    case 32: case 33: g_eax = 4; break;         /* frames */
    default: g_eax = 0; break;
    }
    SHIM_RET(1);
}

static void u_SystemParametersInfoA(void)
{
    uint32_t action = ARG(0), pv = ARG(2);
    switch (action) {
    case 0x10: case 0x53: case 0x52:            /* screen saver / low power active: no */
        if (pv) MEM32(pv) = 0;
        break;
    case 0x30:                                  /* SPI_GETWORKAREA */
        if (pv) put_rect(pv, 0, 0, s_scr_w, s_scr_h);
        break;
    }
    g_eax = 1;
    SHIM_RET(4);
}

static void u_EnumWindows(void)
{
    uint32_t proc = ARG(0), lp = ARG(1);
    int i;
    for (i = 0; i < MAX_WND; i++) {
        uint32_t a[2];
        if (!s_wnd[i].used || s_wnd[i].parent || s_wnd[i].is_dialog) continue;
        a[0] = hwnd_of(&s_wnd[i]); a[1] = lp;
        if (!guest_call(proc, 2, a)) break;
    }
    g_eax = 1;
    SHIM_RET(2);
}

static void u_GetWindowThreadProcessId(void)
{
    if (ARG(1)) MEM32(ARG(1)) = 1;
    g_eax = wnd(ARG(0)) ? 1 : 0;
    SHIM_RET(2);
}

static void u_GetWindowTextA(void)
{
    wnd_t *w = wnd(ARG(0));
    int n = (int)ARG(2);
    g_eax = 0;
    if (w && n > 0) { snprintf(ARGP(char *, 1), n, "%s", w->text); g_eax = (uint32_t)strlen(ARGP(char *, 1)); }
    SHIM_RET(3);
}

static void u_SetWindowTextA(void)
{
    wnd_t *w = wnd(ARG(0));
    if (w) snprintf(w->text, sizeof w->text, "%s", ARG(1) ? ARGP(const char *, 1) : "");
    g_eax = 1;
    SHIM_RET(2);
}

static void u_MessageBoxA(void)
{
    const char *text = ARG(1) ? ARGP(const char *, 1) : "";
    const char *cap = ARG(2) ? ARGP(const char *, 2) : "";
    uint32_t type = ARG(3);
    static const uint32_t answer[] = { 1, 1, 5, 6, 6, 2, 2 };   /* OK, OK, IGNORE, YES, YES, CANCEL, CANCEL */
    rt_log("MessageBox [%s] %s (type 0x%X, from 0x%08X)\n", cap, text, type, g_cur_func);
    if ((type & 0xF) == 5 || (type & 0x10)) plat_message(cap, text);   /* retry/cancel, MB_ICONHAND */
    g_eax = answer[(type & 0xF) < 7 ? (type & 0xF) : 0];
    SHIM_RET(4);
}

static void u_wsprintfA(void)
{
    g_eax = (uint32_t)guest_format(ARGP(char *, 0), 1024, ARGP(const char *, 1), g_esp + 12);
    SHIM_RET_CDECL();
}

static void u_CharUpperBuffA(void)
{
    char *s = ARGP(char *, 0);
    uint32_t i, n = ARG(1);
    for (i = 0; i < n; i++) s[i] = (char)toupper((unsigned char)s[i]);
    g_eax = n;
    SHIM_RET(2);
}

static void u_SetTimer(void)
{
    uint32_t hwnd = ARG(0), id = ARG(1);
    int i, free_i = -1;
    for (i = 0; i < 16; i++) {
        if (s_timers[i].used && s_timers[i].hwnd == hwnd && s_timers[i].id == id && hwnd) { free_i = i; break; }
        if (!s_timers[i].used && free_i < 0) free_i = i;
    }
    if (free_i < 0) { g_eax = 0; SHIM_RET(4); return; }
    s_timers[free_i].used = 1;
    s_timers[free_i].hwnd = hwnd;
    s_timers[free_i].id = hwnd ? id : 0x100u + (uint32_t)free_i;
    s_timers[free_i].period = ARG(2);
    s_timers[free_i].proc = ARG(3);
    s_timers[free_i].due = now_ms() + ARG(2);
    g_eax = s_timers[free_i].id;
    SHIM_RET(4);
}

static void u_KillTimer(void)
{
    int i;
    for (i = 0; i < 16; i++)
        if (s_timers[i].used && s_timers[i].hwnd == ARG(0) && s_timers[i].id == ARG(1)) s_timers[i].used = 0;
    g_eax = 1;
    SHIM_RET(2);
}

static void u_GetDC(void) { g_eax = HDC_BASE; SHIM_RET(1); }
static void u_ReleaseDC(void) { gdi_dc_release(ARG(1)); g_eax = 1; SHIM_RET(2); }

static void u_BeginPaint(void)
{
    uint32_t *ps = ARGP(uint32_t *, 1);
    wnd_t *w = wnd(ARG(0));
    memset(ps, 0, 64);
    ps[0] = HDC_BASE;
    if (w) { w->invalid = 0; put_rect((uint32_t)(uintptr_t)(ps + 2), 0, 0, w->w, w->h); }
    g_eax = HDC_BASE;
    SHIM_RET(2);
}
static void u_EndPaint(void) { g_eax = 1; SHIM_RET(2); }
static void u_FillRect(void)
{
    const int32_t *r = ARGP(const int32_t *, 1);
    gdi_fill(ARG(0), r[0], r[1], r[2], r[3], gdi_brush_color(ARG(2)));
    g_eax = 1;
    SHIM_RET(3);
}

/* DrawEdge(hdc, rect, edge, flags): a 2-pixel bevel, BF_MIDDLE fills */
static void u_DrawEdge(void)
{
    uint32_t hdc = ARG(0), edge = ARG(2), flags = ARG(3);
    int32_t *r = ARGP(int32_t *, 1);
    int l = r[0], t = r[1], rr = r[2], b = r[3];
    int sunk = (edge & 0x0A) != 0;                    /* BDR_SUNKENOUTER / BDR_SUNKENINNER */
    uint32_t tl = sunk ? 0x808080 : 0xFFFFFF, br = sunk ? 0xFFFFFF : 0x808080;
    if (flags & 2) gdi_fill(hdc, l, t, rr, t + 2, tl);       /* BF_TOP */
    if (flags & 1) gdi_fill(hdc, l, t, l + 2, b, tl);        /* BF_LEFT */
    if (flags & 8) gdi_fill(hdc, l, b - 2, rr, b, br);       /* BF_BOTTOM */
    if (flags & 4) gdi_fill(hdc, rr - 2, t, rr, b, br);      /* BF_RIGHT */
    if (flags & 0x800) gdi_fill(hdc, l + 2, t + 2, rr - 2, b - 2, 0xC0C0C0);   /* BF_MIDDLE */
    if (flags & 0x2000) { r[0] += 2; r[1] += 2; r[2] -= 2; r[3] -= 2; }       /* BF_ADJUST */
    g_eax = 1;
    SHIM_RET(4);
}

static int s_cursor_count;
static uint32_t s_cursor = HCURSOR_ARROW;
static void u_SetCursor(void) { g_eax = s_cursor; s_cursor = ARG(0); SHIM_RET(1); }
static void u_ShowCursor(void) { s_cursor_count += ARG(0) ? 1 : -1; g_eax = (uint32_t)s_cursor_count; SHIM_RET(1); }
static void u_LoadIconA(void) { g_eax = HICON_APP; SHIM_RET(2); }
static void u_LoadCursorA(void) { g_eax = HCURSOR_ARROW; SHIM_RET(2); }

/* GetAsyncKeyState: bit 15 = down now, bit 0 = pressed since the last call
 * (once per press: the game counts a new press from bit 0, and with it set
 * on every call a held key repeated its action - the title voice x5) */


/* bit 15 of GetAsyncKeyState, for native code (native.c) */
int user32_key_down(int vk)
{
    vk &= 0xFF;
    return plat_has_focus() && !menu_is_open() && plat_key_down(vk) && !port_key_blocked(vk);
}

static void u_GetAsyncKeyState(void)
{
    int vk = (int)(ARG(0) & 0xFF);
    int down = user32_key_down(vk);
    static uint8_t last[256];
    /* The game reads its keys once a frame and looks at bit 15 only (held
     * now): a tap pressed and released between two reads was lost - every
     * START on the Xbox 360 (its presses are short, the reads come after
     * the release: 0001). Pressed since the last read counts as held, once. */
    if (!down && s_async_pressed[vk] && !menu_is_open()) down = 1;
    g_eax = (down ? 0xFFFF8000u : 0) | s_async_pressed[vk];
    if ((uint8_t)(down | s_async_pressed[vk] << 1) != last[vk]) {
        last[vk] = (uint8_t)(down | s_async_pressed[vk] << 1);
        KEYTRACE("keys: GetAsyncKeyState(0x%02X) = %04X (in 0x%08X, ebx %u, mode %u, devices %u/%u, select %u/%u)\n",
                 vk, g_eax & 0xFFFF, g_cur_func, g_ebx, MEM32(IMG(0x005747D8u)), MEM16(IMG(0x0084D510u)),
                 MEM16(IMG(0x0084D512u)), MEM16(IMG(0x0123A380u)), MEM16(IMG(0x0123A382u)));
    }
    s_async_pressed[vk] = 0;
    SHIM_RET(1);
}

static void u_WinHelpA(void) { g_eax = 1; SHIM_RET(4); }

static const res_module_t *module_of(uint32_t hinst)
{
    if (hinst && hinst == localize_hmodule()) return res_localize();
    return res_exe();
}

static void u_LoadStringA(void)
{
    char *buf = ARGP(char *, 2);
    int n = (int)ARG(3);
    res_load_string(module_of(ARG(0)), ARG(1), buf, n);
    g_eax = n > 0 ? (uint32_t)strlen(buf) : 0;
    SHIM_RET(4);
}

/* menus */
static void u_LoadMenuA(void) { g_eax = user_load_menu(module_of(ARG(0)), ARG(1)); SHIM_RET(2); }
static void u_SetMenu(void) { wnd_t *w = wnd(ARG(0)); if (w) w->menu = ARG(1); g_eax = 1; SHIM_RET(2); }
static void u_GetMenu(void) { wnd_t *w = wnd(ARG(0)); g_eax = w ? w->menu : 0; SHIM_RET(1); }
static void u_DestroyMenu(void) { menu_free(ARG(0)); g_eax = 1; SHIM_RET(1); }
static void u_DrawMenuBar(void) { g_eax = 1; SHIM_RET(1); }

static void u_GetSubMenu(void)
{
    menu_t *m = menu(ARG(0));
    int pos = (int)ARG(1);
    g_eax = m && pos >= 0 && pos < m->n ? m->it[pos].sub : 0;
    SHIM_RET(2);
}

static void u_CheckMenuItem(void)
{
    mitem_t *it = menu_item(ARG(0), ARG(1), ARG(2));
    g_eax = 0xFFFFFFFFu;
    if (it) {
        g_eax = it->flags & 8;
        it->flags = (it->flags & ~8u) | (ARG(2) & 8);
    }
    SHIM_RET(3);
}

static void u_EnableMenuItem(void)
{
    mitem_t *it = menu_item(ARG(0), ARG(1), ARG(2));
    g_eax = 0xFFFFFFFFu;
    if (it) {
        g_eax = it->flags & 3;
        it->flags = (it->flags & ~3u) | (ARG(2) & 3);
    }
    SHIM_RET(3);
}

/* accelerators */
static void u_LoadAcceleratorsA(void)
{
    const uint8_t *p = res_find(module_of(ARG(0)), RT_ACCEL_, ARG(1), NULL);
    g_eax = 0;
    if (p && s_naccel < 8) { s_accel[s_naccel] = p; g_eax = HACCEL_BASE + (uint32_t)s_naccel++; }
    SHIM_RET(2);
}

static void u_TranslateAcceleratorA(void)
{
    uint32_t hwnd = ARG(0), ha = ARG(1);
    const msg_t *m = ARGP(const msg_t *, 2);
    const uint8_t *p;
    g_eax = 0;
    if (ha < HACCEL_BASE || ha - HACCEL_BASE >= (uint32_t)s_naccel ||
        (m->msg != WM_KEYDOWN && m->msg != WM_SYSKEYDOWN && m->msg != WM_CHAR)) { SHIM_RET(3); return; }
    for (p = s_accel[ha - HACCEL_BASE];; p += 8) {
        uint32_t f = p[0] | (p[1] << 8), key = p[2] | (p[3] << 8), id = p[4] | (p[5] << 8);
        int match;
        if (f & 1) {   /* FVIRTKEY */
            match = m->msg != WM_CHAR && key == m->wp &&
                    !!(f & 4) == !!plat_key_down(0x10) && !!(f & 8) == !!plat_key_down(0x11) &&
                    !!(f & 0x10) == (m->msg == WM_SYSKEYDOWN);
        } else {
            match = m->msg == WM_CHAR && key == m->wp;
        }
        if (match) {
            rt_log("user32: accelerator -> command 0x%X\n", id);
            win_send(hwnd, WM_COMMAND, 0x10000u | id, 0);
            g_eax = 1;
            break;
        }
        if (f & 0x80) break;
    }
    SHIM_RET(3);
}

/* dialogs */
static void u_CreateDialogIndirectParamA(void)
{
    g_eax = create_dialog(ARG(1), ARG(2), ARG(3), ARG(4));
    SHIM_RET(5);
}

static void u_DialogBoxIndirectParamA(void)
{
    uint32_t h = create_dialog(ARG(1), ARG(2), ARG(3), ARG(4));
    wnd_t *d = wnd(h);
    g_eax = 0xFFFFFFFFu;
    if (d) {
        /* no dialog UI: answer as the user pressing Cancel would */
        if (!d->ended) win_send(h, WM_COMMAND, 2, 0);   /* IDCANCEL */
        d = wnd(h);
        g_eax = d && d->ended ? d->dlg_result : 2;
        if (d) destroy_window(h);
        rt_log("user32: modal dialog answered %u\n", g_eax);
    }
    SHIM_RET(5);
}

static void u_EndDialog(void)
{
    wnd_t *d = wnd(ARG(0));
    if (d) { d->ended = 1; d->dlg_result = ARG(1); d->visible = 0; }
    g_eax = 1;
    SHIM_RET(2);
}

static wnd_t *dlg_item(uint32_t hdlg, uint32_t id)
{
    int i;
    for (i = 0; i < MAX_WND; i++)
        if (s_wnd[i].used && s_wnd[i].parent == hdlg && s_wnd[i].id == id) return &s_wnd[i];
    return NULL;
}

static void u_GetDlgItem(void) { wnd_t *c = dlg_item(ARG(0), ARG(1)); g_eax = c ? hwnd_of(c) : 0; SHIM_RET(2); }
static void u_SendDlgItemMessageA(void)
{
    wnd_t *c = dlg_item(ARG(0), ARG(1));
    g_eax = c ? win_send(hwnd_of(c), ARG(2), ARG(3), ARG(4)) : 0;
    SHIM_RET(5);
}
static void u_CheckDlgButton(void) { wnd_t *c = dlg_item(ARG(0), ARG(1)); if (c) c->checked = (int)ARG(2); g_eax = 1; SHIM_RET(3); }
static void u_IsDlgButtonChecked(void) { wnd_t *c = dlg_item(ARG(0), ARG(1)); g_eax = c ? (uint32_t)c->checked : 0; SHIM_RET(2); }
static void u_CheckRadioButton(void)
{
    uint32_t id;
    for (id = ARG(1); id <= ARG(2); id++) {
        wnd_t *c = dlg_item(ARG(0), id);
        if (c) c->checked = id == ARG(3);
    }
    g_eax = 1;
    SHIM_RET(4);
}
static void u_SetDlgItemTextA(void)
{
    wnd_t *c = dlg_item(ARG(0), ARG(1));
    if (c) snprintf(c->text, sizeof c->text, "%s", ARG(2) ? ARGP(const char *, 2) : "");
    g_eax = 1;
    SHIM_RET(3);
}
static void u_GetDlgItemTextA(void)
{
    wnd_t *c = dlg_item(ARG(0), ARG(1));
    int n = (int)ARG(3);
    g_eax = 0;
    if (n > 0) {
        snprintf(ARGP(char *, 2), n, "%s", c ? c->text : "");
        g_eax = (uint32_t)strlen(ARGP(char *, 2));
    }
    SHIM_RET(4);
}

/* COMCTL32 (registered here: dialogs) */
static void c_InitCommonControls(void) { SHIM_RET(0); }
static void c_PropertySheetA(void) { rt_log("comctl32: PropertySheet cancelled\n"); g_eax = 0; SHIM_RET(1); }

static const rally_shim_t s_user32[] = {
    { "USER32", "PeekMessageA", u_PeekMessageA },
    { "USER32", "GetMessageA", u_GetMessageA },
    { "USER32", "WaitMessage", u_WaitMessage },
    { "USER32", "TranslateMessage", u_TranslateMessage },
    { "USER32", "DispatchMessageA", u_DispatchMessageA },
    { "USER32", "PostMessageA", u_PostMessageA },
    { "USER32", "SendMessageA", u_SendMessageA },
    { "USER32", "PostQuitMessage", u_PostQuitMessage },
    { "USER32", "DefWindowProcA", u_DefWindowProcA },
    { "USER32", "RegisterClassA", u_RegisterClassA },
    { "USER32", "CreateWindowExA", u_CreateWindowExA },
    { "USER32", "DestroyWindow", u_DestroyWindow },
    { "USER32", "ShowWindow", u_ShowWindow },
    { "USER32", "UpdateWindow", u_UpdateWindow },
    { "USER32", "InvalidateRect", u_InvalidateRect },
    { "USER32", "EnableWindow", u_EnableWindow },
    { "USER32", "SetFocus", u_SetFocus },
    { "USER32", "GetForegroundWindow", u_GetForegroundWindow },
    { "USER32", "IsIconic", u_IsIconic },
    { "USER32", "GetWindowLongA", u_GetWindowLongA },
    { "USER32", "SetWindowLongA", u_SetWindowLongA },
    { "USER32", "SetWindowPos", u_SetWindowPos },
    { "USER32", "GetWindowRect", u_GetWindowRect },
    { "USER32", "GetClientRect", u_GetClientRect },
    { "USER32", "ClientToScreen", u_ClientToScreen },
    { "USER32", "AdjustWindowRectEx", u_AdjustWindowRectEx },
    { "USER32", "SetRect", u_SetRect },
    { "USER32", "OffsetRect", u_OffsetRect },
    { "USER32", "GetSystemMetrics", u_GetSystemMetrics },
    { "USER32", "SystemParametersInfoA", u_SystemParametersInfoA },
    { "USER32", "EnumWindows", u_EnumWindows },
    { "USER32", "GetWindowThreadProcessId", u_GetWindowThreadProcessId },
    { "USER32", "GetWindowTextA", u_GetWindowTextA },
    { "USER32", "SetWindowTextA", u_SetWindowTextA },
    { "USER32", "MessageBoxA", u_MessageBoxA },
    { "USER32", "wsprintfA", u_wsprintfA },
    { "USER32", "CharUpperBuffA", u_CharUpperBuffA },
    { "USER32", "SetTimer", u_SetTimer },
    { "USER32", "KillTimer", u_KillTimer },
    { "USER32", "GetDC", u_GetDC },
    { "USER32", "ReleaseDC", u_ReleaseDC },
    { "USER32", "BeginPaint", u_BeginPaint },
    { "USER32", "EndPaint", u_EndPaint },
    { "USER32", "FillRect", u_FillRect },
    { "USER32", "DrawEdge", u_DrawEdge },
    { "USER32", "SetCursor", u_SetCursor },
    { "USER32", "ShowCursor", u_ShowCursor },
    { "USER32", "LoadIconA", u_LoadIconA },
    { "USER32", "LoadCursorA", u_LoadCursorA },
    { "USER32", "GetAsyncKeyState", u_GetAsyncKeyState },
    { "USER32", "WinHelpA", u_WinHelpA },
    { "USER32", "LoadStringA", u_LoadStringA },
    { "USER32", "LoadMenuA", u_LoadMenuA },
    { "USER32", "SetMenu", u_SetMenu },
    { "USER32", "GetMenu", u_GetMenu },
    { "USER32", "DestroyMenu", u_DestroyMenu },
    { "USER32", "DrawMenuBar", u_DrawMenuBar },
    { "USER32", "GetSubMenu", u_GetSubMenu },
    { "USER32", "CheckMenuItem", u_CheckMenuItem },
    { "USER32", "EnableMenuItem", u_EnableMenuItem },
    { "USER32", "LoadAcceleratorsA", u_LoadAcceleratorsA },
    { "USER32", "TranslateAcceleratorA", u_TranslateAcceleratorA },
    { "USER32", "CreateDialogIndirectParamA", u_CreateDialogIndirectParamA },
    { "USER32", "DialogBoxIndirectParamA", u_DialogBoxIndirectParamA },
    { "USER32", "EndDialog", u_EndDialog },
    { "USER32", "GetDlgItem", u_GetDlgItem },
    { "USER32", "SendDlgItemMessageA", u_SendDlgItemMessageA },
    { "USER32", "CheckDlgButton", u_CheckDlgButton },
    { "USER32", "IsDlgButtonChecked", u_IsDlgButtonChecked },
    { "USER32", "CheckRadioButton", u_CheckRadioButton },
    { "USER32", "SetDlgItemTextA", u_SetDlgItemTextA },
    { "USER32", "GetDlgItemTextA", u_GetDlgItemTextA },
    { "COMCTL32", "#17", c_InitCommonControls },
    { "COMCTL32", "PropertySheetA", c_PropertySheetA },
};

void imports_user32_init(void)
{
    imports_register(s_user32, (int)(sizeof s_user32 / sizeof s_user32[0]));
}
