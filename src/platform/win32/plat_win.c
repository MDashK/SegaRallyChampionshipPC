/* plat_win.c - Windows platform layer: a resizable window with an OpenGL
 * 1.x context (Alt+Enter: borderless full screen), keyboard, XInput pads,
 * waveOut audio, the clock and the data folder.
 *
 * The Windows build is the test bed for the PS Vita port: the game runs on
 * the same portable runtime (no real Win32/DirectX calls from game code), so
 * whatever works here works on the Vita, which only swaps this file.
 */
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
#include "rally.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "opengl32.lib")

static LARGE_INTEGER s_freq, s_t0;
static char s_data_dir[MAX_PATH];
static HWND s_wnd;
static HDC s_dc;
static int s_quit;

/* ---- time ------------------------------------------------------------------ */
uint64_t plat_time_us(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)((t.QuadPart - s_t0.QuadPart) * 1000000ull / (uint64_t)s_freq.QuadPart);
}

void plat_mem_info(unsigned *heap_kb, unsigned *vram_free_kb, unsigned *ram_free_kb)
{
    PROCESS_MEMORY_COUNTERS pmc;
    memset(&pmc, 0, sizeof pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    *heap_kb = (unsigned)(pmc.PagefileUsage / 1024);   /* private bytes */
    *vram_free_kb = *ram_free_kb = 0;
}

void plat_sleep_us(uint32_t us)
{
    /* with timeBeginPeriod(1) Sleep is good to about a millisecond */
    if (us >= 1000) Sleep(us / 1000);
    else Sleep(0);
}

struct job { void (*fn)(void *); void *arg; };
static DWORD WINAPI job_thread(LPVOID p)
{
    struct job j = *(struct job *)p;
    free(p);
    j.fn(j.arg);
    return 0;
}

void *plat_sem_new(int initial) { return CreateSemaphoreA(NULL, initial, 0x7FFFFFFF, NULL); }
void plat_sem_wait(void *sem) { WaitForSingleObject((HANDLE)sem, INFINITE); }
void plat_sem_post(void *sem) { ReleaseSemaphore((HANDLE)sem, 1, NULL); }

void plat_thread_start(void (*fn)(void *), void *arg)
{
    struct job *j = (struct job *)malloc(sizeof *j);
    HANDLE h;
    if (!j) { fn(arg); return; }
    j->fn = fn; j->arg = arg;
    h = CreateThread(NULL, 0, job_thread, j, 0, NULL);
    if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); }
    else { free(j); fn(arg); }
}

/* ---- data folder --------------------------------------------------------------- */
const char *plat_data_dir(void) { return s_data_dir; }

