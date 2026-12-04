/* plat_x360.cpp - the Xbox 360 platform layer (src/runtime/plat.h): a
 * 1280x720 D3D9 device (drawn by gl_d3d9.cpp), XInput, XAudio2, threads,
 * time.
 *
 * The runtime lives in the little-endian world (xbox360/tools/leswap.py):
 * whatever this file writes into its memory (the pad state, key events, the
 * screen size) is stored little-endian, what it reads from there (the
 * sampler's g_cur_func) is swapped, and the audio it mixes arrives as
 * little-endian 16-bit samples, swapped here for XAudio2.
 *
 * Game data (the converter's folder: RALLYD3D.EXE, the data files, MODELS\,
 * BGM\NN.mp3): next to default.xex (game:\), or in game:\data\segarallychpc\.
 * The log and the settings are written there too.
 *
 * Controls, as the Vita's (the game reads a pad as a joystick, plat_joy, and
 * the keyboard; both are given):
 *   left stick / d-pad  steer            A or RT   accelerate
 *   X or LT             brake            B         back
 *   Y                   change view      LB / RB   shift down / up
 *   START               Enter            BACK      the port's options menu
 * and, for the records screens, Y = Page Up, X = Page Down. Controller 2 is
 * player 2 (1P vs 2P). */
#include <xtl.h>
#include <xaudio2.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
extern "C" {
#include "rally_config.h"                 /* RALLY_IMAGE_FIXED: where the game's image goes */
#include "plat.h"
int rally_main(void);
void rt_log(const char *fmt, ...);
void rt_log_flush(void);
void dump_icalls(void);
void perf_sample(uint32_t func);
extern uint32_t g_cur_func;
}

extern "C" int gld3d_init(IDirect3DDevice9 *dev, int w, int h);
extern "C" void gld3d_frame_end(void);
extern "C" ULONG DbgPrint(const char *format, ...);   /* kernel debug output (xenia.log) */

static IDirect3D9 *s_d3d;
static IDirect3DDevice9 *s_dev;
static LARGE_INTEGER s_freq, s_t0;
static char s_datadir[64] = "game:\\";
static const int BB_W = 1280, BB_H = 720;

static void put_le32(void *p, unsigned v)
{
    unsigned char *b = (unsigned char *)p;
    b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); b[2] = (unsigned char)(v >> 16); b[3] = (unsigned char)(v >> 24);
}
static unsigned get_le32(const volatile void *p)
{
    const volatile unsigned char *b = (const volatile unsigned char *)p;
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned)b[3] << 24);
}

static void back_to_dashboard(void) { XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0); }

/* ---- start-up: the game on a thread with a big stack ----------------------
 * The lifted code nests deeply and some frames are large (8 MB on the
 * Vita); the xex's main thread has 256 KB. */

/* a crash: what happened and where, into the log (addresses: default.elf) */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    PCONTEXT c = ep->ContextRecord;
    PEXCEPTION_RECORD r = ep->ExceptionRecord;
    rt_log("\n*** CRASH: exception %08x at %08x, lr %08x, sp %08x, in game function 0x%08X", (unsigned)r->ExceptionCode,
           (unsigned)c->Iar, (unsigned)c->Lr, (unsigned)c->Gpr1, get_le32(&g_cur_func));
    if (r->NumberParameters >= 2)
        rt_log(" (%s %08x)", r->ExceptionInformation[0] ? "write" : "read", (unsigned)r->ExceptionInformation[1]);
    rt_log("\n  code addresses on the stack:");
    {   /* return addresses left on the stack: values in the xex's code range */
        const unsigned *sp = (const unsigned *)(unsigned)c->Gpr1;
        int n = 0;
        for (int i = 0; i < 2048 && n < 24; i++) {
            unsigned v = sp[i];
            if (v >= 0x82000000u && v < 0x84000000u) { rt_log(" %08x", v); n++; }
        }
    }
    rt_log("\n");
    dump_icalls();
    rt_log_flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

/* The game's image (src/runtime/rally_config.h): at a fixed address below
 * 0x80000000, as on the PC (the xex itself is at 0x82000000 and up, where
 * code pointers would have bit 31 set, which the game uses as a flag). */
static void *s_image;
static void plat_fatal_screen(const char *msg);

