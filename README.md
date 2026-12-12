# Sega Rally Championship for Windows, PS Vita and Xbox 360

A native port of **Sega Rally Championship** (SEGA, PC, 1997, Direct3D
version) to **Windows**, the **PlayStation Vita** and the **Xbox 360**, all
from the same code. It is not an emulator: the game's code was recompiled
to run natively, and the PC version's problems are fixed along the way.

**You need your own original Sega Rally Championship PC CD.** No game files
are included here. The converter included in the release makes them from
your disc.

## Features

- **The full game:**
  - Championship, Practice on Desert, Forest, Mountain and Lakeside;
  - Time Attack with the ghost car;
  - 1P vs 2P split screen;
  - records, replays and options.
- **The right speed on any machine:** steady 30 FPS (there's a reason for this. For more info, keep reading). The
  original 90s executable runs too fast or stutters on modern PCs.
- **Fast loading.**
- **Widescreen 16:9** in races.
- **Longer draw distance** than the original (NORMAL, FAR, FARTHEST).
- **1P vs 2P with two controllers** on the PS TV and the Xbox 360.
- **CD music** from your disc (as MP3).
- **Additional Options menu**: press **Select** (Vita) / **BACK** (Xbox 360) /
  **Backspace** (Windows) on the main menu.
  - DISPLAY:
    - draw distance;
    - km/h or MPH;
    - the game's effects: bilinear filtering, fog, perspective correction,
      background, scroll objects, reflections;
    - EXIT GAME;
    - Windows only: window size (1×–4×, full screen) and widescreen on/off.
  - AUDIO: music and effects volume (0–200 %), sound effects on/off.
  - CONTROLS (Windows only): controller (PAD + KEYBOARD or KEYBOARD ONLY),
    key bindings.

## What you need

**To convert your game (once):**

- A Windows PC with the
  [.NET 8 Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/8.0).
- Your **Sega Rally Championship PC CD**, as a disc in the drive or as a
  BIN/CUE image of it. Supported discs:
  - USA;
  - Europe, and the Europe rerelease;
  - Europe v2.11 / Xplosiv;
  - Japan.

**For the PS Vita:**

- A PS Vita / PS TV with homebrew enabled (HENkaku / Ensō) and VitaShell.
- `libshacccg.suprx` installed. Most vitaGL games need it; if you don't have
  it, install it with ShaRKBR33D.
- About 200 MB free on `ux0:`.

**For the Xbox 360:**

- An Xbox 360 that runs homebrew (RGH / JTAG).
- A dashboard that starts `.xex` files (Aurora, FSD or XeXMenu).
- About 200 MB free on the hard disk or a USB drive.

**For Windows:** any PC with OpenGL graphics.

## Installation

### 1. Make the game files from your CD

1. Download the latest release and unzip it.
2. Run `RallyConv.exe` (in `Converter`).
3. Under **Game CD / image**, choose one of:
   - the `.cue` file of your BIN/CUE image (**recommended**: it includes the
     music);
   - `SRALLY\RALLY.EXE` on the CD in your drive.
4. The converter checks that it is a retail CD and shows *"Retail CD exe
   found"* with the disc's region.
5. Choose an output folder and press **Convert**. Encoding the music takes a
   few minutes.

The converter does three things:
- copies the game files;
- adds what the port runs on top of them: the unofficial Direct3D patch
  (2012) and the "Sega Rally mod";
- converts the CD music to MP3.

When it finishes, the output folder holds a `data\segarallychpc` folder.

> An `.iso` image has no CD music in it. The game runs, but without music.
> Use BIN/CUE or the disc itself.

### 2a. PS Vita

1. Copy `segarallychpc.vpk` (in `PSVita`) to the Vita and install it with
   VitaShell.
2. Copy the **`data`** folder from the converter's output folder to the root
   of `ux0:`. The game files must end up in `ux0:data/segarallychpc/`, where
   you should see `RALLYD3D.EXE`, `BGM`, `MODELS` and the rest.
3. Start **Sega Rally Championship** from the LiveArea.

### 2b. Xbox 360

1. Make a folder for the game on the console, for example
   `Hdd1:\Games\SegaRallyChPC\`.
2. Copy `default.xex` (in `Xbox360`) into it.
3. Copy the **contents** of the converter's `data\segarallychpc` folder into
   the same folder, next to `default.xex` (`RALLYD3D.EXE`, `BGM`, `MODELS`
   and the rest). A `data\segarallychpc` folder beside `default.xex` works
   too.
4. Start `default.xex` from Aurora, FSD or XeXMenu.

### 2c. Windows

1. Copy `SegaRallyChPC.exe` (in `Windows`) into the converter's output
   folder, next to its `data` folder.
2. Run `SegaRallyChPC.exe`.

## Controls

| Action | PS Vita | PS TV (DualShock 3 / 4) | Xbox 360 / Xbox controller on Windows | Windows (default keys) |
|--------|---------|-------------------------|----------|------------------------|
| Steer | Left stick / D-pad | Left stick / D-pad | Left stick / D-pad | ← → |
| Accelerate | Cross | Cross or R2 | A or RT | X |
| Brake | Square | Square or L2 | X or LT | Z |
| Shift up / down | R / L (or D-pad ↑ / ↓) | R1 / L1 (or D-pad ↑ / ↓) | RB / LB (or D-pad ↑ / ↓) | ↑ / ↓ |
| Change view | Triangle | Triangle | Y | C |
| Start | START | START | START | Enter |
| Menus: confirm / back | Cross / Circle | Cross / Circle | A / B | Enter |
| Records: page up / down | Triangle / Square | Triangle / Square | Y / X | Page Up / Page Down |
| Options menu (on the main menu) | Select | Select | BACK | Backspace |
| Fullscreen | — | — | — | Alt+Enter |

On Windows, an Xbox (XInput) controller works together with the keyboard,
with the Xbox 360's buttons. That includes handhelds such as the ROG Ally in
their gamepad mode, and a controller connected while the game is running.
Every key can be changed in the options menu (CONTROLS page). There,
CONTROLLER is **PAD + KEYBOARD** (the default) or **KEYBOARD ONLY**: player 1
then uses the keyboard alone and the controller is player 2's.

**1P vs 2P:** player 2 uses the second controller.
- **PS TV:** player 1 keeps the first controller.
- **Xbox 360 and Windows:** player 1 is the first controller that presses a
  button.
- **Windows:** with CONTROLLER on KEYBOARD ONLY, player 1 uses the keyboard
  and one controller is enough for player 2.

## Saves and settings

Everything is kept in the game folder: `ux0:data/segarallychpc/` on the
Vita, the folder of `default.xex` on the Xbox 360, and
`data\segarallychpc\` on Windows.

- **Records:** `SRALLY_0`.
- **Ghost cars:** the `.GST` files.
- **Game settings and controls:** `RALLY.INI`. The port writes its
  controller set-up into it at every start (on Windows it keeps the
  CONTROLLER choice and your keys).
- **Options menu settings:** `RALLY_PORT.INI`.
- **Log:** `rally_log.txt`, useful when reporting a problem.

## Troubleshooting

- **"Game files not found" (Windows):** `SegaRallyChPC.exe` is not next to
  the converter's `data` folder (or in a game folder next to
  `RALLYD3D.EXE`).
- **The game doesn't start on the Vita:**
  - check that `libshacccg.suprx` is installed;
  - check that the game files are in `ux0:data/segarallychpc/`.
- **The converter says "Not a retail CD's RALLY.EXE":** it needs the files
  from an original CD. Files from an already patched or cracked copy can't be
  used.
- **No music:** the conversion was made from an `.iso`, or from a copy
  without the CD audio tracks. Convert again from the BIN/CUE or the disc.
- **Player 2 does nothing in 1P vs 2P:** connect the second controller. On
  the PS TV it must be paired as controller 2.
- **The controller does nothing on Windows:**
  - the game's window must be in front;
  - on the ROG Ally and similar handhelds, use the gamepad mode (the desktop
    mode turns the buttons into keyboard keys);
  - check that CONTROLLER (options menu, CONTROLS page) is PAD + KEYBOARD;
  - the log (`rally_log.txt`) says which controllers were found
    (`plat: controller N connected`).
- **Windows log window:** run `SegaRallyChPC.exe --console` to see the log
  as it is written.

## Known limitations

- Network play is not available
- Widescreen is used in races. Menus, the name entry and the records screens
  stay in 4:3.
- The game runs at 30 FPS, as the original does. Its logic is tied to that
  rate.
- On the PS Vita the frame rate can dip slightly below 30 FPS at the start of
  a race.

### Why 30 FPS?

The game was built to run at 30 frames per second, and its logic is tied to that. The original PC version (1997) already ran at 30 FPS. Each frame isn’t just a picture: it’s also one step of the game. In each step the cars move a fixed amount, the AI decides, the physics advances, and the clock counts. The race timer, for example, drops one second every 30 frames.

If the game ran 60 steps per second, everything would happen twice as fast: cars, opponents, timer, music synced to events. It would be the game in fast-forward, not smoother.

To get real 60 FPS you’d have to separate the game from the picture. The game would keep advancing 30 times per second, and the image would be drawn 60 times, inventing the in-between positions (interpolation). That means rewriting how the original 3D engine draws everything, which is a big job and risky for the game’s behaviour.

And on the Vita there’s no room for it anyway. At 30 FPS the console already spends most of each frame running the game and drawing it. Drawing twice as many frames wouldn’t fit.

In one sentence: The game counts time in frames: at 60 FPS it would run at double speed. Doing proper 60 FPS would mean rewriting the original engine, and the Vita already uses nearly all its power at 30.

## Credits

- Port by **MDashK**
- AI assisted by **Claude** (Anthropic)
- Sega Rally Championship © SEGA. This project is not affiliated with or
  endorsed by SEGA. It contains no game data; you need your own original
  copy of the game.
- The converter applies the unofficial Direct3D patch (2012) and the "Sega
  Rally mod". Thanks to their authors.
- Third-party code:
  - [pcrecomp](https://github.com/sp00nznet/pcrecomp) (MIT), the lifter, in
    `third_party/pcrecomp`
  - dr_mp3 (public domain / MIT-0)
  - vitaGL and VitaSDK
  - RXDK-360 and the Xbox 360 SDK
  - NAudio and LAME (converter)
  - DejaVu fonts (the "Press Start Button" text)

How the port works and how to build it: see
[docs/TECHNICAL.md](docs/TECHNICAL.md).
