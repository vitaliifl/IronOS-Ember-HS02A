#!/usr/bin/env bash
# Builds the interface for this computer, runs the scripted checks and saves every screen.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; core="$here/../../source/Core"
rm -rf "$here/out"; mkdir -p "$here/out"
g++ -std=gnu++17 -g -fsanitize=address,undefined -w -fpermissive -fshort-wchar -fshort-enums -DMODEL_HS02 -DHOST -DCANT_DIRECT_READ_SETTINGS \
  -I"$here/../hs02-lang-preview/shim" -I"$core/BSP/Fnirsi" -I"$core/Inc" -I"$core/BSP" -I"$core/Drivers" \
  -I"$core/Threads/UI/ember" -I"$core/Threads" \
  "$here/host.cpp" "$core/Threads/UI/ember/EmberUI.cpp" "$core/Src/Settings.cpp" -o "$here/out/host"
"$here/out/host" "$here/out"
