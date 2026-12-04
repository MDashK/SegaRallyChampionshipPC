/* perf.h - where a frame's time goes, written to the log every 5 seconds
 * (always on the Vita; on the PC with RALLY_PERF=1). */
#ifndef PERF_H
#define PERF_H
#include <stdint.h>

enum { PERF_SWAP, PERF_2D, PERF_SLEEP, PERF_FILE, PERF_GL, PERF_N };

void perf_add(int what, uint64_t us);   /* time spent in one of the above */
void perf_draw(int tris);               /* one GL draw call */
void perf_upload(int w, int h);         /* a texture uploaded */
void perf_gl_begin(void);               /* time in the renderer (PERF_GL), not nested */
void perf_gl_end(void);
void perf_frame(void);                  /* a frame was shown */

/* sampling (the Vita: a thread every 1 ms): what the game thread is doing */
/* PH_D3D: in the D3D device's draw calls (dx_d3d.c) outside the renderer;
 * PH_GL: in the renderer's GL calls for a batch (render.c rnd_flush) */
enum { PH_GAME, PH_3D, PH_2D, PH_SWAP, PH_SLEEP, PH_FILE, PH_D3D, PH_GL, PH_N };
extern volatile int g_perf_phase;
void perf_sample(uint32_t func);        /* from the sampling thread */

#endif