static bool reserve_image(void)
{
    s_image = VirtualAlloc((void *)RALLY_IMAGE_FIXED, RALLY_IMAGE_FIXED_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (s_image != (void *)RALLY_IMAGE_FIXED) {
        DbgPrint("SegaRally: the image's memory at %08x is not available (got %p)\n", RALLY_IMAGE_FIXED, s_image);
        return false;
    }
    return true;
}

static DWORD WINAPI game_thread(LPVOID)
{
    SetUnhandledExceptionFilter(crash_filter);
    if (!plat_init()) DbgPrint("SegaRally: plat_init failed\n");
    if (s_image != (void *)RALLY_IMAGE_FIXED) {
        plat_fatal_screen("the memory for the game's image could not be reserved");
        return 0;
    }
    {
        void *probe = malloc(64), *big = malloc(4 << 20);
        rt_log("plat_x360: image at %p, heap at %p / %p, stack near %p\n", s_image, probe, big, (void *)&probe);
        free(probe); free(big);
    }
    rally_main();
    rt_log_flush();
    back_to_dashboard();
    return 0;
}

int main()
{
    SetUnhandledExceptionFilter(crash_filter);
    reserve_image();
    HANDLE h = CreateThread(nullptr, 8 * 1024 * 1024, game_thread, nullptr, CREATE_SUSPENDED, nullptr);
    if (!h) { plat_init(); return rally_main(); }
    XSetThreadProcessor(h, 0);
    ResumeThread(h);
    WaitForSingleObject(h, INFINITE);
    back_to_dashboard();
    return 0;
}

/* ---- sampling profiler: every 1 ms, on another hardware thread, the lifted
 * function the game thread is in (g_cur_func) and what it is doing (perf.c) */
static DWORD WINAPI sampler_thread(LPVOID)
{
    for (;;) {
        Sleep(1);
        perf_sample(get_le32(&g_cur_func));
    }
    return 0;
}

static int s_inited;

/* a red screen for a few seconds, then back to the dashboard */
static void plat_fatal_screen(const char *msg)
{
    rt_log("FATAL: %s\n", msg);
    rt_log_flush();
    DbgPrint("SegaRally: %s\n", msg);
    if (s_dev)
        for (int i = 0; i < 300; i++) {
            s_dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(96, 0, 0), 1.0f, 0);
            s_dev->Present(nullptr, nullptr, nullptr, nullptr);
        }
}

extern "C" int plat_init(void)
{
    D3DPRESENT_PARAMETERS pp;
    if (s_inited) return 1;
    s_inited = 1;
    QueryPerformanceFrequency(&s_freq);
    QueryPerformanceCounter(&s_t0);
    atexit(back_to_dashboard);                    /* returning from main would reboot the console */
    {   /* the game files: next to default.xex, or in data\segarallychpc */
        FILE *f = fopen("game:\\RALLYD3D.EXE", "rb");
        if (f) fclose(f);
        else {
            f = fopen("game:\\data\\segarallychpc\\RALLYD3D.EXE", "rb");
            if (f) { fclose(f); strcpy(s_datadir, "game:\\data\\segarallychpc\\"); }
        }
    }
    s_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!s_d3d) return 0;
    memset(&pp, 0, sizeof pp);
    pp.BackBufferWidth = BB_W;
    pp.BackBufferHeight = BB_H;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (FAILED(s_d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &s_dev)))
        return 0;
    if (!gld3d_init(s_dev, BB_W, BB_H)) return 0;
    plat_pump();                                  /* the controllers, before the game first asks */
    {
        HANDLE h = CreateThread(nullptr, 64 * 1024, sampler_thread, nullptr, CREATE_SUSPENDED, nullptr);
        if (h) { XSetThreadProcessor(h, 4); ResumeThread(h); CloseHandle(h); }
    }
    return 1;
}

extern "C" void plat_show(void) {}
extern "C" const char *plat_data_dir(void) { return s_datadir; }
extern "C" void plat_message(const char *title, const char *text)
{
    rt_log("%s: %s\n", title, text);
    DbgPrint("SegaRally: %s: %s\n", title, text);
}

/* ---- time and threads -------------------------------------------------- */
extern "C" uint64_t plat_time_us(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)((t.QuadPart - s_t0.QuadPart) * 1000000 / s_freq.QuadPart);
}

