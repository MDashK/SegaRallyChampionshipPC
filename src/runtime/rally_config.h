/* rally_config.h - force-included before everything else (CMake /FI, -include).
 *
 * Configures pcrecomp's recomp_types.h for this port's memory model
 * (tools/run_lift.py explains it):
 *   - the exe image lives in g_image[] at a host address; IMG(va) is the host
 *     address of original virtual address va, a link-time constant;
 *   - guest pointers to data are host pointers (32-bit hosts only):
 *     RECOMP_FLAT_MEMORY, MEM32(p) reads *(uint32_t *)p;
 *   - every relocated value, code addresses included, is a host address in
 *     g_image (the image holds .text's bytes too: the game keeps tables and
 *     strings inside its code). rally_resolve() maps a code address, host or
 *     VA, to its lifted function and treats any other value as a host
 *     function pointer; RECOMP_JT() gives switches the VA they compare with.
 */
#ifndef RALLY_CONFIG_H
#define RALLY_CONFIG_H

#include <stdint.h>

typedef char rally_assert_32bit_host[(sizeof(void *) == 4) ? 1 : -1];

#define RALLY_IMAGE_BASE 0x00400000u
#if defined(__XBOX360__)
/* The Xbox 360: the xex is at 0x82000000 and up, so the image is not kept
 * in it but at a fixed address below 0x80000000, reserved at start-up
 * (xbox360/plat_x360.cpp), as on the PC: code pointers need no flip, every
 * memory access stays a plain one, and IMG() is still a constant. */
#define RALLY_IMAGE_FIXED 0x50000000u
#define RALLY_IMAGE_FIXED_BYTES 0x01000000u
#define g_image ((unsigned char *)(uintptr_t)RALLY_IMAGE_FIXED)
#else
extern unsigned char g_image[];
#endif
#define IMG(va) ((uint32_t)(uintptr_t)(g_image + ((uint32_t)(va) - RALLY_IMAGE_BASE)))

/* Code pointers (into .text: functions, return addresses, the tables kept
 * there). The game uses bit 31 of a code pointer as a flag (its task lists
 * test it and call ptr & 0x7FFFFFFF: 0x4EB3FC). Its own addresses are below
 * 0x80000000, the PC host's too; on the Vita all of the process's memory is
 * above, so there a code pointer is kept with bit 31 flipped (below again),
 * and every memory access sets the bit back (ADDR, recomp_types.h: on the
 * Vita a valid address always has it). */
#if defined(__vita__)
#define RALLY_CODE_FLIP 0x80000000u
#else
#define RALLY_CODE_FLIP 0u
#endif
#define IMGC(va) (IMG(va) ^ RALLY_CODE_FLIP)

/* a host address inside the image (a code pointer as kept) -> its original
 * VA; other values as they are */
static inline uint32_t rally_va(uint32_t v)
{
    uint32_t d = (v | RALLY_CODE_FLIP) - (uint32_t)(uintptr_t)g_image;
    return d < 0x01000000u ? d + RALLY_IMAGE_BASE : v;
}
#define RECOMP_JT(x) rally_va(x)

/* The x86 `div` / `idiv` of edx:eax by 32 bits (tools/lift32.py emits
 * RECOMP_DIVU64 / RECOMP_DIVS64; recomp_types.h has the plain C ones). The
 * Vita's CPU has no divide instruction: a 64-bit C division is a library
 * call of a few hundred cycles. When the quotient fits 32 bits (always,
 * unless the x86 would fault), a double-precision estimate, corrected by
 * the remainder: exact, with the hardware's divide and conversions only.
 * The same on the PC (where it costs about what MSVC's library call does),
 * so the PC runs the Vita's code. */
