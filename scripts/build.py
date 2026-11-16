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
import shutil
import subprocess
import sys
from pathlib import Path
from typing import NoReturn

ROOT = Path(__file__).resolve().parent.parent


def fail(message: str) -> NoReturn:
    print(f"error: {message}", file=sys.stderr)
    raise SystemExit(2)


def command_exists(name: str) -> bool:
    return shutil.which(name) is not None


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


def check_submodules() -> None:
    required = {
        "NESRecomp": ROOT / "third_party" / "nesrecomp" / "runner" / "cyc" / "project" / "CMakeLists.txt",
        "NESRecomp recomp-net": ROOT / "third_party" / "nesrecomp" / "lib" / "recomp-net" / "CMakeLists.txt",
        "NESRecomp rbengine": ROOT / "third_party" / "nesrecomp" / "lib" / "retcomm-rbengine" / "CMakeLists.txt",
        "SNESRecomp": ROOT / "third_party" / "snesrecomp" / "runner" / "runner.cmake",
        "SNESRecomp recomp-net": ROOT / "third_party" / "snesrecomp" / "lib" / "recomp-net" / "CMakeLists.txt",
        "SNESRecomp rbengine": ROOT / "third_party" / "snesrecomp" / "lib" / "retcomm-rbengine" / "CMakeLists.txt",
    }
    missing = [name for name, marker in required.items() if not marker.is_file()]
    if missing:
        fail(f"Required recompilation submodule(s) missing: {', '.join(missing)}. Run: git submodule update --init --recursive")


def build_native(build_dir: Path, qt_root: str | None) -> None:
    if not command_exists("cmake"):
        fail("CMake 3.21+ is required. Install it with your system package manager or from cmake.org.")
    if os.name == "nt":
        if not (command_exists("cl") or command_exists("clang-cl") or command_exists("g++")):
            fail("No C++ compiler found. On Windows, run this from Developer PowerShell for Visual Studio or install a supported C++ toolchain.")
    elif not (command_exists("c++") or command_exists("g++") or command_exists("clang++")):
        fail("A C++ compiler is required. Install your distribution's build-essential / base-devel package group.")

    build_dir.mkdir(parents=True, exist_ok=True)
    configure = ["cmake", "-S", str(ROOT), "-B", str(build_dir), "-DCMAKE_BUILD_TYPE=Release"]
    if not (build_dir / "CMakeCache.txt").exists() and command_exists("ninja"):
        configure += ["-G", "Ninja"]
    if qt_root:
        configure += [f"-DCMAKE_PREFIX_PATH={qt_root}"]
    run(configure)
    jobs = os.environ.get("JOBS", str(os.cpu_count() or 2))
    run(["cmake", "--build", str(build_dir), "--config", "Release", "--parallel", jobs])
    if os.name == "nt":
        run(["ctest", "--test-dir", str(build_dir), "-C", "Release", "--output-on-failure"])
    else:
        run(["ctest", "--test-dir", str(build_dir), "--output-on-failure"])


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
    parser.add_argument("--package-dir", type=Path, metavar="DIR",
                        help="create ZIPs for the requested target(s) in this directory (with --target all, creates Linux and Windows ZIPs)")
    parser.add_argument("--package-linux", type=Path, metavar="ZIP",
                        help="after a Linux build, create a Linux launcher ZIP at this path (Qt runtime is system-provided)")
    parser.add_argument("--package-windows", type=Path, metavar="ZIP",
                        help="after a Linux MinGW cross-build, create a portable Windows ZIP at this path")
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
    if args.package_dir and (not on_linux or target not in ("linux", "windows", "all")):
        fail("--package-dir is available on Linux after a Linux build, Windows cross-build, or --target all.")
    if args.package_dir and (args.package_linux or args.package_windows):
        fail("Use --package-dir or the per-platform --package-linux/--package-windows options, not both.")
    if args.package_linux and (not on_linux or target not in ("linux", "all")):
        fail("--package-linux is available only after a Linux build on a Linux host (target linux or all).")
    if args.package_windows and (not on_linux or target not in ("windows", "all")):
        fail("--package-windows is available only after a Linux MinGW Windows cross-build (target windows or all).")

    check_submodules()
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
        build_native(root / ("windows-native" if on_windows else "linux-native"), args.qt_root)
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
            build_native(root / "windows", args.qt_root)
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
