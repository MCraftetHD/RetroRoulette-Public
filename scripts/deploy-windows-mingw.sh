#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <build-dir> <vcpkg-root>" >&2
    exit 2
fi
build_dir="$(realpath "$1")"
vcpkg_root="$(realpath "$2")"
triplet="x64-mingw-dynamic"
vcpkg_prefix="$vcpkg_root/installed/$triplet"
mingw_cxx="${MINGW_CXX:-x86_64-w64-mingw32-g++}"

if [[ ! -f "$build_dir/retro-roulette.exe" ]]; then
    echo "No Windows executable found at $build_dir/retro-roulette.exe; build it first." >&2
    exit 1
fi
if [[ ! -d "$vcpkg_prefix/bin" || ! -f "$vcpkg_prefix/bin/Qt6Core.dll" ]]; then
    echo "vcpkg Qt runtime packages not found under $vcpkg_prefix; run scripts/build-windows-mingw.sh first." >&2
    exit 1
fi
if [[ ! -x "$mingw_cxx" ]] && ! command -v "$mingw_cxx" >/dev/null 2>&1; then
    echo "Missing MinGW compiler '$mingw_cxx'; install mingw-w64 or set MINGW_CXX." >&2
    exit 1
fi
mingw_cxx="$(command -v "$mingw_cxx")"
mingw_target="$("$mingw_cxx" -dumpmachine)"
mingw_runtime_dir="${MINGW_RUNTIME_DIR:-/usr/$mingw_target/bin}"

platform_plugin="$vcpkg_prefix/plugins/platforms/qwindows.dll"
if [[ ! -f "$platform_plugin" ]]; then
    platform_plugin="$(find "$vcpkg_prefix" -type f -iname qwindows.dll ! -path '*/debug/*' -print -quit)"
fi
if [[ -z "$platform_plugin" || ! -f "$platform_plugin" ]]; then
    echo "Could not find Qt's qwindows.dll platform plugin under $vcpkg_prefix." >&2
    exit 1
fi
plugin_root="$(dirname "$(dirname "$platform_plugin")")"
if [[ ! -d "$plugin_root/multimedia" ]]; then
    echo "Qt Multimedia plugins were not found at $plugin_root/multimedia." >&2
    exit 1
fi

# CMake app-local deployment is disabled for this cross-build; copy the vcpkg
# runtime DLLs beside the executable so it can also be launched from this tree.
find "$vcpkg_prefix/bin" -maxdepth 1 -type f -iname '*.dll' -exec cp -f '{}' "$build_dir/" \;
rm -rf "$build_dir/plugins"
mkdir -p "$build_dir/plugins"
# Keep only Qt plugin families used by this Widgets launcher. Copying the
# entire vcpkg plugin tree also ships design-time, SQL, QML, and other plugins
# that this application never loads; those add archive size and AV scan work
# at launch. Multimedia is required for user-provided sound previews/playback.
for plugin_family in platforms multimedia imageformats iconengines tls networkinformation; do
    if [[ -d "$plugin_root/$plugin_family" ]]; then
        mkdir -p "$build_dir/plugins/$plugin_family"
        cp -a "$plugin_root/$plugin_family/." "$build_dir/plugins/$plugin_family/"
    fi
done
cat > "$build_dir/qt.conf" <<'EOF'
[Paths]
Prefix=.
Plugins=plugins
EOF

# Qt DLLs built with MinGW also need the compiler runtime libraries on Windows.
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
    cp -f "$runtime_path" "$build_dir/"
done

echo "Deployed Qt and MinGW runtime DLLs/plugins beside $build_dir/retro-roulette.exe"
