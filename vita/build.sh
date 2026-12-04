#!/bin/bash
# Build the PS Vita ELF. Run inside WSL, from anywhere.
# Uses the softfp VitaSDK (the one with vitaGL installed).
set -e
export VITASDK="${VITASDK:-$HOME/vitasdk-softfp}"
cd "$(dirname "$0")"
cmake -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DCMAKE_BUILD_TYPE=Release -B build .
cmake --build build -j"$(nproc)"
echo
echo "Built vita/build/segarally_vita"
