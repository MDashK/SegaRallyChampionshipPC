/* plat_vita.c - the PS Vita platform layer (plat.h): vitaGL at 960x544,
 * sceCtrl, sceAudioOut, kernel timers and threads.
 *
 * The game data (the user's own PC game folder: RALLYD3D.EXE, the data
 * files, the models\ folder and BGM\NN.mp3) lives in ux0:data/segarallychpc/;
 * the log and the settings are written there too.
 *
 * Controls. The game reads a pad as a joystick (joyGetPosEx, plat_joy) or
 * the keyboard (GetAsyncKeyState / key messages, plat_key_*); both are
 * given, as an XInput pad and its keys are on the PC:
 *   left stick / d-pad  steer            cross     accelerate
 *   square              brake            circle    back
 *   triangle            change view      L / R     shift down / up
 *   START               Enter            SELECT    the port's options menu
 * and, for the records screens, triangle = Page Up, square = Page Down.
 * The PS TV's DualShock 3 / 4: L1 / R1 shift down / up, and R2 / L2 also
 * accelerate / brake.
 * Driving is the pad alone (its button table: port.c console_pad_table).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/ctrl.h>
#include <psp2/audioout.h>
#include <psp2/power.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/io/stat.h>
#include <vitaGL.h>
#include <malloc.h>
#include "plat.h"

int rally_main(void);
void rt_log(const char *fmt, ...);
void rt_log_flush(void);

/* the lifted code nests deeply and some frames are large */
unsigned int sceUserMainThreadStackSize = 8 * 1024 * 1024;
/* the newlib heap is reserved at start-up, before vitaGL's constructors run;
 * the vpk asks for extended memory (ATTRIBUTE2=12, vita/package.sh) */
unsigned int _newlib_heap_size_user = 192 * 1024 * 1024;

/* the softfp VitaSDK lacks the user-space Dmacmgr stub vitaGL wants */
int sceDmacMemcpy(void *dst, const void *src, SceSize size) { memcpy(dst, src, size); return 0; }

/* ---- lifecycle ----------------------------------------------------------- */
/* vitaGL's splash screen (its logo, drawn by its own thread from
 * vglInitExtended) is cut off at the first scene, to black. Its last picture
 * is still in the display buffer then: shown again, faded out to black.
 * vitaGL's display buffers (its globals, gxm.c). */
extern void *gxm_color_surfaces_addr[];
extern unsigned int gxm_front_buffer_index, gxm_back_buffer_index;
extern int DISPLAY_STRIDE;

static int splash_lit(const uint32_t *p, int stride)
{
    int x, y, n = 0;
    for (y = 8; y < 544; y += 32)
        for (x = 8; x < 960; x += 32) n += (p[y * stride + x] & 0x00FFFFFFu) != 0;
    return n;
}

static void splash_fade_out(void)
{
    static const float pos[8] = { 0, 0, 960, 0, 0, 544, 960, 544 }, uv[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
    const uint32_t *src;
    uint32_t *pic;
    uint8_t col[16];
    GLuint tex;
    uint64_t t0;
    int stride = DISPLAY_STRIDE > 0 ? DISPLAY_STRIDE : 960, y, i;
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);           /* the first scene: the splash is over */
    src = (const uint32_t *)gxm_color_surfaces_addr[gxm_front_buffer_index];
    if (!src || !splash_lit(src, stride)) src = (const uint32_t *)gxm_color_surfaces_addr[gxm_back_buffer_index];
    if (!src || !splash_lit(src, stride)) { rt_log("splash: no picture left to fade out\n"); return; }
    rt_log("splash: fading out\n");
    pic = (uint32_t *)malloc(960 * 544 * 4);
    if (!pic) return;
    for (y = 0; y < 544; y++) memcpy(pic + y * 960, src + y * stride, 960 * 4);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 960, 544, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    free(pic);
    glViewport(0, 0, 960, 544);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 960, 544, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, pos);
    glTexCoordPointer(2, GL_FLOAT, 0, uv);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
    t0 = sceKernelGetProcessTimeWide();
    for (;;) {
        float t = (float)(sceKernelGetProcessTimeWide() - t0) / 700000.0f, k;
        if (t > 1.0f) t = 1.0f;
        k = 1.0f - t * t * (3.0f - 2.0f * t);   /* smoothstep: eases in and out */
        for (i = 0; i < 4; i++) { col[i * 4] = col[i * 4 + 1] = col[i * 4 + 2] = (uint8_t)(k * 255.0f); col[i * 4 + 3] = 255; }
        glClear(GL_COLOR_BUFFER_BIT);
        if (k > 0.0f) glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        vglSwapBuffers(GL_FALSE);
        if (t >= 1.0f) break;
    }
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisable(GL_TEXTURE_2D);
    glDeleteTextures(1, &tex);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
}

