/* main.c - start-up shared by every platform.
 *
 * Loads the user's RALLYD3D.EXE into the image, binds its imports to the
 * runtime's shims, and runs the game from its own entry point (the MSVC CRT
 * start-up, which calls WinMain). From there it is the original program.
 */
#include <stdio.h>
#include "rally.h"
#include "render.h"
#include "port.h"

int rally_main(void)
{
    char exe[600];
    rt_log("Sega Rally Championship recomp - data folder %s\n", plat_data_dir());
    imports_init();
    rnd_init();
    port_init();
    rnd_begin_frame();
    snprintf(exe, sizeof exe, "%sRALLYD3D.EXE", plat_data_dir());
    if (!image_load(exe)) {
        rt_log("could not load %s\n", exe);
        return 1;
    }
    guest_init();
    rt_log("entering the game at 0x%08X\n", image_entry());
    guest_call(image_entry(), 0, NULL);
    rt_log("the game returned (eax=%u)\n", g_eax);
    return (int)g_eax;
}
