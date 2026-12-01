#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "Usage: $0 <build-dir> <vcpkg-root> <output-zip>" >&2
    exit 2
fi
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="$(realpath "$1")"
vcpkg_root="$(realpath "$2")"
output_zip="$(realpath -m "$3")"
if [[ ! -f "$build_dir/retro-roulette.exe" ]]; then
    echo "No Windows executable found at $build_dir/retro-roulette.exe; run the cross-build first." >&2
    exit 1
fi

staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT
package="$staging/RetroRoulette"
mkdir -p "$package/bin"
cmake --install "$build_dir" --prefix "$package"

"$repo_root/scripts/deploy-windows-mingw.sh" "$package/bin" "$vcpkg_root"

# Put the launcher and its runtime dependencies at the archive root for easy launch.
cp -a "$package/bin/." "$package/"
rm -rf "$package/bin"

cp -f "$repo_root/README.md" "$package/README.md"
cp -f "$repo_root/docs/WINDOWS_GUIDE.md" "$package/WINDOWS_GUIDE.md"

if find "$package" -type f \( -iname '*.nes' -o -iname '*.sfc' -o -iname '*.smc' -o -iname '*.bin' -o -iname '*.gen' -o -iname '*.smd' \) -print -quit | grep -q . || \
   find "$package" -type f -iname '*.md' -exec grep -lUa $'\x00' {} + | grep -q .; then
    echo "Refusing to package: a ROM file was found in the release folder." >&2
    exit 1
fi

command -v zip >/dev/null 2>&1 || { echo "Missing zip; install the Linux zip package." >&2; exit 1; }
mkdir -p "$(dirname "$output_zip")"
rm -f "$output_zip"
(cd "$staging" && zip -qr "$output_zip" RetroRoulette)
echo "Portable Windows release package: $output_zip"
