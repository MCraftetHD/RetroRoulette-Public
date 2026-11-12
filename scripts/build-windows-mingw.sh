#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${VCPKG_ROOT:?Set VCPKG_ROOT to your vcpkg checkout (for example, $HOME/vcpkg)}"
VCPKG_ROOT="$(cd "$VCPKG_ROOT" && pwd)"
build_dir="${1:-$repo_root/build-win64}"
triplet="x64-mingw-dynamic"

if [[ ! -x "$VCPKG_ROOT/vcpkg" ]]; then
    echo "vcpkg executable not found at $VCPKG_ROOT/vcpkg; bootstrap vcpkg first." >&2
    exit 1
fi
if ! command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
    echo "Missing x86_64-w64-mingw32-g++; install the Linux mingw-w64 toolchain." >&2
    exit 1
fi

"$VCPKG_ROOT/vcpkg" install 'qtbase[widgets,network]' qtmultimedia \
    --triplet "$triplet" \
    --host-triplet x64-linux \
    --overlay-triplets "$VCPKG_ROOT/triplets/community"

cmake -S "$repo_root" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_TARGET_TRIPLET="$triplet" \
    -DVCPKG_HOST_TRIPLET=x64-linux \
    -DVCPKG_OVERLAY_TRIPLETS="$VCPKG_ROOT/triplets/community" \
    -DVCPKG_APPLOCAL_DEPS=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF

cmake --build "$build_dir" --parallel "${JOBS:-$(nproc)}"
echo "Windows x64 executable: $build_dir/retro-roulette.exe"
