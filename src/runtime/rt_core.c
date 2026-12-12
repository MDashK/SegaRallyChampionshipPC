/* rt_core.c - the lifted machine: registers, dispatch, guest stack, calls.
 *
 * Every lifted function is a void(void) C function over global x86 registers
 * (pcrecomp recomp32 model). This file owns those globals, resolves indirect
 * call targets, and lets host code (window procedures, callbacks, WinMain)
 * run guest code on the guest stack.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rally.h"

/* ---- register file ------------------------------------------------------- */
uint32_t g_eax, g_ecx, g_edx, g_esp;
uint32_t g_ebx, g_esi, g_edi, g_ebp;
double   g_st[8];
int      g_fp_top;

/* the x87 stack (recomp_types.h, RECOMP_FPU_PTR): st(i) = g_stp[i] */
double g_st_mem[2 * RECOMP_FPU_N];
double *g_stp = g_st_mem + RECOMP_FPU_N / 2;

/* the live slots (and their shadows) back to the middle of g_st_mem */
double *recomp_fpu_recenter(double *top)
{
    double *mid = g_st_mem + RECOMP_FPU_N / 2 - 4, d[8];
    int64_t sh[8];
    int i, n = (int)(g_st_mem + RECOMP_FPU_N - top);
    if (n > 8) n = 8;
    for (i = 0; i < 8; i++) {
        d[i] = i < n ? top[i] : 0.0;
        sh[i] = i < n ? ((int64_t *)top)[RECOMP_FPU_N + i] : 0;
    }
    for (i = 0; i < 8; i++) { mid[i] = d[i]; ((int64_t *)mid)[RECOMP_FPU_N + i] = sh[i]; }
    return mid;
}
uint16_t g_fpu_cw = 0x027F;          /* the x87 default: nearest, 53-bit */
uint64_t g_mm[8];
xmm_t    g_xmm[8];
uint32_t g_mxcsr = 0x1F80;
uint16_t g_seg_cs, g_seg_ds, g_seg_es, g_seg_fs, g_seg_gs, g_seg_ss;
ptrdiff_t g_mem_base;                /* unused: RECOMP_FLAT_MEMORY */
uint32_t g_fs_base, g_gs_base, g_es_base;
uint32_t g_cur_func;
uint32_t g_icall_trace[ICALL_TRACE_SIZE];
uint32_t g_icall_from[ICALL_TRACE_SIZE];
uint32_t g_icall_trace_idx, g_icall_count;

/* ---- logging ------------------------------------------------------------- */
static FILE *s_log;

static void log_open(void)
{
    char path[512];
    snprintf(path, sizeof path, "%srally_log.txt", plat_data_dir());
    s_log = fopen(path, "w");
}

#if defined(RALLY_CONSOLE)
/* On the Vita the log is written by a thread of its own: a write to the
 * memory card waits behind any other read there (the race's music, a few
 * MB, read in the background as the race starts), and the game's thread
 * waited with it (~0.5 s at the start of a race). The lines go to one of
 * two buffers; the thread takes the full one (s_lmtx held only to swap
 * them) and writes it out with the lock free, so a line never waits for
 * the card. A flood that fills the buffer before the thread empties it is
 * dropped (counted), not waited for. */
#define LOG_BUF 65536
static char s_lbuf[2][LOG_BUF];
static int s_lcur, s_llen, s_lstate, s_ldropped;   /* s_lstate: 0 not set up, 1 thread, -1 none */
static void *s_lmtx, *s_lgo, *s_lwrite;           /* s_lwrite: one writer to the file at a time */

static void log_write_pending(void)
{
    int n, cur, dropped;
    plat_sem_wait(s_lwrite);
    plat_sem_wait(s_lmtx);                         /* the buffer filled until now: taken */
    n = s_llen; cur = s_lcur; dropped = s_ldropped;
    s_lcur ^= 1;
    s_llen = 0;
    s_ldropped = 0;
    plat_sem_post(s_lmtx);
    if (n && s_log) {                              /* written with the lock free */
        fwrite(s_lbuf[cur], 1, (size_t)n, s_log);
        if (dropped) fprintf(s_log, "(log: %d lines dropped)\n", dropped);
        fflush(s_log);
    }
    plat_sem_post(s_lwrite);
}

