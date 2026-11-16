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
triplet="x64-mingw-dynamic"
vcpkg_prefix="$vcpkg_root/installed/$triplet"
mingw_cxx="${MINGW_CXX:-x86_64-w64-mingw32-g++}"

if [[ ! -x "$mingw_cxx" ]] && ! command -v "$mingw_cxx" >/dev/null 2>&1; then
    echo "Missing MinGW compiler '$mingw_cxx'; install mingw-w64 or set MINGW_CXX." >&2
    exit 1
fi
mingw_cxx="$(command -v "$mingw_cxx")"
mingw_target="$("$mingw_cxx" -dumpmachine)"
mingw_runtime_dir="${MINGW_RUNTIME_DIR:-/usr/$mingw_target/bin}"
if [[ ! -f "$build_dir/retro-roulette.exe" ]]; then
    echo "No Windows executable found at $build_dir/retro-roulette.exe; run the cross-build first." >&2
    exit 1
fi
if [[ ! -d "$vcpkg_prefix/bin" ]]; then
    echo "vcpkg target packages not found under $vcpkg_prefix; run scripts/build-windows-mingw.sh first." >&2
    exit 1
fi

platform_plugin="$(find "$vcpkg_prefix" -type f -iname qwindows.dll -print -quit)"
if [[ -z "$platform_plugin" ]]; then
    echo "Could not find Qt's qwindows.dll platform plugin under $vcpkg_prefix." >&2
    exit 1
fi
plugin_root="$(dirname "$(dirname "$platform_plugin")")"
if [[ ! -d "$plugin_root/multimedia" ]]; then
    echo "Qt Multimedia plugins were not found at $plugin_root/multimedia." >&2
    exit 1
fi

staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT
package="$staging/RetroRoulette"
mkdir -p "$package/bin"
cmake --install "$build_dir" --prefix "$package"

# Include Qt and vcpkg runtime DLLs. The package path is isolated beside the EXE.
find "$vcpkg_prefix/bin" -maxdepth 1 -type f -iname '*.dll' -exec cp -f '{}' "$package/bin/" \;
# Qt plugins are not ordinary DLL dependencies, so deploy the plugin tree explicitly.
mkdir -p "$package/bin/plugins"
cp -a "$plugin_root/." "$package/bin/plugins/"
cat > "$package/bin/qt.conf" <<'EOF'
[Paths]
Prefix=.
Plugins=plugins
EOF

# Qt DLLs are built with MinGW and need its runtime libraries on Windows.
for runtime_dll in libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll; do
    runtime_path="$("$mingw_cxx" -print-file-name="$runtime_dll")"
    if [[ "$runtime_path" == "$runtime_dll" || ! -f "$runtime_path" ]]; then
        runtime_path="$mingw_runtime_dir/$runtime_dll"
    fi
    if [[ ! -f "$runtime_path" && -f "$vcpkg_prefix/bin/$runtime_dll" ]]; then
        runtime_path="$vcpkg_prefix/bin/$runtime_dll"
    fi
    if [[ ! -f "$runtime_path" ]]; then
        echo "Could not locate MinGW runtime $runtime_dll; checked compiler lookup, $mingw_runtime_dir, and $vcpkg_prefix/bin." >&2
        echo "Set MINGW_RUNTIME_DIR to the directory containing the MinGW runtime DLLs." >&2
        exit 1
    fi
    cp -f "$runtime_path" "$package/bin/"
done

# Put the launcher and its runtime dependencies at the archive root for easy launch.
cp -a "$package/bin/." "$package/"
rm -rf "$package/bin"

cp -f "$repo_root/README.md" "$package/README.md"
cp -f "$repo_root/docs/WINDOWS_GUIDE.md" "$package/WINDOWS_GUIDE.md"

if find "$package" -type f -iname '*.nes' -print -quit | grep -q .; then
    echo "Refusing to package: a .nes ROM file was found in the release folder." >&2
    exit 1
fi

command -v zip >/dev/null 2>&1 || { echo "Missing zip; install the Linux zip package." >&2; exit 1; }
mkdir -p "$(dirname "$output_zip")"
rm -f "$output_zip"
(cd "$staging" && zip -qr "$output_zip" RetroRoulette)
echo "Portable Windows release package: $output_zip"