static int file_exists(const char *p)
{
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* RALLY_DATA, else the exe's folder, else data\segarallychpc\ beside it (the
 * converter's output folder), else ..\_Game (build\ next to _Game\) */
static void find_data_dir(void)
{
    char exe[MAX_PATH], *slash, probe[MAX_PATH];
    const char *env = getenv("RALLY_DATA");
    int up, k;
    if (env && *env) {
        snprintf(s_data_dir, sizeof s_data_dir, "%s%s", env,
                 (env[strlen(env) - 1] == '\\' || env[strlen(env) - 1] == '/') ? "" : "\\");
        return;
    }
    GetModuleFileNameA(NULL, exe, sizeof exe);
    slash = strrchr(exe, '\\');
    if (slash) slash[1] = 0;
    snprintf(probe, sizeof probe, "%sRALLYD3D.EXE", exe);
    if (file_exists(probe)) { strcpy(s_data_dir, exe); return; }
    snprintf(probe, sizeof probe, "%sdata\\segarallychpc\\RALLYD3D.EXE", exe);
    if (file_exists(probe)) { snprintf(s_data_dir, sizeof s_data_dir, "%sdata\\segarallychpc\\", exe); return; }
    for (up = 1; up <= 3; up++) {
        char base[MAX_PATH];
        strcpy(base, exe);
        for (k = 0; k < up; k++) {
            size_t n = strlen(base);
            if (n && base[n - 1] == '\\') base[n - 1] = 0;
            slash = strrchr(base, '\\');
            if (slash) slash[1] = 0;
        }
        snprintf(probe, sizeof probe, "%s_Game\\RALLYD3D.EXE", base);
        if (file_exists(probe)) { snprintf(s_data_dir, sizeof s_data_dir, "%s_Game\\", base); return; }
    }
    strcpy(s_data_dir, exe);
}

void plat_message(const char *title, const char *text)
{
    MessageBoxA(s_wnd, text, title, MB_OK | MB_ICONINFORMATION);
}

/* ---- keyboard --------------------------------------------------------------------- */
#define KQ 64
static struct { int vk, down; } s_keyq[KQ];
static int s_kq_head, s_kq_n;

static void key_push(int vk, int down)
{
    if (s_kq_n == KQ) return;
    s_keyq[(s_kq_head + s_kq_n++) % KQ].vk = vk;
    s_keyq[(s_kq_head + s_kq_n - 1) % KQ].down = down;
}

int plat_key_event(int *vk, int *down)
{
    if (!s_kq_n) return 0;
    *vk = s_keyq[s_kq_head].vk;
    *down = s_keyq[s_kq_head].down;
    s_kq_head = (s_kq_head + 1) % KQ;
    s_kq_n--;
    return 1;
}

/* RALLY_KEYS="t0-t1:vk;...": scripted key presses for tests (seconds since
 * start, Windows virtual-key codes in decimal, e.g. 13 Enter, 38 Up) */
#define MAX_SCRIPT_KEYS 64
static struct { double t0, t1; int vk, down; } s_skeys[MAX_SCRIPT_KEYS];
static int s_nskeys = -1;

static void script_keys(void)
{
    double t = plat_time_us() / 1e6;
    int i;
    if (s_nskeys < 0) {
        const char *k = getenv("RALLY_KEYS");
        s_nskeys = 0;
        while (k && *k && s_nskeys < MAX_SCRIPT_KEYS) {
            double a, b;
            int vk;
            if (sscanf(k, "%lf-%lf:%d", &a, &b, &vk) == 3) {
                s_skeys[s_nskeys].t0 = a; s_skeys[s_nskeys].t1 = b; s_skeys[s_nskeys].vk = vk;
                s_nskeys++;
            }
            while (*k && *k != ';') k++;
            if (*k) k++;
        }
    }
    for (i = 0; i < s_nskeys; i++) {
        int on = t >= s_skeys[i].t0 && t < s_skeys[i].t1;
        if (on != s_skeys[i].down) { s_skeys[i].down = on; key_push(s_skeys[i].vk, on); }
    }
}

static int script_key_down(int vk)
{
    int i;
    for (i = 0; i < (s_nskeys > 0 ? s_nskeys : 0); i++)
        if (s_skeys[i].vk == vk && s_skeys[i].down) return 1;
    return 0;
}

int plat_has_focus(void) { return (s_wnd && GetForegroundWindow() == s_wnd) || s_nskeys > 0; }
int plat_key_down(int vk)
{
    return script_key_down(vk) || (s_wnd && GetForegroundWindow() == s_wnd && (GetAsyncKeyState(vk) & 0x8000) != 0);
}

/* ---- window -------------------------------------------------------------------------- */
/* window modes: 0..3 = 1x..4x of 480 lines (4:3 or 16:9), 4 = borderless
 * full screen over the monitor; s_win_last: the windowed mode Alt+Enter
 * returns to */
static int s_win_mode = 1, s_win_wide, s_win_last = 1;

int plat_has_window_modes(void) { return 1; }
int plat_window_mode(void) { return s_win_mode; }

void plat_window_set(int mode, int wide)
{
    MONITORINFO mi;
    if (mode < 0 || mode >= PLAT_WIN_MODES) mode = 1;
    mi.cbSize = sizeof mi;
    GetMonitorInfoA(MonitorFromWindow(s_wnd, MONITOR_DEFAULTTONEAREST), &mi);
    s_win_wide = wide;
    if (mode == 4) {
        RECT m = mi.rcMonitor;
        SetWindowLongA(s_wnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(s_wnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        int h = 480 * (mode + 1), w = wide ? ((h * 16 / 9) + 1) & ~1 : h * 4 / 3;
        RECT wa = mi.rcWork, r;
        int maxw, maxh;
        DWORD st = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        r.left = r.top = 0; r.right = 640; r.bottom = 480;
        AdjustWindowRect(&r, st, FALSE);
        maxw = (wa.right - wa.left) - ((r.right - r.left) - 640);
        maxh = (wa.bottom - wa.top) - ((r.bottom - r.top) - 480);
        if (w > maxw) { h = h * maxw / w; w = maxw; }   /* bigger than the screen: the largest that fits */
        if (h > maxh) { w = w * maxh / h; h = maxh; }
        r.left = r.top = 0; r.right = w; r.bottom = h;
        AdjustWindowRect(&r, st, FALSE);
        SetWindowLongA(s_wnd, GWL_STYLE, st);
        SetWindowPos(s_wnd, HWND_NOTOPMOST,
                     wa.left + ((wa.right - wa.left) - (r.right - r.left)) / 2,
                     wa.top + ((wa.bottom - wa.top) - (r.bottom - r.top)) / 2,
                     r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        s_win_last = mode;
    }
    s_win_mode = mode;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CLOSE: s_quit = 1; return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) {   /* Alt+Enter: full screen <-> the last window size */
            if (!(lp & (1 << 30))) plat_window_set(s_win_mode == 4 ? s_win_last : 4, s_win_wide);
            return 0;
        }
        if (wp == VK_F4) { s_quit = 1; return 0; }
        key_push((int)wp, 1);
        return 0;   /* Alt alone would open the system menu and stall the game */
    case WM_SYSKEYUP: key_push((int)wp, 0); return 0;
    case WM_SYSCHAR: return 0;
    case WM_KEYDOWN: key_push((int)wp, 1); return 0;
    case WM_KEYUP: key_push((int)wp, 0); return 0;
    case WM_SYSCOMMAND: if ((wp & 0xFFF0) == SC_KEYMENU) return 0; break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && s_win_mode == 4) { SetCursor(NULL); return TRUE; }
        break;
    }
    return DefWindowProcA(h, m, wp, lp);
}

int plat_init(void)
{
    WNDCLASSA wc;
    PIXELFORMATDESCRIPTOR pfd;
    RECT r, wa;
    HGLRC rc;
    int pf, scale = 2;
    {
        typedef BOOL (WINAPI *DpiFn)(void);
        DpiFn f = (DpiFn)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDPIAware");
        if (f) f();
    }
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "SegaRallyRecomp";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassA(&wc);
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    while (scale > 1 && (640 * scale > wa.right - wa.left - 32 || 480 * scale > wa.bottom - wa.top - 64)) scale--;
    r.left = 0; r.top = 0; r.right = 640 * scale; r.bottom = 480 * scale;
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    s_wnd = CreateWindowA("SegaRallyRecomp", "Sega Rally Championship", WS_OVERLAPPEDWINDOW,
                          wa.left + ((wa.right - wa.left) - (r.right - r.left)) / 2,
                          wa.top + ((wa.bottom - wa.top) - (r.bottom - r.top)) / 2,
                          r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!s_wnd) return 0;
    s_dc = GetDC(s_wnd);
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pf = ChoosePixelFormat(s_dc, &pfd);
    SetPixelFormat(s_dc, pf, &pfd);
    rc = wglCreateContext(s_dc);
    if (!rc || !wglMakeCurrent(s_dc, rc)) return 0;
    plat_set_vsync(0);   /* the frame pacer keeps the time */
    rt_log("plat: OpenGL %s (%s)\n", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER));
    return 1;
}