/* a PS TV: its DualShock 3 / 4 read with the "2" calls, which give L1 / R1
 * and L2 / R2 apart (the plain call reads L1 / R1 as the Vita's L / R and
 * has no L2 / R2) */
static int s_tv;

int plat_init(void)
{
    SceAppUtilInitParam ip;
    SceAppUtilBootParam bp;
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    memset(&ip, 0, sizeof ip);
    memset(&bp, 0, sizeof bp);
    sceAppUtilInit(&ip, &bp);
    sceCommonDialogSetConfigParam(&(SceCommonDialogConfigParam){0});
    vglInitExtended(0, 960, 544, 16 * 1024 * 1024, SCE_GXM_MULTISAMPLE_NONE);
    splash_fade_out();
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    s_tv = sceKernelGetModel() == SCE_KERNEL_MODEL_VITATV;
    rt_log("plat_vita: %s\n", s_tv ? "PS TV" : "PS Vita");
    /* the game thread on core 0; audio on core 1, file loads on core 2 */
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x10000);
    return 1;
}

void plat_show(void) {}
const char *plat_data_dir(void) { return "ux0:data/segarallychpc/"; }
void plat_message(const char *title, const char *text) { rt_log("%s: %s\n", title, text); }

/* ---- time and threads -------------------------------------------------- */
uint64_t plat_time_us(void) { return (uint64_t)sceKernelGetProcessTimeWide(); }
void plat_mem_info(unsigned *heap_kb, unsigned *vram_free_kb, unsigned *ram_free_kb)
{
    struct mallinfo mi = mallinfo();
    *heap_kb = (unsigned)(mi.uordblks / 1024);
    *vram_free_kb = (unsigned)(vglMemFree(VGL_MEM_VRAM) / 1024);
    *ram_free_kb = (unsigned)(vglMemFree(VGL_MEM_RAM) / 1024);
}
void plat_sleep_us(uint32_t us) { sceKernelDelayThread(us); }

struct job { void (*fn)(void *); void *arg; };
static int job_thread(SceSize args, void *argp)
{
    struct job j = *(struct job *)argp;
    (void)args;
    j.fn(j.arg);
    return sceKernelExitDeleteThread(0);
}
void *plat_sem_new(int initial)
{
    SceUID s = sceKernelCreateSema("rally_sem", 0, initial, 0x7FFFFFFF, NULL);
    return s < 0 ? NULL : (void *)(intptr_t)s;
}
void plat_sem_wait(void *sem) { sceKernelWaitSema((SceUID)(intptr_t)sem, 1, NULL); }
void plat_sem_post(void *sem) { sceKernelSignalSema((SceUID)(intptr_t)sem, 1); }

void plat_thread_start(void (*fn)(void *), void *arg)
{
    struct job j;
    SceUID th;
    j.fn = fn; j.arg = arg;
    th = sceKernelCreateThread("job", job_thread, 0x10000100 + 20, 0x10000, 0, 0x40000 /* core 2 */, NULL);
    if (th < 0) { fn(arg); return; }
    sceKernelStartThread(th, sizeof j, &j);
}