static void log_thread(void *arg)
{
    (void)arg;
    for (;;) {
        plat_sem_wait(s_lgo);
        log_write_pending();
    }
}

void rt_log_flush(void)
{
    if (s_lstate != 1) return;
    log_write_pending();
}

void rt_log(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (!s_lstate) {
        log_open();
        s_lmtx = plat_sem_new(1);
        s_lgo = plat_sem_new(0);
        s_lwrite = plat_sem_new(1);
        s_lstate = s_lmtx && s_lgo && s_lwrite ? 1 : -1;
        if (s_lstate == 1) plat_thread_start(log_thread, NULL);
    }
    if (s_lstate != 1) {
        if (s_log) { fwrite(line, 1, (size_t)n, s_log); fflush(s_log); }
        return;
    }
    plat_sem_wait(s_lmtx);
    if (s_llen + n > LOG_BUF) s_ldropped++;        /* the thread has not caught up */
    else {
        memcpy(s_lbuf[s_lcur] + s_llen, line, (size_t)n);
        s_llen += n;
    }
    plat_sem_post(s_lmtx);
    plat_sem_post(s_lgo);
}
#else
void rt_log_flush(void) {}

void rt_log(const char *fmt, ...)
{
    va_list ap;
    if (!s_log) log_open();
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    if (s_log) {
        va_start(ap, fmt);
        vfprintf(s_log, fmt, ap);
        va_end(ap);
        fflush(s_log);
    }
}
#endif

void dump_icalls(void)
{
    int i;
    rt_log("last indirect calls (newest last):\n");
    for (i = 0; i < 32; i++) {
        uint32_t k = (g_icall_trace_idx - 32 + i) & (ICALL_TRACE_SIZE - 1);
        if (g_icall_trace[k])
            rt_log("  0x%08X <- 0x%08X\n", g_icall_trace[k], g_icall_from[k]);
    }
}

