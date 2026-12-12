# Roadmap

## Architecture (decided)

- **Whole-program lift** with pcrecomp `lift32` (not Ghidra C): mechanical,
  0 lift errors, no per-function fixups. The Daytona port needed hundreds of
  Ghidra fixups and still lifted its 3D engine for correctness. Hot functions
  can later be replaced by hand-written C (`HOOKS` in `tools/run_lift.py`).
- **Relocated-image memory model**: the exe image in `g_image[]`, guest data
  pointers are host pointers (both targets are 32-bit), code addresses stay
  VAs. The runtime's shims take the game's pointers directly.
- **One portable runtime** (no real Win32/DirectX calls from game code): the
  Windows build is the test bed for the Vita build, which swaps only the
  platform layer. DirectDraw surfaces in memory, Direct3D 5 → OpenGL fixed
  function (opengl32 / vitaGL), DirectSound mixed in software, MCI CD audio
  from MP3 — the design proven by the Daytona USA Deluxe port.

## Phase 1 — PC bring-up (current)

1. [x] Catalog, lift, MSVC x86 build, CRT start-up to WinMain.
2. [x] USER32 / GDI32: windows, message queue, timers, menus, accelerators;
       modal dialogs answered as Cancel; GDI fills/edges on surfaces (loading bar).
3. [x] LOCALIZE.DLL (reimplemented on its resources) and the exe's `.rsrc`.
4. [x] DirectDraw (CPU surfaces, Blt/Lock/Flip) and Direct3D 5 (DrawPrimitive,
       TL vertices, render states, ARGB1555 textures) -> OpenGL. 2D written
       over the 3D is drawn as an overlay (sentinel colour).
5. [x] DirectSound (software mixer), MCI CD audio -> `BGM\NN.mp3` (async load),
       mmio WAVs, LZ32 (SZDD-compressed models), joystick from XInput.
6. [x] Input: keyboard (GetAsyncKeyState with the once-per-press bit) and
       XInput; scripted keys for tests (RALLY_KEYS).
7. [x] Play-through: attract, title, menus, a full championship (Desert,
       Forest, Mountain, Lakeside extra stage) and the ending credits.

Fixed after the first play-throughs: `aam` was not lifted (HUD digits, a
crash on the high-score table); ARGB1555 alpha expanded to 192 (every model
see-through); 16.16 mixer positions wrapped at 65536 frames (the title voice
and the crowd looped forever); frame textures reused across formats
(flicker); functions behind tables with empty slots were not seeded.

Lift lessons (the game's "script" modules, built by another compiler):
code addresses are relocated like data (tables and strings live in .text);
`push x; ret` is a jump; `add esp, 4; pop [0x5D893C]; ret` returns two levels
up, handled with real return addresses and frame unwinding (run_lift.py).
Functions reached only through pointers are seeded by
tools/seed_code_pointers.py.

## Phase 2 — PC fixes and improvements

- [ ] Frame pacing verified (the hook is written): constant 30 Hz logic on
      every machine, no busy wait, smooth presentation.
- [ ] States 1–6 of the main loop count loop iterations: pace them by time.
- [x] Loading time: the game loads one item per frame while the loading
      bar is up; paced at 30 Hz that was 33 ms per ~1 ms item (~50 s at
      start-up). Frames that show only the loading bar now run unpaced
      (hooks.c), and the bar is presented at most ~60 times a second.
- [ ] 60 fps: the game's own frame-rate menu (0x9C6F..0x9C72: unlimited,
      17, 33, 50 ms) only changes how often the fixed-step logic runs, so
      60 Hz doubles the game speed (cars, AI, timers). Needs interpolated
      frames between two 30 Hz logic steps instead (see below).
- [ ] Music: track changes without stalls; looping as on the CD.
- [ ] To check against the original if it sounds wrong again: the skid sound
      (DRIFT1.WAV, sound id 4) restarts every ~270 ms while drifting. Sound
      commands 5..9 all play id 4, and the play function (0x475AB0) always
      does Stop + rewind + Play on a playing buffer, as the original does;
      the open question is how often the script sends those commands.
- [x] Window 1x..4x (480-line steps, 4:3 or 16:9) and borderless full
      screen (Alt+Enter), saved in RALLY_PORT.INI.
- [x] Options menu (Backspace / pad Back / Vita Select, on the main menu
      only - game mode 11 at 0x5747D8): pages DISPLAY (window, widescreen,
      km/h-MPH, the Game Effects switches at 0x574E38, exit), AUDIO (music
      and effect volumes in the mixer), CONTROLS (controller 0x123A380 and
      the keyboard key table 0x1239DF0 - the game reads both every frame -
      also written to RALLY.INI) and ABOUT. The game pauses while it is
      open; keys and pad buttons held when it closes stay hidden from the
      game until released. A hint sits at the upper right of the main menu.
