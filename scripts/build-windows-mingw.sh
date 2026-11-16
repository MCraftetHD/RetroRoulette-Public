#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

fail() { echo "error: $*" >&2; exit 1; }

VCPKG_ROOT="${VCPKG_ROOT:-$HOME/vcpkg}"
[[ -d "$VCPKG_ROOT" ]] || fail "vcpkg checkout not found at $VCPKG_ROOT; set VCPKG_ROOT to its location."
VCPKG_ROOT="$(cd "$VCPKG_ROOT" && pwd)"
build_dir="${1:-${MINGW_BUILD_DIR:-$repo_root/build-win64}}"
triplet="x64-mingw-dynamic"
host_triplet="x64-linux-dynamic"
mingw_cxx="${MINGW_CXX:-x86_64-w64-mingw32-g++}"

need_command() {
    command -v "$1" >/dev/null 2>&1 || fail "Missing '$1'. Install the Linux build prerequisites listed in README.md."
}

[[ "$(uname -s)" == Linux ]] || fail "This script cross-compiles Windows on a Linux host. On Windows, use scripts/build.py --target native."
[[ -x "$VCPKG_ROOT/vcpkg" ]] || fail "vcpkg executable not found at $VCPKG_ROOT/vcpkg; bootstrap vcpkg first."
[[ -f "$VCPKG_ROOT/scripts/toolchains/mingw.cmake" ]] || fail "vcpkg MinGW toolchain is missing at $VCPKG_ROOT/scripts/toolchains/mingw.cmake. Update or repair the vcpkg checkout."
[[ -f "$VCPKG_ROOT/triplets/community/$triplet.cmake" ]] || fail "vcpkg community triplet $triplet.cmake is missing under $VCPKG_ROOT/triplets/community. Update vcpkg or initialize its community triplets."

need_command cmake
need_command ninja
need_command python3
need_command pkg-config
need_command "$mingw_cxx"
mingw_cxx="$(command -v "$mingw_cxx")"
if ! command -v nasm >/dev/null 2>&1; then
    echo "Missing nasm: Qt Multimedia's FFmpeg dependency requires it for the MinGW build." >&2
    echo "Arch/CachyOS: sudo pacman -S --needed nasm" >&2
    echo "Debian/Ubuntu: sudo apt install nasm" >&2
    echo "Fedora: sudo dnf install nasm" >&2
    echo "openSUSE: sudo zypper install nasm" >&2
    exit 1
fi

# Qt Declarative only adds qmltime when Qt is built with shared libraries.
# Use a dynamic Linux host triplet so the host Qt package contains qmltime as
# well as other host-side tools; x64-linux defaults to static libraries.
# These autotools are host prerequisites, not MinGW ports.
missing_tools=()
for tool in autoconf automake autoreconf libtoolize; do
    command -v "$tool" >/dev/null 2>&1 || missing_tools+=("$tool")
done
if ((${#missing_tools[@]})); then
    echo "Missing host build tools required by vcpkg/Qt: ${missing_tools[*]}" >&2
    echo "Arch/CachyOS: sudo pacman -S --needed autoconf autoconf-archive automake libtool" >&2
    echo "Debian/Ubuntu: sudo apt install autoconf autoconf-archive automake libtool" >&2
    echo "Fedora: sudo dnf install autoconf autoconf-archive automake libtool" >&2
    echo "openSUSE: sudo zypper install autoconf autoconf-archive automake libtool" >&2
    exit 1
fi

# Include the special [core] feature to suppress qtbase's default feature set.
# Its Windows-only windeployqt feature must not be propagated to Linux host
# dependencies; the package script deploys the Windows runtime manually.
"$VCPKG_ROOT/vcpkg" install 'qtbase[core,widgets,network]' qtmultimedia qtwebsockets \
    --triplet "$triplet" \
    --host-triplet "$host_triplet" \
    --overlay-triplets "$VCPKG_ROOT/triplets/community"

cmake -S "$repo_root" -B "$build_dir" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/toolchains/mingw.cmake" \
    -DCMAKE_CXX_COMPILER="$mingw_cxx" \
    -DVCPKG_TARGET_TRIPLET="$triplet" \
    -DVCPKG_HOST_TRIPLET="$host_triplet" \
    -DVCPKG_OVERLAY_TRIPLETS="$VCPKG_ROOT/triplets/community" \
    -DVCPKG_APPLOCAL_DEPS=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF

cmake --build "$build_dir" --parallel "${JOBS:-$(nproc)}"
# Stage support sources/helpers beside the build-tree executable. The launcher
# discovers these under <app-dir>/share/retro-roulette at runtime.
cmake --install "$build_dir" --prefix "$build_dir" --component RuntimeSupport
"$repo_root/scripts/deploy-windows-mingw.sh" "$build_dir" "$VCPKG_ROOT"
echo "Windows x64 executable with Qt runtime and build support: $build_dir/retro-roulette.exe"