/* ---- video: one fixed 16:9 screen ----------------------------------------- */
int plat_has_window_modes(void) { return 0; }
int plat_window_mode(void) { return 4; }
void plat_window_set(int mode, int wide) { (void)mode; (void)wide; }
void plat_screen_size(int *w, int *h) { *w = 960; *h = 544; }
void plat_swap(void) { vglSwapBuffers(GL_FALSE); }
void plat_set_vsync(int on) { (void)on; }

/* ---- input ---------------------------------------------------------------- */
static SceCtrlData s_pad;
static uint32_t s_prev_buttons;
/* the PS TV: a second paired controller (the first of ports 2..4 in use;
 * port 0 reads the first one) is player 2 (1P vs 2P) */
static SceCtrlData s_pad2;
static int s_pad2_port, s_pad2_check, s_pad2_logs, s_pad1_logs;
static uint32_t s_pad2_prev;

static void pad_clear(SceCtrlData *p)
{
    memset(p, 0, sizeof *p);
    p->lx = p->ly = p->rx = p->ry = 128;       /* the sticks centred */
}

static void find_pad2(void)
{
    static uint8_t was[5] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    SceCtrlPortInfo pi;
    int i, port = 0;
    memset(&pi, 0, sizeof pi);
    if (sceCtrlGetControllerPortInfo(&pi) < 0) memset(&pi, 0, sizeof pi);
    if (memcmp(was, pi.port, 5)) {
        memcpy(was, pi.port, 5);
        rt_log("plat_vita: controller ports %d %d %d %d %d (multi %d)\n", pi.port[0], pi.port[1], pi.port[2],
               pi.port[3], pi.port[4], sceCtrlIsMultiControllerSupported());
    }
    for (i = 2; i < 5 && !port; i++)
        if (pi.port[i] != SCE_CTRL_TYPE_UNPAIRED) port = i;
    if (port != s_pad2_port) {
        if (port) rt_log("plat_vita: controller 2 on port %d\n", port);
        else rt_log("plat_vita: controller 2 not connected\n");
    }
    s_pad2_port = port;
}

/* the keys a button stands for (Windows virtual-key codes) */
/* Driving and the game's menus go through the pad (plat_joy; its button
 * table is set in port.c): a button that also sent a driving key would do
 * two things at once (the game reads both). The keys left are for screens
 * that read only keys. */
static const struct { uint32_t button; int vk; } s_keymap[] = {
    { SCE_CTRL_UP, 0x26 }, { SCE_CTRL_DOWN, 0x28 }, { SCE_CTRL_LEFT, 0x25 }, { SCE_CTRL_RIGHT, 0x27 },
    { SCE_CTRL_START, 0x0D },                         /* Enter */
    { SCE_CTRL_SQUARE, 0x22 }, { SCE_CTRL_TRIANGLE, 0x21 },  /* Page Down / Up: the records */
};
#define NKEYMAP (int)(sizeof s_keymap / sizeof s_keymap[0])

#define KEYQ 64
static struct { int vk, down; } s_keyq[KEYQ];
static int s_keyq_r, s_keyq_w;

static void key_push(int vk, int down)
{
    int n = (s_keyq_w + 1) % KEYQ;
    if (n == s_keyq_r) return;
    s_keyq[s_keyq_w].vk = vk;
    s_keyq[s_keyq_w].down = down;
    s_keyq_w = n;
}

/* Debugging (Vita3K): a file KEYS in the data folder, "t0-t1:vk;..." (seconds
 * since start, Windows key codes, as RALLY_KEYS on the PC): scripted presses */
#define MAX_SKEYS 64
static struct { double t0, t1; int vk, down; } s_skeys[MAX_SKEYS];
static int s_nskeys = -1;