- [x] Widescreen (Hor+) only in a race (mode 3, or the attract race: mode 1
      with a course sky loaded, 0x574DC4); the logo, title, menus and car
      selection stay 4:3. The 3D spans the 16:9 picture (the game leaves
      clipping to the GPU), the sky quad (a panorama that repeats every
      screen width) is carried on past both edges (seamless, scrolling with the
      middle), full-screen
      fades are widened. The HUD (2D the game draws in software over the
      3D) is cut into pieces and those in the top/bottom bands of either
      half go to the picture's edges, with the tachometer needle (a D3D
      triangle from 0x4651C0).
- [x] Widescreen edge gaps: the Saturn renderer (SH-2 code translated to
      x86, registers in memory at 0x5D88F8) counts objects and vertices as
      visible inside a screen band at +0x18 of its two view blocks
      (0xA7C500 / 0xA7CD00: 320 x 240, the 4:3 picture); in a Hor+ race the
      band grows with the picture (port.c view_band).
- [x] Draw distance (menu: NORMAL = the original, FAR, FARTHEST): the
      course is a ring of 128 blocks; 0x456AE4 lists the camera block,
      the one behind and 9 ahead (cut by a per-position count and a
      1500-polygon budget). Replaced (hooks.c course_blocks) to carry on
      2 / 4 blocks further for the course renderer only - the scenery
      objects keep the original list (theirs are loaded for it alone). For
      the course draw the far plane (view block +4, 255.0) goes out and
      back (patches around each call of 0x4D29C4), depths past 200.0 are
      squeezed into 200..255 for the depth sort (0x4D48D0 files z >> 10 in
      tables made for z < 255, 8 polygons a slot: squeezing all depths
      crowded out the car and people near the camera), the two view
      blocks' windows in the command memory are spread over its free part
      (0x4D1E99 / 0x4D1F12: A 512..4416, B 4448..7904, gouraud tables,
      unused in races, at 7936 / 8064; a full window drops the rest of
      the frame's polygons), a window near full in one frame takes a block
      off the next ones (port.c draw_pressure), and the PC renderer's
      per-quad array (0x98ECF0, 2048) is moved to a larger one.
      RALLY_DRAW_ALT=1 alternates the extra blocks frame by frame (with
      RALLY_SHOT=1, the same scene both ways); RALLY_LOG_CMDS=1 logs the
      windows' use.
      Checked on Desert (championship and practice); Forest, Mountain and
      Lake not yet. 2-player split screen not checked with the wide HUD.
- [x] km/h-MPH kept in RALLY_PORT.INI (known bug of the D3D version).
- [x] rally.exe carries the game's icon, taken from the user's RALLYD3D.EXE
      at build time (tools/extract_icon.py; never in the repository).
- [x] Wide HUD: at the top, pieces move to the edges only clear of the
      middle (the time limit's single digit stayed off-centre).
- [x] Options menu EXIT GAME closes the window (WM_CLOSE).
- [~] The game ended at the end of the championship's credits: the ending's
      last state (0x46DC23) pushes the saved return address (0x5D893C) and
      jumps into a leaf (0x46D823) whose plain `ret` returns there, up the
      stack. A computed jump into another function now passes its own return
      address on (g_tail_ra, tools/run_lift.py). The saved address is
      0x46D7CB itself, inside 0x46D6B8, and a copy stays on the stack, so
      that function's own `ret` jumps there again (the x86 runs its end
      twice): a `ret` to an address no call in progress holds (a shadow
      stack of return addresses) but that is known code now runs as a jump
      (RALLY_RET_CHECK_N), 0x46D7CB seeded. When the credits end (mode 72)
      the task wrapper 0x4B3388 still came back from 0x46D6B8 with two
      slots on the stack and popped its own return address (0x4B3396) into
      esi, the main loop's PeekMessage pointer (called every frame after
      that: no message pump, the white fade to the name entry skipped).
      Its saved registers are put back from its frame (ebp - 0x14, the same
      on every right path; rally_stack_repair logs the case with the last
      256 returns that went elsewhere). Root cause still to find from that
      log.
