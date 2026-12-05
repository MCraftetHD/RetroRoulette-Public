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

Why several cartridges share one tree
-------------------------------------
An engine build is expensive and a cartridge is not. A fresh tree of the pinned
engine takes about a minute and a half; the recompiled program for one more
cartridge costs a few seconds on top. Six cartridges used to pay that minute
and a half six times because every build had its own tree.

So a tree is keyed to the *engine*, not to the game: one directory per engine
revision under --shared-root, holding a games.json for every cartridge built
there so far. The engine compiles them into one runner that dispatches on the
cartridge's SHA-256 (GBCLLR_PROGRAM_COUNT), and the launcher's existing
--rom argument tells that runner which of them to play. Adding a title is an
incremental build; rebuilding the same title is a no-op.

The requested title stays the *primary* cartridge (-DGAME/-DGBCLLR_ROM), never
a spare: only the primary gets the per-game profile variables (SML2's qualified
audio/picture/timer) applied FORCE, and gbcllr's staging step writes the tree's
play.json from it.

Reproducing what a fresh tree does is what the shared one must not lose, so the
primary may move and a cartridge may leave: both are just a reconfigure of the
same tree (seconds, not minutes). --isolated selects the old behaviour -- one
private tree per --projects-root, holding only this title -- for callers that
want a tree whose meaning does not depend on what else was built in it.

BUILD_TESTING=OFF
-----------------
The engine's CMakeLists adds about twenty test executables (each with its
machines, cable and net peers) that a player build never runs. They are 55% of
the build steps and are why a build used to take twice as long. It is off here.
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
import time

import gb_engine_patch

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
    digest.update(gb_engine_patch.EFFECTIVE_PATCH_REVISION.encode())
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


#: State file in a shared tree naming the cartridges it was generated for.
#: Membership is not derivable from the build output alone: the engine keeps a
#: SHA-256 table, not titles, and a title whose file has moved must still be
#: reported rather than silently dropped.
_TREE_STATE = "retro-roulette-games.json"

#: A tree is written by one build at a time. The launcher can run several GB
#: builds at once (up to its own concurrency setting), and two configures of one
#: tree would interleave their generated program.
_TREE_LOCK = "retro-roulette-build.lock"


def _tree_name(engine: pathlib.Path, prefix_path: list[pathlib.Path] | None) -> str:
    """A directory name for one engine checkout in one configuration.

    Everything that changes what the tree contains goes in: the revision, the
    checkout it came from (CMake caches absolute source paths), the helper's own
    revision, and the configuration flags that decide what gets compiled. Two
    builds that share all of these can share the object files; two that do not
    must not, or the second configure would silently reuse the first's cache.
    """
    revision = engine_revision(engine) or "unknown"
    digest = hashlib.sha256()
    digest.update(revision.encode())
    digest.update(str(engine.resolve()).encode())
    digest.update(_GB_BUILD_REVISION.encode())
    digest.update(gb_engine_patch.EFFECTIVE_PATCH_REVISION.encode())
    digest.update(("headless" if os.environ.get("RR_GB_HEADLESS") else "windowed").encode())
    digest.update(sys.platform.encode())
    for prefix in prefix_path or []:
        digest.update(str(prefix).encode())
    # Short: a shared tree is one more level under the launcher's app data, and
    # Windows still has a 260-character path limit unless long paths are opted
    # into.
    return f"engine-{revision[:12]}-{digest.hexdigest()[:12]}"


def _lock_owner_state(lock: pathlib.Path) -> str:
    """Whether the build that took this lock still exists.

    "alive", "dead", or "unknown" when the question cannot be answered:

    * there is no owner file (an older lock, or one taken by hand), or
    * the platform is Windows, where `os.kill(pid, 0)` is not a probe -- any
      signal but a console event makes that call terminate the process it names,
      which is why a Windows Python would need `ctypes` for this -- so the age of
      the lock decides instead.
    """
    if os.name == "nt":
        return "unknown"
    try:
        pid = int((lock / "owner").read_text(encoding="utf-8").strip())
    except (OSError, ValueError):
        return "unknown"
    if pid <= 0:
        return "unknown"
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return "dead"
    except (PermissionError, OSError):
        return "unknown"
    return "alive"