void plat_show(void)
{
    if (s_wnd && !IsWindowVisible(s_wnd)) {
        ShowWindow(s_wnd, SW_SHOW);
        SetForegroundWindow(s_wnd);
    }
}

void plat_set_vsync(int on)
{
    typedef BOOL (WINAPI *SwapFn)(int);
    SwapFn swap = (SwapFn)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap) swap(on);
}

void plat_screen_size(int *w, int *h)
{
    RECT r;
    if (s_wnd && GetClientRect(s_wnd, &r) && r.right > 0 && r.bottom > 0) { *w = r.right; *h = r.bottom; }
    else { *w = 640; *h = 480; }
}

/* RALLY_SHOT=N: save every Nth frame as shot_XXXX.bmp in the working folder */
static void debug_shot(void)
{
    static int frame, every = -1, from;
    if (every < 0) {
        every = getenv("RALLY_SHOT") ? atoi(getenv("RALLY_SHOT")) : 0;
        from = getenv("RALLY_SHOT_FROM") ? atoi(getenv("RALLY_SHOT_FROM")) : 0;   /* first frame */
    }
    frame++;
    if (every > 0 && frame >= from && frame % every == 0) {
        static unsigned char *px;
        static int pxsize;
        int w, h, size;
        char name[64];
        FILE *f;
        BITMAPFILEHEADER fh;
        BITMAPINFOHEADER ih;
        plat_screen_size(&w, &h);
        w &= ~3;
        size = w * h * 3;
        if (size > pxsize) { free(px); px = (unsigned char *)malloc(size); pxsize = px ? size : 0; }
        if (!px) return;
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, w, h, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, px);
        snprintf(name, sizeof name, "shot_%04d.bmp", frame / every);
        f = fopen(name, "wb");
        if (!f) return;
        memset(&fh, 0, sizeof fh); memset(&ih, 0, sizeof ih);
        fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + size;
        ih.biSize = sizeof ih; ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24;
        fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f); fwrite(px, size, 1, f);
        fclose(f);
    }
}