- [x] FOUND (2026-11-26, in Vita3K): the ending's staff roll starts in
      0x46D98B (Saturn state_end_a, its state word 0xA7B120 = 0x060D0020),
      whose pass-counter test compares the counter's ADDRESS with 60, signed
      (a bug of the original; the PSP port notes "it always goes on"). On
      the Vita the game's memory is above 0x80000000: negative, the test
      failed every pass, the roll never started (no credits over the
      replay) nor ended (no name entry). native.c replaces 0x46D98B (reached
      by a computed jump) with the PC's path. Vita3K (OpenGL renderer)
      reproduces Vita-only logic; a file DUMPNOW in the data folder dumps
      the state to the log.
- [ ] (history) Vita logs 6/7: the ending's replay showed no credits and never
      reached the name entry. On the PC (a championship played to the end,
      2026-11-25) the credits show over the replay and the name entry comes:
      a Vita-only problem, to confirm with the "ending:" trace. The PC run's
      flow: mode 72 (state 0x46EB18) -> 73 dispatch 0x29 (0x44605B), 0x2A
      (0x46CFB0), track 3, 0x2B (0x46D6B8: the replay with the credits),
      then the repaired return at 0x4B3396, mode 72 (0x46ED9C), track 13,
      mode 73 dispatch 1 (0x443BE0: the name entry). The credits' song now
      fades out over 1.5 s before the name entry's track (a play that
      changes the track in mode 72). A short freeze at the white fade: the
      3.3 MB sprite set loaded there (0x47EAE0).
      Log 10 (Vita): in the replay the sprite pass (0x4E8E90 -> 0x489360)
      locks the back buffer every frame and writes nothing (HUD flag
      0x5749FC 0, 0x574A38 0); the PC's last returns before the credits end
      show VDP1 polygons (0x463930, colour 0x449D90) all through the
      replay: the credits are drawn into the command memory after the
      course. The replays had no draw-distance pressure (only mode 3): a
      full command window drops what comes last. Now the pressure works in
      modes 1 and 73, and the ending (mode 73 with 0x9EB10D bit 1) keeps
      the original draw distance and polygon budget; "draw: replay command
      memory nearly full" in the log. Log 11: not it (the ending flag is
      already 0 in the replay, no command memory pressure). The log now
      counts, in mode 73, the VDP1 commands by kind and the D3D draws
      ("ending: VDP1 a frame"), for the PC and the Vita side by side.
      Log 13 + the PC run: the replay itself is the same on both (VDP1
      counts, draw states, triangles). The credits are the phase after it
      (~60 s at ~800 triangles on the PC), where the PC repairs the stack at
      0x4B3396 every frame (0x46D6B8 returns 4 bytes off); the Vita's log
      stops right there: it hangs at the replay's end. The sampler thread
      now reports a hang (no frame for 3 s): where the samples fall, the
      script state and the last returns that went elsewhere.
      The scroll credits below are another sequence (0x84D570 0x2C/0x2D,
      not seen in the ending):
      credits and never reaches the name entry. The credits: the result
      screens' dispatcher 0x84D570 = 0x2C (0x479120) loads sprite set 4
      (scrobj\staff2, ~2 MB, log 7 shows it allocated fine) and runs
      0x4C1270 (credits flag 0x574A48 = 1, scroll 0x849158 = 0, state
      0x4C12E0), then 0x2D each frame: 0x4C12E0 adds 1.4 to the scroll and,
      0x10E frames after it reaches the end, sets 0x84D570 = -1 (on to the
      next state, the name entry); the sprite pass 0x489360 draws the lines
      through 0x4C1390 while 0x574A48 is set (0x47E8D0 clears it). On the
      PC, 0x84D570 = 0x2C forced from the ranking (RALLY_GOTO_MODE=52:73,
      RALLY_SET8=60-61:84D570=2C) scrolls the whole list over black. On
      the Vita neither 0x4C1390 nor 0x488FE0 shows in the profile of the
      ending's replay: not running. The log now traces 0x84D570, 0x574A48
      and the script state (0xA4B11C) in modes 72/73 ("ending:").
      Debug: RALLY_POKE8=s:addr:bits (A5B635:3C holds the race clock above
      60), RALLY_SET8=s[-until]:addr=val,..., RALLY_SET_STATE=s:va,
      RALLY_MEMSNAP=s:n, RALLY_LOG_BYTES=addr:n (at each mode change).
- [x] Widescreen wherever a course's sky or the course is drawn
      (d3d_sky_seen, the course renderer): races, the attract race,
      replays and the ending's replay with the credits.
- [x] CD stop: in a race (modes 3/5/7, the pause menu) the music pauses
      and a play without a start position resumes it; car / course
      selection to the loading screen (already mode 71 at the stop) fades
      over 3 s; elsewhere over 1.5 s.