extern "C" void plat_mem_info(unsigned *heap_kb, unsigned *vram_free_kb, unsigned *ram_free_kb)
{
    MEMORYSTATUS ms;
    GlobalMemoryStatus(&ms);
    put_le32(heap_kb, (unsigned)((ms.dwTotalPhys - ms.dwAvailPhys) / 1024));
    put_le32(vram_free_kb, 0);
    put_le32(ram_free_kb, (unsigned)(ms.dwAvailPhys / 1024));
}

extern "C" void plat_sleep_us(uint32_t us) { Sleep(us >= 1000 ? us / 1000 : 0); }

struct Job { void (*fn)(void *); void *arg; };
static DWORD WINAPI job_thread(LPVOID p)
{
    Job j = *(Job *)p;
    delete (Job *)p;
    j.fn(j.arg);
    return 0;
}
extern "C" void plat_thread_start(void (*fn)(void *), void *arg)
{
    Job *j = new Job{ fn, arg };
    HANDLE h = CreateThread(nullptr, 256 * 1024, job_thread, j, CREATE_SUSPENDED, nullptr);
    if (!h) { delete j; fn(arg); return; }
    XSetThreadProcessor(h, 2);                    /* the background jobs (music, the log): another core */
    SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL);
    ResumeThread(h);
    CloseHandle(h);
}

extern "C" void *plat_sem_new(int initial) { return CreateSemaphore(nullptr, initial, 0x7FFFFFFF, nullptr); }
extern "C" void plat_sem_wait(void *sem) { WaitForSingleObject((HANDLE)sem, INFINITE); }
extern "C" void plat_sem_post(void *sem) { ReleaseSemaphore((HANDLE)sem, 1, nullptr); }

/* ---- video: one fixed 16:9 screen ----------------------------------------- */
extern "C" int plat_has_window_modes(void) { return 0; }
extern "C" int plat_window_mode(void) { return 4; }
extern "C" void plat_window_set(int mode, int wide) { (void)mode; (void)wide; }
extern "C" void plat_screen_size(int *w, int *h) { put_le32(w, BB_W); put_le32(h, BB_H); }
extern "C" void plat_set_vsync(int on) { (void)on; }

extern "C" void plat_swap(void)
{
    gld3d_frame_end();
    s_dev->Present(nullptr, nullptr, nullptr, nullptr);
}

/* ---- input ---------------------------------------------------------------- */
static XINPUT_STATE s_pad[2];
static bool s_pad_ok[2];
static WORD s_prev_buttons;
static int s_p1 = -1;                             /* the controller that is player 1 (slot 0 or 1) */

/* the keys a button stands for (Windows virtual-key codes). Driving and the
 * game's menus go through the pad (plat_joy; its button table is set in
 * port.c): a button that also sent a driving key would do two things at
 * once. The keys left are for screens that read only keys. */
