# Xbox 360 port

The same lifted game and runtime as the PS Vita and Windows versions,
built for the Xbox 360 with RXDK-360 (a patched Clang targeting
`powerpc64-unknown-xbox360`, with the XDK's libraries). The runtime's
GL 1.x renderer is drawn by D3D9, input comes from XInput and audio goes
out through XAudio2. The layer is adapted from the Daytona USA DX port.

## Byte order

The lifted code treats memory as the x86 did: little-endian. Values are
written as four bytes and read back one by one, and files and the EXE's data
are loaded straight into structures. The 360 is big-endian. Rather than
rewrite that C, everything that shares the game's memory (the generated code
in `src/recomp/gen` and the runtime in `src/runtime`) is built in a
**little-endian world**:

1. clang emits LLVM IR straight from the front end (`-Xclang -disable-llvm-passes`);
2. `tools/leswap.py` turns every 16/32/64-bit, float, double and pointer load
   and store into a byte-reversed one (`llvm.bswap`, which PowerPC folds into
   `lhbrx`/`lwbrx`/`sthbrx`/`stwbrx`), byte-swaps the integer and float
   constants of static data, and generates a constructor that swaps the
   pointers in static data at start-up;
3. the module is then optimised and compiled. Running the pass before
   optimisation matters: an optimised module has already folded byte
   sequences into native-order constants (`memcmp(p, ".text", 5)` becomes a
   32-bit compare).

The pass leaves three things alone:
- accesses through a `va_list`;
- aggregate copies (structs passed or returned by value);
- variables defined in native code (`build/le_globals.txt` lists the
  little-endian world's own variables; any other, such as picolibc's
  `stderr`, is native).

**Files**: the RXDK's stdio reads in small blocks (on the console the game
took a minute to reach the SEGA Sports screen and the music started late),
so `include/le_world.h` sends the runtime's `fopen` / `fread` / ... to
`le_stdio.c`, plain descriptors with one kernel call per read, as the
Daytona port does.

**The native world** is:
- `plat_x360.cpp` (D3D9 device, XInput, XAudio2, threads);
- `gl_d3d9.cpp` (the GL subset);
- picolibc, the RXDK runtime and the XDK.

Where data crosses between the worlds it is converted explicitly:
- the pad state, key events, the screen size and the memory figures are
  stored little-endian;
- audio samples are swapped for XAudio2;
- vertices are converted while `gl_d3d9.cpp` interleaves them.

On the GPU:
- **Textures** use little-endian formats (`GPUENDIAN_NONE`), so the RGBA
  bytes go up unchanged. GL's RGBA5551 (the HUD) has no Xenos format: its
  texels are rotated to ARGB1555 as they go up.
- **Indices** use `D3DFMT_LE_INDEX16`.
- **Vertices** are converted on the CPU: the endian field of a vertex
  declaration is not used for user-pointer draws.

## Memory

The xex is loaded at 0x82000000 and up. The game's relocated image
(`g_image`) is not kept in it: code pointers there would have bit 31 set,
which the game uses as a flag (the Vita has to flip it, `RALLY_CODE_FLIP`,
and set it back on every memory access). On the 360 the image is put at a
fixed address below 0x80000000 instead (`RALLY_IMAGE_FIXED`,
`src/runtime/rally_config.h`, reserved by `plat_x360.cpp` before anything
runs), as on the PC: no flip, plain memory accesses, and `IMG()` stays a
constant.

That also keeps the code under 32 MB: a PowerPC `bl` reaches +-32 MB, and a
longer call goes through an lld `__long_branch_` stub that loads its target
through r2 (the TOC), which nothing sets on the 360. The bit-31 test on
every access had made the code 15% larger, past that limit (the xex then
hung in `_start`, before `main`).

## Building

Requirements (the same toolchain as the Sonic 3 A.I.R. Xbox 360 port):
- Xbox 360 SDK;
- RXDK-360 (fixed with `fix_rxdk_ppc64.py`); set `RXDK360` to its folder
  (`build.py` and `shaders/build_shaders.cmd` default to `E:\RXDK-360`);
- Visual Studio 2022.

```
py -3 tools/run_lift.py          (if src/recomp/gen is not there yet)
py -3 xbox360/build.py xex
```

This builds `build/segarally.lib` (the generated C and the runtime, through
`leswap.py`); then `segarally.vcxproj` compiles the native C++ and links
`deploy/default.xex`. The shaders (`shaders/gl.hlsl`) are precompiled to
headers by `shaders/build_shaders.cmd` (the XDK's `fxc`).

## Running

The game files (the converter's output folder, `tools/converter`) go next
to `default.xex`, or in `data\segarallychpc\` beside it. Log and settings:
`rally_log.txt`, `RALLY.INI` and `RALLY_PORT.INI` in the same folder.

- **Xenia**: `xenia_canary.exe deploy\default.xex`. Writing next to the xex
  needs `allow_game_relative_writes = true`.
- **Console** (RGH/JTAG): copy the folder to the hard disk and start
  `default.xex` from Aurora / FSD / XeXMenu.

**Controls**: player 1 is the first controller that presses a button (any
slot), player 2 the other one (1P vs 2P); START and the d-pad work in the
menus from either.

| Action | Button |
|--------|--------|
| Steer | left stick / d-pad |
| Accelerate | A or RT |
| Brake | X or LT |
| Change view | Y |
| Back | B |
| Shift down / up | LB / RB |
| Start | START |
| Options menu (on the main menu) | BACK |

**Debug**: a file `gltest.txt` next to the xex draws a colour test pattern
over every frame (vertex colours and a little-endian texture). A file
`JOY2MIRROR` in the data folder makes controller 2 a copy of controller 1,
so one keyboard in Xenia (`--hid=keyboard --keyboard_mode=1`) drives both
players of 1P vs 2P.
