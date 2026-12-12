# Sega Rally Championship — technical overview

How the Windows / PS Vita / Xbox 360 port of **Sega Rally Championship**
(SEGA, PC, 1997, Direct3D version) is built. For installing and playing, see
the main [README](../README.md).

## How it works

The port is a **whole-program static recompilation**. The game's x86 machine
code is translated to C function by function by
[pcrecomp](https://github.com/sp00nznet/pcrecomp)'s `lift32` (vendored under
`third_party/pcrecomp`, with small fixes), then compiled natively for x86
(Windows), ARM (PS Vita) or PowerPC (Xbox 360). Nothing is emulated at the
CPU level.

- **The C is generated on your machine from your own `RALLYD3D.EXE`.** It is
  a derivative of the game's code, so it is not in this repository.
- **Memory model:** at start-up the port loads the user's `RALLYD3D.EXE` into
  a relocated image. Every relocated value, code addresses included, becomes
  a host pointer, because the game keeps tables and strings inside `.text`.
  `rally_resolve()` / `rally_va()` map host code pointers back to the
  original addresses, and switch tables use `RECOMP_JT()`.
- **One portable runtime** (`src/runtime`) carries its own implementation of
  the Win32 and DirectX 5 functions the game calls:
  - USER32 / GDI32 (windows, the message queue, timers, menus, dialogs);
  - DirectDraw surfaces kept in memory;
  - Direct3D 5 drawn with fixed-function OpenGL;
  - DirectSound mixed in software;
  - MCI CD audio played from `BGM\NN.mp3` (dr_mp3);
  - joysticks and the keyboard from the platform's input.

  Only the platform layer changes between targets:
  - `src/platform/win32/plat_win.c`: Windows, with OpenGL, XInput and waveOut;
  - `vita/plat_vita.c`: PS Vita, with vitaGL, sceCtrl and sceAudioOut;
  - `xbox360/plat_x360.cpp`: Xbox 360, with GL on D3D9, XInput and XAudio2.
- **Fixes and additions** live in the runtime, as hooks on lifted functions
  (`HOOKS` / `NATIVE` / `PATCHES` in `tools/run_lift.py`, `src/runtime/hooks.c`,
  `native.c`):
  - the frame pacer at a steady 30 Hz (the original busy-waits and its
    frameskip runs away);
  - fast loading;
  - widescreen (Hor+ 3D, the sky extended, the HUD moved to the edges);
  - draw distance;
  - the options menu (`port.c`);
  - the controller set-up (written to RALLY.INI on every platform; on
    Windows XInput controllers send keys as on the consoles) and 1P vs 2P on
    two controllers;
  - "Press Start Button" pictures on consoles (`press_start.c`).

See [RECON.md](RECON.md) for what is known about the binary and
[ROADMAP.md](ROADMAP.md) for the history of the work and its findings.

## Supported executable

`RALLYD3D.EXE` from the 2012 unofficial Direct3D patch (md5
`8cc247a15d40e10b4d300848308ce6cb`, PE timestamp `0x345A4F17`), with or
without the `_inmm.dll` import rename. The data converter
(`tools/converter`) makes exactly this file from any retail CD's `RALLY.EXE`.

## Repository layout

