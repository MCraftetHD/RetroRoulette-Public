#!/usr/bin/env python3
"""Scaffold and build one ROM-specific SNESRecomp project in app data.

The ROM and generated C never leave the user's machine. Each project is tied
by SHA-256 to its source image; the framework is supplied by Retro Roulette's
pinned SNESRecomp submodule. Title-specific completion detection is deliberately
not added here: roulette clears remain manual unless a separately validated
detector is implemented.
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


def configure_console_encoding() -> None:
    """Keep Windows build logs printable even when tools emit non-ACP text."""
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure:
            try:
                reconfigure(errors="backslashreplace")
            except (OSError, ValueError):
                pass


def emit(message: str) -> None:
    print(message, flush=True)


def run(command: list[str], cwd: pathlib.Path, env: dict[str, str] | None = None) -> None:
    emit("$ " + " ".join(command))
    process = subprocess.Popen(
        command,
        cwd=str(cwd),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )
    assert process.stdout is not None
    for line in process.stdout:
        print(line, end="", flush=True)
    code = process.wait()
    if code:
        raise RuntimeError(f"Command failed with exit code {code}: {command[0]}")


def find_bash() -> str:
    candidates = [os.environ.get("BASH", ""), shutil.which("bash") or "", shutil.which("bash.exe") or ""]
    if os.name == "nt":
        roots = [
            os.environ.get("ProgramFiles", "C:/Program Files"),
            os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"),
        ]
        local_app_data = os.environ.get("LOCALAPPDATA")
        if local_app_data:
            roots.append(str(pathlib.Path(local_app_data) / "Programs"))
        for root in roots:
            candidates.extend((
                str(pathlib.Path(root) / "Git" / "bin" / "bash.exe"),
                str(pathlib.Path(root) / "Git" / "usr" / "bin" / "bash.exe"),
            ))
    for candidate in candidates:
        if candidate and pathlib.Path(candidate).is_file():
            return str(pathlib.Path(candidate).resolve())
    raise RuntimeError("Bash was not found. Install Git for Windows (including Git Bash) and retry the SNES build.")


def project_slug(display_name: str) -> str:
    return re.sub(r"[^A-Za-z0-9]+", "", display_name.title()) or "SnesGame"


def tool_path(path: pathlib.Path) -> str:
    """Use CMake/MSYS-friendly slash paths while retaining native cwd paths."""
    return str(path).replace("\\", "/")


def sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def configure_rust_build_environment(env: dict[str, str]) -> None:
    """Expose Rustup's Cargo to GUI-launched builds and select MSVC's linker."""
    cargo = shutil.which("cargo", path=env.get("PATH"))
    cargo_homes: list[pathlib.Path] = []
    if env.get("CARGO_HOME"):
        cargo_homes.append(pathlib.Path(env["CARGO_HOME"]))
    for variable in ("HOME", "USERPROFILE"):
        if env.get(variable):
            cargo_homes.append(pathlib.Path(env[variable]) / ".cargo")
    try:
        cargo_homes.append(pathlib.Path.home() / ".cargo")
    except (OSError, RuntimeError):
        pass

    if not cargo:
        executable_names = ("cargo.exe", "cargo") if os.name == "nt" else ("cargo",)
        seen: set[pathlib.Path] = set()
        for cargo_home in cargo_homes:
            if cargo_home in seen:
                continue
            seen.add(cargo_home)
            for executable in executable_names:
                candidate = cargo_home / "bin" / executable
                if candidate.is_file() and (os.name == "nt" or os.access(candidate, os.X_OK)):
                    cargo = str(candidate)
                    current_path = env.get("PATH", "")
                    env["PATH"] = str(candidate.parent) + (os.pathsep + current_path if current_path else "")
                    break
            if cargo:
                break

    if not cargo:
        raise RuntimeError(
            "Cargo was not found on PATH or in the standard Rustup install location "
            "(~/.cargo/bin). Install Rust with rustup (https://rustup.rs/), then restart "
            "Retro Roulette and retry the SNES build."
        )
    emit(f"Using Cargo for Rust builds: {pathlib.Path(cargo).resolve()}")

    if os.name == "nt":
        compiler = shutil.which("cl.exe", path=env.get("PATH"))
        if not compiler:
            raise RuntimeError("MSVC cl.exe was not found in the native build worker PATH.")
        linker = pathlib.Path(compiler).with_name("link.exe")
        if not linker.is_file():
            raise RuntimeError(f"The matching MSVC linker is missing beside cl.exe: {linker}")
        linker = linker.resolve()
        env["CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER"] = str(linker)
        emit(f"Using MSVC linker for Rust builds: {linker}")


def writable_framework(source: pathlib.Path, cache: pathlib.Path, revision: str) -> pathlib.Path:
    marker = cache / ".retro-roulette-framework-ref"
    if marker.is_file() and marker.read_text(encoding="ascii").strip() == revision and \
            (cache / "runner" / "runner.cmake").is_file():
        return cache
    if cache.exists():
        shutil.rmtree(cache)
    temporary = cache.with_name(cache.name + ".copying")
    if temporary.exists():
        shutil.rmtree(temporary)
    ignore = shutil.ignore_patterns(
        ".git", ".github", "docs", "tests", "_triage", "cosim", "fuzz",
        "__pycache__", "*.pyc", "target",
    )
    temporary.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, temporary, ignore=ignore)
    (temporary / ".retro-roulette-framework-ref").write_text(revision + "\n", encoding="ascii")
    temporary.rename(cache)
    return cache


def expected_project_hash(identity: pathlib.Path) -> str:
    for line in identity.read_text(encoding="utf-8").splitlines():
        match = re.match(r"\s*expected_sha256\s*=\s*[\"']?([0-9a-fA-F]{64})", line)
        if match:
            return match.group(1).lower()
    raise RuntimeError("The generated project has no pinned ROM SHA-256 in rom_identity.txt.")


def main() -> int:
    configure_console_encoding()
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom", required=True, type=pathlib.Path)
    parser.add_argument("--projects-root", required=True, type=pathlib.Path)
    parser.add_argument("--framework-root", required=True, type=pathlib.Path)
    parser.add_argument("--framework-cache", required=True, type=pathlib.Path)
    parser.add_argument("--framework-ref", required=True)
    parser.add_argument("--display-name", required=True)
    parser.add_argument("--result", required=True, type=pathlib.Path)
    parser.add_argument("--generate-only", action="store_true")
    args = parser.parse_args()
    if sys.version_info < (3, 11):
        raise RuntimeError("SNESRecomp generation needs Python 3.11 or newer.")

    rom = args.rom.resolve(strict=True)
    projects_root = args.projects_root.resolve()
    framework_source = args.framework_root.resolve(strict=True)
    framework_cache = args.framework_cache.resolve()
    result_path = args.result.resolve()
    if not (framework_source / "runner" / "runner.cmake").is_file():
        raise RuntimeError(f"Pinned SNESRecomp source is incomplete: {framework_source}")
    wizard = framework_source / "tools" / "new_project" / "setup_project.sh"
    if not wizard.is_file():
        raise RuntimeError("The bundled SNESRecomp project wizard is missing.")
    bash = find_bash()
    project_name = project_slug(args.display_name) + "SNESRecomp"
    project = projects_root / project_name
    if not project.exists() and not shutil.which("git"):
        raise RuntimeError("Git is required to initialize a local SNES game project.")
    cmake = shutil.which("cmake")
    if not args.generate_only and not cmake:
        raise RuntimeError("CMake was not found. Install CMake and a C/C++ build toolchain, then retry.")
    framework = writable_framework(framework_source, framework_cache, args.framework_ref)
    if not (framework / "runner" / "runner.cmake").is_file():
        raise RuntimeError(f"Writable SNESRecomp build cache is incomplete: {framework}")
    projects_root.mkdir(parents=True, exist_ok=True)
    rom_digest = sha256(rom)
    marker = project / ".retro-roulette-rom-sha256"

    if not (project / "CMakeLists.txt").is_file():
        if project.exists():
            raise RuntimeError(f"Refusing to overwrite an incomplete project directory: {project}")
        run([
            bash,
            tool_path(wizard),
            "--rom", tool_path(rom),
            "--dir", tool_path(projects_root),
            "--name", args.display_name,
            "--players", "1",
            "--no-recomp-ui",
            "--no-netplay",
            "--no-ci",
            "--no-fetch-boxart",
            "--no-github",
            "--no-submodules",
            "--no-generate",
            "--no-build",
            "--yes",
        ], projects_root)
        marker.write_text(rom_digest + "\n", encoding="ascii")

    if not (project / "CMakeLists.txt").is_file():
        raise RuntimeError(f"The SNES project scaffold did not create {project}")
    if not marker.is_file() or marker.read_text(encoding="ascii").strip().lower() != rom_digest:
        raise RuntimeError("This build directory is already associated with a different ROM image.")
    if expected_project_hash(project / "rom_identity.txt") != rom_digest:
        raise RuntimeError("The generated project identity does not match the imported ROM; refusing to build stale output.")

    env = os.environ.copy()
    env["SNESRECOMP_ROOT"] = tool_path(framework)
    configure_rust_build_environment(env)
    run([bash, tool_path(project / "tools" / "regen.sh"), "--rom", tool_path(rom)], project, env)
    generated_dir = project / "src" / "gen"
    generated_manifest = generated_dir / ".retro-roulette-rom-sha256"
    generated_manifest.write_text(rom_digest + "\n", encoding="ascii")
    if args.generate_only:
        payload = {"project": str(project), "generated": str(generated_dir), "rom_sha256": rom_digest}
    else:
        # Keep MSBuild's intermediate/TLog paths short. The source tree sits
        # under a game/flavor-specific AppData directory, so nesting `build`
        # beneath the long project name can exceed MSBuild's path handling.
        build = projects_root / "b"
        emit(f"Using shortened CMake build directory: {build}")
        run([
            cmake, "-S", tool_path(project), "-B", tool_path(build),
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DSNESRECOMP_ROOT={tool_path(framework)}",
        ], project, env)
        run([cmake, "--build", tool_path(build), "--config", "Release", "--parallel", "2"], project, env)
        executable_name = project_name + (".exe" if os.name == "nt" else "")
        candidates = [build / "Release" / executable_name, build / executable_name]
        executable = next((candidate for candidate in candidates if candidate.is_file()), None)
        if executable is None:
            raise RuntimeError(f"Build finished without producing {executable_name} under {build}")
        payload = {
            "project": str(project),
            "generated": str(generated_dir),
            "executable": str(executable.resolve()),
            "rom_sha256": rom_digest,
        }

    result_path.parent.mkdir(parents=True, exist_ok=True)
    result_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    emit("Retro Roulette SNES result: " + json.dumps(payload, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"SNES build failed: {exc}", file=sys.stderr, flush=True)
        raise SystemExit(1)
