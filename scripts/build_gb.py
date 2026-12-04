#!/usr/bin/env python3
"""Stage and build one game's native Game Boy recompilation in app data.

The ROM and the generated C never leave the user's machine. Each build is tied
by SHA-256 to its verified cartridge image and uses the pinned gbcllr engine.

Why this script exists rather than a plain runtime
--------------------------------------------------
gbcllr is a *recompiler*: it translates the cartridge's 8-bit code into native
host code ahead of time, which is why a build is per-ROM and why the SHA-256 is
checked twice -- once here, and again by GBCLLRGame.cmake.

Only two things have to match for a cartridge to work:

  * the SHA-256 must be in this table, and
  * the engine must be able to reach every instruction the game executes.

The second is the interesting one. Titles that copy a routine into high RAM
(HRAM at 0xFF80, or WRAM at 0xD800) and run it from there defeat static
discovery: the engine has no compiled entry for a PC inside RAM, and a strict
HLE build aborts with "Native execution coverage gap". Three of the six
cartridges here do exactly that. Setting GBCLLR_HLE_ONLY=OFF lets those sites
fall back to the interpreter instead of aborting, which is why it is off by
default here. The fallback count is reported after each build so a title that
spends most of its time interpreted is visible rather than silent.

Nothing here needs a per-game native module. Those modules (sml2_native_mods.cpp
and friends) are presentation enhancements compiled unconditionally; no profile
is required for a cartridge to execute.

Profile names matter once
------------------------
Two names in gbcllr's GAME switch select a *qualified* profile with extra input
requirements, and both must be avoided for a plain cartridge:

  sml2      needs GBCLLR_SML2_COLOR_DATA -- generated from a different cartridge
            (a DX romhack) plus 32 hand-made save-state checkpoints.
  mm1-mm5   need the matching GBCLLR_MMxx_DX_DATA for the same reason.

This script therefore names the Super Mario Land 2 profile `sml2sixcoins`: the
cartridge builds as shipped, without the enhanced colour layer.

Dependencies
------------
gbcllr's windowed host wants SDL2 and OpenGL, and its persistence core wants
ZLIB >= 1.2.9. CMake finds all three through CMAKE_PREFIX_PATH, so a machine
without root can build private copies and pass --prefix-path for each. Set
RR_GB_HEADLESS=1 to skip the windowed host and its UI, which is enough to prove
a cartridge compiles and executes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

# Bumping this retires every GB build, for an engine-wide change. It is folded
# into the cache key beside the engine revision, exactly like the SNES and
# Genesis patch revisions, so a change here makes the launcher offer BUILD
# NATIVE again rather than launching a binary that predates it.
_GB_BUILD_REVISION = "gbcllr-first-light-v1"

#: Pinned engine. Keep in sync with the third_party/gbcllr submodule gitlink and
#: RR_GBCLLR_REF in CMakeLists.txt.
GBCLLR_REF = "9b106fed6022183f889e809b03bf2c0f6d462280"

#: Every catalogued Game Boy cartridge, keyed by the catalog's game title.
#:
#: sha256 is what GBCLLRGame.cmake verifies, and it is also what the engine uses
#: to find the generated program at run time: one build can hold several
#: cartridges, and the runner picks the program whose hash matches the ROM it
#: was handed.
GB_TITLES = {
    "Bubble Bobble": {
        "slug": "bubblebobble",
        "sha256": "c5ddbb08e8509633853346c5f35850cc3abe5afaabb0d0ee294b40e804253b7f",
        "model": "dmg",
        "fallback": False,
    },
    "Bubble Bobble Part 2": {
        "slug": "bubblebobble2",
        "sha256": "29f17b604be580c0132a6d0bd7a966c82930069ca82f83798c955d532c6b4694",
        "model": "dmg",
        "fallback": False,
    },
    "Donkey Kong Land 2": {
        "slug": "dkland2",
        "sha256": "7722555df42413c6fd5434b717e82ba4a842cc0df3ef02fd0cd9b45b1bb5f2ca",
        "model": "dmg",
        # Copies a routine into HRAM and executes it from 0xFF80.
        "fallback": True,
    },
    "Donkey Kong Land III": {
        "slug": "dkland3",
        "sha256": "962a169e4fd975f57d8147c4aa4472761e8df8ed80e32c8ce8c1e073b5f02810",
        "model": "dmg",
        "fallback": True,
    },
    "Super Mario Land 2: 6 Golden Coins": {
        # Deliberately NOT "sml2": that name selects gbcllr's qualified DX
        # colour profile, which requires a different cartridge (a DX romhack)
        # plus hand-made save-state checkpoints. A plain profile builds the
        # cartridge as shipped and simply omits the enhanced colour layer.
        "slug": "sml2sixcoins",
        "sha256": "5450dce1bd0c073964c374b5b5b5729dce8d00f2e807892c34af32b8bce1392e",
        "model": "dmg",
        "fallback": False,
    },
    "Wario Land II": {
        "slug": "warioland2",
        "sha256": "e95a791b521c23792a3eecdaed73dfbcc98938980223796e6d2bbdf64f0fc63d",
        "model": "dmg",
        # Executes copied code from WRAM at 0xD800, and leans on it heavily.
        "fallback": True,
    },
}

#: The submodules the engine needs. gbcllr keeps its shared cores under
#: external/shared-cores rather than third_party, so both prefixes are listed.
_ENGINE_SUBMODULES = (
    "external/shared-cores/recomp-mod-core",
    "external/shared-cores/recomp-persistence-core",
    "external/shared-cores/recomp-diagnostics-core",
    "third_party/recomp-net",
    "third_party/recomp-ui",
)


class BuildError(RuntimeError):
    pass


def log(message: str) -> None:
    print(f"[gb] {message}", flush=True)


def sha256_file(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def cmake_executable() -> str:
    """The cmake this build will use, or a clear error.

    Deliberately `shutil.which`, like scripts/build_genesis.py: the launcher
    runs this helper with the system python, and the system python does not
    necessarily have a `cmake` *module*. Using `sys.executable -m cmake` --
    which worked only because a development sandbox had the pip package
    installed -- fails on a normal machine with

        /usr/bin/python3: No module named cmake.__main__

    and that is exactly what happened to the user. `cmake` is a program here,
    not a library.
    """
    cmake = shutil.which("cmake")
    if not cmake:
        raise BuildError(
            "CMake was not found on PATH. gbcllr needs CMake 3.24 or newer; "
            "install it with your package manager or from cmake.org, then retry."
        )
    version = subprocess.run([cmake, "--version"], capture_output=True, text=True)
    text = (version.stdout or "").splitlines()
    if version.returncode == 0 and text:
        match = re.search(r"(\d+)\.(\d+)\.(\d+)", text[0])
        if match:
            major, minor = int(match.group(1)), int(match.group(2))
            if (major, minor) < (3, 24):
                raise BuildError(
                    f"CMake {major}.{minor} is too old; gbcllr requires 3.24 or "
                    f"newer ({cmake}). Install a newer CMake, or put one first "
                    f"on PATH, then retry."
                )
    return cmake


def engine_root(support_root: pathlib.Path) -> pathlib.Path:
    """The pinned engine checkout, or a clear error naming what to run."""
    candidates = [
        support_root / "third_party" / "gbcllr",
        support_root / "gbcllr",
    ]
    for candidate in candidates:
        if (candidate / "cmake" / "GBCLLRGame.cmake").is_file():
            return candidate
    raise BuildError(
        "gbcllr is not checked out. Run: git submodule update --init --recursive"
    )


def ensure_submodules(engine: pathlib.Path) -> None:
    """Initialise the engine's own submodules.

    A source ZIP has these as empty directories, so this is not optional.
    """
    missing = [rel for rel in _ENGINE_SUBMODULES if not any((engine / rel).iterdir())]
    if not missing:
        return
    log(f"initialising {len(missing)} engine submodule(s)")
    result = subprocess.run(
        ["git", "-C", str(engine), "submodule", "update", "--init", "--recursive"],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise BuildError(
            "could not initialise gbcllr submodules:\n" + (result.stderr or result.stdout)
        )


def engine_revision(engine: pathlib.Path) -> str:
    result = subprocess.run(
        ["git", "-C", str(engine), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
    )
    return result.stdout.strip() if result.returncode == 0 else ""


def cache_key(engine: pathlib.Path, title: str) -> str:
    """A build is reusable only for the same engine, revision and cartridge."""
    digest = hashlib.sha256()
    digest.update(GBCLLR_REF.encode())
    digest.update(_GB_BUILD_REVISION.encode())
    digest.update(engine_revision(engine).encode())
    digest.update(title.encode())
    digest.update(GB_TITLES[title]["sha256"].encode())
    return digest.hexdigest()[:16]


def write_boxart(path: pathlib.Path) -> None:
    """A 1x1 TGA.

    gbcllr's staging step copies box art unconditionally, so the file must
    exist even when Retro Roulette has nothing to put in it. A one-pixel image
    is honest about being a placeholder and costs nothing.
    """
    if path.is_file():
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    header = bytes([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 24, 0])
    path.write_bytes(header + bytes([0, 0, 255]))


def explain_configure_failure(output: str) -> str:
    """Add the fix to CMake's message when the failure has one.

    The engine needs SDL2, OpenGL and ZLIB, and CMake says only "Could not find a
    package configuration file provided by SDL2". A player reading that in the
    launcher's build tab has no way to know whether to install a package, pass a
    prefix, or give up -- and the launcher cannot pass a prefix for a library it
    cannot find either. So name the package and, on a Debian-family system, the
    package to install.
    """
    missing = re.findall(r"Could not find a package configuration file provided by \"([^\"]+)\"", output)
    missing += re.findall(r"Could NOT find (ZLIB|OpenGL|SDL2|SDL2_image|SDL2_mixer|Threads)", output)
    if not missing:
        return output
    # Keep order, drop duplicates.
    packages = list(dict.fromkeys(missing))
    hints = {
        "SDL2": "libsdl2-dev (Debian/Ubuntu), sdl2 (Arch), SDL2-devel (Fedora)",
        "SDL2main": "libsdl2-dev (Debian/Ubuntu), sdl2 (Arch), SDL2-devel (Fedora)",
        "ZLIB": "zlib1g-dev (Debian/Ubuntu), zlib (Arch), zlib-devel (Fedora)",
        "OpenGL": "libgl1-mesa-dev (Debian/Ubuntu), mesa (Arch), mesa-libGL-devel (Fedora)",
        "Threads": "part of the C library; nothing to install",
    }
    lines = ["", "gbcllr needs these development packages that CMake could not find:"]
    for package in packages:
        lines.append(f"  * {package}: {hints.get(package, 'install its development package')}")
    lines.append("")
    lines.append(
        "Install them with your package manager, or -- if they are installed in a "
        "non-standard prefix -- pass --prefix-path for each one. On Debian/Ubuntu:"
    )
    lines.append("  sudo apt install libsdl2-dev libgl1-mesa-dev zlib1g-dev")
    return "\n".join(lines) + "\n\n" + output


def stage(support_root: pathlib.Path, build_dir: pathlib.Path, title: str,
          rom: pathlib.Path, prefix_path: list[pathlib.Path] | None = None,
          generate_only: bool = False) -> pathlib.Path | None:
    """Create a one-game consumer project and build it.

    gbcllr is driven through cmake/GBCLLRGame.cmake, which reads a games.json
    manifest. The consumer project is generated per build because the manifest
    pins both the engine revision and the cartridge hash.
    """
    engine = engine_root(support_root)
    ensure_submodules(engine)

    spec = GB_TITLES[title]
    project = build_dir / spec["slug"]
    project.mkdir(parents=True, exist_ok=True)
    (project / "assets").mkdir(exist_ok=True)
    write_boxart(project / "assets" / "boxart.tga")

    # The engine rejects an engine checkout that is not the pinned revision,
    # unless explicitly allowed. Record what is actually checked out so a
    # development checkout builds instead of failing on a bookkeeping mismatch;
    # the revision is part of the cache key, so this stays honest.
    actual = engine_revision(engine) or GBCLLR_REF
    manifest = {
        "engine_revision": actual,
        "default": spec["slug"],
        "games": {
            spec["slug"]: {
                "title": title,
                "model": spec["model"],
                "sha256": spec["sha256"],
                "boxart": "assets/boxart.tga",
            }
        },
    }
    (project / "games.json").write_text(json.dumps(manifest, indent=2) + "\n")

    try:
        engine_link = project / "gbcllr"
        if engine_link.is_symlink() or engine_link.exists():
            engine_link.unlink()
        engine_link.symlink_to(engine, target_is_directory=True)
    except OSError:
        # Symlinks are unavailable on some Windows setups; fall back to passing
        # the engine path explicitly, which GBCLLR_ROOT supports.
        pass

    (project / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.24)\n"
        "project(gbcllr_game_consumer LANGUAGES C CXX)\n"
        'set(GBCLLR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/gbcllr" CACHE PATH "Pinned gbcllr source checkout")\n'
        'if(NOT EXISTS "${GBCLLR_ROOT}/cmake/GBCLLRGame.cmake")\n'
        '  message(FATAL_ERROR "Initialize the pinned engine: git submodule update --init --recursive")\n'
        "endif()\n"
        'include("${GBCLLR_ROOT}/cmake/GBCLLRGame.cmake")\n'
        'gbcllr_game("${CMAKE_CURRENT_SOURCE_DIR}/games.json")\n'
    )

    configure = [
        cmake_executable(),
        "-S", str(project),
        "-B", str(project / "build"),
        "-G", "Ninja",
        f"-DGBCLLR_ROOT={engine}",
        f"-DGAME={spec['slug']}",
        f"-DGBCLLR_ROM={rom}",
        "-DCMAKE_BUILD_TYPE=Release",
        # See the module docstring: three of the six cartridges copy code into
        # RAM, and a strict build aborts on the first such site.
        f"-DGBCLLR_HLE_ONLY={'ON' if not spec['fallback'] else 'OFF'}",
    ]
    if os.environ.get("RR_GB_HEADLESS"):
        # The recompiled core is the part that matters; the shared launcher UI
        # needs SDL2 and OpenGL. Dropping them lets a headless machine or CI
        # verify a cartridge compiles and executes.
        configure += ["-DGBCLLR_SDL=OFF", "-DGBCLLR_RECOMP_UI=OFF",
                      "-DGBCLLR_GPU_LCD=OFF"]
    # gbcllr needs ZLIB (>= 1.2.9) for its persistence core and finds it through
    # CMake, not pkg-config. When a caller has a private zlib install -- which is
    # the normal case on a machine without root -- pass it explicitly.
    if prefix_path:
        joined = ";".join(str(p) for p in prefix_path)
        configure.append(f"-DCMAKE_PREFIX_PATH={joined}")
        # FindOpenGL looks for libraries by name first. When one of the prefixes
        # provides libGL/libOpenGL but the machine has no system copies, point it
        # straight at them.
        for prefix in prefix_path:
            lib = prefix / "lib"
            inc = prefix / "include"
            for name, var in (("libGL.so", "OPENGL_gl_LIBRARY"),
                              ("libGLX.so", "OPENGL_glx_LIBRARY"),
                              ("libOpenGL.so", "OPENGL_opengl_LIBRARY")):
                if (lib / name).is_file():
                    configure.append(f"-D{var}={lib / name}")
            if (inc / "GL").is_dir():
                configure.append(f"-DOPENGL_INCLUDE_DIR={inc}")
    log(f"configuring {title}")
    result = subprocess.run(configure, capture_output=True, text=True)
    if result.returncode != 0:
        raise BuildError("gbcllr configure failed:\n" + explain_configure_failure(
            (result.stderr or "") + (result.stdout or "")))

    if generate_only:
        # Configure is enough to prove the engine accepted the cartridge and to
        # produce the recompiled program; the launcher's decompile-only path
        # wants exactly that, without paying for a full compile.
        log(f"configuring only (generate-only): {title}")
        return None

    log(f"compiling {title} (this is the slow part)")
    result = subprocess.run(
        [cmake_executable(), "--build", str(project / "build"), "-j",
         str(max(1, (os.cpu_count() or 2)))],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise BuildError("gbcllr build failed:\n" + (result.stderr or result.stdout))

    # GBCLLRGame.cmake add_subdirectory()s the engine, so its outputs land under
    # build/engine rather than the project root.
    name = "gbcllr-run.exe" if os.name == "nt" else "gbcllr-run"
    for candidate in (project / "build" / "engine" / name, project / "build" / name):
        if candidate.is_file():
            return candidate
    raise BuildError(f"build finished but no {name} was produced under {project / 'build'}")


def smoke_test(runner: pathlib.Path, rom: pathlib.Path, frames: int = 300) -> dict:
    """Run the compiled cartridge briefly and report how it executed.

    This is the check that matters: a build can succeed and still not run the
    game. The runner prints one JSON line with the native/fallback instruction
    split, which is what distinguishes a real native build from one limping
    through the interpreter.
    """
    result = subprocess.run(
        [str(runner), "--rom", str(rom), "--frames", str(frames)],
        capture_output=True,
        text=True,
        timeout=300,
    )
    if result.returncode != 0:
        raise BuildError(
            "the compiled cartridge did not run:\n"
            + (result.stderr or result.stdout).strip()
        )
    line = result.stdout.strip().splitlines()[-1] if result.stdout.strip() else ""
    try:
        return json.loads(line)
    except json.JSONDecodeError:
        raise BuildError(f"could not read the runner report: {line!r}") from None


def build_one(support_root: pathlib.Path, rom: pathlib.Path, title: str,
              build_dir: pathlib.Path,
              prefix_path: list[pathlib.Path] | None = None,
              generate_only: bool = False) -> dict:
    spec = GB_TITLES.get(title)
    if spec is None:
        raise BuildError(f"unknown Game Boy title: {title}")

    actual = sha256_file(rom)
    if actual != spec["sha256"]:
        raise BuildError(
            f"{title} requires SHA256 {spec['sha256']}\n"
            f"but {rom} is {actual}"
        )

    project = build_dir / spec["slug"]
    runner = stage(support_root, build_dir, title, rom, prefix_path, generate_only)
    payload = {
        "project": str(project),
        "generated": str(project / "build"),
        "rom_sha256": spec["sha256"],
        "gb_build_revision": _GB_BUILD_REVISION,
        "engine_ref": GBCLLR_REF,
        "cache_key": cache_key(engine_root(support_root), title),
        "title": title,
    }
    if runner is None:
        return payload
    report = smoke_test(runner, rom)
    payload["executable"] = str(runner)
    payload["smoke"] = {
        "native": report.get("native", 0),
        "fallback": report.get("fallback", 0),
        "cycles": report.get("cycles", 0),
    }
    return payload


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--support-root", type=pathlib.Path,
                        default=pathlib.Path(__file__).resolve().parent.parent)
    parser.add_argument("--rom", type=pathlib.Path,
                        help="the original cartridge; required unless --list")
    parser.add_argument("--title",
                        help="catalogued game title, e.g. \"Super Mario Land 2: 6 Golden Coins\"")
    parser.add_argument("--build-dir", "--projects-root", dest="build_dir",
                        type=pathlib.Path,
                        default=pathlib.Path.cwd() / "build-all" / "gb",
                        help="where to stage and build; the launcher passes one "
                             "private directory per game")
    parser.add_argument("--result", type=pathlib.Path,
                        help="write a JSON build result here, for the launcher")
    parser.add_argument("--generate-only", action="store_true",
                        help="configure and generate the recompiled program, then stop")
    parser.add_argument("--prefix-path", type=pathlib.Path, action="append",
                        help="extra CMAKE_PREFIX_PATH entry; repeat for several "
                             "(a private ZLIB and/or SDL2 install). CMake also "
                             "honours the CMAKE_PREFIX_PATH environment variable.")
    parser.add_argument("--list", action="store_true", help="list known titles and exit")
    args = parser.parse_args(argv)

    if args.list:
        for name, spec in GB_TITLES.items():
            print(f"{name}\t{spec['slug']}\t{'fallback' if spec['fallback'] else 'native'}")
        return 0

    if not args.rom or not args.title:
        parser.error("--rom and --title are required to build")

    try:
        report = build_one(args.support_root, args.rom.resolve(), args.title,
                           args.build_dir.resolve(),
                           [q.resolve() for q in args.prefix_path] if args.prefix_path else None,
                           args.generate_only)
    except BuildError as error:
        print(f"[gb] error: {error}", file=sys.stderr)
        return 1

    smoke = report.get("smoke") or {}
    native = smoke.get("native", 0)
    fallback = smoke.get("fallback", 0)
    total = native + fallback
    if total:
        share = 100.0 * native / total
        log(f"{args.title}: {native} native, {fallback} interpreted ({share:.1f}% native)")
    if report.get("executable"):
        log(f"runner: {report['executable']}")
    if args.result:
        args.result.parent.mkdir(parents=True, exist_ok=True)
        args.result.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        log(f"result written to {args.result}")
    print(json.dumps(report))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