static void script_keys(void)
{
    double t = (double)sceKernelGetProcessTimeWide() / 1e6;
    int i;
    if (s_nskeys < 0) {
        char buf[2048], *k = buf;
        FILE *f = fopen("ux0:data/segarallychpc/KEYS", "r");
        size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[n] = 0;
        s_nskeys = 0;
        while (*k && s_nskeys < MAX_SKEYS) {
            double a, b;
            int vk;
            if (sscanf(k, "%lf-%lf:%d", &a, &b, &vk) == 3) {
                s_skeys[s_nskeys].t0 = a; s_skeys[s_nskeys].t1 = b; s_skeys[s_nskeys].vk = vk;
                s_nskeys++;
            }
            while (*k && *k != ';') k++;
            if (*k) k++;
        }
        if (s_nskeys) rt_log("keys: %d scripted presses\n", s_nskeys);
    }
    for (i = 0; i < s_nskeys; i++) {
        int on = t >= s_skeys[i].t0 && t < s_skeys[i].t1;
        if (on != s_skeys[i].down) { s_skeys[i].down = on; key_push(s_skeys[i].vk, on); }
    }
}

int plat_pump(void)
{
    uint32_t changed;
    int i;
    script_keys();
    pad_clear(&s_pad);
    if ((s_tv ? sceCtrlPeekBufferPositive2(0, &s_pad, 1) : sceCtrlPeekBufferPositive(0, &s_pad, 1)) < 0)
        pad_clear(&s_pad);
    if (s_tv && s_pad.buttons != s_prev_buttons && s_pad1_logs < 20) {
        s_pad1_logs++;
        rt_log("plat_vita: controller 1 buttons %x\n", (unsigned)s_pad.buttons);
    }
    if (--s_pad2_check <= 0) {                 /* paired controllers: now and then (a system call) */
        s_pad2_check = 60;
        find_pad2();
    }
    pad_clear(&s_pad2);
    if (s_pad2_port && sceCtrlPeekBufferPositive2(s_pad2_port, &s_pad2, 1) < 0) pad_clear(&s_pad2);
    if (s_pad2.buttons != s_pad2_prev && s_pad2_logs < 20) {
        s_pad2_logs++;
        rt_log("plat_vita: controller 2 (port %d) buttons %x\n", s_pad2_port, (unsigned)s_pad2.buttons);
    }
    s_pad2_prev = s_pad2.buttons;
    changed = s_pad.buttons ^ s_prev_buttons;
    for (i = 0; i < NKEYMAP; i++)
        if (changed & s_keymap[i].button) key_push(s_keymap[i].vk, (s_pad.buttons & s_keymap[i].button) != 0);
    s_prev_buttons = s_pad.buttons;
    return 1;
}

int plat_has_focus(void) { return 1; }

int plat_key_event(int *vk, int *down)
{
    if (s_keyq_r == s_keyq_w) return 0;
    *vk = s_keyq[s_keyq_r].vk;
    *down = s_keyq[s_keyq_r].down;
    s_keyq_r = (s_keyq_r + 1) % KEYQ;
    return 1;
}

int plat_key_down(int vk)
{
    int i;
    for (i = 0; i < s_nskeys; i++)
        if (s_skeys[i].vk == vk && s_skeys[i].down) return 1;
    for (i = 0; i < NKEYMAP; i++)
        if (s_keymap[i].vk == vk && (s_pad.buttons & s_keymap[i].button)) return 1;
    return 0;
}

/* as an XInput pad on the PC (plat_win.c): buttons 1..8 = A B X Y LB RB
 * Back Start (cross circle square triangle L R SELECT START), the d-pad as
 * the POV hat, X = steering, Y = accelerate (up) / brake (down). Joystick
 * 2: the PS TV's second controller. The PS TV's DualShock 3 / 4 (both read
 * with the "2" calls): L1 / R1 are L / R, and R2 / L2 also press cross /
 * square (accelerate / brake), as the 360's triggers. Both joysticks are
 * always present: the game looks for its joysticks once, at start, and a
 * controller paired later would never be read. */
