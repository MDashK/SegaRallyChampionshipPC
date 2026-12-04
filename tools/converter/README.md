# RallyConv — data converter

Windows tool (C#, .NET 8, WinForms) that builds the port's data folder (for
Windows, the PS Vita and the Xbox 360) from the user's own **Sega Rally
Championship PC** CD. Made from the Daytona USA
Deluxe port's converter (DayConv), same structure.

Input (Browse or drag and drop):

- `.cue` (with its `.bin` tracks) — game files **and** CD music
- a `.bin` with a `.cue` next to it (used automatically)
- `.iso` / lone `.bin` — game files only (an ISO has no CD audio)
- `SRALLY\RALLY.EXE` on the CD drive — files from the disc, music read raw
  from the drive (`IOCTL_CDROM_RAW_READ`); from a folder on a hard disk the
  files are used but there is no music

Supported discs (`SRALLY\RALLY.EXE`):

| md5 | crc32 | disc |
|---|---|---|
| `dc88027e70b4a34f83b6753f52050553` | `b32d7991` | USA |
| `4a59c82bd8bb4f59667351f6543ae9bf` | `702d1338` | Europe |
| `2f2860e0e91102a6cf7c376fbfe6fdcc` | `30f87849` | Europe (rerelease) |
| `1892771fe26f38905ea219cffcb57921` | `04c52bc1` | Europe v2.11, v2.11 Xplosiv |
| `36cf75ae33869bb06583b26b9002bea5` | `31a6aab7` | Japan |

Steps:

1. `SRALLY\RALLY.EXE` must be one of the above.
2. The disc's `SRALLY` folder goes to `<output>\data\segarallychpc\`
   (without `RALLY.EXE`, which the port does not run).
3. What the port runs on top of the retail files is added: the unofficial
   Direct3D patch (2012) — `RALLYD3D.EXE`, made from the disc's `RALLY.EXE`
   by a delta (one per disc version), the exact file the port was built from
   (md5 `8cc247a15d40e10b4d300848308ce6cb`) — and its Direct3D resources
   (`MODELS\`, `SCROLL\SKY\`, `SCROLL\ARCHIVE.BIN`, ...), and the "Sega Rally
   mod" (engine sounds, loading screens, 2D backdrops, `GAMEOVER.WAV`). Files
   close to a disc file are deltas against it; the rest are stored whole.
   Every file is md5-checked. `SCROBJ\VSBEST~1.BMP` (the 8.3 name the game
   asks for) is made from the disc's `VSBESTLAP.BMP` where the disc has only
   the long name.
4. CD tracks 2–23 are encoded to `BGM\NN.mp3` (LAME via NAudio.Lame).

The user then copies `data` to the root of `ux0:` (PS Vita), the contents of
`data\segarallychpc` next to `default.xex` (Xbox 360), or puts the Windows
exe next to `data` (see the main README). Every one of the six
discs gives the same 703 files as the folder the port is tested with.

## Building

The patch data is made from the game files, so it is not in the repository
(nor the icon, the game's `ICON1.ICO`):

    python tools/converter/make_patch.py --game _Game --out tools/converter/RallyConv/patch.bin --cd "<CD 1>\SRALLY" --cd "<CD 2>\SRALLY" ...
    copy _Game\ICON1.ICO tools\converter\RallyConv\app.ico
    cd tools/converter/RallyConv
    dotnet publish -c Release -o ../publish

`--game` is the working game folder (retail install + Direct3D patch + mod,
the one the port is tested with); each `--cd` is a disc's `SRALLY` folder
(all the disc versions: the exe deltas are made against each). The result is
one `RallyConv.exe` (needs the .NET 8 Desktop Runtime).
`RallyConv.exe --cli <input> <output> [--no-music]` converts without the window.
