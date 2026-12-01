#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <build-dir> <output-zip>" >&2
    exit 2
fi
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="$(realpath "$1")"
output_zip="$(realpath -m "$2")"
if [[ ! -f "$build_dir/retro-roulette" && ! -f "$build_dir/Release/retro-roulette" ]]; then
    echo "No Linux launcher found under $build_dir; run the Linux build first." >&2
    exit 1
fi
command -v cmake >/dev/null 2>&1 || { echo "Missing cmake; install CMake to stage the Linux launcher." >&2; exit 1; }
command -v zip >/dev/null 2>&1 || { echo "Missing zip; install the Linux zip package." >&2; exit 1; }

staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT
package="$staging/RetroRoulette"
mkdir -p "$package"
cmake --install "$build_dir" --config Release --prefix "$package"
cp -f "$repo_root/README.md" "$package/README.md"
cp -f "$repo_root/docs/BUILDING.md" "$package/BUILDING.md"

if find "$package" -type f \( -iname '*.nes' -o -iname '*.sfc' -o -iname '*.smc' -o -iname '*.bin' -o -iname '*.gen' -o -iname '*.smd' \) -print -quit | grep -q . || \
   find "$package" -type f -iname '*.md' -exec grep -lUa $'\x00' {} + | grep -q .; then
    echo "Refusing to package: a ROM file was found in the release folder." >&2
    exit 1
fi
mkdir -p "$(dirname "$output_zip")"
rm -f "$output_zip"
(cd "$staging" && zip -qr "$output_zip" RetroRoulette)
echo "Linux launcher ZIP: $output_zip"
echo "Note: the archive includes Retro Roulette support sources, but uses Qt runtime libraries from the host Linux distribution."
