#!/usr/bin/env python3
"""Build Retro Roulette for the host OS and/or cross-build Windows from Linux.

Examples:
  python3 scripts/build.py                         # native build
  python3 scripts/build.py --target all            # Linux + Windows cross-build
  python3 scripts/build.py --target windows        # Windows native on Windows, MinGW cross-build on Linux
  python3 scripts/build.py --target all --install-deps --bootstrap-vcpkg
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from typing import NoReturn

ROOT = Path(__file__).resolve().parent.parent


def fail(message: str) -> NoReturn:
    print(f"error: {message}", file=sys.stderr)
    raise SystemExit(2)


def command_exists(name: str, *, path: str | None = None) -> bool:
    return shutil.which(name, path=path) is not None


def run(command: list[str], *, cwd: Path = ROOT, env: dict[str, str] | None = None) -> None:
    printable = subprocess.list2cmdline(command) if os.name == "nt" else " ".join(command)
    print("+", printable, flush=True)
    try:
        subprocess.run(command, cwd=cwd, env=env, check=True)
    except subprocess.CalledProcessError as error:
        fail(f"command exited with status {error.returncode}: {printable}")


def linux_id() -> tuple[str, set[str]]:
    values: dict[str, str] = {}
    try:
        for line in Path("/etc/os-release").read_text(encoding="utf-8").splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                values[key] = value.strip().strip('"')
    except OSError:
        pass
    family = {values.get("ID", "").lower()}
    family.update(values.get("ID_LIKE", "").lower().split())
    return values.get("ID", "unknown").lower(), family


def package_sets(target: str) -> tuple[str, list[str]] | None:
    distro, family = linux_id()
    cross = target in ("windows", "all")
    native = target in ("linux", "all")
    if "arch" in family or distro in {"cachyos", "manjaro", "endeavouros"}:
        packages = ["base-devel", "cmake", "ninja", "python", "qt6-base", "qt6-multimedia", "qt6-websockets", "sdl2"] if native else []
        if cross:
            packages += ["git", "curl", "zip", "unzip", "pkgconf", "mingw-w64-gcc", "nasm",
                         "autoconf", "autoconf-archive", "automake", "libtool"]
        return "pacman", packages
    if family & {"debian", "ubuntu", "linuxmint", "pop"}:
        packages = ["build-essential", "cmake", "ninja-build", "python3", "qt6-base-dev",
                    "qtmultimedia6-dev", "libqt6websockets6-dev", "libsdl2-dev"] if native else []
        if cross:
            packages += ["git", "curl", "zip", "unzip", "pkg-config", "mingw-w64", "nasm",
                         "autoconf", "autoconf-archive", "automake", "libtool"]
        return "apt-get", packages
    if family & {"fedora", "rhel", "centos"}:
        packages = ["gcc-c++", "cmake", "ninja-build", "python3", "qt6-qtbase-devel",
                    "qt6-qtmultimedia-devel", "qt6-qtwebsockets-devel", "SDL2-devel"] if native else []
        if cross:
            packages += ["git", "curl", "zip", "unzip", "pkgconf-pkg-config", "mingw64-gcc-c++", "nasm",
                         "autoconf", "autoconf-archive", "automake", "libtool"]
        return "dnf", packages
    if family & {"opensuse", "suse", "sles"}:
        packages = ["gcc-c++", "cmake", "ninja", "python311", "qt6-base-devel",
                    "qt6-multimedia-devel", "qt6-websockets-devel", "libSDL2-devel"] if native else []
        if cross:
            packages += ["git", "curl", "zip", "unzip", "pkg-config", "mingw64-cross-gcc-c++", "nasm",
                         "autoconf", "autoconf-archive", "automake", "libtool"]
        return "zypper", packages
    return None


def install_linux_deps(target: str) -> None:
    plan = package_sets(target)
    if plan is None:
        distro, _ = linux_id()
        fail(f"automatic package installation is not configured for '{distro}'. Install the prerequisites listed in README.md.")
    manager, packages = plan
    packages = list(dict.fromkeys(packages))
    if not packages:
        return
    executable = shutil.which(manager)
    if not executable:
        fail(f"could not find {manager}; install prerequisites manually (see README.md).")
    prefix: list[str] = []
    if os.geteuid() != 0:
        sudo = shutil.which("sudo")
        if not sudo:
            fail("--install-deps needs root or sudo. Install the listed packages manually if sudo is unavailable.")
        prefix = [sudo]
    if manager == "apt-get":
        run(prefix + [executable, "update"])
        run(prefix + [executable, "install", "-y", *packages])
    elif manager == "pacman":
        run(prefix + [executable, "-S", "--needed", *packages])
    elif manager == "dnf":
        run(prefix + [executable, "install", "-y", *packages])
    elif manager == "zypper":
        run(prefix + [executable, "--non-interactive", "install", *packages])


def _pinned_submodule_specs() -> list[tuple[Path, str, str, list[str] | None]]:
    cmake_text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

    def read_ref(var_name: str, default: str) -> str:
        match = re.search(rf'set\s*\(\s*{var_name}\s+"([0-9a-fA-F]{{40}})"\s*\)', cmake_text)
        return match.group(1) if match else default

    nes_ref = read_ref("RR_NESRECOMP_REF", "4f11ad150189d78709a3da2893e19a0045edcd6c")
    snes_ref = read_ref("RR_SNESRECOMP_REF", "80a41241e39bfffd384506fbe7ca65b386e03050")
    genesis_ref = read_ref("RR_SEGAGENESISRECOMP_REF", "eec3e7b36af5a17d52b03c9a36b86f5bf93d026b")
    sonic1_ref = read_ref("RR_SONIC1RECOMP_REF", "a405e78fc0cfb84359cfce62c59b45782d8d4f1d")
    sonic2_ref = read_ref("RR_SONIC2RECOMP_REF", "7278237add61a313dac6e9c7472252471e93b7b2")
    sonic3k_ref = read_ref("RR_SONIC3KRECOMP_REF", "5f15cf16e3f13bda3ebd1fa8484e636544c22166")
    gbcllr_ref = read_ref("RR_GBCLLR_REF", "9b106fed6022183f889e809b03bf2c0f6d462280")

    urls = {
        "third_party/nesrecomp": "https://github.com/mstan/nesrecomp.git",
        "third_party/snesrecomp": "https://github.com/RetroPortingToolKit/snesrecomp.git",
        "third_party/segagenesisrecomp": "https://github.com/mstan/segagenesisrecomp.git",
        "third_party/sonicthehedgehogrecomp": "https://github.com/mstan/SonicTheHedgehogRecomp.git",
        "third_party/sonicthehedgehog2recomp": "https://github.com/mstan/SonicTheHedgehog2Recomp.git",
        "third_party/sonic3andknucklesrecomp": "https://github.com/mstan/sonic3andknucklesrecomp.git",
        "third_party/gbcllr": "https://github.com/mstan/gbcllr.git",
    }
    gitmodules = ROOT / ".gitmodules"
    if gitmodules.is_file():
        current_path: str | None = None
        for line in gitmodules.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            if stripped.startswith("path ="):
                current_path = stripped.split("=", 1)[1].strip()
            elif stripped.startswith("url =") and current_path in urls:
                urls[current_path] = stripped.split("=", 1)[1].strip()
    return [
        (ROOT / "third_party" / "nesrecomp", urls["third_party/nesrecomp"], nes_ref, None),
        (ROOT / "third_party" / "snesrecomp", urls["third_party/snesrecomp"], snes_ref, None),
        (ROOT / "third_party" / "segagenesisrecomp", urls["third_party/segagenesisrecomp"], genesis_ref, ["external"]),
        (ROOT / "third_party" / "sonicthehedgehogrecomp", urls["third_party/sonicthehedgehogrecomp"], sonic1_ref, ["recomp-ui", "segagenesisrecomp"]),
        (ROOT / "third_party" / "sonicthehedgehog2recomp", urls["third_party/sonicthehedgehog2recomp"], sonic2_ref, ["recomp-ui", "segagenesisrecomp"]),
        (ROOT / "third_party" / "sonic3andknucklesrecomp", urls["third_party/sonic3andknucklesrecomp"], sonic3k_ref, ["recomp-ui", "segagenesisrecomp"]),
        # gbcllr keeps its shared cores under external/shared-cores rather than
        # third_party, so the submodule hint below is a mix of both.
        (ROOT / "third_party" / "gbcllr", urls["third_party/gbcllr"], gbcllr_ref,
         ["external", "third_party/recomp-ui", "third_party/recomp-net"]),
    ]


def _find_git_executable() -> str | None:
    found = shutil.which("git")
    if found:
        return found
    if os.name == "nt":
        for var in ("ProgramFiles", "ProgramFiles(x86)"):
            root = os.environ.get(var)
            if root:
                candidate = Path(root) / "Git" / "cmd" / "git.exe"
                if candidate.is_file():
                    return str(candidate)
        local_app_data = os.environ.get("LOCALAPPDATA")
        if local_app_data:
            candidate = Path(local_app_data) / "Programs" / "Git" / "cmd" / "git.exe"
            if candidate.is_file():
                return str(candidate)
    return None


def _normalize_patch_line_endings(root: Path) -> None:
    """Rewrite CRLF back to LF in any patch file under `root`.

    A `.patch` file is a byte-for-byte description of another file, so its line
    endings are part of its meaning. Git for Windows, installed with its default
    core.autocrlf=true, converts them to CRLF on checkout, and then every hunk
    fails to match because each context line carries a trailing CR.

    This is not theoretical. The pinned Sonic 2 tree applies
    cmake/gme-ym2612-dac.patch with `git apply` while it configures, so a CRLF
    patch fails the whole Genesis build with

        error: patch failed: gme/Vgm_Emu_Impl.h:54
        error: gme/Vgm_Emu_Impl.h: patch does not apply

    A real clone is covered by .gitattributes ("*.patch -text"). A source ZIP
    carries no .gitattributes and no .git, so the conversion happens in whatever
    git fallback checked the tree out; normalize it here instead.

    Only CRLF is rewritten. A patch that is deliberately CRLF in its own right
    keeps its meaning because the context lines it describes are CRLF too, and
    normalizing both sides of the comparison is not what this does -- it only
    fixes files that git itself converted.
    """
    for patch in sorted(root.rglob("*.patch")):
        try:
            data = patch.read_bytes()
        except OSError:
            continue
        if b"\r\n" not in data:
            continue
        # Do not touch a CRLF patch that git did not produce: if the file has no
        # LF-only lines at all it may be intentionally CRLF.
        crlf = data.count(b"\r\n")
        bare_lf = data.count(b"\n") - crlf
        if crlf and bare_lf:
            continue
        patch.write_bytes(data.replace(b"\r\n", b"\n"))
        print(f"+ Normalized line endings in {patch.relative_to(ROOT)}", flush=True)


def check_submodules(*, auto_init: bool = True) -> None:
    required_by_submodule: list[tuple[Path, dict[str, Path]]] = [
        (
            ROOT / "third_party" / "nesrecomp",
            {
                "NESRecomp": ROOT / "third_party" / "nesrecomp" / "runner" / "cyc" / "project" / "CMakeLists.txt",
                "NESRecomp recomp-net": ROOT / "third_party" / "nesrecomp" / "lib" / "recomp-net" / "CMakeLists.txt",
                "NESRecomp rbengine": ROOT / "third_party" / "nesrecomp" / "lib" / "retcomm-rbengine" / "CMakeLists.txt",
            },
        ),
        (
            ROOT / "third_party" / "snesrecomp",
            {
                "SNESRecomp": ROOT / "third_party" / "snesrecomp" / "runner" / "runner.cmake",
                "SNESRecomp recomp-net": ROOT / "third_party" / "snesrecomp" / "lib" / "recomp-net" / "CMakeLists.txt",
                "SNESRecomp rbengine": ROOT / "third_party" / "snesrecomp" / "lib" / "retcomm-rbengine" / "CMakeLists.txt",
            },
        ),
        (
            ROOT / "third_party" / "segagenesisrecomp",
            {
                "SegaGenesisRecomp": ROOT / "third_party" / "segagenesisrecomp" / "cmake" / "GenesisRecompRunner.cmake",
                "SegaGenesisRecomp m68k": ROOT / "third_party" / "segagenesisrecomp" / "external" / "m68k-recomp-core" / "CMakeLists.txt",
                "SegaGenesisRecomp z80": ROOT / "third_party" / "segagenesisrecomp" / "external" / "z80-recomp-core" / "CMakeLists.txt",
                "SegaGenesisRecomp rbengine": ROOT / "third_party" / "segagenesisrecomp" / "external" / "rbengine" / "CMakeLists.txt",
                "SegaGenesisRecomp recomp-net": ROOT / "third_party" / "segagenesisrecomp" / "external" / "recomp-net" / "CMakeLists.txt",
                "SegaGenesisRecomp shared-cores": ROOT / "third_party" / "segagenesisrecomp" / "external" / "shared-cores" / "sega-psg-core" / "CMakeLists.txt",
            },
        ),
        (
            ROOT / "third_party" / "sonicthehedgehogrecomp",
            {
                "Sonic 1 Recomp": ROOT / "third_party" / "sonicthehedgehogrecomp" / "CMakeLists.txt",
                "Sonic 1 recomp-ui": ROOT / "third_party" / "sonicthehedgehogrecomp" / "recomp-ui" / "CMakeLists.txt",
                "Sonic 1 segagenesisrecomp": ROOT / "third_party" / "sonicthehedgehogrecomp" / "segagenesisrecomp" / "cmake" / "GenesisRecompRunner.cmake",
                "Sonic 1 segagenesisrecomp m68k": ROOT / "third_party" / "sonicthehedgehogrecomp" / "segagenesisrecomp" / "external" / "m68k-recomp-core" / "CMakeLists.txt",
                "Sonic 1 segagenesisrecomp z80": ROOT / "third_party" / "sonicthehedgehogrecomp" / "segagenesisrecomp" / "external" / "z80-recomp-core" / "CMakeLists.txt",
                "Sonic 1 segagenesisrecomp rbengine": ROOT / "third_party" / "sonicthehedgehogrecomp" / "segagenesisrecomp" / "external" / "rbengine" / "CMakeLists.txt",
                "Sonic 1 segagenesisrecomp recomp-net": ROOT / "third_party" / "sonicthehedgehogrecomp" / "segagenesisrecomp" / "external" / "recomp-net" / "CMakeLists.txt",
            },
        ),
        (
            ROOT / "third_party" / "sonicthehedgehog2recomp",
            {
                "Sonic 2 Recomp": ROOT / "third_party" / "sonicthehedgehog2recomp" / "CMakeLists.txt",
                "Sonic 2 recomp-ui": ROOT / "third_party" / "sonicthehedgehog2recomp" / "recomp-ui" / "CMakeLists.txt",
                "Sonic 2 segagenesisrecomp": ROOT / "third_party" / "sonicthehedgehog2recomp" / "segagenesisrecomp" / "cmake" / "GenesisRecompRunner.cmake",
                "Sonic 2 segagenesisrecomp m68k": ROOT / "third_party" / "sonicthehedgehog2recomp" / "segagenesisrecomp" / "external" / "m68k-recomp-core" / "CMakeLists.txt",
                "Sonic 2 segagenesisrecomp z80": ROOT / "third_party" / "sonicthehedgehog2recomp" / "segagenesisrecomp" / "external" / "z80-recomp-core" / "CMakeLists.txt",
                "Sonic 2 segagenesisrecomp rbengine": ROOT / "third_party" / "sonicthehedgehog2recomp" / "segagenesisrecomp" / "external" / "rbengine" / "CMakeLists.txt",
                "Sonic 2 segagenesisrecomp recomp-net": ROOT / "third_party" / "sonicthehedgehog2recomp" / "segagenesisrecomp" / "external" / "recomp-net" / "CMakeLists.txt",
            },
        ),
        (
            ROOT / "third_party" / "sonic3andknucklesrecomp",
            {
                "Sonic 3K Recomp": ROOT / "third_party" / "sonic3andknucklesrecomp" / "CMakeLists.txt",
                "Sonic 3K recomp-ui": ROOT / "third_party" / "sonic3andknucklesrecomp" / "recomp-ui" / "CMakeLists.txt",
                "Sonic 3K segagenesisrecomp": ROOT / "third_party" / "sonic3andknucklesrecomp" / "segagenesisrecomp" / "cmake" / "GenesisRecompRunner.cmake",
                "Sonic 3K segagenesisrecomp m68k": ROOT / "third_party" / "sonic3andknucklesrecomp" / "segagenesisrecomp" / "external" / "m68k-recomp-core" / "CMakeLists.txt",
                "Sonic 3K segagenesisrecomp z80": ROOT / "third_party" / "sonic3andknucklesrecomp" / "segagenesisrecomp" / "external" / "z80-recomp-core" / "CMakeLists.txt",
                "Sonic 3K segagenesisrecomp rbengine": ROOT / "third_party" / "sonic3andknucklesrecomp" / "segagenesisrecomp" / "external" / "rbengine" / "CMakeLists.txt",
                "Sonic 3K segagenesisrecomp recomp-net": ROOT / "third_party" / "sonic3andknucklesrecomp" / "segagenesisrecomp" / "external" / "recomp-net" / "CMakeLists.txt",
            },
        ),
    ]
    # Game Boy is not in `required_by_submodule`: the launcher neither links
    # gbcllr nor needs it to build, so a checkout without it is still a working
    # launcher for the other three consoles. It is listed here and initialized
    # anyway, because the alternative is what actually happened --
    # `--init-submodules` skipped it, gameboyRoot() found nothing, and every GB
    # build failed with "engine not found" after the player pressed BUILD.
    optional_by_submodule: list[tuple[Path, dict[str, Path]]] = [
        (
            ROOT / "third_party" / "gbcllr",
            {
                "gbcllr": ROOT / "third_party" / "gbcllr" / "cmake" / "GBCLLRGame.cmake",
                "gbcllr recomp-ui": ROOT / "third_party" / "gbcllr" / "third_party" / "recomp-ui" / "CMakeLists.txt",
                "gbcllr recomp-net": ROOT / "third_party" / "gbcllr" / "third_party" / "recomp-net" / "CMakeLists.txt",
                "gbcllr shared-cores": ROOT / "third_party" / "gbcllr" / "external" / "shared-cores" / "recomp-mod-core" / "CMakeLists.txt",
            },
        ),
    ]
    missing_subdirs = {
        subdir
        for subdir, markers in required_by_submodule
        if any(not marker.is_file() for marker in markers.values())
    }
    missing_subdirs |= {
        subdir
        for subdir, markers in optional_by_submodule
        if any(not marker.is_file() for marker in markers.values())
    }
    # `required_by_submodule` keeps its promise: the hard failure below only
    # ever names a submodule the launcher genuinely cannot do without.
    _ = optional_by_submodule
    if missing_subdirs and auto_init:
        git = _find_git_executable()
        if not git:
            fail("Git is required to initialize submodules. Install Git and retry.")

        def _init_nested(subdir: Path, nested: list[str] | None) -> None:
            """Finish the nested submodules of one freshly added submodule.

            This runs *inside* `subdir` (`git -C`), so every path it names is
            relative to that submodule, not to the superproject. That distinction
            is not cosmetic: the Game Boy entry used to pass its hints
            ("external", "third_party/recomp-ui") from the superproject, where
            neither path exists, so `--init-submodules` failed on
            `pathspec ... did not match any file(s) known to git` every time --
            which is why a fresh clone had no engine.

            `--recursive` with no pathspec is used throughout: it initialises
            every nested submodule but the ones git marks `update = none`
            ("shallow" entries), which is the behaviour wanted here. Naming the
            paths adds nothing and is what broke.
            """
            _ = nested  # kept for the call sites; see the docstring above
            run([git, "-C", str(subdir), "submodule", "update", "--init", "--recursive"])

        print("+ Initializing missing recompilation submodules...", flush=True)
        specs_by_dir = {subdir: (url, ref, nested) for subdir, url, ref, nested in _pinned_submodule_specs()}
        if (ROOT / ".git").exists():
            for subdir, _markers in required_by_submodule + optional_by_submodule:
                if subdir not in missing_subdirs:
                    continue
                _url, _ref, nested = specs_by_dir[subdir]
                rel = str(subdir.relative_to(ROOT))
                if nested is None:
                    run([git, "submodule", "update", "--init", "--recursive", rel])
                else:
                    run([git, "submodule", "update", "--init", rel])
                    _init_nested(subdir, nested)
        else:
            print("+ No .git metadata found (source ZIP); fetching pinned public submodules.", flush=True)
            for subdir, _markers in required_by_submodule + optional_by_submodule:
                if subdir not in missing_subdirs:
                    continue
                url, ref, nested = specs_by_dir[subdir]
                if not (subdir / ".git").exists():
                    if subdir.exists():
                        shutil.rmtree(subdir)
                    subdir.parent.mkdir(parents=True, exist_ok=True)
                    run([git, "clone", url, str(subdir)])
                run([git, "-C", str(subdir), "checkout", ref])
                _init_nested(subdir, nested)
    missing = [
        name
        for _subdir, markers in required_by_submodule
        for name, marker in markers.items()
        if not marker.is_file()
    ]
    if missing:
        fail(
            f"Required recompilation submodule(s) missing: {', '.join(missing)}. "
            "Run: python3 scripts/build.py --init-submodules (or git submodule update --init --recursive)."
        )

    # Runs on every invocation, not only when a submodule is initialized: an
    # existing tree can already have CRLF patches from an earlier checkout, and
    # "Already initialized ... (skipping)" means the fast path would never fix
    # them. Cheap: it stats a handful of files.
    for subdir, _markers in required_by_submodule + optional_by_submodule:
        if subdir.is_dir():
            _normalize_patch_line_endings(subdir)


def _env_get(env: dict[str, str], name: str, default: str | None = None) -> str | None:
    if name in env:
        return env[name]
    target = name.lower()
    for key, value in env.items():
        if key.lower() == target:
            return value
    return default


def _env_set(env: dict[str, str], name: str, value: str) -> None:
    target = name.lower()
    for existing in [k for k in env if k.lower() == target]:
        if existing != name:
            del env[existing]
    env[name] = value


def _prepend_windows_path(env: dict[str, str], entries: list[str]) -> None:
    current = [p for p in (_env_get(env, "PATH", "") or "").split(";") if p]
    merged: list[str] = []
    seen: set[str] = set()
    for entry in entries + current:
        cleaned = entry.strip().strip('"').rstrip("\\/")
        if not cleaned:
            continue
        lower = cleaned.lower()
        if lower.endswith("\\git\\usr\\bin") or lower.endswith("/git/usr/bin"):
            continue
        if lower not in seen:
            seen.add(lower)
            merged.append(cleaned)
    _env_set(env, "PATH", ";".join(merged))


def find_windows_cmake(env: dict[str, str]) -> str | None:
    path_val = _env_get(env, "PATH")
    found = shutil.which("cmake", path=path_val)
    if found:
        return found
    candidates: list[Path] = []
    for var in ("ProgramFiles", "ProgramFiles(x86)"):
        root = _env_get(env, var)
        if root:
            candidates.append(Path(root) / "CMake" / "bin" / "cmake.exe")
    local_app_data = _env_get(env, "LOCALAPPDATA")
    if local_app_data:
        candidates.append(Path(local_app_data) / "Programs" / "CMake" / "bin" / "cmake.exe")
        candidates.append(Path(local_app_data) / "Microsoft" / "WinGet" / "Links" / "cmake.exe")
        winget_packages = Path(local_app_data) / "Microsoft" / "WinGet" / "Packages"
        if winget_packages.is_dir():
            for pkg in winget_packages.glob("Kitware.CMake*"):
                candidates.extend(pkg.rglob("cmake.exe"))
    for candidate in candidates:
        if candidate.is_file():
            _prepend_windows_path(env, [str(candidate.parent)])
            return str(candidate)
    return None


def find_vswhere(env: dict[str, str]) -> Path | None:
    roots: list[str] = []
    for var in ("ProgramFiles(x86)", "ProgramFiles"):
        root = _env_get(env, var) or os.environ.get(var)
        if root:
            roots.append(root)
    roots.extend([r"C:\Program Files (x86)", r"C:\Program Files"])
    for root in roots:
        candidate = Path(root) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if candidate.is_file():
            return candidate
    found = shutil.which("vswhere.exe", path=_env_get(env, "PATH"))
    return Path(found) if found else None


def load_msvc_environment(env: dict[str, str]) -> None:
    if any(command_exists(tool, path=_env_get(env, "PATH")) for tool in ("cl", "clang-cl", "g++")):
        return
    vswhere = find_vswhere(env)
    if not vswhere:
        fail(
            "No C++ compiler found on PATH and Visual Studio Installer (vswhere.exe) was not found. "
            "Install Visual Studio 2022 or Build Tools with 'Desktop development with C++', "
            "or run from Developer PowerShell for VS 2022."
        )
    query = subprocess.run(
        [
            str(vswhere),
            "-latest",
            "-products",
            "*",
            "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property",
            "installationPath",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    install_path = query.stdout.strip().splitlines()[0].strip() if query.stdout.strip() else ""
    devcmd = Path(install_path) / "Common7" / "Tools" / "VsDevCmd.bat" if install_path else None
    if not devcmd or not devcmd.is_file():
        fail(
            "Visual Studio was found, but the C++ x64 build tools (VsDevCmd.bat) are missing. "
            "In Visual Studio Installer, add the 'Desktop development with C++' workload."
        )
    print(f"+ Loading Visual Studio x64 environment from {devcmd}", flush=True)
    preserved_tools: list[str] = []
    path_val = _env_get(env, "PATH")
    for tool in ("cmake", "ninja", "python", "python3"):
        found = shutil.which(tool, path=path_val)
        if found:
            preserved_tools.append(str(Path(found).parent))
    comspec = _env_get(env, "ComSpec") or "cmd.exe"
    cmdline = f'"{comspec}" /d /s /c "call "{devcmd}" -no_logo -arch=amd64 -host_arch=amd64 && set"'
    result = subprocess.run(
        cmdline,
        env=env,
        capture_output=True,
        text=True,
        encoding="oem" if os.name == "nt" else "utf-8",
        errors="replace",
        check=False,
    )
    if result.returncode != 0:
        fail(f"VsDevCmd.bat failed with exit code {result.returncode}: {result.stderr.strip()}")
    for line in result.stdout.splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if key:
            norm_key = "PATH" if key.lower() == "path" else key
            _env_set(env, norm_key, value)
    _prepend_windows_path(env, preserved_tools)


def _qt_version_key(path: Path) -> tuple[int, ...]:
    parts = [int(p) for p in re.findall(r"\d+", path.name)]
    return tuple(parts) if parts else (0,)


def discover_windows_qt_root(qt_root: str | None, *, using_msvc: bool, env: dict[str, str]) -> str | None:
    if qt_root:
        return qt_root
    search_bases: list[Path] = []
    for drive in ("C:", "D:", "E:"):
        search_bases.append(Path(f"{drive}/Qt"))
    user_profile = _env_get(env, "USERPROFILE")
    if user_profile:
        search_bases.append(Path(user_profile) / "Qt")
    local_app_data = _env_get(env, "LOCALAPPDATA")
    if local_app_data:
        search_bases.append(Path(local_app_data) / "Qt")
    candidates: list[tuple[tuple[int, ...], int, Path]] = []
    for base in search_bases:
        if not base.is_dir():
            continue
        for version_dir in base.iterdir():
            if not version_dir.is_dir() or not version_dir.name.startswith("6."):
                continue
            ver_key = _qt_version_key(version_dir)
            for kit_dir in version_dir.iterdir():
                if not kit_dir.is_dir():
                    continue
                if not (kit_dir / "lib" / "cmake" / "Qt6" / "Qt6Config.cmake").is_file():
                    continue
                name = kit_dir.name.lower()
                if using_msvc:
                    if "mingw" in name or "arm" in name:
                        continue
                    kit_score = 3 if "msvc2022_64" in name else 2 if "msvc" in name and "64" in name else 1
                else:
                    if "msvc" in name or "arm" in name:
                        continue
                    kit_score = 2 if "mingw" in name and "64" in name else 1
                candidates.append((ver_key, kit_score, kit_dir))
    for vcpkg_candidate in [env.get("VCPKG_ROOT"), "C:/vcpkg"]:
        if vcpkg_candidate:
            prefix = Path(vcpkg_candidate) / "installed" / "x64-windows"
            if (prefix / "share" / "qt6" / "Qt6Config.cmake").is_file() or (
                prefix / "lib" / "cmake" / "Qt6" / "Qt6Config.cmake"
            ).is_file():
                candidates.append(((6, 0, 0), 0, prefix))
    if not candidates:
        return None
    candidates.sort(key=lambda item: (item[0], item[1]), reverse=True)
    chosen = candidates[0][2]
    cmake_qt6 = chosen / "lib" / "cmake" / "Qt6"
    if not cmake_qt6.is_dir():
        cmake_qt6 = chosen / "share" / "qt6"
    missing_mods = [
        mod for mod in ("Qt6Multimedia", "Qt6WebSockets")
        if not (cmake_qt6.parent / mod / f"{mod}Config.cmake").is_file()
        and not (chosen / "share" / mod.lower() / f"{mod}Config.cmake").is_file()
    ]
    if missing_mods:
        print(
            f"warning: auto-detected Qt 6 kit at {chosen}, but {', '.join(missing_mods)} was not found alongside Qt6Config.cmake.",
            file=sys.stderr,
        )
    print(f"+ Auto-detected Qt 6 kit: {chosen}", flush=True)
    return str(chosen)


def find_windeployqt(qt_root: str | None, env: dict[str, str]) -> Path | None:
    if qt_root:
        for entry in qt_root.split(";"):
            entry = entry.strip()
            if not entry:
                continue
            prefix = Path(entry)
            for candidate in (
                prefix / "bin" / "windeployqt.exe",
                prefix / "tools" / "qt6" / "bin" / "windeployqt.exe",
            ):
                if candidate.is_file():
                    return candidate
    found = shutil.which("windeployqt.exe", path=_env_get(env, "PATH")) or shutil.which("windeployqt", path=_env_get(env, "PATH"))
    return Path(found) if found else None


def _ensure_qt6_runtime_files(exe_path: Path, qt_root: str | None) -> None:
    if not qt_root:
        return
    qt_prefixes = [Path(entry.strip()) for entry in qt_root.split(";") if entry.strip()]
    qt_prefix = next((p for p in qt_prefixes if (p / "bin" / "Qt6Core.dll").is_file()), None)
    if not qt_prefix:
        return
    target_dir = exe_path.parent
    required_dlls = (
        "Qt6Core.dll",
        "Qt6Gui.dll",
        "Qt6Widgets.dll",
        "Qt6Network.dll",
        "Qt6Multimedia.dll",
        "Qt6WebSockets.dll",
    )
    for dll_name in required_dlls:
        dest = target_dir / dll_name
        src = qt_prefix / "bin" / dll_name
        if not dest.is_file() and src.is_file():
            shutil.copy2(src, dest)
    # Copy any transitive Qt6*.dll / FFmpeg DLLs from Qt bin if needed (e.g. avcodec/swresample).
    for extra_glob in ("av*.dll", "sw*.dll"):
        for src in (qt_prefix / "bin").glob(extra_glob):
            dest = target_dir / src.name
            if not dest.is_file():
                shutil.copy2(src, dest)
    for plugin_subdir in ("platforms", "multimedia", "tls", "styles", "imageformats"):
        src_dir = qt_prefix / "plugins" / plugin_subdir
        if not src_dir.is_dir():
            continue
        dest_dir = target_dir / plugin_subdir
        if plugin_subdir == "platforms" and (dest_dir / "qwindows.dll").is_file():
            continue
        if dest_dir.is_dir() and any(dest_dir.glob("*.dll")):
            continue
        dest_dir.mkdir(parents=True, exist_ok=True)
        for dll in src_dir.glob("*.dll"):
            # Skip debug *d.dll when deploying a Release build.
            if dll.stem.endswith("d") and (src_dir / f"{dll.stem[:-1]}.dll").is_file():
                continue
            shutil.copy2(dll, dest_dir / dll.name)


def deploy_windows_native(
    build_dir: Path, dist_dir: Path, qt_root: str | None, *, env: dict[str, str], using_msvc: bool
) -> Path | None:
    if dist_dir.exists():
        shutil.rmtree(dist_dir)
    run(["cmake", "--install", str(build_dir), "--config", "Release", "--prefix", str(dist_dir)], env=env)
    exe_path = dist_dir / "bin" / "retro-roulette.exe"
    if not exe_path.is_file():
        fail(f"cmake --install finished without producing {exe_path}.")
    windeployqt = find_windeployqt(qt_root, env)
    if windeployqt:
        deploy_cmd = [str(windeployqt), "--release", "--no-translations"]
        if using_msvc:
            deploy_cmd.append("--compiler-runtime")
        deploy_cmd.append(str(exe_path))
        run(deploy_cmd, env=env)
        # Also deploy Qt runtime DLLs beside the raw build executable so running
        # from build-all/windows-native/ directly works without missing DLLs.
        for raw_exe in (build_dir / "retro-roulette.exe", build_dir / "Release" / "retro-roulette.exe"):
            if raw_exe.is_file():
                raw_cmd = [str(windeployqt), "--release", "--no-translations"]
                if using_msvc:
                    raw_cmd.append("--compiler-runtime")
                raw_cmd.append(str(raw_exe))
                subprocess.run(raw_cmd, env=env, check=False)
                _ensure_qt6_runtime_files(raw_exe, qt_root)
    else:
        print(
            "warning: windeployqt.exe was not found; copying Qt 6 runtime DLLs directly from Qt prefix.",
            file=sys.stderr,
        )
    _ensure_qt6_runtime_files(exe_path, qt_root)
    return exe_path


def _is_leaked_rom(path: Path) -> bool:
    suffix = path.suffix.lower()
    if suffix in {".nes", ".sfc", ".smc", ".bin", ".gen", ".smd"}:
        return True
    if suffix == ".md":
        with path.open("rb") as stream:
            head = stream.read(512)
        return b"\x00" in head or head[0x100:0x104] in {b"SEGA", b"sega"}
    return False


def package_windows_native(dist_dir: Path, output_zip: Path) -> None:
    bin_dir = dist_dir / "bin"
    exe_path = bin_dir / "retro-roulette.exe"
    if not exe_path.is_file():
        fail(f"No staged Windows launcher found at {exe_path}.")
    with tempfile.TemporaryDirectory(prefix="rr-win-pkg-") as temp_root:
        package_root = Path(temp_root) / "RetroRoulette"
        package_root.mkdir(parents=True, exist_ok=True)
        shutil.copytree(bin_dir, package_root, dirs_exist_ok=True)
        share_dir = dist_dir / "share"
        if share_dir.is_dir():
            shutil.copytree(share_dir, package_root / "share", dirs_exist_ok=True)
        shutil.copy2(ROOT / "README.md", package_root / "README.md")
        shutil.copy2(ROOT / "docs" / "WINDOWS_GUIDE.md", package_root / "WINDOWS_GUIDE.md")
        for leaked in package_root.rglob("*"):
            if leaked.is_file() and _is_leaked_rom(leaked):
                fail(f"Refusing to package: ROM file found in release staging folder: {leaked}")
        output_zip.parent.mkdir(parents=True, exist_ok=True)
        if output_zip.exists():
            output_zip.unlink()
        with zipfile.ZipFile(output_zip, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for item in sorted(package_root.rglob("*")):
                if item.is_file():
                    archive.write(item, item.relative_to(Path(temp_root)))
    print(f"Portable Windows release package: {output_zip}")


def build_native(
    build_dir: Path,
    qt_root: str | None,
    *,
    deploy: bool = False,
    package_zip: Path | None = None,
) -> None:
    env = os.environ.copy()
    if os.name == "nt":
        if not find_windows_cmake(env):
            fail("CMake 3.21+ is required. Install it with winget (Kitware.CMake) or from cmake.org.")
        load_msvc_environment(env)
        using_msvc = command_exists("cl", path=_env_get(env, "PATH")) or command_exists("clang-cl", path=_env_get(env, "PATH"))
        qt_root = discover_windows_qt_root(qt_root, using_msvc=using_msvc, env=env)
        if not qt_root:
            fail(
                "Qt 6 (Core, Gui, Widgets, Network, Multimedia, WebSockets) was not found. "
                "Install the Qt 6 MSVC 2022 64-bit kit and pass --qt-root C:/Qt/<ver>/msvc2022_64 "
                "(or set CMAKE_PREFIX_PATH)."
            )
    else:
        using_msvc = False
        if not command_exists("cmake", path=_env_get(env, "PATH")):
            fail("CMake 3.21+ is required. Install it with your system package manager or from cmake.org.")
        if not (command_exists("c++", path=_env_get(env, "PATH")) or command_exists("g++", path=_env_get(env, "PATH")) or command_exists("clang++", path=_env_get(env, "PATH"))):
            fail("A C++ compiler is required. Install your distribution's build-essential / base-devel package group.")

    build_dir.mkdir(parents=True, exist_ok=True)
    configure = ["cmake", "-S", str(ROOT), "-B", str(build_dir), "-DCMAKE_BUILD_TYPE=Release"]
    if not (build_dir / "CMakeCache.txt").exists() and command_exists("ninja", path=_env_get(env, "PATH")):
        configure += ["-G", "Ninja"]
    if qt_root:
        configure += [f"-DCMAKE_PREFIX_PATH={qt_root}"]
    run(configure, env=env)
    jobs = _env_get(env, "JOBS", str(os.cpu_count() or 2)) or str(os.cpu_count() or 2)
    run(["cmake", "--build", str(build_dir), "--config", "Release", "--parallel", jobs], env=env)
    if os.name == "nt":
        run(["ctest", "--test-dir", str(build_dir), "-C", "Release", "--output-on-failure"], env=env)
        if deploy or package_zip is not None:
            dist_dir = build_dir / "dist"
            deploy_windows_native(build_dir, dist_dir, qt_root, env=env, using_msvc=using_msvc)
            if package_zip is not None:
                package_windows_native(dist_dir, package_zip)
    else:
        run(["ctest", "--test-dir", str(build_dir), "--output-on-failure"], env=env)


def prepare_vcpkg(target: str, root_value: str | None, bootstrap: bool) -> str | None:
    if sys.platform != "linux" or target not in ("windows", "all"):
        return root_value
    default_root = Path.home() / "vcpkg"
    if not root_value and ((default_root / "vcpkg").is_file() or bootstrap):
        root_value = str(default_root)
    if not root_value:
        fail(
            "No vcpkg checkout was found. Set VCPKG_ROOT or pass --vcpkg-root PATH "
            "to reuse one, or use --bootstrap-vcpkg for a first-time setup (defaults to ~/vcpkg)."
        )
    root = Path(root_value).expanduser().resolve()
    executable = root / "vcpkg"
    bootstrap_script = root / "bootstrap-vcpkg.sh"
    if executable.is_file() and os.access(executable, os.X_OK):
        return str(root)
    if not bootstrap:
        fail(f"vcpkg executable not found under {root}; bootstrap vcpkg or use --bootstrap-vcpkg.")
    if not bootstrap_script.is_file():
        if root.exists() and any(root.iterdir()):
            fail(f"{root} exists but is not a vcpkg checkout. Choose an empty path or pass --vcpkg-root for your checkout.")
        if not command_exists("git"):
            fail("Git is required to clone vcpkg. Install it and retry.")
        root.parent.mkdir(parents=True, exist_ok=True)
        run(["git", "clone", "https://github.com/microsoft/vcpkg.git", str(root)])
    run([str(bootstrap_script), "-disableMetrics"], cwd=root)
    if not executable.is_file():
        fail(f"vcpkg bootstrap completed without producing {executable}.")
    return str(root)


def build_windows_cross(build_dir: Path, vcpkg_root: str | None) -> None:
    if sys.platform != "linux":
        fail("The MinGW cross-build runs on Linux. On Windows, choose --target native/windows to build with MSVC or MinGW natively.")
    if not vcpkg_root or not (Path(vcpkg_root) / "vcpkg").is_file():
        fail("A bootstrapped vcpkg checkout is required for the Linux-to-Windows build.")
    check_submodules()
    env = os.environ.copy()
    env["VCPKG_ROOT"] = vcpkg_root
    script = ROOT / "scripts" / "build-windows-mingw.sh"
    run([str(script), str(build_dir)], env=env)


def main() -> None:
    parser = argparse.ArgumentParser(description="Build Retro Roulette for Linux and/or Windows.")
    parser.add_argument("--target", choices=("native", "linux", "windows", "all"), default="native",
                        help="native host build, Linux, Windows, or both (default: native)")
    parser.add_argument("--build-root", type=Path, default=ROOT / "build-all",
                        help="directory for generated builds (default: ./build-all)")
    parser.add_argument("--vcpkg-root", default=os.environ.get("VCPKG_ROOT"),
                        help="vcpkg checkout for the Linux-to-Windows build (or set VCPKG_ROOT)")
    parser.add_argument("--bootstrap-vcpkg", action="store_true",
                        help="clone vcpkg into --vcpkg-root (default: ~/vcpkg) and bootstrap it if needed")
    parser.add_argument("--qt-root", default=os.environ.get("QT_ROOT") or os.environ.get("CMAKE_PREFIX_PATH"),
                        help="Qt 6 prefix for a native build (or set QT_ROOT/CMAKE_PREFIX_PATH)")
    parser.add_argument("--install-deps", action="store_true",
                        help="install supported Linux prerequisites using the detected package manager (requires sudo)")
    parser.add_argument("--init-submodules", action="store_true",
                        help="initialize/update missing git submodules automatically before building (default)")
    parser.add_argument("--no-init-submodules", action="store_true",
                        help="fail instead of automatically initializing missing git submodules")
    parser.add_argument("--no-deploy", action="store_true",
                        help="on Windows, skip staging the portable dist/ folder with windeployqt")
    parser.add_argument("--package-dir", type=Path, metavar="DIR",
                        help="create ZIPs for the requested target(s) in this directory (with --target all, creates Linux and Windows ZIPs)")
    parser.add_argument("--package-linux", type=Path, metavar="ZIP",
                        help="after a Linux build, create a Linux launcher ZIP at this path (Qt runtime is system-provided)")
    parser.add_argument("--package-windows", type=Path, metavar="ZIP",
                        help="after a Windows native build or Linux MinGW cross-build, create a portable Windows ZIP at this path")
    args = parser.parse_args()

    target = args.target
    on_linux = sys.platform == "linux"
    on_windows = os.name == "nt"
    if not (on_linux or on_windows):
        fail("supported build hosts are Linux and Windows.")
    if target == "linux" and not on_linux:
        fail("a native Linux build requires a Linux host.")
    if target == "all" and on_windows:
        print("Windows host detected: 'all' means the native Windows build; cross-compiling Linux requires a Linux host.")
        target = "windows"
    if args.package_dir and not (
        (on_linux and target in ("linux", "windows", "all"))
        or (on_windows and target in ("native", "windows"))
    ):
        fail("--package-dir requires target linux, windows, or all on Linux, or native/windows on Windows.")
    if args.package_dir and (args.package_linux or args.package_windows):
        fail("Use --package-dir or the per-platform --package-linux/--package-windows options, not both.")
    if args.package_linux and (not on_linux or target not in ("linux", "all")):
        fail("--package-linux is available only after a Linux build on a Linux host (target linux or all).")
    if args.package_windows and not (
        (on_linux and target in ("windows", "all"))
        or (on_windows and target in ("native", "windows"))
    ):
        fail("--package-windows requires target windows or all on Linux, or native/windows on Windows.")

    check_submodules(auto_init=not args.no_init_submodules)
    if args.install_deps:
        if not on_linux:
            fail("--install-deps is supported on Linux only; see README.md for Windows setup.")
        install_linux_deps("all" if target == "all" else "linux" if target == "linux" else "windows" if target == "windows" else "linux")

    args.vcpkg_root = prepare_vcpkg(target, args.vcpkg_root, args.bootstrap_vcpkg)
    root = args.build_root.resolve()
    package_linux_zip = (
        args.package_linux.resolve() if args.package_linux else
        args.package_dir.resolve() / "RetroRoulette-linux-x64.zip" if args.package_dir else None
    )
    package_windows_zip = (
        args.package_windows.resolve() if args.package_windows else
        args.package_dir.resolve() / "RetroRoulette-windows-x64.zip" if args.package_dir else None
    )
    if target == "native":
        build_native(
            root / ("windows-native" if on_windows else "linux-native"),
            args.qt_root,
            deploy=on_windows and not args.no_deploy,
            package_zip=package_windows_zip if on_windows else None,
        )
    elif target == "linux":
        build_dir = root / "linux"
        build_native(build_dir, args.qt_root)
        if package_linux_zip:
            run([str(ROOT / "scripts" / "package-linux.sh"), str(build_dir),
                 str(package_linux_zip)])
    elif target == "windows":
        if on_linux:
            build_dir = root / "windows-mingw"
            build_windows_cross(build_dir, args.vcpkg_root)
            if package_windows_zip:
                run([str(ROOT / "scripts" / "package-windows-mingw.sh"), str(build_dir),
                     str(args.vcpkg_root), str(package_windows_zip)])
        else:
            build_native(
                root / "windows",
                args.qt_root,
                deploy=not args.no_deploy,
                package_zip=package_windows_zip,
            )
    else:  # all on Linux: native Linux and MinGW Windows cross-build
        linux_build_dir = root / "linux"
        build_native(linux_build_dir, args.qt_root)
        windows_build_dir = root / "windows-mingw"
        build_windows_cross(windows_build_dir, args.vcpkg_root)
        if package_linux_zip:
            run([str(ROOT / "scripts" / "package-linux.sh"), str(linux_build_dir),
                 str(package_linux_zip)])
        if package_windows_zip:
            run([str(ROOT / "scripts" / "package-windows-mingw.sh"), str(windows_build_dir),
                 str(args.vcpkg_root), str(package_windows_zip)])

    print("Build complete.")


if __name__ == "__main__":
    main()
