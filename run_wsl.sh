#!/usr/bin/env bash
# Builds (when needed) and starts the app inside WSL or on Linux. Options go to the app: ./run_wsl.sh --mock=amd
# MB_BUILD_DIR chooses the build folder, MB_REBUILD=1 configures it again.
set -e
project="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build="${MB_BUILD_DIR:-$HOME/mb_build}"
if [ "$MB_REBUILD" = 1 ] || [ ! -f "$build/CMakeCache.txt" ]; then
    cmake -S "$project" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
elif ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$project" "$build/CMakeCache.txt"; then
    echo "[HATA] $build başka bir klasördeki projeye ait. MB_BUILD_DIR ile başka bir derleme klasörü seç." >&2
    exit 1
fi
cmake --build "$build" -j --target OSProjectMotherboard
exec "$build/OSProjectMotherboard" "$@"