void rt_fatal(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("FATAL: %s\n", buf);
    rt_log("  in 0x%08X  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
           g_cur_func, g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    dump_icalls();
    rt_log_flush();
    plat_message("Sega Rally Championship", "The game stopped with an error. The details are in rally_log.txt, in the game folder.");
    exit(1);
}

/* ---- dispatch ------------------------------------------------------------ */
recomp_func_t recomp_lookup(uint32_t va)
{
    int lo = 0, hi = (int)recomp_dispatch_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t m = recomp_dispatch_table[mid].address;
        if (m == va) return recomp_dispatch_table[mid].func;
        if (m < va) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }
recomp_func_t recomp_lookup_import(uint32_t va) { (void)va; return NULL; }

int rally_is_guest_code(uint32_t va)
{
    return va - RALLY_CODE_LO < RALLY_CODE_HI - RALLY_CODE_LO;
}

/* indirect calls are frequent (COM methods, the game's task lists, a
 * per-texel pixel packer while textures load): a direct-mapped cache in front
 * of the binary search of ~6500 entries */
#define RCACHE 4096
static struct { uint32_t key; rally_fn_t fn; } s_rcache[RCACHE];

rally_fn_t rally_resolve(uint32_t va)
{
    uint32_t key = va, k = (va ^ (va >> 13)) & (RCACHE - 1);
    if (s_rcache[k].key == key && s_rcache[k].fn) return s_rcache[k].fn;
    va = rally_va(va);
    if (rally_is_guest_code(va)) {
        recomp_func_t f = rally_native(va);   /* native.c: rewritten hot functions */
        if (!f) f = recomp_lookup(va);
        if (!f) {
            static unsigned n;
            if (n++ < 50) rt_log("dispatch: no lifted entry at 0x%08X (from 0x%08X)\n", va, g_cur_func);
        } else {
            s_rcache[k].key = key;
            s_rcache[k].fn = f;
        }
        return f;
    }
    if (va < 0x10000u) {
        rt_log("dispatch: call through bad pointer 0x%08X (from 0x%08X)\n", va, g_cur_func);
        return NULL;
    }
    return (rally_fn_t)(uintptr_t)va;   /* a host shim with the lifted ABI */
}

void recomp_not_lifted(uint32_t va)
{
    rt_fatal("reached code that was not lifted: 0x%08X", va);
}

/* ---- guest stack, TIB ---------------------------------------------------- */
#define GUEST_STACK_SIZE (2u << 20)
static uint8_t *s_stack;
static uint32_t s_tib[0x40];          /* fs:[0] = SEH chain head, fs:[0x18] = self */

void guest_init(void)
{
    s_stack = (uint8_t *)calloc(1, GUEST_STACK_SIZE);
    if (!s_stack) rt_fatal("no memory for the guest stack");
    g_esp = (uint32_t)(uintptr_t)(s_stack + GUEST_STACK_SIZE - 64);
    s_tib[0] = 0xFFFFFFFFu;                                    /* end of SEH chain */
    s_tib[1] = (uint32_t)(uintptr_t)(s_stack + GUEST_STACK_SIZE); /* stack base */
    s_tib[2] = (uint32_t)(uintptr_t)s_stack;                   /* stack limit */
    s_tib[0x18 / 4] = (uint32_t)(uintptr_t)s_tib;              /* linear TIB address */
    g_fs_base = (uint32_t)(uintptr_t)s_tib;
}

uint32_t guest_call(uint32_t va, int nargs, const uint32_t *args)
{
    rally_fn_t fn = rally_resolve(va);
    uint32_t saved_esp, saved[7], saved_func = g_cur_func;
    int i;
    g_tail_ra = 0;      /* a jump into a runtime function: not for the callback it makes */
    if (!fn) rt_fatal("guest_call: nothing at 0x%08X", va);
    /* callee-saved registers survive, as the host C ABI expects */
    saved[0] = g_ebx; saved[1] = g_esi; saved[2] = g_edi; saved[3] = g_ebp;
    saved[4] = g_ecx; saved[5] = g_edx; saved[6] = (uint32_t)g_fp_top;
    saved_esp = g_esp;
    for (i = nargs - 1; i >= 0; i--) {
        g_esp -= 4;
        MEM32(g_esp) = args[i];
    }
    g_esp -= 4;
    MEM32(g_esp) = RECOMP_RETADDR;
    fn();
    if (g_unwind) {   /* returned past this host call: nothing above to land on */
        rt_log("guest_call(0x%08X): return to 0x%08X found no frame\n", va, g_unwind);
        g_unwind = 0;
    }
    /* stdcall callees popped their arguments, cdecl ones did not: either
     * way the stack goes back to where it was. */
    g_esp = saved_esp;
    g_ebx = saved[0]; g_esi = saved[1]; g_edi = saved[2]; g_ebp = saved[3];
    g_ecx = saved[4]; g_edx = saved[5];
    (void)saved[6];
    g_cur_func = saved_func;
    return g_eax;
}

/* crash reports: the guest stack and the script modules' register block */
void rally_debug_dump(void)
{
    int i;
    rt_log("guest stack at %08X:", g_esp);
    for (i = 0; i < 24; i++) rt_log("%s%08X", (i % 8) ? " " : "\n  ", MEM32(g_esp + 4u * (uint32_t)i));
    rt_log("\nscript registers 0x5D88F8..:");
    for (i = 0; i < 22; i++) rt_log("%s%08X", (i % 8) ? " " : "\n  ", MEM32(IMG(0x005D88F8u) + 4u * (uint32_t)i));
    rt_log("\nHUD sprite table 0x68F8C0 [0..95]:");
    for (i = 0; i < 96; i++) rt_log("%s%08X", (i % 8) ? " " : "\n  ", MEM32(IMG(0x0068F8C0u) + 4u * (uint32_t)i));
    rt_log("\n");
}

uint32_t g_unwind;   /* rally_config.h: a return further up the stack in progress */
uint32_t g_tail_ra;
uint32_t g_ra_stack[RALLY_RA_DEPTH];
uint32_t g_ra_sp;

/* every `ret` that does not return to its own caller (a return further up,
 * or a jump), in the log: rare, and what the ending's stack games need to be
 * followed (the first 400 of a run) */
/* Every `ret` that does not return to its own caller (a return further up,
 * or a jump) goes into a ring of the last 256; the first 40 of a run also
 * to the log, and the ring is written out at the first call that finds
 * nothing (rally_unresolved_call): what led there (the ending's stack games). */
#define RET_RING 256
static struct { uint32_t func, target, own, esp, calls, mode, active; } s_rets[RET_RING];
static unsigned s_rets_n;

void rally_ret_note(uint32_t ra, uint32_t target, uint32_t esp)
{
    unsigned k = s_rets_n++ % RET_RING;
    s_rets[k].func = g_cur_func;
    s_rets[k].target = rally_va(target);
    s_rets[k].own = rally_va(ra);
    s_rets[k].esp = esp;
    s_rets[k].calls = g_ra_sp;
    s_rets[k].mode = MEM32(IMG(0x005747D8u));
    s_rets[k].active = (uint32_t)rally_ra_active(target);
    if (s_rets_n <= 40)
        rt_log("ret in 0x%08X: to 0x%08X (own 0x%08X), %s, esp %08X, calls %u, mode %u\n", s_rets[k].func, s_rets[k].target,
               s_rets[k].own, s_rets[k].active ? "up to a call in progress" : "not a call in progress", esp, g_ra_sp, s_rets[k].mode);
}

void ret_ring_dump(void)
{
    unsigned n = s_rets_n < RET_RING ? s_rets_n : RET_RING, i;
    rt_log("the last %u returns that went elsewhere (oldest first):\n", n);
    for (i = 0; i < n; i++) {
        unsigned k = (s_rets_n - n + i) % RET_RING;
        rt_log("  ret in 0x%08X: to 0x%08X (own 0x%08X) %s esp %08X calls %u mode %u\n", s_rets[k].func, s_rets[k].target,
               s_rets[k].own, s_rets[k].active ? "up" : "jump", s_rets[k].esp, s_rets[k].calls, s_rets[k].mode);
    }
    rt_log("calls in progress (innermost last):");
    for (i = g_ra_sp > 32 ? g_ra_sp - 32 : 0; i < g_ra_sp; i++) rt_log(" %08X", rally_va(g_ra_stack[i & (RALLY_RA_DEPTH - 1)]));
    rt_log("\n");
}

int rally_ra_active(uint32_t ra)
{
    uint32_t n = g_ra_sp < RALLY_RA_DEPTH ? g_ra_sp : RALLY_RA_DEPTH, i;
    for (i = 1; i <= n; i++)
        if (g_ra_stack[(g_ra_sp - i) & (RALLY_RA_DEPTH - 1)] == ra) return 1;
    return 0;
}

/* a frame whose stack was not where its code expects it (run_lift.py
 * PATCHES): put back; the first times logged, with the returns before */
uint32_t rally_stack_repair(uint32_t va, uint32_t esp, uint32_t want)
{
    static unsigned n;
    if (n++ < 5) {
        rt_log("stack at 0x%08X: esp %08X, its frame wants %08X (%+d bytes); [esp] %08X %08X %08X\n", va, esp, want,
               (int)(want - esp), MEM32(esp), MEM32(esp + 4u), MEM32(esp + 8u));
        if (n == 1) ret_ring_dump();
    }
    return want;
}

void rally_unresolved_call(uint32_t va)
{
    static unsigned n;
    if (n++ < 20) rt_log("call: nothing at 0x%08X (VA 0x%08X, from 0x%08X)\n", va, rally_va(va), g_cur_func);
    if (n == 1) ret_ring_dump();
}
