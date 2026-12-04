# RALLYD3D.EXE — reconnaissance

What is known about the binary this project recompiles, and where the PC
version's problems come from. Addresses are original virtual addresses.

## The binary

| | |
|---|---|
| File | `RALLYD3D.EXE`, 2,959,872 bytes (2012 "Direct3D patch" build) |
| PE timestamp | `0x345A4F17` (1997-10-31) |
| `.text` SHA-1 | `94691780899727c8ef09bfbfcef292b370d94690` |
| Image base / size | `0x00400000` / `0xE88000` (`.data` is 13 MB, mostly BSS) |
| Code | `0x401000`–`0x51FC4F` (1.17 MB), MSVC 4.x, linker 3.10 |
| Relocations | yes: 127,861 HIGHLOW (6,840 of them point at code) |
| Protection | none |
| Entry | `0x515B20` (MSVC CRT start-up) → WinMain `0x4BB690` |

Two variants are accepted; their code and data are identical:

- the file the 2012 patch shipped (`DOCS/EXEs.rar` has a copy);
- the same file with `WINMM.dll` renamed `_INMM.dll` and the first letter of
  each WINMM function replaced by `_` (`_imeGetTime`, `_ciSendCommandA`…),
  for the `_inmm.dll` CD-audio wrapper. `src/runtime/image.c` undoes the rename.

`RALLY.EXE` (1997-01, DirectDraw software renderer) is a different build and is
not supported.

## Imports (192)

`KERNEL32` 71, `USER32` 72, `GDI32` 19, `WINMM` 10 (timer, MCI CD audio, mmio,
joystick), `ADVAPI32` 4 (registry), `LZ32` 4, `DDRAW` 2, `DSOUND` 1,
`COMCTL32` 2, `DPLAYX` 2 (network play), and three of the game's own DLLs:

| DLL | What it is | Port |
|---|---|---|
| `LOCALIZE.DLL` | `WW_GetLangID`, `WW_LoadString`, `WW_LoadMenu`, `WW_LoadResource`: strings, menus and resources from its `.rsrc` | reimplemented (read its resources) |
| `DXENABLE.DLL` | `_DirectXEnabler2`: a DirectX presence check / dialog | stub, always succeeds |
| `FF.DLL` | `FFFunc`: force feedback through DirectInput, loaded when `FFstick=1` | stub (later: Vita/pad rumble) |

Direct3D is reached through `IDirectDraw::QueryInterface` (Direct3D immediate
mode, DirectX 5 era): no D3D import.

## Main loop

WinMain `0x4BB690` creates the window, loads settings, then:

```
while (1) {
    while (!PeekMessage(...))
        state_handler[*0x5A6B88]();          // table at 0x5A6DB0
    GetMessage / TranslateAccelerator / DispatchMessage
}
```

State 0 (`0x4BB390`) is the game frame:

1. if a frame-rate mode is set (`[0x83D4C0] != 0`), call the **pacer**
   `0x5074A0`; if it returns 1, return (not time yet);
2. `0x412BF0` (input), `0x4787A0` (game logic), timed with `timeGetTime`;
3. surface-lost checks (`IDirectDrawSurface::IsLost`, restore);
4. `0x412920`; if `[0x5A6B38]` (draw this frame) then render `0x4E8E90`
   (and `0x4BC1F0` if `[0x5A6BD8]`); then `0x4D8190`.

States 1–6 (`0x4BB510`…`0x4BB650`) each count calls to 1000 and then post a
`WM_COMMAND` (ids `0x9C4C`, `0x9C46`, `0x9C52`, `0x9C8E`, `0x9C90`, `0x9C92`):
they count *loop iterations*, not time, so on a fast CPU they fire almost
immediately. To be paced by time in the port.

## Why it runs too fast and stutters (the pacer, `0x5074A0`)

- `[0x83D4C0]` = frame-rate mode (menu items `0x9C6F`–`0x9C72`; default 2).
  Byte table `0x6388F0` maps mode → period index; `0x521108` = `{0, 17, 33, 50}` ms.
  Mode 2 → 33 ms (30 fps).
- Each call: `elapsed = timeGetTime() - last`. While the adaptive skip level
  `[0x63894C]` is 0 and `elapsed < period`, it returns 1 ("wait"), so the
  message loop spins at 100% CPU.
- Every N frames (table `0x521118`: 20, 19, 10, 7, 5, 4, 3, 2 by level) it
  compares the real time of those frames with `period × N`, ±1/256, and moves
  the skip level up or down (0–7). With level > 0, **it never waits**, and
  only some frames are drawn.

On Windows 95 hardware the level settled. On a modern PC, `timeGetTime` ticks
every 15.6 ms (the game never calls `timeBeginPeriod`), so a 33 ms period
becomes 46.8 ms frames, the level goes to 1 — and at level 1 the game runs
unthrottled on a fast CPU/GPU for 19 frames, then slows again. That is the
speed-up and the stutter. The usual workarounds (CPU slow-down tools,
`_inmm` timer options) make other things worse (music, loading).

**Fix (`src/runtime/hooks.c`, hook in `tools/run_lift.py`)**: the pacer is
replaced by a microsecond deadline clock: it sleeps (no busy wait) until the
next frame is due, never runs ahead, skips *drawing* (not logic) at most two
frames in a row when the host is behind, and restarts the clock after long
stalls instead of fast-forwarding.

## Other findings (to be used)

- Debug overlay `0x4B87C0` (FPS, camera, car state; `[0x5A6B1C]` selects the page).
- Settings: `RALLY.INI` (profile API), registry (ADVAPI32), menu commands
  through `WM_COMMAND` ids around `0x9C40`–`0x9C92`.
- CD audio: MCI (`mciSendCommandA`) in `0x41BF70`–`0x41CF00`.
- Joystick: `joyGetPosEx` in `0x45B370`/`0x45B760`; keyboard: `GetAsyncKeyState`.
- File loading: `CreateFile/ReadFile` and `LZOpenFile/LZRead` (`0x432730` loads
  `SCROLL_E.BIN`/`SCROLL_J.BIN`).
- Command line switches in WinMain: `-P -b -f -j -k -w -x` (`-x` = 320×240).