void plat_swap(void) { debug_shot(); SwapBuffers(s_dc); }

int plat_pump(void)
{
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    script_keys();
    return !s_quit;
}

/* ---- XInput pads ------------------------------------------------------------------------ */
typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad pad; } XState;
typedef DWORD (WINAPI *XGetStateFn)(DWORD, XState *);
static XGetStateFn s_xget;
static int s_xinit;

void plat_joy(int index, PlatJoy *j)
{
    XState st;
    memset(j, 0, sizeof *j);
    j->pov = -1;
    if (!s_xinit) {
        static const char *const dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        int i;
        s_xinit = 1;
        for (i = 0; i < 3 && !s_xget; i++) {
            HMODULE m = LoadLibraryA(dlls[i]);
            if (m) s_xget = (XGetStateFn)GetProcAddress(m, "XInputGetState");
        }
    }
    if (!s_xget || index > 3 || s_xget((DWORD)index, &st) != 0) return;
    j->present = 1;
    /* the game reads X (steering) and Y (up = accelerate, down = brake):
     * the triggers drive Y when pressed, else the left stick does */
    j->x = st.pad.lx;
    if (st.pad.lt > 8 || st.pad.rt > 8) j->y = ((int)st.pad.lt - (int)st.pad.rt) * 128;
    else j->y = -st.pad.ly - 1;
    j->z = ((int)st.pad.lt - (int)st.pad.rt) * 128;
    j->r = st.pad.rx;
    j->u = -st.pad.ry - 1;
    j->v = 0;
    {
        static const WORD map[10] = { 0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0020, 0x0010, 0x0040, 0x0080 };
        int i;
        for (i = 0; i < 10; i++) if (st.pad.buttons & map[i]) j->buttons |= 1u << i;
        if (st.pad.lt > 64) j->buttons |= 1u << 10;
        if (st.pad.rt > 64) j->buttons |= 1u << 11;
    }
    {
        int up = st.pad.buttons & 1, dn = st.pad.buttons & 2, lf = st.pad.buttons & 4, rt = st.pad.buttons & 8;
        if (up) j->pov = rt ? 4500 : lf ? 31500 : 0;
        else if (dn) j->pov = rt ? 13500 : lf ? 22500 : 18000;
        else if (rt) j->pov = 9000;
        else if (lf) j->pov = 27000;
    }
}

/* ---- audio: waveOut with a feeder thread -------------------------------------------------- */
static PlatAudioCb s_cb;
static CRITICAL_SECTION s_cs;
#define NBUF 4
#define BUFFRAMES 1024