| Path | Contents |
|---|---|
| `tools/catalog.py` | function catalog (`work/functions.json`) |
| `tools/seed_code_pointers.py` | code reached only through pointers (callbacks, handler tables, task pointers with bit 31 set) -> `work/run_seeds.json` |
| `tools/run_lift.py` | the lift driver: relocated-image model, hooks, patches -> `src/recomp/gen/` |
| `tools/gen_import_list.py` | `src/runtime/import_list.h` (the exe's imports) |
| `tools/make_texts.py` | `src/runtime/press_start.h` (the "Press Start Button" masks, drawn from DejaVu fonts) |
| `tools/extract_icon.py` | the Windows exe's icon, taken from your `RALLYD3D.EXE` at build time |
| `tools/ghidra/`, `tools/ghidra_decompile.bat` | Ghidra reading pass (seeded with the catalog) for reverse engineering |
| `tools/showfn.py`, `tools/disx86.py` | read a function's decompilation / disassembly |
| `tools/converter/` | RallyConv, the data converter (C#, .NET 8), and `make_patch.py` |
| `src/runtime/` | portable runtime: lifted machine, image loader, Win32 / DirectX shims, renderer, mixer, hooks, options menu |
| `src/platform/win32/` | Windows platform layer |
| `vita/` | PS Vita platform layer and build (VitaSDK, vitaGL) |
| `xbox360/` | Xbox 360 platform layer, GL on D3D9, little-endian build (RXDK-360); see [xbox360/README.md](../xbox360/README.md) |
| `third_party/pcrecomp/` | pcrecomp lifter and runtime header (MIT), with small fixes |
| `third_party/dr_libs/` | dr_mp3 (public domain / MIT-0) |

## Generating the C (all targets)

Requirements: Python 3.10+ with `pip install pefile capstone`.

1. Put your game folder in `_Game\`. That is the converter's
   `data\segarallychpc\` folder, with `RALLYD3D.EXE`, the data files and
   `BGM\NN.mp3`.
2. Run:

   ```
   py -3 tools/catalog.py
   py -3 tools/seed_code_pointers.py
   py -3 tools/run_lift.py
   ```

   This gives about 6,400 functions with 0 errors and about 1.3 M lines of C
   in `src/recomp/gen/`. It takes about a minute.

## Building

### Windows

Requirements: Visual Studio 2022 (C++ desktop tools, x86) and CMake 3.20+.

`build.cmd` builds `build\rally.exe`. Set `VSDIR` if Visual Studio is not
found by `vswhere`.

`rally.exe` finds the game:
- in `RALLY_DATA`, if set;
- else next to the exe;
- else in `data\segarallychpc\` beside the exe;
- else in `..\_Game\`.

Other notes:
- It is a window program. `--console` opens a console with the log.
- The log is also written to `rally_log.txt` in the game folder.
- `build_trace.cmd` builds a variant that records lifted function entries,
  for `RALLY_CALLPROF`.

### PS Vita

In WSL, with the softfp VitaSDK that has vitaGL (`VITASDK`, default
`~/vitasdk-softfp`):

```
bash vita/build.sh
bash vita/package.sh      # -> vita/segarallychpc.vpk
```

The game folder goes to `ux0:data/segarallychpc/`.

### Xbox 360

With the Xbox 360 SDK, RXDK-360 and Visual Studio 2022:

```
py -3 xbox360/build.py xex      # -> xbox360/deploy/default.xex
```

See [xbox360/README.md](../xbox360/README.md). It covers the little-endian
world, the fixed image address and the 32 MB branch limit.

### Data converter

The patch data is made from the game files, so it is not in the repository.
See [tools/converter/README.md](../tools/converter/README.md).

## Debugging

The log (`rally_log.txt`, in the game folder) has a timing line every 5
seconds (`perf:`; on Windows set `RALLY_PERF=1`) and a crash report with the
guest registers, the last indirect calls and a symbolised host stack.

Environment variables on Windows:

| Variable | Effect |
|---|---|
| `RALLY_DATA` | the game folder |
| `RALLY_KEYS="t0-t1:vk;..."` | scripted key presses (seconds, Windows key codes) |
| `RALLY_PAD="t0-t1:mask[@slot];..."` | scripted XInput controller presses (hex XInput buttons, 10000 = RT, 20000 = LT; the slot is connected from its first press) |
| `RALLY_JOY2MIRROR=1` | joystick 2 is a copy of joystick 1 (1P vs 2P with one controller) |
| `RALLY_SHOT=N`, `RALLY_SHOT_FROM=F` | screenshots (`shot_*.bmp`) |
| `RALLY_MEMSNAP=s:n` | memory snapshots of the game's data |
| `RALLY_GOTO_MODE=s:mode` | jump to a game mode |
| `RALLY_NONATIVE=1`, `RALLY_NATIVE_CHECK=1` | use / compare the lifted versions of the native rewrites |
| `RALLY_LOG_FILES=1`, `RALLY_LOG_SOUND`, `RALLY_LOG_DRAW` | more logging |

On the consoles the same switches are files in the data folder: `KEYS`,
`MEMSNAP`, `DUMPNOW`, `NONATIVE`, `NATIVECHECK`, and `JOY2MIRROR` on the
Xbox 360.