void plat_joy(int index, PlatJoy *j)
{
    static const uint32_t vita[8] = { SCE_CTRL_CROSS, SCE_CTRL_CIRCLE, SCE_CTRL_SQUARE, SCE_CTRL_TRIANGLE,
                                      SCE_CTRL_LTRIGGER, SCE_CTRL_RTRIGGER, SCE_CTRL_SELECT, SCE_CTRL_START };
    static const uint32_t tv[8] = { SCE_CTRL_CROSS | SCE_CTRL_R2, SCE_CTRL_CIRCLE, SCE_CTRL_SQUARE | SCE_CTRL_L2,
                                    SCE_CTRL_TRIANGLE, SCE_CTRL_L1, SCE_CTRL_R1, SCE_CTRL_SELECT, SCE_CTRL_START };
    const uint32_t *map = s_tv ? tv : vita;
    const SceCtrlData *pad = index == 1 ? &s_pad2 : &s_pad;
    uint32_t b = pad->buttons;
    int i, lx, ly;
    memset(j, 0, sizeof *j);
    j->pov = -1;
    if (index < 0 || index > 1) return;
    j->present = 1;
    for (i = 0; i < 8; i++) if (b & map[i]) j->buttons |= 1u << i;
    lx = (int)pad->lx - 128;
    ly = (int)pad->ly - 128;
    lx = lx > 16 ? (lx - 16) * 127 / 111 : lx < -16 ? (lx + 16) * 128 / 112 : 0;   /* dead zone */
    ly = ly > 16 ? (ly - 16) * 127 / 111 : ly < -16 ? (ly + 16) * 128 / 112 : 0;
    if (b & SCE_CTRL_LEFT) lx = -128;
    if (b & SCE_CTRL_RIGHT) lx = 127;
    j->x = lx * 256;
    j->y = ly * 256;
    j->z = j->y;
    {
        int up = b & SCE_CTRL_UP, dn = b & SCE_CTRL_DOWN, lf = b & SCE_CTRL_LEFT, rt = b & SCE_CTRL_RIGHT;
        if (up) j->pov = rt ? 4500 : lf ? 31500 : 0;
        else if (dn) j->pov = rt ? 13500 : lf ? 22500 : 18000;
        else if (rt) j->pov = 9000;
        else if (lf) j->pov = 27000;
    }
}

/* ---- sampling profiler: every 1 ms, on another core, the lifted function
 * the game thread is in (g_cur_func) and what it is doing (perf.c) -------- */
extern uint32_t g_cur_func;
void perf_sample(uint32_t func);

static int sampler_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        sceKernelDelayThread(1000);
        perf_sample(*(volatile uint32_t *)&g_cur_func);
    }
    return 0;
}

static void sampler_start(void)
{
    SceUID t = sceKernelCreateThread("rally_sampler", sampler_thread, 0x10000100 - 8, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

/* ---- audio: 44100 Hz stereo, pulled from the mixer ----------------------------- */
static PlatAudioCb s_cb;
static SceKernelLwMutexWork s_mtx;
#define GRAIN 1024

static int audio_thread(SceSize args, void *argp)
{
    static int16_t buf[2][GRAIN * 2];
    int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, GRAIN, 44100, SCE_AUDIO_OUT_MODE_STEREO);
    int cur = 0;
    (void)args; (void)argp;
    if (port < 0) return 0;
    for (;;) {
        sceKernelLockLwMutex(&s_mtx, 1, NULL);
        s_cb(buf[cur], GRAIN);
        sceKernelUnlockLwMutex(&s_mtx, 1);
        sceAudioOutOutput(port, buf[cur]);
        cur ^= 1;
    }
    return 0;
}

void plat_audio_start(PlatAudioCb cb)
{
    SceUID th;
    s_cb = cb;
    sceKernelCreateLwMutex(&s_mtx, "audio", 2, 0, NULL);
    th = sceKernelCreateThread("audio", audio_thread, 0x10000100, 0x10000, 0, 0x20000 /* core 1 */, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
}

void plat_audio_lock(void) { if (s_cb) sceKernelLockLwMutex(&s_mtx, 1, NULL); }
void plat_audio_unlock(void) { if (s_cb) sceKernelUnlockLwMutex(&s_mtx, 1); }

/* ---- entry ---------------------------------------------------------------- */
int main(void)
{
    sceIoMkdir("ux0:data/segarallychpc", 0777);
    plat_init();
    sampler_start();
    rally_main();
    rt_log_flush();
    sceKernelExitProcess(0);
    return 0;
}