- [x] Game over: CD track 16 (the Saturn's game over jingle) is a sound
      effect on the PC (0x41C9E0 / 0x41C3F0) that left the music playing;
      the music now fades out (rally_cd_jingle). The game loops only the
      tracks its play asked to (0x5266FC), never 2 or 14..17.
- [ ] Music loop: works on the main menu in tests (the end notification
      restarts the track); the MCI commands and notifications are logged
      for the case where it does not.
- [x] The speed figure follows the km/h-MPH setting: the game worked it
      out from the region (0x5A6B4C, 1 = mph) while the setting only
      changed the label (km/h shown with mph figures); patched at 0x48C38F,
      0x48C715, 0x48C9E3.
- [ ] Optional 60 fps presentation: logic at 30 Hz, an extra frame drawn
      between two logic frames. Candidates: interpolate the TL vertices of
      matching draws between consecutive frames (one frame of latency), or
      render twice from interpolated car/camera state (needs the game's
      object structures).

## Phase 3 — PS Vita

- [x] `vita/` platform layer (plat_vita.c: vitaGL 960x544, SceCtrl as an
      XInput-style pad plus keys, SceAudioOut), CMake, VPK packaging
      (vita/build.sh, vita/package.sh in WSL, softfp VitaSDK), data in
      `ux0:data/segarallychpc/`. Widescreen always on. Triangle / square also
      send Page Up / Page Down (the records screens).
- [x] Unaligned 16/32/64-bit, float and double guest accesses on ARM
      (aligned(1) types in recomp_types.h).
- [x] vitaGL has no working immediate mode (crashed at the first 2D
      screen): render.c draws its screen quads from vertex arrays.
- [x] Code pointers with bit 31 flipped on the Vita (IMGC, RALLY_CODE_FLIP;
      ADDR sets the bit back): the game flags tasks in bit 31 of a code
      pointer (0x4EB3FC calls ptr & 0x7FFFFFFF), and the Vita's memory is
      all above 0x80000000.
- [x] Files opened to read are read whole and served from memory; name
      lookups cached (the card is slow per access).
- [x] Controls: player 1 is pad 1 with a fixed button table written to
      RALLY.INI at start-up (port.c vita_pad_table: R/L shift up/down,
      cross accelerate, square brake, triangle view, cross/circle confirm /
      back in the menus); the buttons send no driving keys (the game reads
      the pad and keyboard tables together); L/R reach the game only in a
      race (elsewhere they are menu up/down); the options menu takes the
      d-pad once (keys, not the POV too); larger options hint.
- [x] Loading bar shown 20 times a second, counted from the end of the
      swap (each swap waits for the vertical blank: every loaded item
      swapped on the Vita).
- [x] Loading: the game opens scroll\archive.bin (3.6 MB) ~100 times per
      course; each open read it whole (~375 MB, ~860 ms an open on the
      card). Files read are kept (vfs.c, 12 files / 48 MB, dropped when
      written) and read unbuffered.
- [x] Texture atlas (render.c, as in the Daytona port): D3D textures also
      go into a 4096x2048 texture with a 2-pixel border (a course keeps
      ~350 textures, ~3M texels, none freed: 2048x2048 filled up in the
      first race); draws with UVs in 0..1 use it and batch across textures.
      Untextured draws use a white block of it, and states differing only in
      where the alpha comes from are made one (DECAL / COPY / MODULATE with
      an alpha format: the texture's alpha, as GL_MODULATE with vertex alpha
      255; alpha 0 dropped under SRC_ALPHA blends; MODULATE without an alpha
      format = MODULATEALPHA). A race: ~1200 draws a frame down to 3-10,
      pictures identical to RALLY_NOATLAS=1 (which turns it off).
      RALLY_LOG_BATCH=1 logs what still ends batches.
- [x] The game's software frames are written straight into the texture
      memory on the Vita (16-bit when the GXM format matches; vitaGL's
      glTexSubImage2D waits for the GPU and converts per pixel: 10-23 ms a
      frame), two rings (opaque / overlay). The overlay (the HUD) writes
      only the grid cells holding pixels now or when that texture was last
      written (2D 8-10 ms a race frame on the Vita before).
- [x] Lifted code: the x87 stack is a moving pointer (RECOMP_FPU_PTR,
      recomp_types.h: a push / pop shifted all 8 slots and shadows in
      memory); float -> int rounding without libm in int32 range; indirect
      calls go through a 4096-entry cache before the binary search (the
      texture loader calls a pixel packer through a pointer per texel);
      unscaled 16-bit Blt / BltFast clip a row once (no per-pixel checks).
      Guest memory is no longer volatile (RECOMP_MEM_QUAL, rally_config.h:
      the game has no threads of its own; ARM keeps its alignment-1 types).
- [x] Course loading: the texture converter 0x4CF330 is native C
      (native.c, handed out by rally_resolve: the game reaches it only
      through a pointer); a texture has 16 colours, packed once instead of a
      packer call per texel - identical output (RALLY_NATIVE_CHECK=1 runs
      both and compares; RALLY_NONATIVE=1 the lifted one). A file kept in
      memory is not opened again (archive.bin: once per texture). A texture
      in the atlas gets its own GL texture only when a draw needs it (UVs
      outside 0..1: a handful), and 16-bit textures convert through tables
      (the Vita's CPU has no divide instruction). The log has
      "loading: N ms" for each loading bar (Vita log 6: 0.5-2.6 s, from
      8-13 s).
- [x] Atlas space: freed cells are reused when big enough (best fit, the
      rest cut off and kept), shelves take textures up to half as tall
      again, and when nothing fits the textures still in it are packed again
      (a course frees its ~350 at the next; with exact sizes only it was
      "full" at 21% in the third race, then 300-850 draws a frame).
- [ ] Performance: the log has a line every 5 s (perf.c: fps; game, 3D,
      swap, 2D, sleep and file time; draws, triangles and texture uploads a
      frame) and, on the Vita, a sampling profile (a thread on core 2 reads
      g_cur_func and the phase every 1 ms: the busiest lifted functions;
      "d3d" is the D3D device's draw calls outside the renderer).
      Vita: race 9-16 fps before the atlas / FPU rounds, ~20 after (game
      30-37 ms, 3D 4-7, 2D 7); loading then still 0x4CF330 + its packer,
      ~50%. Log 6: race ~20 fps (game 27-37 ms, 3D 4-5, 2D 9; 0x463090
      ~18% of which the D3D calls ~12%). The log now splits the 2D ("perf
      2d": flush, convert, quads) and has the memory ("perf mem"). Log 7:
      the 2D is the overlay conversion (6.5 ms): now 64-bit cell tests and
      two pixels a step (PC 0.7 -> 0.2 ms); log 10: the cell scan is
      memory latency (prefetch: 2.5 -> 1.4 ms), the texture's memory costs
      nothing, the whole conversion 6 -> 3.5-4.3 ms; races ~26 fps.
      Log 13 (race): game 69%, 2D 11%, 3D 8%, d3d 3%. The HUD of a 3D
      frame is now converted on a worker thread (render.c overlay_async)
      while the game runs the next frame, and drawn one frame late; the
      sentinel fill, Lock, Blt and GetDC wait for the job if it reads that
      buffer. On by default on the Vita, RALLY_ASYNC2D=1 on the PC; checked
      in Vita3K (attract demo, 30 fps, no hang). Log 14: 2D 0.9 ms, but
      races still ~25 fps: the lifted game is 28-40 ms of the frame. Its
      per-quad path was ~17% of it: 0x462980 (a sprite -> 4 TL vertices)
      with 0x449E90 / 0x412640 / 0x4658E0 and the projection 0x462600..,
      lifted at ~3 us a quad (the x87 through the lifted stack, a lifted
      call per piece), and 0x463090 (~1200 SetRenderState + DrawPrimitive
      through the COM vtable). Both are now C (run_lift.py NATIVE: the
      lift is kept as sub_<va>_lifted; native.c, dx_d3d.c); the quad is
      bit-exact against the lift (RALLY_NATIVE_CHECK, ~200k quads). The
      renderer's "3D" time is now from the samples: the clock is a system
      call on the Vita and was read twice per game draw. A file NONATIVE
      (or NATIVECHECK) in the data folder does what the variables do.
      Next: the course renderer's SH-2 functions (0x4D3D5B, 0x4D643A,
      0x4D69D0, 0x4A5F20), script-module code (registers in memory).
      Log 15: races at 30 fps most of the time (game 16-25 ms), frames up
      to ~60 ms now and then. Two one-off stalls: 0.9 s in 0x477A60 (the
      game plays a sound and polls GetStatus until it ends: the original
      behaviour) and 1.4 s in 0x4B3388 (script code, the end of a race).
      Music fades are equal-power (a linear fall sounded half as long).
- [x] Log 16: races at 30 fps with dips to 28-29 and ~25 at the start.
      0x4D643A (the course's SH-2 fixed-point divide, ~5%) is now C
      (NATIVE sh_div): its x86 64/32 `div` was a libgcc call on the Vita
      (no divide instruction); a double divide corrected by the remainder,
      checked equal on >1M divides (RALLY_NATIVE_CHECK). The vertex fog's
      three integer /255 per vertex are now multiply-shifts. A "gl" phase
      in the samples is the batches' GL calls (rnd_flush), apart from "3D".
- [x] Log 17: the "gl" phase is only ~2% (vitaGL is not the cost); the
      renderer's batching ("3D") 8-10%, memory-bound (put_verts has no
      library calls). 0x4D69D0 (the course's vertex transform: 6 calls a
      frame, each a block of vertices, ~5%) is now C (NATIVE course_xform,
      the divide inlined; every memory register, stack slot, x86 register
      and flag left as the lift leaves them; >10k blocks equal under
      RALLY_NATIVE_CHECK). The native divide no longer converts a 64-bit
      integer to double (a library call too). RALLY_CALLPROF also counts
      in the attract demo (mode 1); build_trace.cmd builds it.
      Next: the x86 `div`/`idiv` sites (71 + signed) are libgcc calls on
      the Vita (0x461E20 ~1.3%): a fast exact helper in lift32.py needs a
      full Vita rebuild; 0x4D3D5B (~8%, ~550 calls a frame) and 0x4A5F20.
- [x] Log 18: the stutter at each race start was not the music: after the
      countdown 0x475AB0 plays "GO!" (sound 0x42) and polls GetStatus until
      it ends (~0.3 s, the game stopped), then asks for the race's track.
      In a race (modes 3/5/7) the polls from 0x475C22 / 0x475C3C on that
      buffer read "stopped" (dx_sound.c); the title's wait on 0x42 and the
      pause jingle's (0x477A60) are left. Frames over 150 ms are logged
      ("perf: a N ms frame at T"), music requests with their time.
      RALLY_KEYS (plat_win.c) scripted a race start on the PC to find it.
- [x] Log 19: a ~0.5 s stall at the Forest's start was the log: rt_log
      wrote and flushed each line to the memory card from the game's
      thread, and a write waited behind the race music's background read.
      On the Vita the log now has a thread of its own (rt_core.c; flushed
      before exits and rt_fatal). The title's voice wait and the pause
      jingle's (0x477A60) are gone too (the Saturn game has neither).
- [x] "Press Start Button" for the PC's "Press Enter key": the attract
      demo's picture (ADV_PUSH inside SCROLL/ARCHIVE.BIN) and the title's
      (TITLE_A.BG) are drawn over when read (press_start.c, from vfs.c),
      from masks drawn with DejaVu fonts (tools/make_texts.py ->
      press_start.h), only for the exact English pictures (FNV-1a).
- [x] x86 `div`/`idiv` (116 sites): lift32.py emits RECOMP_DIVU64 /
      RECOMP_DIVS64; rally_config.h's are exact with a double estimate
      corrected by the remainder (no libgcc 64-bit division; 10^8 random
      and edge cases equal to plain C), on the PC too.
- [x] Log 21: the one race dip left (a ~0.2 s frame in the Flip ~0.5 s after
      the race music is asked for) was the async log itself: its thread
      wrote to the card with its lock held, and the game's next line (the
      perf summary, from the Flip) waited for it behind the music's read.
      The lock now only swaps the two buffers; a flood is dropped, not
      waited for. The DUMPNOW debug file is looked for by a thread of its
      own (it was an fopen on the game's thread every 150 frames).
- [x] The championship's ceremony (the drivers holding the trophy, before
      the ending's replay) in widescreen: it is the only user of
      models\ending.md_ (port_file_opened, from vfs_open), in modes 72/73.
- [x] The main menu's "Link Game" (item 3; network play is not in the port
      and it crashed the Vita) is passed over: cursor [0xA539A6] / last
      [0xA539A8] / the menu's saved choice [0xA5397A] go to 4 or 2.
- [x] Record names came out as "..." on the Vita (practice and the
      championship): the name entry's save (Saturn 0x06030940) writes the
      name into the record slots at [0xA53D70] / [0xA53D78] only when they
      test positive (`cmp [R5], 0; setg` at 0x470CEE / 0x470D3C): patched.
- [x] Time attack's car and course selection (Vita): random colours,
      faces missing. The object shading 0x4D6D2D runs only when the model's
      lighting pointer tests positive (`cmp eax, 0; jle` at 0x4D6D36), so
      it was skipped. run_lift.py PATCHES_BEFORE puts C ahead of a branch.
      Found with Vita3K (a file KEYS scripts presses on the Vita build) and
      a hardware write watch on the PC (DR0) to find the writers.
- [x] Log 22: in races one 88 ms frame in 68 periods; the other long frames
      are loads (race start, menu screens).
- [x] Data converter for the end user (tools/converter, RallyConv; from the
      Daytona USA Deluxe port's DayConv): a CUE/BIN, ISO or the CD drive ->
      data\segarallychpc\ with RALLYD3D.EXE made by delta from the disc's
      RALLY.EXE (five disc versions), the Direct3D patch's and the mod's
      files, BGM\02..23.mp3. All six Redump discs give the same 703 files as
      _Game; the PC port runs from the result (music included).
- [x] Log 20 (Vita only): the practice's course selection locked up (its
      timer at 11, "call through bad pointer 0x0 from 0x4FE03B" every
      frame). The script tasks end when their handler leaves R3
      ([0x5D8904]) negative; handler 0x4FE377 leaves a callee's address
      there, positive on the PC, negative on the Vita (memory above
      0x80000000), so the task "ended" and the next, none, ran. After the 17
      `cmp [0x5D8904], 0; setge` sites an address counts as positive on the
      Vita (run_lift.py PATCHES). The ending's credits were the same kind.
- [x] vitaGL's splash logo (its own thread, cut to black at the first
      scene) fades out: its last picture is read back from the display
      buffer (vitaGL's gxm_color_surfaces_addr) and faded over 0.7 s
      (plat_vita.c; Vita3K keeps no CPU copy of it: "splash: no picture").
- [x] Car / course selection music fade: 5 s, cos curve (the square root
      kept it loud and then dropped it).
- [x] The loading bar (GDI on the front buffer) is no longer shown: the
      screen keeps the last frame and the loading does not wait for 20
      swaps a second. Its time still lets the frame pacer skip its wait.
- [x] EXIT GAME in the options menu on the Vita too (WM_CLOSE, as the
      window's close box; the game returns, then sceKernelExitProcess).

- [x] 1P vs 2P on consoles: RALLY.INI gets the pad table for player 2 too
      (device 1 = "a joystick"; the game reads the player's own: 0x45B770,
      joystick 2 for player 2). The PS TV's second controller (port 2) is
      joystick 2.
- [x] PS TV, console test: joystick 2 always present (the game looks for
      its joysticks once, at start, before the first controller read: the
      2P could not pick anything), player 2 = the first paired controller
      of ports 2..4; the DualShock 3 / 4 read with the "2" calls (both
      pads): L1 / R1 shift, R2 / L2 accelerate / brake (as cross / square).

- [x] Windows, an XInput controller (a ROG Ally in its gamepad mode) gave
      no input at all:
      - a new RALLY.INI has no DeviceSelect, the game's default is the
        keyboard alone (class 0, joyGetPosEx never called): pad_table
        (was console_pad_table) runs on Windows too, selecting the pad only
        when RALLY.INI has no choice, and writing the README's keys (the
        game's own preset is Num 0 / Num 1 for accelerate / brake);
      - START never became Enter (the game's start key; device 1 has no
        joystick start): player 1's controller sends keys as on the
        consoles (d-pad arrows, START Enter, X / Y Page Down / Up);
      - joysticks are looked for once at start: always present now;
      - XInput read once a pump (empty slots every second), player 1 = the
        first controller pressed, RT / LT accelerate / brake, nothing read
        in the background;
      - the options menu's CONTROLLER (PAD + KEYBOARD / KEYBOARD ONLY) and
        key changes are applied when it closes (0x4070E0 rebuilds the live
        tables; before, only at the next start);
      - an A pressed in the options menu reached the game as a confirm when
        it closed (the joystick latch kept it while the game was paused):
        the latch is cleared while the menu is open (every platform).
      Checked with scripted controllers (RALLY_PAD): new install to a race,
      a controller connected after start, keyboard alone, 1P vs 2P with two.

## Phase 4 — Xbox 360

- [x] Build from the Daytona USA DX port's layer (xbox360/): the lifted C
      and the runtime compiled to LLVM IR and byte-swapped (leswap.py, the
      "little-endian world"), plat_x360.cpp (D3D9 1280x720, XInput x2,
      XAudio2, threads), gl_d3d9.cpp (GL subset; DECAL and COMBINE shaders,
      GL 5551 rotated to 1555, glCopyTexImage2D by Resolve).
- [x] The image at a fixed address below 0x80000000 (RALLY_IMAGE_FIXED,
      reserved at start-up), as on the PC: no code-pointer flip, plain memory
      accesses. With the Vita's bit-31 test per access the code was 37.7 MB,
      past a `bl`'s 32 MB: lld's long-branch stubs use r2 (TOC), unset on
      the 360, and the xex hung in _start. Now 30.4 MB, no stubs.
- [x] Xenia: attract race at 30 FPS (about 25 ms of slack a frame),
      widescreen, HUD.
- [x] Console test 1: a minute to the SEGA Sports screen, late music, the
      pad ignored. Files now as plain descriptors (le_stdio.c; Xenia: first
      frame 20 s -> 1 s, an MP3 of 4 MB read in 79 ms); menu keys from either
      controller, player 1 = the first controller pressed (the console had
      two connected and START was read from slot 1 only).
- [x] Console test 2: only START / BACK (keys) worked. The game looks for
      its joysticks once at start-up (0x45B370), before the controllers were
      first read, and found none: joysticks 1 and 2 are now always present
      (as on the Vita) and the controllers are read in plat_init.
- [x] Console test 3:
      - the stages' sky mirrored at the sides: the RALLY.INI the game makes
        (the converter leaves none) has no [User] D3DBG, default Disable
        (0x4CA27F: [0x573654]): the sky is then a 2D picture behind the 3D,
        which can only be mirrored. port.c writes D3DBG=Enable when missing
        (every platform). A clamped full-width sky quad (previews, ending)
        is now carried on wrapped too, never mirrored (dx_d3d.c);
      - 1P vs 2P: both players on one controller. The keys (d-pad = arrows,
        START = Enter) came from both controllers, and the game reads keys
        and joystick together: now from player 1's controller only once it
        is known (either before, for START on the title);
      - the music at the end of the ending's staff roll: faded with the
        picture (0x46DB0F fade to black, 0x46DC23 hold) instead of cut when
        the name entry starts.
- [x] Widescreen side areas kept old pixels beside a 4:3 picture (title
      screen, the Guide over it): D3D's Clear keeps to the scissor rectangle
      while the scissor test is on, and gl_d3d9's whole-screen clear left the
      last draw's (4:3) one on. Xenia clears it all, the console does not.
- [x] Console tests 4-6: START ignored on the attract demo and the title on
      the console (Xenia took it). The attract and title take only the Enter
      key, as GetAsyncKeyState(0x0D) bit 15 (held now), read once a frame in
      0x47DC30. The key trace (imports_user32.c "keys:") showed the console's
      presses are short taps: down and up both before the game's next read,
      so it only ever got 0001. GetAsyncKeyState now reports a key pressed
      since the last read as held, once; joystick buttons pressed between two
      joyGetPosEx are kept for the next one (joy_latch_pump). Every platform;
      checked on the PC with 5 ms scripted taps. The log was cut off when the
      console was turned off: fflush now commits written files (fsync).
- [x] Console test 7 (a championship played through, 1P fine), 1P vs 2P:
      - the course loading crashed: "no lifted entry at 0x0045C2E8". The 2P
        race's tasks are set as pointers with bit 31 (mov eax, 0x8045C2E8 at
        0x45BC3B..0x45BCB9; the task lists call ptr & 0x7FFFFFFF): never
        seeded, so never lifted. seed_code_pointers.py now seeds relocated
        values with bit 31 set pointing into .text (4 new functions);
      - the split screen: each player's 3D ran over the other's half. The
        game draws them through D3D viewports 640x240 at y 0 / 240 and leaves
        the clipping to them; dx_d3d ignored viewports. A viewport smaller
        than the screen is now the draw's clip (RState clip_*, a scissor in
        render.c, the 4:3 sides carried on in widescreen);
      - player 2 could not move up / down the car list: the game's joystick
        input makes up / down of the shift buttons (Up+R, Down+L), hidden
        outside a race on consoles (player 1 has the d-pad's arrow keys);
        joystick 2's d-pad up / down (or stick) are those buttons there.
      Checked in Xenia with plat_x360's JOY2MIRROR debug file (controller 2
      a copy of 1: one keyboard confirms for both players).
- [x] 1P vs 2P with two pads on the console (console test 8: fine).
- [x] Console test 8, the time attack's ghost drove into a wall: the stored
      run (DESERT.GST, written from the recording buffer 0xB8A900) held
      ADSAFARI.MAD's data (the attract demo loads it over 0xB5B100..0xBBA900,
      the stored runs and the recording buffer included), not the run's input
      words: the run had not been recorded there. A record's replay points
      the recording at a stored run and sets [0xA53D17] (Saturn 0x060A8C17),
      which the next race keeps; port.c clears it for a race that is not a
      replay ([0xA55910] != 2) and logs every change ("ghost:"). vfs.c reads
      a .GST whose first 512 input words do not repeat (genuine runs: 90-96 %,
      the damaged one 24 %) as empty. Debug: a MEMSNAP file in the data
      folder ("seconds:count") dumps memory as RALLY_MEMSNAP does (consoles).
      Not yet seen which screen left the flag set (the "ghost:" lines will).

## Not planned

- Network play (DirectPlay): stubbed.