#if 1
static inline uint32_t rally_udiv_hl(uint32_t hi, uint32_t lo, uint32_t d, uint32_t *rem)   /* hi < d */
{
    uint64_t n = (uint64_t)hi << 32 | lo;
    uint32_t q;
    int64_t r;
    if (!hi) {                       /* a 32-bit quotient of 32-bit values: the double's is exact */
        q = (uint32_t)((double)lo / (double)d);
        *rem = lo - q * d;
        return q;
    }
    {   /* n as a double is within 2^10 of it: q within 2^10 / d + 1 */
        double qd = ((double)hi * 4294967296.0 + (double)lo) / (double)d;
        q = qd >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)qd;
    }
    r = (int64_t)(n - (uint64_t)q * d);
    if (r < 0 || r >= (int64_t)d) {  /* the remainder's quotient (|r| < 2^34: exact as a double) */
        double t = ((double)(int32_t)(r >> 32) * 4294967296.0 + (double)(uint32_t)r) / (double)d;
        int32_t k = (int32_t)t;
        if ((double)k > t) k--;
        q += (uint32_t)k;
        r = (int64_t)(n - (uint64_t)q * d);
        while (r < 0) { q--; r += d; }
        while (r >= (int64_t)d) { q++; r -= d; }
    }
    *rem = (uint32_t)r;
    return q;
}
#define RECOMP_DIVU64(lo, hi, dv) do { \
    uint32_t _d = (uint32_t)(dv), _h = (hi), _l = (lo); \
    if (!_d) { lo = 0; hi = 0; } \
    else if (_h < _d) { uint32_t _r; lo = rally_udiv_hl(_h, _l, _d, &_r); hi = _r; } \
    else { uint64_t _n = (uint64_t)_h << 32 | _l; lo = (uint32_t)(_n / _d); hi = (uint32_t)(_n % _d); } \
} while (0)
#define RECOMP_DIVS64(lo, hi, dv) do { \
    int32_t _d = (int32_t)(dv); \
    int64_t _n = (int64_t)((uint64_t)(uint32_t)(hi) << 32 | (uint32_t)(lo)); \
    if (!_d || (_d == -1 && _n == INT64_MIN)) { lo = 0; hi = 0; } \
    else { \
        uint64_t _un = _n < 0 ? 0u - (uint64_t)_n : (uint64_t)_n; \
        uint32_t _ud = _d < 0 ? 0u - (uint32_t)_d : (uint32_t)_d; \
        if ((uint32_t)(_un >> 32) < _ud) { \
            uint32_t _r, _q = rally_udiv_hl((uint32_t)(_un >> 32), (uint32_t)_un, _ud, &_r); \
            lo = (_n < 0) != (_d < 0) ? 0u - _q : _q; hi = _n < 0 ? 0u - _r : _r; \
        } else { lo = (uint32_t)(int32_t)(_n / _d); hi = (uint32_t)(int32_t)(_n % _d); } \
    } \
} while (0)
#endif

typedef void (*rally_fn_t)(void);
rally_fn_t rally_resolve(uint32_t va);
#define RECOMP_RESOLVE(va) rally_resolve(va)

/* Return addresses (tools/run_lift.py, "returns"). A call pushes its real
 * return address; a function keeps the one it was entered with (_ra), and a
 * `ret` that pops a different one is a return further up the stack (the
 * script modules abort their caller that way): g_unwind holds the target and
 * each frame returns until the one whose call it returns to. */
uint32_t rally_poly_budget(uint32_t original);   /* port.c: the course polygon budget (draw distance) */
uint32_t rally_course_draw_count(uint32_t n);   /* hooks.c: the course renderer's block count */
void rally_course_drawn(void);                  /* hooks.c: after the course renderer */
uint32_t rally_depth_bucket(uint32_t v);        /* hooks.c: the depth sort's bucket, in range */
void rally_cmd_window(int view);                /* hooks.c: a view block's command window */
uint32_t rally_stack_repair(uint32_t va, uint32_t esp, uint32_t want); /* rt_core.c: esp put back (logged) */
void rally_cd_jingle(void);                     /* imports_winmm.c: the game over jingle stops the music */
extern uint32_t g_rally_quad_state[];           /* hooks.c: the renderer's per-quad state (8192 x 2) */
extern uint32_t g_unwind;
/* set by a computed jump into another function: that function's return
 * address (the jumping one's), instead of the top of the stack */