static DWORD WINAPI audio_thread(LPVOID p)
{
    HWAVEOUT wo;
    WAVEFORMATEX f;
    WAVEHDR hdr[NBUF];
    static int16_t buf[NBUF][BUFFRAMES * 2];
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    int i;
    (void)p;
    memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = 44100; f.wBitsPerSample = 16;
    f.nBlockAlign = 4; f.nAvgBytesPerSec = 44100 * 4;
    if (waveOutOpen(&wo, WAVE_MAPPER, &f, (DWORD_PTR)ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        rt_log("plat: no audio output\n");
        return 0;
    }
    memset(hdr, 0, sizeof hdr);
    for (i = 0; i < NBUF; i++) {
        hdr[i].lpData = (LPSTR)buf[i];
        hdr[i].dwBufferLength = BUFFRAMES * 4;
        waveOutPrepareHeader(wo, &hdr[i], sizeof hdr[i]);
        memset(buf[i], 0, sizeof buf[i]);
        waveOutWrite(wo, &hdr[i], sizeof hdr[i]);
    }
    for (;;) {
        WaitForSingleObject(ev, 50);
        for (i = 0; i < NBUF; i++) {
            if (hdr[i].dwFlags & WHDR_DONE) {
                EnterCriticalSection(&s_cs);
                s_cb(buf[i], BUFFRAMES);
                LeaveCriticalSection(&s_cs);
                waveOutWrite(wo, &hdr[i], sizeof hdr[i]);
            }
        }
    }
}

void plat_audio_start(PlatAudioCb cb)
{
    HANDLE h;
    s_cb = cb;
    h = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    if (h) { SetThreadPriority(h, THREAD_PRIORITY_TIME_CRITICAL); CloseHandle(h); }
}

void plat_audio_lock(void) { if (s_cb) EnterCriticalSection(&s_cs); }
void plat_audio_unlock(void) { if (s_cb) LeaveCriticalSection(&s_cs); }

/* ---- crash report: exception, lifted state, symbolised host stack (rally.pdb) ---------------- */
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    HANDLE proc = GetCurrentProcess(), th = GetCurrentThread();
    STACKFRAME64 sf;
    CONTEXT ctx = *ep->ContextRecord;
    char symbuf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *sym = (SYMBOL_INFO *)symbuf;
    int i;
    rt_log("\n*** CRASH: exception 0x%08lx at %p", ep->ExceptionRecord->ExceptionCode,
           ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        rt_log(" (%s 0x%08lx)", ep->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
               (unsigned long)ep->ExceptionRecord->ExceptionInformation[1]);
    rt_log("\n  guest: in 0x%08X eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
           g_cur_func, g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    { void dump_icalls(void); void rally_debug_dump(void); dump_icalls(); rally_debug_dump(); }
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(proc, NULL, TRUE);
    memset(&sf, 0, sizeof sf);
    sf.AddrPC.Offset = ctx.Eip; sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Ebp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Esp; sf.AddrStack.Mode = AddrModeFlat;
    for (i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_I386, proc, th, &sf, &ctx, NULL,
                                       SymFunctionTableAccess64, SymGetModuleBase64, NULL); i++) {
        DWORD64 disp = 0;
        memset(sym, 0, sizeof symbuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        if (SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym)) {
            IMAGEHLP_LINE64 line;
            DWORD ld = 0;
            line.SizeOfStruct = sizeof line;
            if (SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &ld, &line))
                rt_log("  #%d %s+0x%llx (%s:%lu)\n", i, sym->Name, disp, line.FileName, line.LineNumber);
            else
                rt_log("  #%d %s+0x%llx\n", i, sym->Name, disp);
        } else {
            if (i > 2) break;
            rt_log("  #%d 0x%08llx\n", i, sf.AddrPC.Offset);
        }
    }
    ExitProcess(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* ---- RALLY_SAMPLE=ms: sampling profiler ---------------------------------------------------- *
 * Every few ms the game thread is suspended and the lifted function running
 * (g_cur_func) and the host function (EIP, symbolised) are counted; every
 * 5 s the most frequent ones go to the log, with the share of samples spent
 * sleeping or waiting in the OS. */
static HANDLE s_mainthread;
#define PROF_N 4096
static struct { uint32_t key; unsigned n; } s_prof_g[PROF_N], s_prof_h[PROF_N];

static void prof_add(void *tab, uint32_t key)
{
    struct { uint32_t key; unsigned n; } *t = tab;
    uint32_t i = (key * 2654435761u) & (PROF_N - 1);
    while (t[i].n && t[i].key != key) i = (i + 1) & (PROF_N - 1);
    t[i].key = key;
    t[i].n++;
}

static int prof_cmp(const void *a, const void *b)
{
    return (int)((const unsigned *)b)[1] - (int)((const unsigned *)a)[1];
}

static void prof_dump(unsigned total)
{
    HANDLE proc = GetCurrentProcess();
    char symbuf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *sym = (SYMBOL_INFO *)symbuf;
    int i;
    qsort(s_prof_g, PROF_N, sizeof s_prof_g[0], prof_cmp);
    qsort(s_prof_h, PROF_N, sizeof s_prof_h[0], prof_cmp);
    rt_log("[profile] %u samples; lifted functions:", total);
    for (i = 0; i < 12 && s_prof_g[i].n; i++)
        rt_log(" %08X %u%%", s_prof_g[i].key, s_prof_g[i].n * 100 / (total ? total : 1));
    rt_log("\n[profile] host:");
    for (i = 0; i < 12 && s_prof_h[i].n; i++) {
        DWORD64 disp = 0;
        memset(sym, 0, sizeof symbuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        if (SymFromAddr(proc, s_prof_h[i].key, &disp, sym)) rt_log(" %s %u%%", sym->Name, s_prof_h[i].n * 100 / (total ? total : 1));
        else rt_log(" %08X %u%%", s_prof_h[i].key, s_prof_h[i].n * 100 / (total ? total : 1));
    }
    rt_log("\n");
    memset(s_prof_g, 0, sizeof s_prof_g);
    memset(s_prof_h, 0, sizeof s_prof_h);
}

static DWORD WINAPI prof_thread(LPVOID p)
{
    int period = (int)(INT_PTR)p;
    unsigned total = 0;
    uint64_t next = plat_time_us() + 5000000;
    SymSetOptions(SYMOPT_UNDNAME);
    SymInitialize(GetCurrentProcess(), NULL, TRUE);
    for (;;) {
        CONTEXT c;
        Sleep(period);
        if (SuspendThread(s_mainthread) == (DWORD)-1) return 0;
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(s_mainthread, &c)) {
            DWORD64 base = SymGetModuleBase64(GetCurrentProcess(), c.Eip);
            /* outside the exe (OS / driver code): count the caller frame instead */
            prof_add(s_prof_h, base == 0x60000000u ? (uint32_t)c.Eip : 0xFFFFFFFFu);
            prof_add(s_prof_g, g_cur_func);
            total++;
        }
        ResumeThread(s_mainthread);
        if (plat_time_us() >= next) { prof_dump(total); total = 0; next += 5000000; }
    }
}

/* ---- entry -------------------------------------------------------------------------------- */
int rally_main(void);

/* A window program (no console); --console opens one for the log. */
int main(int argc, char **argv)
{
    int i;
    char probe[MAX_PATH + 16];
    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--console") && AllocConsole()) {
            freopen("CONOUT$", "w", stdout);
            freopen("CONOUT$", "w", stderr);
        }
    QueryPerformanceFrequency(&s_freq);
    QueryPerformanceCounter(&s_t0);
    timeBeginPeriod(1);
    InitializeCriticalSection(&s_cs);
    SetUnhandledExceptionFilter(crash_filter);
    if (getenv("RALLY_SAMPLE")) {
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_mainthread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        CreateThread(NULL, 0, prof_thread, (LPVOID)(INT_PTR)atoi(getenv("RALLY_SAMPLE")), 0, NULL);
    }
    find_data_dir();
    snprintf(probe, sizeof probe, "%sRALLYD3D.EXE", s_data_dir);
    if (!file_exists(probe)) {
        MessageBoxA(NULL, "Game files not found.\n\nPut this program in the converter's output folder, next to its "
                    "\"data\" folder (or in the game folder, next to RALLYD3D.EXE).", "Sega Rally Championship",
                    MB_OK | MB_ICONEXCLAMATION);
        return 1;
    }
    if (!plat_init()) { MessageBoxA(NULL, "Could not create an OpenGL window.", "Sega Rally", MB_OK); return 1; }
    return rally_main();
}