class TreeLock:
    """Serialise builds of one tree, portably.

    A directory creation is atomic on every platform this runs on, including
    Windows, and needs nothing from the standard library that `fcntl` or
    `msvcrt` would make platform-specific.

    A lock left behind by a killed build would otherwise block every later
    build, so it records the process that took it. Where that is cheap and safe
    to ask (POSIX), a lock whose owner is gone is broken at once; a slow build is
    never mistaken for a dead one because its owner is still alive. Where it is
    not -- Windows, whose only kill-free liveness probe would need `ctypes` --
    the age alone decides, and the timeout is generous enough for a build on a
    slow machine.
    """

    def __init__(self, tree: pathlib.Path, stale: int = 3600) -> None:
        self.path = tree / _TREE_LOCK
        self.stale = stale
        self.held = False

    def __enter__(self) -> "TreeLock":
        self.path.parent.mkdir(parents=True, exist_ok=True)
        waited = 0.0
        announced = False
        while True:
            try:
                self.path.mkdir()
                self.held = True
                (self.path / "owner").write_text(str(os.getpid()), encoding="utf-8")
                return self
            except FileExistsError:
                pass
            except OSError as error:
                raise BuildError(
                    f"could not lock the shared Game Boy build tree {self.path}: {error}"
                ) from None
            state = _lock_owner_state(self.path)
            if state == "dead":
                log("removing a build lock whose owner is gone")
                shutil.rmtree(self.path, ignore_errors=True)
                continue
            if state == "unknown":
                # Nothing can say whether that build is still running, so age is
                # the only evidence available.
                try:
                    age = time.time() - self.path.stat().st_mtime
                except OSError:
                    age = 0.0
                if age > self.stale:
                    log("removing a stale build lock left by an interrupted build")
                    shutil.rmtree(self.path, ignore_errors=True)
                    continue
            if not announced:
                log("another Game Boy build is using this tree; waiting for it to finish")
                announced = True
            if waited >= self.stale:
                raise BuildError(
                    f"timed out waiting for another build to release {self.path}"
                )
            time.sleep(0.25)
            waited += 0.25

    def __exit__(self, *_: object) -> None:
        if self.held:
            shutil.rmtree(self.path, ignore_errors=True)
            self.held = False


def prune_superseded_trees(shared_root: pathlib.Path, keep_name: str) -> None:
    """Remove trees built for an engine revision that is no longer pinned.

    One tree is a compiled engine (tens of megabytes), and a tree for another
    pin can never be launched: the launcher retires a build whose engine
    reference moved. Deleting one is best effort and skipped while another
    build holds it, so it can never remove a tree someone is writing.
    """
    if not shared_root.is_dir():
        return
    for entry in shared_root.iterdir():
        if entry.name == keep_name or not entry.name.startswith("engine-"):
            continue
        if not entry.is_dir() or (entry / _TREE_LOCK).exists():
            continue
        log(f"removing the superseded engine tree {entry.name}")
        shutil.rmtree(entry, ignore_errors=True)


def _roms_by_sha256(directory: pathlib.Path) -> dict[str, pathlib.Path]:
    """Every catalogued cartridge sitting in one directory, by hash.

    A Game Boy cartridge is at most a few megabytes, so hashing the handful of
    files beside the requested one costs far less than the compile it saves.
    """
    by_hash = {spec["sha256"]: title for title, spec in GB_TITLES.items()}
    found: dict[str, pathlib.Path] = {}
    if not directory.is_dir():
        return found
    try:
        entries = sorted(directory.iterdir())
    except OSError:
        return found
    for entry in entries:
        if not entry.is_file() or entry.suffix.lower() not in (".gb", ".gbc"):
            continue
        try:
            actual = sha256_file(entry)
        except OSError:
            continue
        if actual in by_hash:
            found.setdefault(actual, entry)
    return found