extern uint32_t g_tail_ra;
#define RALLY_RET_CHECK() do { if (MEM32(esp) != _ra) g_unwind = MEM32(esp); } while (0)
/* The return addresses of the calls in progress (RALLY_CALL / RALLY_ICALL),
 * innermost last: a `ret` to one of them returns up to it (g_unwind). A
 * `ret` to an address none of them holds is, on the x86, a jump: the ending
 * returns into the middle of 0x46D6B8 through its saved PR, and that
 * function's own `ret` then finds the same address again on the stack. The
 * code there runs as a jump, with this function's return address. */
#define RALLY_RA_DEPTH 4096
extern uint32_t g_ra_stack[RALLY_RA_DEPTH];
extern uint32_t g_ra_sp;
int rally_ra_active(uint32_t ra);
void rally_ret_note(uint32_t ra, uint32_t target, uint32_t esp);   /* rt_core.c: logs the first ones */
#define RALLY_RET_CHECK_N(n) \
    if (MEM32(esp) != _ra) { \
        uint32_t _rt = MEM32(esp); \
        rally_ret_note(_ra, _rt, esp); \
        if (!rally_ra_active(_rt) && RECOMP_RESOLVE(_rt)) { \
            esp += 4u + (n); \
            g_tail_ra = _ra; \
            RECOMP_ITAIL(_rt); \
            g_tail_ra = 0; \
            RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); return; \
        } \
        g_unwind = _rt; \
    }
#define RALLY_UNWOUND(ra) \
    if (g_unwind) { if (g_unwind == (ra)) g_unwind = 0; else { RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); return; } }
#define RALLY_CALL(func, ra) do { \
    uint32_t _caller = g_cur_func; \
    PUSH32(esp, (ra)); \
    g_ra_stack[g_ra_sp++ & (RALLY_RA_DEPTH - 1)] = (ra); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_REGS_OUT(); \
    func(); \
    RECOMP_REGS_IN(); \
    g_ra_sp--; \
    g_cur_func = _caller; \
    RALLY_UNWOUND(ra) \
} while (0)
#define RALLY_ICALL(target, ra) do { \
    uint32_t _va = (uint32_t)(target); \
    recomp_func_t _fn; \
    g_icall_trace[g_icall_trace_idx & (ICALL_TRACE_SIZE-1)] = _va; \
    g_icall_from[g_icall_trace_idx & (ICALL_TRACE_SIZE-1)] = g_cur_func; \
    g_icall_trace_idx++; \
    _fn = RECOMP_RESOLVE(_va); \
    if (_fn) { \
        uint32_t _caller = g_cur_func; \
        PUSH32(esp, (ra)); \
        g_ra_stack[g_ra_sp++ & (RALLY_RA_DEPTH - 1)] = (ra); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        _fn(); \
        RECOMP_REGS_IN(); \
        g_ra_sp--; \
        g_cur_func = _caller; \
        RALLY_UNWOUND(ra) \
    } else { \
        rally_unresolved_call(_va); \
        eax = 0; \
    } \
} while (0)
void rally_unresolved_call(uint32_t va);

#ifndef RECOMP_FLAT_MEMORY
#define RECOMP_FLAT_MEMORY 1
#endif
#ifndef RECOMP_LOCAL_REGS
#define RECOMP_LOCAL_REGS 1
#endif
/* the x87 stack as a moving pointer (recomp_types.h; rt_core.c) */
#ifndef RECOMP_FPU_PTR
#define RECOMP_FPU_PTR 1
#endif
/* Guest memory without volatile: the game has no threads of its own (its
 * timer is SetTimer, through the message loop), and on ARM the accesses
 * already use alignment-1 types (recomp_types.h). -DRECOMP_MEM_QUAL=volatile
 * puts it back. */
#ifndef RECOMP_MEM_QUAL
#define RECOMP_MEM_QUAL
#endif
/* A return address leaked into a value is benign at 0 (shadows-recomp). */
#ifndef RECOMP_RETADDR
#define RECOMP_RETADDR 0u
#endif

#endif
