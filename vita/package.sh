#!/bin/bash
# Package the Vita homebrew as a .vpk (eboot only). Run inside WSL.
#
# The game data is NOT in the vpk: copy your own PC game folder to
# ux0:data/segarallychpc/ on the device (RALLYD3D.EXE, the data files, the
# MODELS folder and BGM/02.mp3 .. 23.mp3). The log (rally_log.txt) and the
# settings (RALLY.INI, RALLY_PORT.INI) are written there.
#
# ELF -> vita-elf-create -> vita-make-fself -> vita-pack-vpk
set -e
export VITASDK="${VITASDK:-$HOME/vitasdk-softfp}"
cd "$(dirname "$0")"
mkdir -p vpk
cd vpk
# ATTRIBUTE2=12: extended memory mode
"$VITASDK/bin/vita-mksfoex" -s TITLE_ID=SRALLYPC0 -d ATTRIBUTE2=12 "Sega Rally Championship" param.sfo
"$VITASDK/bin/vita-elf-create" ../build/segarally_vita segarally.velf
"$VITASDK/bin/vita-make-fself" -c segarally.velf eboot.bin
"$VITASDK/bin/vita-pack-vpk" -s param.sfo -b eboot.bin ../segarallychpc.vpk
echo
echo "Built vita/segarallychpc.vpk (eboot only). Game data: ux0:data/segarallychpc/"