def _load_tree_state(tree: pathlib.Path) -> dict[str, str]:
    state = tree / _TREE_STATE
    if not state.is_file():
        return {}
    try:
        payload = json.loads(state.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return {}
    cartridges = payload.get("cartridges") if isinstance(payload, dict) else None
    if not isinstance(cartridges, dict):
        return {}
    known = {title: path for title, path in cartridges.items() if title in GB_TITLES}
    return {title: str(path) for title, path in known.items()}


def _save_tree_state(tree: pathlib.Path, cartridges: dict[str, pathlib.Path]) -> None:
    (tree / _TREE_STATE).write_text(
        json.dumps({"cartridges": {title: str(path) for title, path in cartridges.items()}},
                   indent=2) + "\n",
        encoding="utf-8")
    # Said out loud, in the launcher's build tab too: a tree that compiled a
    # different set of cartridges than expected is otherwise indistinguishable
    # from a correct one.
    log(f"tree holds {len(cartridges)} cartridge(s): " + ", ".join(sorted(cartridges)))


def plan_cartridges(tree: pathlib.Path, title: str,
                    rom: pathlib.Path) -> dict[str, pathlib.Path]:
    """Which cartridges this tree should hold, and where each one is.

    The requested title is always present and is always the one CMake builds as
    primary. The rest come from two places: what the tree was generated for
    before, and what else sits in the requested cartridge's folder. Both are
    reduced to catalogued SHA-256 matches, so a renamed ROM is found again and a
    foreign file is never compiled.

    Including the neighbours is the point of sharing a tree: an engine build is
    about a minute and a half whether it compiles one cartridge or six, and each
    extra cartridge is seconds. It also means a title built here keeps working
    when a sibling is added later -- its program is still in the runner.
    """
    cartridges: dict[str, pathlib.Path] = {}
    for known, path in _load_tree_state(tree).items():
        candidate = pathlib.Path(path)
        if known == title:
            continue
        if candidate.is_file() and sha256_file(candidate) == GB_TITLES[known]["sha256"]:
            cartridges[known] = candidate
        else:
            log(f"{known} is no longer at {path}; leaving it out of this tree")
    by_hash = {spec["sha256"]: known for known, spec in GB_TITLES.items()}
    for actual, path in _roms_by_sha256(rom.parent).items():
        known = by_hash[actual]
        if known != title:
            cartridges[known] = path
    cartridges[title] = rom
    # Requested title last: it is the primary, and dict order is the build order
    # for the additional list.
    return {key: cartridges[key] for key in sorted(cartridges)}


def _write_manifest(tree: pathlib.Path, engine: pathlib.Path,
                    cartridges: dict[str, str], title: str) -> None:
    """The games.json the engine reads: engine pin plus every cartridge here.

    CMake verifies the engine revision against this and requires GBCLLR_ROM to
    match the primary entry's SHA-256, so it is the place the tree's contents are
    declared rather than inferred.
    """
    games = {}
    for known, path in cartridges.items():
        spec = GB_TITLES[known]
        # Exactly the keys GBCLLRGame.cmake reads. The cartridge path is not
        # among them: CMake takes it from GBCLLR_ROM / GBCLLR_ADDITIONAL_ROMS so
        # that it can hash it and keep it out of a source file.
        games[spec["slug"]] = {
            "title": known,
            "model": spec["model"],
            "sha256": spec["sha256"],
            "boxart": "assets/boxart.tga",
        }
    manifest = {
        # A development checkout builds instead of failing on a bookkeeping
        # mismatch; the revision is part of the tree name, so this stays honest.
        "engine_revision": engine_revision(engine) or GBCLLR_REF,
        "default": GB_TITLES[title]["slug"],
        "games": games,
    }
    (tree / "games.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


def _write_project(tree: pathlib.Path, engine: pathlib.Path) -> None:
    """The four-line consumer project, and how it finds the engine."""
    link = tree / "gbcllr"
    try:
        # Inside the tree, so the relative GBCLLR_ROOT below resolves even when
        # the tree itself is reached through a different path.
        if link.is_symlink() or link.exists():
            link.unlink()
        link.symlink_to(engine, target_is_directory=True)
    except (OSError, NotImplementedError):
        # Symlinks are unavailable on some Windows setups (and need a privilege
        # on others); GBCLLR_ROOT takes the path directly, so say it explicitly.
        pass
    (tree / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.24)\n"
        "project(gbcllr_game_consumer LANGUAGES C CXX)\n"
        'set(GBCLLR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/gbcllr" CACHE PATH "Pinned gbcllr source checkout")\n'
        'if(NOT EXISTS "${GBCLLR_ROOT}/cmake/GBCLLRGame.cmake")\n'
        '  message(FATAL_ERROR "Initialize the pinned engine: git submodule update --init --recursive")\n'
        "endif()\n"
        'include("${GBCLLR_ROOT}/cmake/GBCLLRGame.cmake")\n'
        'gbcllr_game("${CMAKE_CURRENT_SOURCE_DIR}/games.json")\n',
        encoding="utf-8")


def _configure_arguments(tree: pathlib.Path, engine: pathlib.Path,
                         cartridges: dict[str, pathlib.Path], title: str,
                         prefix_path: list[pathlib.Path] | None) -> list[str]:
    spec = GB_TITLES[title]
    primary = cartridges[title]
    additional = [path for known, path in cartridges.items() if known != title]
    arguments = [
        cmake_executable(),
        "-S", str(tree),
        "-B", str(tree / "build"),
        "-G", "Ninja",
        # Absolute, and passed rather than left to the symlink below: creating a
        # symlink needs a privilege on Windows, so the path is the reliable way
        # for CMake to find the engine.
        f"-DGBCLLR_ROOT={engine.resolve()}",
        f"-DGAME={spec['slug']}",
        # Absolute: the configure can be re-run from anywhere, and CMake keeps
        # whatever form it was given in its cache.
        f"-DGBCLLR_ROM={primary.resolve()}",
        # Plain semicolon-separated paths, unquoted: the engine's own list() of
        # this variable is what splits it.
        f"-DGBCLLR_ADDITIONAL_ROMS={';'.join(str(path.resolve()) for path in additional)}",
        "-DCMAKE_BUILD_TYPE=Release",
        # Three of the six cartridges copy code into RAM. A strict build aborts
        # on the first such site, so it is off for every cartridge here rather
        # than per title: the count is what the smoke run reports, and the
        # instruction split is identical either way.
        "-DGBCLLR_HLE_ONLY=OFF",
        # The engine's own test executables are most of the build and none of
        # the game. See the module docstring.
        "-DBUILD_TESTING=OFF",
    ]
    if os.environ.get("RR_GB_HEADLESS"):
        # The recompiled core is the part that matters; the shared launcher UI
        # needs SDL2 and OpenGL. Dropping them lets a headless machine or CI
        # verify a cartridge compiles and executes.
        arguments += ["-DGBCLLR_SDL=OFF", "-DGBCLLR_RECOMP_UI=OFF",
                      "-DGBCLLR_GPU_LCD=OFF"]
    # gbcllr needs ZLIB (>= 1.2.9) for its persistence core and finds it through
    # CMake, not pkg-config. When a caller has a private zlib install -- which is
    # the normal case on a machine without root -- pass it explicitly.
    if prefix_path:
        joined = ";".join(str(p) for p in prefix_path)
        arguments.append(f"-DCMAKE_PREFIX_PATH={joined}")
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
                    arguments.append(f"-D{var}={lib / name}")
            if (inc / "GL").is_dir():
                arguments.append(f"-DOPENGL_INCLUDE_DIR={inc}")
    return arguments


def _runner_name() -> str:
    return "gbcllr-run.exe" if os.name == "nt" else "gbcllr-run"


def _find_runner(tree: pathlib.Path) -> pathlib.Path | None:
    # GBCLLRGame.cmake add_subdirectory()s the engine, so its outputs land under
    # build/engine rather than the project root.
    name = _runner_name()
    for candidate in (tree / "build" / "engine" / name, tree / "build" / name):
        if candidate.is_file():
            return candidate
    return None


def _build_command(tree: pathlib.Path) -> list[str]:
    command = [cmake_executable(), "--build", str(tree / "build"),
               "-j", str(max(1, (os.cpu_count() or 2)))]
    # `cmake --build` needs --config for the multi-config generators (Visual
    # Studio and Xcode). Ninja and Makefiles ignore it, so it is always safe.
    command += ["--config", "Release"]
    return command


def stage(support_root: pathlib.Path, projects_root: pathlib.Path, title: str,
          rom: pathlib.Path, prefix_path: list[pathlib.Path] | None = None,
          generate_only: bool = False, shared_root: pathlib.Path | None = None,
          isolated: bool = False) -> tuple[pathlib.Path | None, pathlib.Path]:
    """Generate (and unless generate-only, compile) a cartridge.

    Returns the runner if one was produced, and the tree the build wrote -- which
    is what a caller points at after a generate-only run.
    """
    engine = engine_root(support_root)
    ensure_submodules(engine)

    # The engine the launcher needs carries two changes that are not upstream: a
    # cheat register with a live code list, and a keyboard-and-pad input source.
    # Applied before anything reads the checkout, because every identity below --
    # the tree name and the launcher's engine reference -- is derived from it.
    written = gb_engine_patch.apply(engine)
    if written:
        log("patched the engine: " + ", ".join(written))

    spec = GB_TITLES[title]

    if isolated:
        # One private tree per requested title, holding only that title: what
        # this helper did before trees were shared.
        tree = projects_root / spec["slug"]
    else:
        if shared_root is None:
            shared_root = projects_root.parent / "gb-engine-cache"
        tree = shared_root / _tree_name(engine, prefix_path)

    with TreeLock(tree):
        if not isolated and shared_root is not None:
            prune_superseded_trees(shared_root, tree.name)
        cartridges = plan_cartridges(tree, title, rom) if not isolated else {title: rom}
        tree.mkdir(parents=True, exist_ok=True)
        (tree / "assets").mkdir(exist_ok=True)
        write_boxart(tree / "assets" / "boxart.tga")
        _write_manifest(tree, engine, cartridges, title)
        _write_project(tree, engine)

        log(f"configuring {title}")
        result = subprocess.run(
            _configure_arguments(tree, engine, cartridges, title, prefix_path),
            capture_output=True, text=True,
        )
        if result.returncode != 0:
            raise BuildError("gbcllr configure failed:\n" + explain_configure_failure(
                (result.stderr or "") + (result.stdout or "")))
        if not isolated:
            # Recorded as soon as the tree has accepted them, so a generate-only
            # run still leaves the next build knowing what is here.
            _save_tree_state(tree, cartridges)

        if generate_only:
            # Configure is enough to prove the engine accepted the cartridge and
            # to produce the recompiled program; the launcher's decompile-only
            # path wants exactly that, without paying for a full compile.
            log(f"configuring only (generate-only): {title}")
            return None, tree

        log(f"compiling {title} (this is the slow part)")
        result = subprocess.run(_build_command(tree), capture_output=True, text=True)
        if result.returncode != 0:
            raise BuildError("gbcllr build failed:\n" + (result.stderr or result.stdout))

        runner = _find_runner(tree)
        if runner is None:
            raise BuildError(
                f"build finished but no {_runner_name()} was produced under {tree / 'build'}")
        if len(cartridges) > 1:
            log(f"{len(cartridges)} cartridge(s) share this tree; adding another is incremental")
        return runner, tree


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
              generate_only: bool = False,
              shared_root: pathlib.Path | None = None,
              isolated: bool = False) -> dict:
    spec = GB_TITLES.get(title)
    if spec is None:
        raise BuildError(f"unknown Game Boy title: {title}")

    actual = sha256_file(rom)
    if actual != spec["sha256"]:
        raise BuildError(
            f"{title} requires SHA256 {spec['sha256']}\n"
            f"but {rom} is {actual}"
        )

    engine = engine_root(support_root)
    runner, tree = stage(support_root, build_dir, title, rom, prefix_path,
                         generate_only, shared_root, isolated)
    payload = {
        "project": str(tree),
        "generated": str(tree / "build"),
        "rom_sha256": spec["sha256"],
        "gb_build_revision": _GB_BUILD_REVISION,
        "engine_ref": GBCLLR_REF,
        "cache_key": cache_key(engine, title),
        "title": title,
        "build_tree": str(tree),
        "shared_tree": not isolated,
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
    parser.add_argument("--shared-root", type=pathlib.Path, default=None,
                        help="where trees shared between cartridges live (default: "
                             "beside --projects-root, so every cartridge of one "
                             "engine revision reuses one compile)")
    parser.add_argument("--isolated", action="store_true",
                        help="give this cartridge a private tree under "
                             "--projects-root instead of the shared one; a tree "
                             "then holds only the requested title")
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
                           args.generate_only,
                           args.shared_root.resolve() if args.shared_root else None,
                           args.isolated)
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