static const struct { WORD button; int vk; } s_keymap[] = {
    { XINPUT_GAMEPAD_DPAD_UP, 0x26 }, { XINPUT_GAMEPAD_DPAD_DOWN, 0x28 },
    { XINPUT_GAMEPAD_DPAD_LEFT, 0x25 }, { XINPUT_GAMEPAD_DPAD_RIGHT, 0x27 },
    { XINPUT_GAMEPAD_START, 0x0D },                                   /* Enter */
    { XINPUT_GAMEPAD_X, 0x22 }, { XINPUT_GAMEPAD_Y, 0x21 },           /* Page Down / Up: the records */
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

/* The buttons that send keys (START = Enter, the d-pad = arrows): player 1's
 * controller once known, either before (START on the title from any slot).
 * Never both after: the game reads the keys and the joystick together, so
 * the second controller would also move player 1 (console test 3, 1P vs 2P). */
static WORD key_buttons(void)
{
    if (s_p1 >= 0) return s_pad[s_p1].Gamepad.wButtons;
    return s_pad[0].Gamepad.wButtons | s_pad[1].Gamepad.wButtons;
}

extern "C" int plat_pump(void)
{
    for (int i = 0; i < 2; i++) {
        static bool was[2];
        bool ok = XInputGetState(i, &s_pad[i]) == ERROR_SUCCESS;
        if (ok != was[i]) rt_log("plat_x360: controller %d %s\n", i + 1, ok ? "connected" : "not connected");
        was[i] = ok;
        s_pad_ok[i] = ok;
        if (!ok) memset(&s_pad[i], 0, sizeof s_pad[i]);
    }
    {   /* Debugging (Xenia, one keyboard): a file JOY2MIRROR in the data folder
         * makes controller 2 a copy of controller 1 (both players of 1P vs 2P) */
        static int mirror = -1;
        if (mirror < 0) {
            char p[96];
            FILE *f;
            snprintf(p, sizeof p, "%sJOY2MIRROR", s_datadir);
            f = fopen(p, "rb");
            mirror = f != nullptr;
            if (f) { fclose(f); rt_log("plat_x360: controller 2 mirrors controller 1 (JOY2MIRROR)\n"); }
        }
        if (mirror) { s_pad[1] = s_pad[0]; s_pad_ok[1] = s_pad_ok[0]; }
    }
    if (s_p1 < 0)   /* player 1: the first controller to press something (any slot) */
        for (int i = 0; i < 2; i++)
            if (s_pad_ok[i] && (s_pad[i].Gamepad.wButtons || s_pad[i].Gamepad.bRightTrigger > 40)) {
                s_p1 = i;
                rt_log("plat_x360: controller %d is player 1\n", i + 1);
                break;
            }
    WORD b = key_buttons(), changed = b ^ s_prev_buttons;
    {   /* the first changes, for the log (input on hardware) */
        static int logged;
        if (changed && logged < 40) {
            logged++;
            rt_log("plat_x360: buttons %04x (pad 1 %04x, pad 2 %04x), triggers %d/%d, left stick %d,%d\n", b,
                   s_pad[0].Gamepad.wButtons, s_pad[1].Gamepad.wButtons, s_pad[0].Gamepad.bLeftTrigger,
                   s_pad[0].Gamepad.bRightTrigger, s_pad[0].Gamepad.sThumbLX, s_pad[0].Gamepad.sThumbLY);
        }
    }
    for (int i = 0; i < NKEYMAP; i++)
        if (changed & s_keymap[i].button) key_push(s_keymap[i].vk, (b & s_keymap[i].button) != 0);
    s_prev_buttons = b;
    return 1;
}

extern "C" int plat_has_focus(void) { return 1; }

extern "C" int plat_key_event(int *vk, int *down)
{
    if (s_keyq_r == s_keyq_w) return 0;
    put_le32(vk, (unsigned)s_keyq[s_keyq_r].vk);
    put_le32(down, (unsigned)s_keyq[s_keyq_r].down);
    s_keyq_r = (s_keyq_r + 1) % KEYQ;
    return 1;
}

extern "C" int plat_key_down(int vk)
{
    WORD b = key_buttons();
    for (int i = 0; i < NKEYMAP; i++)
        if (s_keymap[i].vk == vk && (b & s_keymap[i].button)) return 1;
    return 0;
}

static int stick(int v)
{
    v >>= 8;                                      /* -128..127 */
    return v > 24 ? (v - 24) * 127 / 103 : v < -24 ? (v + 24) * 128 / 104 : 0;   /* dead zone */
}

/* as an XInput pad on the PC (plat_win.c): buttons 1..8 = A B X Y LB RB
 * Back Start, the d-pad as the POV hat, X = steering, Y = accelerate (up) /
 * brake (down); the triggers as A / X */
extern "C" void plat_joy(int index, PlatJoy *out)
{
    static const WORD map[8] = { XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
                                 XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
                                 XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START };
    PlatJoy j;
    memset(&j, 0, sizeof j);
    j.pov = -1;
    int joy = index;
    if (index == 0 || index == 1) {               /* joystick 1 = player 1's controller, 2 = the other */
        int p1 = s_p1 < 0 ? 0 : s_p1;
        index = index == 0 ? p1 : 1 - p1;
    }
    /* Always present, as the Vita's: the game looks for its joysticks once,
     * at start-up (0x45B370), before the controllers are first read (console
     * test 2: every button but START / BACK - keys - was ignored) */
    if (index >= 0 && index < 2) j.present = 1;
    if (index >= 0 && index < 2 && s_pad_ok[index]) {
        const XINPUT_GAMEPAD &g = s_pad[index].Gamepad;
        WORD b = g.wButtons;
        int lx = stick(g.sThumbLX), ly = -stick(g.sThumbLY);
        for (int i = 0; i < 8; i++) if (b & map[i]) j.buttons |= 1u << i;
        if (g.bRightTrigger > 40) j.buttons |= 1u << 0;
        if (g.bLeftTrigger > 40) j.buttons |= 1u << 2;
        if (b & XINPUT_GAMEPAD_DPAD_LEFT) lx = -128;
        if (b & XINPUT_GAMEPAD_DPAD_RIGHT) lx = 127;
        j.x = lx * 256;
        j.y = ly * 256;
        j.z = j.y;
        int up = b & XINPUT_GAMEPAD_DPAD_UP, dn = b & XINPUT_GAMEPAD_DPAD_DOWN;
        int lf = b & XINPUT_GAMEPAD_DPAD_LEFT, rt = b & XINPUT_GAMEPAD_DPAD_RIGHT;
        if (up) j.pov = rt ? 4500 : lf ? 31500 : 0;
        else if (dn) j.pov = rt ? 13500 : lf ? 22500 : 18000;
        else if (rt) j.pov = 9000;
        else if (lf) j.pov = 27000;
    }
    {   /* the first presses each joystick sees (which controller is which, 1P vs 2P) */
        static int logged[2];
        static uint32_t last[2];
        if (joy >= 0 && joy < 2 && j.buttons != last[joy] && logged[joy] < 30) {
            logged[joy]++;
            rt_log("plat_x360: joystick %d (controller %d) buttons %x\n", joy + 1, index + 1, (unsigned)j.buttons);
        }
        if (joy >= 0 && joy < 2) last[joy] = j.buttons;
    }
    /* into little-endian memory, field by field (all 32-bit) */
    const unsigned *src = (const unsigned *)&j;
    for (unsigned i = 0; i < sizeof j / 4; i++) put_le32((unsigned *)out + i, src[i]);
}

/* ---- audio: XAudio2, a feeder thread keeping 3 buffers queued ------------ */
static PlatAudioCb s_cb;
static CRITICAL_SECTION s_cs;
static IXAudio2 *s_xa;
static IXAudio2SourceVoice *s_voice;
#define NBUF 3
#define BUFFRAMES 1024

static DWORD WINAPI audio_thread(LPVOID)
{
    static short buf[NBUF][BUFFRAMES * 2];
    int cur = 0;
    for (;;) {
        XAUDIO2_VOICE_STATE vs;
        s_voice->GetState(&vs);
        if (vs.BuffersQueued >= NBUF) { Sleep(2); continue; }
        EnterCriticalSection(&s_cs);
        s_cb(buf[cur], BUFFRAMES);
        LeaveCriticalSection(&s_cs);
        for (int i = 0; i < BUFFRAMES * 2; i++) {   /* little-endian samples -> native */
            unsigned short v = (unsigned short)buf[cur][i];
            buf[cur][i] = (short)((v >> 8) | (v << 8));
        }
        XAUDIO2_BUFFER xb;
        memset(&xb, 0, sizeof xb);
        xb.AudioBytes = BUFFRAMES * 4;
        xb.pAudioData = (const BYTE *)buf[cur];
        s_voice->SubmitSourceBuffer(&xb);
        cur = (cur + 1) % NBUF;
    }
    return 0;
}

extern "C" void plat_audio_start(PlatAudioCb cb)
{
    WAVEFORMATEX wf;
    IXAudio2MasteringVoice *master;
    InitializeCriticalSection(&s_cs);
    if (FAILED(XAudio2Create(&s_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(s_xa->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, 0, nullptr))) {
        rt_log("plat_x360: XAudio2 unavailable, no sound\n");
        return;
    }
    memset(&wf, 0, sizeof wf);
    wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = 44100; wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4; wf.nAvgBytesPerSec = 44100 * 4;
    if (FAILED(s_xa->CreateSourceVoice(&s_voice, &wf, 0, XAUDIO2_DEFAULT_FREQ_RATIO, nullptr, nullptr, nullptr))) {
        rt_log("plat_x360: CreateSourceVoice failed, no sound\n");
        return;
    }
    s_voice->Start(0, XAUDIO2_COMMIT_NOW);
    rt_log("plat_x360: XAudio2 started (44100 Hz stereo)\n");
    s_cb = cb;
    HANDLE h = CreateThread(nullptr, 64 * 1024, audio_thread, nullptr, CREATE_SUSPENDED, nullptr);
    if (h) { XSetThreadProcessor(h, 3); ResumeThread(h); CloseHandle(h); }
}

extern "C" void plat_audio_lock(void) { if (s_cb) EnterCriticalSection(&s_cs); }
extern "C" void plat_audio_unlock(void) { if (s_cb) LeaveCriticalSection(&s_cs); }
