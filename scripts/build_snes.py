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
import tempfile
import urllib.request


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


def install_rustup_toolchain(env: dict[str, str], cargo_home: pathlib.Path) -> None:
    """Install Rustup's minimal stable toolchain for this user when needed."""
    if os.name == "nt":
        raise RuntimeError(
            "Cargo is missing from the Windows native-build environment. Close and reopen "
            "Retro Roulette so its Rustup setup can update PATH, then retry."
        )

    rustup = shutil.which("rustup", path=env.get("PATH"))
    rustup_candidate = cargo_home / "bin" / "rustup"
    if not rustup and rustup_candidate.is_file() and os.access(rustup_candidate, os.X_OK):
        rustup = str(rustup_candidate)

    if rustup:
        install_cwd = pathlib.Path(env.get("HOME") or env.get("USERPROFILE") or pathlib.Path.home())
        emit("Rustup is installed; installing its minimal stable toolchain for this user.")
        run([rustup, "toolchain", "install", "stable", "--profile", "minimal"], install_cwd, env)
        run([rustup, "default", "stable"], install_cwd, env)
        return

    installer_url = "https://sh.rustup.rs"
    emit(f"Rust/Cargo is missing. Downloading the official Rustup installer from {installer_url}")
    request = urllib.request.Request(installer_url, headers={"User-Agent": "RetroRoulette native build"})
    with urllib.request.urlopen(request, timeout=60) as response:
        installer = response.read(2 * 1024 * 1024 + 1)
    if len(installer) > 2 * 1024 * 1024:
        raise RuntimeError("The Rustup installer download was unexpectedly large; refusing to run it.")
    if not installer.startswith(b"#!/bin/sh"):
        raise RuntimeError("The Rustup installer response was not a shell script; refusing to run it.")

    with tempfile.TemporaryDirectory(prefix="retro-roulette-rustup-") as temp_dir:
        installer_path = pathlib.Path(temp_dir) / "rustup-init.sh"
        installer_path.write_bytes(installer)
        emit("Installing Rustup and the minimal stable Rust toolchain for this user. This may take several minutes.")
        install_cwd = pathlib.Path(env.get("HOME") or env.get("USERPROFILE") or pathlib.Path.home())
        run([
            "/bin/sh", str(installer_path), "-y", "--profile", "minimal",
            "--default-toolchain", "stable", "--no-modify-path",
        ], install_cwd, env)


def configure_rust_build_environment(env: dict[str, str]) -> None:
    """Find or bootstrap Cargo for GUI-launched builds and select MSVC's linker."""
    home = env.get("HOME") or env.get("USERPROFILE")
    if not home:
        home = str(pathlib.Path.home())
    cargo_home = pathlib.Path(env.get("CARGO_HOME") or (pathlib.Path(home) / ".cargo"))
    env["CARGO_HOME"] = str(cargo_home)

    cargo = shutil.which("cargo", path=env.get("PATH"))
    cargo_homes = [cargo_home]
    default_cargo_home = pathlib.Path(home) / ".cargo"
    if default_cargo_home not in cargo_homes:
        cargo_homes.append(default_cargo_home)

    def discover_cargo() -> str | None:
        found = shutil.which("cargo", path=env.get("PATH"))
        if found:
            return found
        executable_names = ("cargo.exe", "cargo") if os.name == "nt" else ("cargo",)
        for candidate_home in cargo_homes:
            for executable in executable_names:
                candidate = candidate_home / "bin" / executable
                if candidate.is_file() and (os.name == "nt" or os.access(candidate, os.X_OK)):
                    path = str(candidate.parent)
                    current_path = env.get("PATH", "")
                    env["PATH"] = path + (os.pathsep + current_path if current_path else "")
                    return str(candidate)
        return None

    cargo = discover_cargo()
    if not cargo:
        install_rustup_toolchain(env, cargo_home)
        cargo = discover_cargo()
    if not cargo:
        raise RuntimeError(
            f"Rustup finished but Cargo was not created in {cargo_home / 'bin'}. "
            "Check the Rustup output above and retry the native build."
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


_FRAMEWORK_PATCH_REVISION = "rr-wai-unwind-1"


def patch_framework_wai_unwind(framework: pathlib.Path) -> None:
    """Let a WAI in nested interpreted code unwind to the frame scheduler.

    Some generated AOT call paths enter LLE without their own scheduler yield
    contract. A WAI there otherwise behaves like an ordinary opcode and a
    WAI/BRA idle loop spins until the interpreter's million-step safety cap.
    The owning frame scheduler can resume at the WAI continuation and service
    hardware time/interrupts normally.
    """
    bridge = framework / "runner" / "src" / "snes" / "interp_bridge.c"
    source = bridge.read_text(encoding="utf-8")
    old = """        if (in.waiting) {
            in.waiting = false;
            if (auto_quiescent || yield_pc) {
                lle_resume_set(((uint32_t)in.k << 16) | in.pc, INTERP_RESUME_SITE_WAI, in.sp);
                s_lle_wai_yield = 1;
                sync_interp_to_cpu(&in, cpu);
                bridge_apu_flush(cpu);
                return 1;
            }
        }
"""
    new = """        if (in.waiting) {
            in.waiting = false;
            if (auto_quiescent || yield_pc) {
                lle_resume_set(((uint32_t)in.k << 16) | in.pc, INTERP_RESUME_SITE_WAI, in.sp);
                s_lle_wai_yield = 1;
                sync_interp_to_cpu(&in, cpu);
                bridge_apu_flush(cpu);
                return 1;
            }
            /* A nested fallback (yield_pc == 0) inside the frame scheduler
             * cannot spin in a WAI loop: the host is below this call stack and
             * must advance hardware time before the guest can wake. Hand the
             * post-WAI continuation outward; the scheduler's own interpreter
             * frame will observe WAI and publish its resume point. Do not
             * unwind architectural interrupt handlers, which have their own
             * RTI boundary and cannot be suspended this way. */
            if (!stop_on_rti && s_lle_sched_depth > 0 &&
                s_interp_bridge_depth > 1) {
                return bridge_cooperative_yield(
                    cpu, &in, ((uint32_t)in.k << 16) | in.pc, 0,
                    INTERP_RESUME_SITE_WAI);
            }
        }
"""
    count = source.count(old)
    if count != 1:
        raise RuntimeError(
            f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one WAI bridge block in {bridge}, found {count}"
        )
    bridge.write_text(source.replace(old, new), encoding="utf-8")


def writable_framework(source: pathlib.Path, cache: pathlib.Path, revision: str) -> pathlib.Path:
    effective_revision = f"{revision}-{_FRAMEWORK_PATCH_REVISION}"
    marker = cache / ".retro-roulette-framework-ref"
    if marker.is_file() and marker.read_text(encoding="ascii").strip() == effective_revision and \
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
    patch_framework_wai_unwind(temporary)
    (temporary / ".retro-roulette-framework-ref").write_text(effective_revision + "\n", encoding="ascii")
    temporary.rename(cache)
    emit(f"Applied SNES runtime compatibility patch: {_FRAMEWORK_PATCH_REVISION}")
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
