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
import contextlib
import hashlib
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import urllib.request

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import patch_scope  # noqa: E402  (needs the path above)


def rmtree_safe(path: pathlib.Path) -> None:
    """Remove a directory tree even if Windows marked files read-only."""
    def clear_readonly(func, target, _exc_info) -> None:
        try:
            os.chmod(target, stat.S_IWRITE | stat.S_IREAD)
        except OSError:
            pass
        func(target)

    if sys.version_info >= (3, 12):
        def on_exc(func, target, _exc) -> None:
            clear_readonly(func, target, None)
        shutil.rmtree(path, onexc=on_exc)
    else:
        shutil.rmtree(path, onerror=clear_readonly)


def configure_console_encoding() -> None:
    """Keep Windows build logs printable even when tools emit non-ACP text."""
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure:
            try:
                reconfigure(errors="backslashreplace")
            except (OSError, ValueError):
                pass


def build_jobs() -> str:
    """How many compilation jobs a native build gets.

    The SNES helper hardcoded this to 2 and the launcher did the same for NES,
    which left every native build using a fraction of the machine. Genesis
    already sized itself to the CPU. RR_BUILD_JOBS overrides.
    """
    requested = os.environ.get("RR_BUILD_JOBS", "").strip()
    if requested.isdigit() and int(requested) > 0:
        return requested
    return str(max(2, min(os.cpu_count() or 2, 16)))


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


# Runtime compatibility patches applied on top of the pinned framework.
#
# This used to be one revision for the whole console, and bumping it retired
# every SNES build -- repairing Donkey Kong Country 3 meant re-running the
# recompiler for all twenty-five titles. The revision survived because nothing
# declared what a patch was *for*: a module that only ever runs when
# ``RR_DKC3_TARGET_LEVEL`` is set was indistinguishable from one that changes
# how every ROM is generated.
#
# Each patch now declares a scope in ``_PATCH_SCOPES``: CORE (every title, the
# default and what the old global revision meant) or an explicit list of titles.
# ``_snv_registry()`` reads every patch function, derives a per-game fingerprint
# from the patches that apply, and reports it in the result JSON. A change to a
# title-scoped patch therefore rebuilds that title and nothing else, while a
# change to a CORE patch still rebuilds everything -- the guard rail that stops
# a fix from silently never reaching a game.
#
# See scripts/patch_scope.py for the rules, including ``rr-scope:`` markers for
# splitting one shared function into per-title sections.
#
# The revision is kept, and still bumps, because a deliberate "rebuild
# everything" is occasionally the right answer. It is no longer the only lever.
_FRAMEWORK_PATCH_REVISION = "rr-spc-lost-76"

#: Titles in ``src/rom_catalog.cpp`` with console "SNES", in catalog order.
#: ``tests/patch_scope_test.py`` fails if this drifts from the catalog.
SNES_TITLES = (
    "Donkey Kong Country",
    "Super Mario World",
    "Super Mario World 2: Yoshi’s Island",
    "Teenage Mutant Ninja Turtles IV: Turtles in Time",
    "Super Bomberman",
    "Super Bomberman 2",
    "Super Bomberman 3",
    "Super Bomberman 4",
    "Super Bomberman 5",
    "Arkanoid: Doh It Again",
    "Bust-A-Move",
    "Contra III: The Alien Wars",
    "Donkey Kong Country 2: Diddy’s Kong Quest",
    "Donkey Kong Country 3: Dixie Kong’s Double Trouble!",
    "Mega Man 7",
    "Mega Man X",
    "Mega Man X2",
    "Mega Man X3",
    "The Jungle Book",
    "The Lion King",
    "Kirby Super Star",
    "Kirby’s Dream Course",
    "Super Castlevania IV",
    "Super Ghouls ’N Ghosts",
    "Super Mario All-Stars",
)

#: Scope of every patch function. Anything not listed is CORE, deliberately:
#: forgetting to annotate a patch makes too many games rebuild, never too few.
_PATCH_SCOPES = {
    # ── title-hosted modules: each one only ever runs under its own
    # RR_<TITLE>_TARGET_* variable, so it cannot affect another title's build.
    "patch_framework_smw_host": ["Super Mario World"],
    "patch_framework_yi_host": ["Super Mario World 2: Yoshi’s Island"],
    "patch_framework_tmnt4_stage": ["Teenage Mutant Ninja Turtles IV: Turtles in Time"],
    "patch_framework_tmnt4_store_filter": [
        "Teenage Mutant Ninja Turtles IV: Turtles in Time"],
    "patch_framework_tmnt4_load_filter": [
        "Teenage Mutant Ninja Turtles IV: Turtles in Time"],
    "patch_framework_dkc_host": [
        "Donkey Kong Country",
        "Donkey Kong Country 2: Diddy’s Kong Quest",
        "Donkey Kong Country 3: Dixie Kong’s Double Trouble!",
    ],
    "patch_framework_the_jungle_book_host": ["The Jungle Book"],
    "patch_framework_the_lion_king_host": ["The Lion King"],
    "patch_framework_super_bomberman_host": [
        "Super Bomberman", "Super Bomberman 2", "Super Bomberman 3",
        "Super Bomberman 4", "Super Bomberman 5",
    ],
    # Arkanoid, Bust-A-Move, Contra III, the Mega Man titles, Kirby Super Star,
    # Kirby's Dream Course, Castlevania IV and the Mega Man X trilogy all live
    # in one function, so it is CORE-shaped by necessity -- its sections are
    # separated by ``rr-scope:`` markers inside the module source instead.
    # ── framework seams that every title compiles and runs
    # (apu_port_ring carries the rr-spc-lost instrumentation; block_move_filters
    # gives the store/load hooks their permission to rewrite a value).
}

#: Human-readable names, used in rebuild reasons the launcher shows.
_PATCH_LABELS = {
    "patch_framework_apu_port_ring": "APU port ring / SPC trace",
    "patch_framework_apu_handshake": "APU handshake",
    "patch_framework_apu_write_lockstep": "APU write lockstep",
    "patch_framework_apu_f1_drain": "APU port drain",
    "patch_framework_apu_poll_trace": "APU poll trace",
    "patch_framework_block_move_filters": "WRAM move filters",
    "patch_framework_dkc_host": "DKC host module",
    "patch_framework_smw_host": "SMW host module",
    "patch_framework_new_snes_host": "hosted arcade titles",
    "patch_framework_viewer_effects": "viewer effects runtime",
}


def _snes_registry(ref: str = "") -> "patch_scope.Registry":
    """One ``Registry`` describing every patch this helper applies.

    Built by reading the module, so a patch function that exists is registered
    and one that was renamed cannot be silently dropped from the fingerprint.
    """
    registry = patch_scope.Registry("SNES", ref, _FRAMEWORK_PATCH_REVISION)
    for name, function in sorted(globals().items()):
        if not name.startswith("patch_framework_") or not callable(function):
            continue
        registry.add(
            name,
            _PATCH_SCOPES.get(name, patch_scope.CORE),
            _FRAMEWORK_PATCH_REVISION,
            function,
            _PATCH_LABELS.get(name, name.removeprefix("patch_framework_")),
        )
    return registry


def patch_framework_wai_unwind(framework: pathlib.Path) -> None:
    """Yield WAI from nested code and suspend/resume WAI-blocked IRQ handlers."""
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """         * Only yield from scheduler/quiescent runs — never from a host
         * interrupt handler (stop_on_rti), where nested delivery isn't set up. */
""",
        """         * Scheduler and interrupt hosts preserve their respective
         * continuations when WAI yields back to them. */
""",
    )
    replace_once(
        "runner/src/snes/interp_bridge.c",
        """        if (in.waiting) {
            in.waiting = false;
            if (auto_quiescent || yield_pc) {
                lle_resume_set(((uint32_t)in.k << 16) | in.pc, INTERP_RESUME_SITE_WAI, in.sp);
                s_lle_wai_yield = 1;
                sync_interp_to_cpu(&in, cpu);
                bridge_apu_flush(cpu);
                return 1;
            }
        }
""",
        """        if (in.waiting) {
            in.waiting = false;
            if (auto_quiescent || yield_pc || stop_on_rti) {
                static unsigned s_wai_trace_sched;
                static unsigned s_wai_trace_interrupt;
                unsigned *trace_budget = stop_on_rti ? &s_wai_trace_interrupt
                                                     : &s_wai_trace_sched;
                /* Separate budgets: a guest that yields once per frame from
                 * the mainline must not exhaust the trace before the
                 * interrupt host reports its own WAI continuation. */
                if (getenv("RR_VERBOSE") &&
                    *trace_budget < (stop_on_rti ? 48u : 128u)) {
                    (*trace_budget)++;
                    fprintf(stderr,
                            "[wai_trace] kind=%s entry=$%06X pc=$%06X "
                            "resume=$%06X stop_on_rti=%d sched=%d depth=%d "
                            "sp=$%04X cycles=%llu\\n",
                            stop_on_rti ? "interrupt" :
                                (auto_quiescent ? "scheduler" : "yield"),
                            (unsigned)entry_pc24, (unsigned)pc_before,
                            (unsigned)(((uint32_t)in.k << 16) | in.pc),
                            stop_on_rti, s_lle_sched_depth,
                            s_interp_bridge_depth, (unsigned)in.sp,
                            (unsigned long long)cpu->master_cycles);
                }
                /* The interrupt host retains the architectural stack frame
                 * and resumes this continuation on the next wake event. */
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
             * frame will observe WAI and publish its resume point. */
            if (s_lle_sched_depth > 0 && s_interp_bridge_depth > 1) {
                return bridge_cooperative_yield(
                    cpu, &in, ((uint32_t)in.k << 16) | in.pc, 0,
                    INTERP_RESUME_SITE_WAI);
            }
        }
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """        if (s_cap_reports < 32) {
            const uint32_t last_pc = ((uint32_t)in.k << 16) | in.pc;
            s_cap_reports++;
            fprintf(stderr,
""",
        """        if (s_cap_reports < 32) {
            const uint32_t last_pc = ((uint32_t)in.k << 16) | in.pc;
            s_cap_reports++;
            if (getenv("RR_VERBOSE")) {
                fprintf(stderr,
                        "[interp_context] entry=$%06X depth=%d sched=%d "
                        "stop_on_rti=%d yield_pc=$%06X cycles=%llu\\n",
                        (unsigned)entry_pc24, s_interp_bridge_depth,
                        s_lle_sched_depth, stop_on_rti, (unsigned)yield_pc,
                        (unsigned long long)cpu->master_cycles);
            }
            fprintf(stderr,
""",
    )
    replace_once(
        "runner/src/snes/interp_bridge.c",
        """    ppudma_note_interrupt(g_snes && g_snes->inNmi);
    return interp_bridge_run_ex2(cpu, entry_pc24, cpu->S, NULL, NULL,
                                 0, 0, 0, 0, NULL, 0, 1);
""",
        """    ppudma_note_interrupt(g_snes && g_snes->inNmi);
    static unsigned s_interrupt_trace_count;
    const int trace = getenv(\"RR_VERBOSE\") != NULL &&
                      s_interrupt_trace_count < 128;
    if (trace) {
        s_interrupt_trace_count++;
        fprintf(stderr,
                \"[interrupt_trace] begin kind=%s vector=$%06X sp=$%04X \"
                \"I=%u cycles=%llu\\n\",
                g_snes && g_snes->inNmi ? \"NMI\" : \"IRQ\",
                (unsigned)entry_pc24, (unsigned)cpu->S,
                (unsigned)cpu->_flag_I,
                (unsigned long long)cpu->master_cycles);
    }
    const int result = interp_bridge_run_ex2(
        cpu, entry_pc24, cpu->S, NULL, NULL, 0, 0, 0, 0, NULL, 0, 1);
    if (trace) {
        fprintf(stderr,
                \"[interrupt_trace] end kind=%s vector=$%06X result=%d \"
                \"wai_pending=%d resume=$%06X sp=$%04X cycles=%llu\\n\",
                g_snes && g_snes->inNmi ? \"NMI\" : \"IRQ\",
                (unsigned)entry_pc24, result, s_lle_wai_yield,
                (unsigned)s_lle_resume_pc24, (unsigned)cpu->S,
                (unsigned long long)cpu->master_cycles);
    }
    return result;
""",
    )
    replace_once(
        "runner/src/snes/interp_bridge.h",
        """/* True if the most recent auto-quiescent yield was a 65816 WAI. The host
 * should deliver NMI/IRQ before resuming at interp_bridge_lle_resume_pc().
 * Sticky until read (then cleared). */
""",
        """/* True if the most recent scheduler or interrupt-handler yield was a
 * 65816 WAI. Resume at interp_bridge_lle_resume_pc() after the wake event.
 * Sticky until read (then cleared). */
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        "#include \"snes/dma.h\"\n",
        "#include \"snes/cart.h\"\n#include \"snes/dma.h\"\n",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """static uint32_t s_resume_pc;
static SnesGenericBootPolicy s_boot;
""",
        """static uint32_t s_resume_pc;
static uint32_t s_interrupt_resume_pc;
static uint16_t s_interrupt_entry_s;
static bool s_interrupt_suspended;
static SnesGenericBootPolicy s_boot;
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """static void run_interrupt(uint32_t vector, uint64_t frame_end) {
    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
    interp_bridge_set_master_deadline(frame_end);
    (void)interp_bridge_run_interrupt(&g_cpu, vector);
    /* Clearing matters: a deadline left armed stays true for every AOT block
     * prologue afterwards, which turns every compiled body into an immediate
     * yield-unwind. */
    interp_bridge_set_master_deadline(0);
    {
        uint32_t resume = interp_bridge_lle_resume_pc();
        if (resume) s_resume_pc = resume;
    }
}
""",
        """static void run_interrupt(uint32_t vector, uint64_t frame_end) {
    const bool resuming = s_interrupt_suspended;
    const uint16_t entry_s = resuming ? s_interrupt_entry_s : g_cpu.S;
    if (resuming) {
        vector = s_interrupt_resume_pc;
    } else {
        s_interrupt_entry_s = g_cpu.S;
        cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
    }
    interp_bridge_set_master_deadline(frame_end);
    const int completed = interp_bridge_run_interrupt(&g_cpu, vector);
    /* Clearing matters: a deadline left armed stays true for every AOT block
     * prologue afterwards, which turns every compiled body into an immediate
     * yield-unwind. */
    interp_bridge_set_master_deadline(0);
    const int took_wai = interp_bridge_lle_took_wai();
    if (took_wai && g_cpu.S == entry_s) {
        /* A handler that has restored its entry stack before WAI is using the
         * wait as a cooperative frame boundary, not a suspended IRQ frame. */
        s_interrupt_suspended = false;
        s_interrupt_resume_pc = 0;
        s_interrupt_entry_s = 0;
    } else if (took_wai) {
        s_interrupt_suspended = true;
        s_interrupt_resume_pc = interp_bridge_lle_resume_pc();
        s_interrupt_entry_s = entry_s;
    } else if (resuming && completed) {
        s_interrupt_suspended = false;
        s_interrupt_resume_pc = 0;
        s_interrupt_entry_s = 0;
    } else if (!resuming && completed) {
        uint32_t resume = interp_bridge_lle_resume_pc();
        if (resume) s_resume_pc = resume;
        s_interrupt_entry_s = 0;
    }
}
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """    for (slice = 0; slice < GFD_MAX_SLICES_PER_FRAME; slice++) {
        if (g_cpu.master_cycles >= frame_end) break;
        interp_bridge_set_master_deadline(frame_end);
""",
        """    for (slice = 0; slice < GFD_MAX_SLICES_PER_FRAME; slice++) {
        if (g_cpu.master_cycles >= frame_end) break;
        if (s_interrupt_suspended) {
            if (g_snes->inIrq) {
                run_interrupt(irq_vector(), frame_end);
                continue;
            }
            g_cpu.master_cycles = frame_end;
            snes_sync_master_clock(g_snes, frame_end);
            cart_sync_coprocessors(g_snes->cart, frame_end);
            break;
        }
        interp_bridge_set_master_deadline(frame_end);
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """            g_snes->inIrq = true;
            cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
            (void)interp_bridge_run_interrupt(&g_cpu, irq_vector());
            g_snes->inIrq = false;
            {
                uint32_t resume = interp_bridge_lle_resume_pc();
                if (resume) s_resume_pc = resume;
            }
""",
        """            g_snes->inIrq = true;
            run_interrupt(irq_vector(), g_cpu.master_cycles +
                          GFD_MASTER_CYCLES_PER_FRAME);
            g_snes->inIrq = false;
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """    s_resume_pc = 0;
}

const RtlGameInfo *snes_generic_frame_driver_game_info""",
        """    s_resume_pc = 0;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_suspended = false;
}

const RtlGameInfo *snes_generic_frame_driver_game_info""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        "#include <stdbool.h>\n#include <stdint.h>\n",
        "#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n",
    )
    replace_once(
        "runner/src/beam_frame_driver.h",
        "void snes_beam_frame_driver_get_position(uint32_t *pc, bool *wai);\nvoid snes_beam_frame_driver_set_position(uint32_t pc, bool wai);\n",
        "void snes_beam_frame_driver_get_position(uint32_t *pc, bool *wai);\nvoid snes_beam_frame_driver_set_position(uint32_t pc, bool wai);\nvoid snes_beam_frame_driver_get_interrupt(uint32_t *pc, bool *suspended, uint16_t *entry_s, bool *wake_armed);\nvoid snes_beam_frame_driver_set_interrupt(uint32_t pc, bool suspended, uint16_t entry_s, bool wake_armed);\n",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """/* The CPU executed WAI and is halted until an interrupt line asserts. */
static bool s_wai_halted;
""",
        """/* The CPU executed WAI and is halted until an interrupt line asserts. */
static bool s_wai_halted;
/* An interrupt handler may itself execute WAI. Keep its continuation and
 * already-pushed architectural frame until the next interrupt wakes it. */
static uint32_t s_interrupt_resume_pc;
static uint16_t s_interrupt_entry_s;
static bool s_interrupt_suspended;
static bool s_interrupt_wake_armed;
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void run_interrupt(uint32_t vector, uint64_t deadline) {
  /* The beam keeps running through the handler, as on hardware. A held beam
   * cannot satisfy a handler that polls it -- Doom's reads OPVCT to choose its
   * split, then waits for H-blank -- and the handler spins to the step cap.
   * The bridge yields at the instruction that latched the IRQ, so the handler
   * already starts where the real CPU would take it. */
  cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
  interp_bridge_set_master_deadline(deadline);
  (void)interp_bridge_run_interrupt(&g_cpu, vector);
  /* A deadline left armed stays true for every AOT block prologue afterwards
   * and turns each compiled body into an immediate yield. */
  interp_bridge_set_master_deadline(0);
  update_resume_pc();
}
""",
        """static void run_interrupt(uint32_t vector, uint64_t deadline) {
  static unsigned s_trace_count;
  const int trace = getenv("RR_VERBOSE") != NULL && s_trace_count < 128;
  const bool resuming = s_interrupt_suspended;
  const uint16_t entry_s = resuming ? s_interrupt_entry_s : g_cpu.S;
  if (trace) {
    s_trace_count++;
    fprintf(stderr,
            "[interrupt_driver] begin source=%s resume=%d entry=$%06X "
            "guest_pc=$%06X sp=$%04X cycles=%llu deadline=%llu\\n",
            g_snes->inNmi ? "NMI" : "IRQ", resuming,
            (unsigned)(resuming ? s_interrupt_resume_pc : vector),
            (unsigned)s_resume_pc, (unsigned)g_cpu.S,
            (unsigned long long)g_cpu.master_cycles,
            (unsigned long long)deadline);
  }
  if (resuming) {
    vector = s_interrupt_resume_pc;
  } else {
    /* The beam keeps running through the handler, as on hardware. A held beam
     * cannot satisfy a handler that polls it -- Doom's reads OPVCT to choose
     * its split, then waits for H-blank. */
    s_interrupt_entry_s = g_cpu.S;
    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
  }
  interp_bridge_set_master_deadline(deadline);
  const int completed = interp_bridge_run_interrupt(&g_cpu, vector);
  /* A deadline left armed stays true for every AOT block prologue afterwards
   * and turns each compiled body into an immediate yield. */
  interp_bridge_set_master_deadline(0);
  const int took_wai = interp_bridge_lle_took_wai();
  if (took_wai && g_cpu.S == entry_s) {
    /* A handler that restored its entry stack before WAI is using the wait as
     * a cooperative frame boundary, not a suspended IRQ frame. */
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
  } else if (took_wai) {
    s_interrupt_suspended = true;
    s_interrupt_resume_pc = interp_bridge_lle_resume_pc();
    s_interrupt_entry_s = entry_s;
    /* The interrupt that brought us here is not a wake for this WAI. */
    s_interrupt_wake_armed = false;
  } else if (resuming && completed) {
    /* RTI has now consumed the original interrupt frame. Do not replace the
     * interrupted mainline PC with the old handler continuation. */
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
  }
  if (trace)
    fprintf(stderr,
            "[interrupt_driver] end completed=%d wai=%d balanced_wai=%d "
            "suspended=%d continuation=$%06X sp=$%04X cycles=%llu\\n",
            completed, took_wai, took_wai && g_cpu.S == entry_s,
            s_interrupt_suspended,
            (unsigned)s_interrupt_resume_pc, (unsigned)g_cpu.S,
            (unsigned long long)g_cpu.master_cycles);
}
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    if (!s_wai_halted && !irq_wanted()) {
      interp_bridge_set_master_deadline(frame_end);
""",
        """    if (s_interrupt_suspended) {
      if (!irq_line_asserted()) s_interrupt_wake_armed = true;
      if (s_interrupt_wake_armed && irq_line_asserted()) {
        s_wai_halted = false;
        s_interrupt_wake_armed = false;
        run_interrupt(irq_vector(), frame_end);
        continue;
      }
    }
    if (!s_interrupt_suspended && !s_wai_halted && !irq_wanted()) {
      interp_bridge_set_master_deadline(frame_end);
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    if (irq_wanted()) {
      s_wai_halted = false;
""",
        """    if (!s_interrupt_suspended && irq_wanted()) {
      s_wai_halted = false;
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """void snes_beam_frame_driver_reset(void) {
  s_resume_pc = 0;
  s_wai_halted = false;
}
""",
        """void snes_beam_frame_driver_reset(void) {
  s_resume_pc = 0;
  s_wai_halted = false;
  s_interrupt_resume_pc = 0;
  s_interrupt_suspended = false;
  s_interrupt_entry_s = 0;
  s_interrupt_wake_armed = false;
}
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """void snes_beam_frame_driver_set_position(uint32_t pc, bool wai) {
  s_resume_pc = pc;
  s_wai_halted = wai;
}
""",
        """void snes_beam_frame_driver_set_position(uint32_t pc, bool wai) {
  s_resume_pc = pc;
  s_wai_halted = wai;
}

void snes_beam_frame_driver_get_interrupt(uint32_t *pc, bool *suspended,
                                          uint16_t *entry_s,
                                          bool *wake_armed) {
  *pc = s_interrupt_resume_pc;
  *suspended = s_interrupt_suspended;
  *entry_s = s_interrupt_entry_s;
  *wake_armed = s_interrupt_wake_armed;
}

void snes_beam_frame_driver_set_interrupt(uint32_t pc, bool suspended,
                                          uint16_t entry_s,
                                          bool wake_armed) {
  s_interrupt_resume_pc = pc;
  s_interrupt_suspended = suspended;
  s_interrupt_entry_s = entry_s;
  s_interrupt_wake_armed = wake_armed;
}
""",
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        """typedef struct {
  uint32_t magic, size, resume_pc, wai_halted;
} BeamFrameState;
""",
        """typedef struct {
  uint32_t magic, size, resume_pc, wai_halted;
  uint32_t interrupt_resume_pc, interrupt_suspended, interrupt_entry_s;
  uint32_t interrupt_wake_armed;
} BeamFrameState;
""",
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        """      s->wai_halted <= 1 && s->resume_pc <= 0xffffffu &&
      (!s->resume_pc || cpu_pc24_resumable(s->resume_pc));
""",
        """      s->wai_halted <= 1 && s->interrupt_suspended <= 1 &&
      s->interrupt_entry_s <= 0xffffu && s->interrupt_wake_armed <= 1 &&
      s->resume_pc <= 0xffffffu && s->interrupt_resume_pc <= 0xffffffu &&
      (!s->resume_pc || cpu_pc24_resumable(s->resume_pc)) &&
      (!s->interrupt_suspended ||
       cpu_pc24_resumable(s->interrupt_resume_pc));
""",
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        "#define BEAM_STATE_MAGIC 0x31534642u /* BFS1 */",
        "#define BEAM_STATE_MAGIC 0x34534642u /* BFS4 */",
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        'return "beam-frame-state-v1";',
        'return "beam-frame-state-v4";',
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        """  bool wai;
  snes_beam_frame_driver_get_position(&state.resume_pc, &wai);
  state.wai_halted = wai;
""",
        """  bool wai, interrupt_suspended;
  uint16_t interrupt_entry_s;
  bool interrupt_wake_armed;
  snes_beam_frame_driver_get_position(&state.resume_pc, &wai);
  snes_beam_frame_driver_get_interrupt(&state.interrupt_resume_pc,
                                       &interrupt_suspended,
                                       &interrupt_entry_s,
                                       &interrupt_wake_armed);
  state.wai_halted = wai;
  state.interrupt_suspended = interrupt_suspended;
  state.interrupt_entry_s = interrupt_entry_s;
  state.interrupt_wake_armed = interrupt_wake_armed;
""",
    )
    replace_once(
        "runner/src/beam_frame_driver_state.c",
        """  snes_beam_frame_driver_set_position(state.resume_pc, state.wai_halted != 0);
""",
        """  snes_beam_frame_driver_set_position(state.resume_pc, state.wai_halted != 0);
  snes_beam_frame_driver_set_interrupt(state.interrupt_resume_pc,
                                       state.interrupt_suspended != 0,
                                       (uint16_t)state.interrupt_entry_s,
                                       state.interrupt_wake_armed != 0);
""",
    )


FRAME_TRACE_HELPERS = r"""/* Retro Roulette: bounded per-frame display trace (RR_VERBOSE).
 *
 * A picture that alternates between two states every frame is either the guest
 * rewriting the display registers on alternate fields or the host restoring a
 * stale register baseline for one of them. The presented pixels cannot tell the
 * two apart. Print the register baseline the render is about to use and a hash
 * of the pixels it then produced, so consecutive frames can be compared
 * register for register. Host-only instrumentation: it never writes guest
 * state, and it stops after RR_FRAME_TRACE frames (default 240). */
static unsigned s_rr_trace_frame;
static int s_rr_trace_on = -1;
static unsigned s_rr_trace_limit = 240;
static unsigned s_rr_trace_start;

static int rr_frame_trace_enabled(void) {
  if (s_rr_trace_on < 0) {
    const char *limit = getenv("RR_FRAME_TRACE");
    const char *start = getenv("RR_FRAME_TRACE_START");
    s_rr_trace_on = getenv("RR_VERBOSE") != NULL;
    if (limit && *limit) s_rr_trace_limit = (unsigned)strtoul(limit, NULL, 10);
    if (start && *start) s_rr_trace_start = (unsigned)strtoul(start, NULL, 10);
  }
  return s_rr_trace_on;
}

/* Inside the window? The window spans RR_FRAME_TRACE frames from
 * RR_FRAME_TRACE_START, so a title that only misbehaves once its title screen
 * is up can be traced there without printing the boot sequence again. */
static int rr_frame_trace_wanted(void) {
  return rr_frame_trace_enabled() && s_rr_trace_frame >= s_rr_trace_start &&
         s_rr_trace_frame - s_rr_trace_start < s_rr_trace_limit;
}

static void rr_frame_trace_state(const Ppu *ppu, const char *tag) {
  if (!ppu || !rr_frame_trace_wanted())
    return;
  fprintf(stderr,
          "[frame-state] n=%u at=%s inidisp=$%02X tm=$%02X ts=$%02X "
          "bgmode=$%02X cgwsel=$%02X cgadsub=$%02X win=$%02X/$%02X even=%u\n",
          s_rr_trace_frame, tag, (unsigned)ppu->inidisp,
          (unsigned)ppu->screenEnabled[0], (unsigned)ppu->screenEnabled[1],
          (unsigned)ppu->bgmode, (unsigned)ppu->cgwsel, (unsigned)ppu->cgadsub,
          (unsigned)ppu->screenWindowed[0], (unsigned)ppu->screenWindowed[1],
          (unsigned)ppu->evenFrame);
  fflush(stderr);
}

static void rr_frame_trace_pixels(const Ppu *ppu) {
  uint64_t hash = 1469598103934665603ULL;
  size_t i, bytes;
  if (!ppu || !rr_frame_trace_enabled())
    return;
  if (!rr_frame_trace_wanted() || !ppu->renderBuffer || ppu->renderPitch < 256) {
    s_rr_trace_frame++;
    return;
  }
  bytes = (size_t)ppu->renderPitch * 224u;
  for (i = 0; i < bytes; i++) {
    hash ^= ppu->renderBuffer[i];
    hash *= 1099511628211ULL;
  }
  fprintf(stderr, "[frame-pixels] n=%u hash=%016llx pitch=%u\n",
          s_rr_trace_frame++, (unsigned long long)hash,
          (unsigned)ppu->renderPitch);
  fflush(stderr);
}

"""


def patch_framework_frame_state_trace(framework: pathlib.Path) -> None:
    """Trace the display registers and rendered pixels of every frame.

    An image that alternates between two states on consecutive frames has two
    possible owners: the guest, writing different display registers on
    alternate fields, or the host, rendering one of the two frames from a stale
    register baseline. Both look identical in a screenshot pair, so the trace
    records what the renderer itself was given (``[frame-state]``) and what it
    produced from it (``[frame-pixels]``). The answer decides whether the fix
    belongs in the guest's field model or in the raster journal.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    # Beam-aligned driver: the frame most SNES games present here.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """#include <stdbool.h>
#include <stdint.h>
""",
        """#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """void snes_beam_frame_driver_draw_ppu_frame(void) {
  snes_beam_frame_driver_draw_ppu_frame_observed(NULL, NULL);
""",
        FRAME_TRACE_HELPERS + """void snes_beam_frame_driver_draw_ppu_frame(void) {
  snes_beam_frame_driver_draw_ppu_frame_observed(NULL, NULL);
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  snes_set_hdma_beam_enabled(g_snes, false);
  ppu_rasterRenderBegin(g_ppu);
""",
        """  snes_set_hdma_beam_enabled(g_snes, false);
  ppu_rasterRenderBegin(g_ppu);
  rr_frame_trace_state(g_ppu, "raster-baseline");
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    dma_doHdma(g_snes->dma);
  }
  ppu_rasterRenderEnd(g_ppu);
""",
        """    dma_doHdma(g_snes->dma);
  }
  rr_frame_trace_pixels(g_ppu);
  ppu_rasterRenderEnd(g_ppu);
""",
    )

    # Generic frame driver: games that render from their final register state.
    replace_once(
        "runner/src/generic_frame_driver.c",
        """#include <stdio.h>
#include <string.h>
""",
        """#include <stdio.h>
#include <stdlib.h>
#include <string.h>
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """void snes_generic_frame_driver_draw_ppu_frame(void) {
    SimpleHdma hdma_chans[8];
""",
        FRAME_TRACE_HELPERS + """void snes_generic_frame_driver_draw_ppu_frame(void) {
    SimpleHdma hdma_chans[8];
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """    int trigger, line, ch;
""",
        """    int trigger, line, ch;

    rr_frame_trace_state(g_ppu, "final-registers");
""",
    )
    replace_once(
        "runner/src/generic_frame_driver.c",
        """        ppu_runLine(g_ppu, line);
    }
}
""",
        """        ppu_runLine(g_ppu, line);
    }
    rr_frame_trace_pixels(g_ppu);
}
""",
    )


APU_POLL_TRACE_HELPER = r"""/* Retro Roulette: bounded APU-handshake trace (RR_VERBOSE).
 *
 * A guest sound-driver upload polls an APU port waiting for the SPC to
 * acknowledge each byte -- Donkey Kong Country's boot loader is exactly
 * `LDA $2140 / EOR $00 / BNE` in a loop, one poll per byte transferred. When an
 * acknowledgement never arrives the guest spins in that poll until the
 * interpreter's step cap and the picture freezes with no further output, which
 * looks identical to a guest hang.
 *
 * Two shapes of that spin need different evidence. A poll whose value stops
 * changing is the SPC not running, running the wrong code, or having written a
 * value the guest will not accept. A poll whose value keeps CHANGING is a
 * desynchronised handshake: the SPC is alive and writing port 0, just never with
 * the token the guest waits for. So count consecutive reads at one instruction
 * regardless of value, and report both: latches, SPC position, both clocks, and
 * the value histogram. `rr_port_ring_dump` then prints the port events that led
 * here (CPU writes, SPC writes, SPC reads) from the ring kept in apu.c.
 */
static void rr_apu_poll_trace(uint16_t adr, uint8_t value, const CpuState *cpu) {
    static int on = -1;
    static unsigned reports;
    static uint16_t last_adr;
    static uint8_t last_value;
    static unsigned repeats;
    /* Spin tracker: consecutive reads at one instruction, whatever they return. */
    static uint32_t spin_pc;
    static uint16_t spin_adr;
    static unsigned spin_reads, spin_reports, spin_threshold;
    static uint64_t spin_master_start;
    static unsigned long long spin_rd0, spin_wr0;
    static uint8_t spin_val[4];
    static unsigned spin_hits[4], spin_val_count, spin_other;
    const uint32_t pc = (uint32_t)(g_interp816_cur_pc & 0xFFFFFFu);
    if (on < 0) on = getenv("RR_VERBOSE") != NULL;
    if (!on || !g_snes || !g_snes->apu) return;

    if (adr != spin_adr || pc != spin_pc) {
        spin_adr = adr;
        spin_pc = pc;
        spin_reads = 0;
        spin_reports = 0;
        spin_threshold = 4096u;
        spin_val_count = 0;
        spin_other = 0;
        spin_master_start = cpu->master_cycles;
        { void rr_port_event_counts(unsigned long long *, unsigned long long *);
          rr_port_event_counts(&spin_rd0, &spin_wr0); }
    }
    spin_reads++;
    {
        unsigned i;
        for (i = 0; i < spin_val_count; i++)
            if (spin_val[i] == value) break;
        if (i < spin_val_count) {
            spin_hits[i]++;
        } else if (spin_val_count < 4u) {
            spin_val[spin_val_count] = value;
            spin_hits[spin_val_count] = 1;
            spin_val_count++;
        } else {
            spin_other++;
        }
    }
    if (spin_reads >= spin_threshold && spin_reports < 3u) {
        const Apu *apu = g_snes->apu;
        unsigned i;
        unsigned long long rd_now = 0, wr_now = 0;
        { void rr_port_event_counts(unsigned long long *, unsigned long long *);
          rr_port_event_counts(&rd_now, &wr_now); }
        spin_reports++;
        spin_threshold = spin_reads * 8u;
        /* The guest's own comparison target: `LDA $2140 / EOR $00 / BNE`
         * compares against direct-page $00, which the loader keeps the token
         * in. If `expected` is one of the values the latch carries, the poll
         * cannot be stuck; if it is not, the two sides are one token apart and
         * the latch merely looks busy. Both look identical without this. */
        const unsigned dp = (unsigned)cpu->D;
        /* cpu_read8 predates const-correctness and only reads; the trace holds a
         * const pointer because it must not write, so say so once here. */
        CpuState *const readable = (CpuState *)cpu;
        const unsigned expected = (unsigned)cpu_read8(readable, 0, (uint16)(cpu->D + 0));
        const unsigned flag = (unsigned)cpu_read8(readable, 0, (uint16)(cpu->D + 1));
        /* a_seen: the poll has already returned A. If it has, the loop
         * should have fallen through, so the guest is not comparing A and
         * the code window below is the only thing that can say what it
         * compares. If it has not, A is the missing token, by name. */
        int a_seen = 0;
        {
            unsigned k;
            for (k = 0; k < spin_val_count; k++)
                if ((unsigned)(cpu->A & 0xFFu) == (unsigned)spin_val[k])
                    a_seen = 1;
        }
        fprintf(stderr,
                "[apu_spin] pc=$%06X adr=$%04X reads=%u last=$%02X "
                "a=$%04X x=$%04X y=$%04X p=$%02X a_seen=%d "
                "dp=$%04X expected=$%02X flag=$%02X xor=$%02X "
                "in=%02X%02X%02X%02X out=%02X%02X%02X%02X "
                "spc_pc=$%04X spc_clk=%llu master=%llu span=%llu q=%u "
                "spc_rd=%llu spc_wr=%llu\n",
                (unsigned)pc, (unsigned)adr, spin_reads, (unsigned)value,
                (unsigned)cpu->A, (unsigned)cpu->X, (unsigned)cpu->Y,
                (unsigned)cpu->P, a_seen,
                dp, expected, flag, (unsigned)(value ^ expected),
                (unsigned)apu->inPorts[0], (unsigned)apu->inPorts[1],
                (unsigned)apu->inPorts[2], (unsigned)apu->inPorts[3],
                (unsigned)apu->outPorts[0], (unsigned)apu->outPorts[1],
                (unsigned)apu->outPorts[2], (unsigned)apu->outPorts[3],
                apu->spc ? (unsigned)apu->spc->pc : 0u,
                (unsigned long long)apu->portClock,
                (unsigned long long)cpu->master_cycles,
                (unsigned long long)(cpu->master_cycles - spin_master_start),
                (unsigned)apu_portQueueDepth(apu),
                rd_now - spin_rd0, wr_now - spin_wr0,
                (unsigned)apu->ram[apu->spc->pc],
                (unsigned)apu->ram[(uint16_t)(apu->spc->pc + 1u)],
                (unsigned)apu->ram[(uint16_t)(apu->spc->pc + 2u)],
                apu->spc ? (unsigned)apu->spc->y : 0u);
        for (i = 0; i < spin_val_count; i++)
            fprintf(stderr, "[apu_spin] reads saw $%02X x%u\n",
                    (unsigned)spin_val[i], spin_hits[i]);
        if (spin_other)
            fprintf(stderr, "[apu_spin] reads saw %u other values\n", spin_other);
        {
            /* The loop itself, read through the guest bus. Its token (`CMP
             * #$xx`, `EOR $xx`) says which byte the guest waits for; without
             * it the spin line only says that it waits. */
            unsigned k;
            /* 0x20 bytes of run-up, so the loop that feeds the poll --
             * counter bump, block-end test, the store of the token in
             * direct page -- is in the same window as the poll itself.
             * `*` marks the instruction the poll is stuck on. */
            fprintf(stderr, "[apu_spin_code] from=$%06X poll_at=+$20",
                    (unsigned)((pc - 0x20u) & 0xFFFFFFu));
            for (k = 0; k < 64u; k++)
                fprintf(stderr, "%s%02X", (k == 0x20u) ? " *" : " ",
                        (unsigned)snes_read(g_snes,
                                           (pc - 0x20u + k) & 0xFFFFFFu));
            fprintf(stderr, "\n");
            fprintf(stderr, "[apu_spin_code] dp=$%04X", dp);
            for (k = 0; k < 40u; k++)
                fprintf(stderr, " %02X",
                        (unsigned)cpu_read8(readable, 0, (uint16)(cpu->D + k)));
            fprintf(stderr, "\n");
            /* The loader's own words, by name. TMNT IV's uploader keeps the
             * source pointer at dp+$03 (bank:address), the block length at
             * dp+$0C, the read index at dp+$1A, the per-byte counter it sends
             * on port 0 at dp+$20 and the next block's base at dp+$22. A
             * length that is never reached and an index that resets are the
             * difference between one big block and an endless retry, and only
             * these four words say which it is. */
            {
                uint8_t dpb[40];
                for (k = 0; k < 40u; k++)
                    dpb[k] = (uint8_t)cpu_read8(readable, 0, (uint16)(cpu->D + k));
                const unsigned len = dpb[0x0C] | ((unsigned)dpb[0x0D] << 8);
                const unsigned idx = dpb[0x1A] | ((unsigned)dpb[0x1B] << 8);
                fprintf(stderr,
                        "[apu_loader] src=$%02X%02X%02X len=$%04X idx=$%04X "
                        "left=$%04X cnt=$%02X next_base=$%02X%02X\n",
                        (unsigned)dpb[5], (unsigned)dpb[4], (unsigned)dpb[3],
                        len, idx, (unsigned)((len - idx) & 0xFFFFu),
                        (unsigned)dpb[0x20],
                        (unsigned)dpb[0x22], (unsigned)dpb[0x23]);
            }
        }
        fflush(stderr);
        { void rr_port_ring_dump(const char *tag); rr_port_ring_dump("apu_spin"); }
    }

    if (adr != last_adr || value != last_value) {
        last_adr = adr;
        last_value = value;
        repeats = 0;
        return;
    }
    /* A healthy handshake re-reads the same value for a few hundred polls
     * while the SPC consumes the byte; 20,000 without a change is a stall. */
    if (++repeats < 20000u) return;
    if (reports >= 24u) return;
    reports++;
    repeats = 0;
    {
        const Apu *apu = g_snes->apu;
        fprintf(stderr,
                "[apu_poll] adr=$%04X read=$%02X guest_pc=$%06X spc_pc=$%04X "
                "spc_clock=%llu master=%llu in=%02X%02X%02X%02X "
                "out=%02X%02X%02X%02X\n",
                (unsigned)adr, (unsigned)value,
                (unsigned)(g_interp816_cur_pc & 0xFFFFFFu),
                apu->spc ? (unsigned)apu->spc->pc : 0u,
                (unsigned long long)apu->portClock,
                (unsigned long long)cpu->master_cycles,
                (unsigned)apu->inPorts[0], (unsigned)apu->inPorts[1],
                (unsigned)apu->inPorts[2], (unsigned)apu->inPorts[3],
                (unsigned)apu->outPorts[0], (unsigned)apu->outPorts[1],
                (unsigned)apu->outPorts[2], (unsigned)apu->outPorts[3]);
        fflush(stderr);
    }
}

/* The single funnel every guest read of $2140-$2143 passes through, whatever
 * executes it: the interpreter, a recompiled block, or a helper. Hooking the
 * interpreter's read path alone missed a title whose loader runs as recompiled
 * code -- the trace stayed silent while the guest spun. */
void rr_apu_read_observe(uint16_t adr, uint8_t value) {
    extern CpuState g_cpu;
    rr_apu_poll_trace(adr, value, &g_cpu);
}

"""


def patch_framework_field_baseline(framework: pathlib.Path) -> None:
    """Take a field's register baseline where the picture starts, not mid-vblank.

    The raster journal rebuilds a frame-model host's picture from two things: the
    register file at the field's start (the baseline) and every display-register
    write the guest made during it, replayed at the beam line it was written on.

    The baseline was snapshotted at V=225 -- the instant the field boundary is
    crossed. That is inside vblank, and a guest's vblank is a *sequence*: Donkey
    Kong Country and Super Mario World both write a "screen off for the transfer"
    value and the real value a few hundred clocks later. When the beam crossed
    V=225 between those two writes, the restore landed in the field that had
    already been drawn -- at a key past its last line, where the replay can never
    apply it -- and the field that followed started from the blanked baseline with
    no restore left anywhere. The same screen then renders two ways on alternate
    fields: SMW's title and file-select screens lose their colour-maths
    background (BG2 on the subscreen) on every other field, which is the strobe
    this port has been reported for since 0.14.48.

    The log says it in one line: consecutive fields whose journals differ by
    exactly one entry, and whose baselines are otherwise identical --

        [raster] n=375 field=1 entries=29 base_inidisp=$0F base_tm=$04
        [raster] n=376 field=0 entries=30 base_inidisp=$0F base_tm=$04

    A field's picture is the register state at the start of its VISIBLE area plus
    what is written during it, so that is where the baseline is taken now:

    * the boundary at VM=225 only rotates the journal (it still stops recording
      into the field that ended and starts the next one);
    * the baseline is snapshotted at V=0, the first line the guest can see;
    * the writes filed between V=225 and V=0 are already in that snapshot, so the
      journal marks them (`skip`) and the replay starts after them. HDMAEN is the
      exception: `$420C` still reaches the host, which owns HDMA.

    Nothing is written to guest state and nothing is substituted for a frame: the
    picture is still exactly the field the guest drew, from the state it drew it
    with.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/ppu.h",
        "void ppu_rasterFieldBoundary(void);\n",
        "void ppu_rasterFieldBoundary(void);\n"
        "/* The field\'s baseline, taken where its visible area begins. */\n"
        "void ppu_rasterFieldVisible(void);\n",
    )

    # The journal remembers which writes are already in the baseline.
    replace_once(
        "runner/src/snes/ppu.c",
        """  uint8_t hdmaen;
  int count;
""",
        """  uint8_t hdmaen;
  /* Retro Roulette: entries filed before the visible area are already in
   * regs, so the replay starts after them. */
  int skip;
  int count;
""",
    )
    replace_once(
        "runner/src/snes/ppu.c",
        """  f->hdmaen = g_snesrecomp_last_hdmaen;
  f->count = 0;
""",
        """  f->hdmaen = g_snesrecomp_last_hdmaen;
  f->skip = 0;
  f->count = 0;
""",
    )

    # The boundary rotates the journal; the baseline waits for V=0.
    replace_once(
        "runner/src/snes/ppu.c",
        "  raster_snapshot(&s_field[s_raster_cur], ppu);\n",
        """  /* Retro Roulette: the baseline belongs to the field\'s VISIBLE area, so it
   * is taken at V=0 (ppu_rasterFieldVisible) and not here. snapshotting at
   * this instant caught the guest between a vblank blank and its restore, and
   * the field that followed kept the blank with nothing left to undo it. */
  {
    PpuRasterField *next = &s_field[s_raster_cur];
    next->count = 0;
    next->dropped = 0;
    next->skip = 0;
    s_raster_baseline_pending = 1;
  }
""",
    )

    # The static that says a field is waiting for its baseline.
    replace_once(
        "runner/src/snes/ppu.c",
        "static int s_raster_hdmaen_pending;\n",
        "static int s_raster_hdmaen_pending;\n"
        "/* Retro Roulette: this field\'s baseline is still to be taken, at V=0. */\n"
        "static int s_raster_baseline_pending;\n"
        "/* Retro Roulette: how many baselines have been reported, so the trace\n"
        " * says the baseline happened without saying it sixty times a second. */\n"
        "static unsigned s_rr_baseline_notes;\n",
    )

    # The new hook, next to the boundary it completes.
    replace_once(
        "runner/src/snes/ppu.c",
        "void ppu_rasterReset(void) {\n",
        """/* Retro Roulette: the register file a field\'s picture is built from.
 *
 * Called when the beam reaches V=0, the first line the guest can see, so every
 * vblank write -- including the restore that a transfer\'s blank would otherwise
 * outlive -- is already part of it. The writes filed since the boundary are
 * kept out of the replay for the same reason: they are in this snapshot. */
void ppu_rasterFieldVisible(void) {
  PpuRasterField *f;
  Ppu *ppu;
  if (s_guest_scope) return;
  if (!s_raster_armed || !s_raster_baseline_pending || s_raster_rendering) return;
  ppu = raster_machine_ppu();
  if (!ppu) return;
  f = &s_field[s_raster_cur];
  memcpy(f->regs, &ppu->inidisp, PPU_SAVESTATE_REGS_SIZE);
  f->scrollPrev = ppu->scrollPrev;
  f->scrollPrev2 = ppu->scrollPrev2;
  f->m7prev = ppu->m7prev;
  f->hdmaen = g_snesrecomp_last_hdmaen;
  f->skip = f->count;
  s_raster_baseline_pending = 0;
  if (rr_raster_trace_wanted() && s_rr_baseline_notes < 4u) {
    s_rr_baseline_notes++;
    fprintf(stderr, "[raster] baseline at V=0: %d vblank write(s) already in it\\n",
            f->skip);
    fflush(stderr);
  }
}

void ppu_rasterReset(void) {
""",
    )
    replace_once(
        "runner/src/snes/ppu.c",
        """  s_raster_armed = 0;
  s_raster_have_completed = 0;
""",
        """  s_raster_armed = 0;
  s_raster_have_completed = 0;
  s_raster_baseline_pending = 0;
""",
    )

    # The replay starts after the writes the baseline already carries; only
    # HDMAEN among them still has to reach the host.
    # When two consecutive fields disagree about how many writes they recorded,
    # one register write is landing on either side of the boundary. That is the
    # shape of the stroke, and the entry list names the register.
    replace_once(
        "runner/src/snes/ppu.c",
        "void ppu_rasterRenderBegin(Ppu *ppu) {\n",
        """/* Retro Roulette: the journal that differs. A field whose entry count
 * swings by one against the field before it is one register write landing on
 * either side of the boundary; the entry list names which, once, per run. */
static int s_rr_last_entries = -1;
static unsigned s_rr_entry_reports;

static void rr_raster_note_entries(const PpuRasterField *f) {
  int i;
  if (!rr_raster_trace_wanted()) return;
  if (s_rr_last_entries >= 0 && f->count != s_rr_last_entries &&
      s_rr_entry_reports < 6u) {
    s_rr_entry_reports++;
    fprintf(stderr, "[raster] entries %d -> %d (the journal changed size)\\n",
            s_rr_last_entries, f->count);
    for (i = 0; i < f->count && i < 64; i++)
      fprintf(stderr, "[raster] entry %d key=%u reg=$%04X val=$%02X\\n",
              i, (unsigned)f->e[i].key, (unsigned)f->e[i].reg,
              (unsigned)f->e[i].val);
    fflush(stderr);
  }
  s_rr_last_entries = f->count;
}

void ppu_rasterRenderBegin(Ppu *ppu) {
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  s_raster_next = 0;
  s_raster_hdmaen_pending = 0;
""",
        """  s_raster_hdmaen_pending = 0;
  /* Retro Roulette: what was filed before the visible area is in the baseline
   * already. HDMAEN is not display state -- the host owns HDMA -- so it is
   * forwarded even from there. */
  {
    int i;
    for (i = 0; i < f->skip && i < f->count; i++)
      if (f->e[i].reg == 0x420C) {
        s_raster_hdmaen = f->e[i].val;
        s_raster_hdmaen_pending = 1;
      }
    s_raster_next = f->skip < f->count ? f->skip : f->count;
  }
  rr_raster_note_entries(f);
""",
    )

    # V=0 in the beam walk, which is where a field's picture begins.
    replace_once(
        "runner/src/snes/snes.c",
        "        h = 0; v++; if (v >= 262u) v = 0;\n",
        "        h = 0; v++;\n"
        "        if (v >= 262u) { v = 0; ppu_rasterFieldVisible(); }\n",
    )
    replace_once(
        "runner/src/snes/snes.c",
        """      if (v >= 262u) {
        v = 0;
        snes->rdnmiPending = false;
""",
        """      if (v >= 262u) {
        v = 0;
        ppu_rasterFieldVisible();
        snes->rdnmiPending = false;
""",
    )


def patch_framework_raster_cgram_and_hdma(framework: pathlib.Path) -> None:
    """Journal mid-frame CGRAM writes and seed the V=0 HDMAEN baseline.

    Two raster bugs share the same frame-model boundary:
    1. Mid-frame palette splits (e.g. Kirby Super Star's IRQ at V=168 writing
       CGRAM via $2121/$2122) left $2121/$2122 out of the raster journal and
       outside PpuRasterField, so the entire frame rendered with the post-split
       HUD palette instead of restoring the V=0 palette before line 1.
    2. HDMA enable ($420C) at V=0 was not pushed to the DMA unit before
       dma_initHdma/dma_doHdma ran at the top of draw_ppu_frame, so mid-frame
       HDMA channels left active from the previous frame's split (e.g. Super
       Ghouls 'N Ghosts at V=38) fired at V=0 and overwrote the top HUD.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    # 1. Journal $2121/$2122 (CGADD/CGDATA) writes in the raster field journal.
    replace_once(
        "runner/src/snes/ppu.c",
        """    case 0x2118: case 0x2119:
    case 0x2121: case 0x2122:                          /* CGRAM port */
      return 0;
""",
        """    case 0x2118: case 0x2119:
      return 0;
""",
    )

    # 2. Snapshot and restore CGRAM + write-latch state with the field baseline.
    replace_once(
        "runner/src/snes/ppu.c",
        """  uint8_t scrollPrev, scrollPrev2, m7prev;
  uint8_t hdmaen;
""",
        """  uint8_t scrollPrev, scrollPrev2, m7prev;
  uint8_t hdmaen;
  uint16_t cgram[256];
  uint8_t cgramPointer, cgramSecondWrite, cgramBuffer;
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  f->m7prev = ppu->m7prev;
  f->hdmaen = g_snesrecomp_last_hdmaen;
  f->skip = 0;
""",
        """  f->m7prev = ppu->m7prev;
  f->hdmaen = g_snesrecomp_last_hdmaen;
  memcpy(f->cgram, ppu->cgram, sizeof(f->cgram));
  f->cgramPointer = ppu->cgramPointer;
  f->cgramSecondWrite = ppu->cgramSecondWrite;
  f->cgramBuffer = ppu->cgramBuffer;
  f->skip = 0;
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  f->m7prev = ppu->m7prev;
  f->hdmaen = g_snesrecomp_last_hdmaen;
  f->skip = f->count;
""",
        """  f->m7prev = ppu->m7prev;
  f->hdmaen = g_snesrecomp_last_hdmaen;
  memcpy(f->cgram, ppu->cgram, sizeof(f->cgram));
  f->cgramPointer = ppu->cgramPointer;
  f->cgramSecondWrite = ppu->cgramSecondWrite;
  f->cgramBuffer = ppu->cgramBuffer;
  f->skip = f->count;
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  uint8_t oamAdr, oamInHigh, oamSecondWrite, oamBuffer;
} s_raster_port;
""",
        """  uint8_t oamAdr, oamInHigh, oamSecondWrite, oamBuffer;
  uint16_t cgram[256];
  uint8_t cgramPointer, cgramSecondWrite, cgramBuffer;
} s_raster_port;
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  s_raster_port.oamAdr = ppu->oamAdr;
  s_raster_port.oamInHigh = ppu->oamInHigh;
  s_raster_port.oamSecondWrite = ppu->oamSecondWrite;
  s_raster_port.oamBuffer = ppu->oamBuffer;
  memcpy(&ppu->inidisp, f->regs, PPU_SAVESTATE_REGS_SIZE);
  ppu->scrollPrev = f->scrollPrev;
  ppu->scrollPrev2 = f->scrollPrev2;
  ppu->m7prev = f->m7prev;
  s_raster_render = f;
  s_raster_hdmaen_pending = 0;
  /* Retro Roulette: what was filed before the visible area is in the baseline
   * already. HDMAEN is not display state -- the host owns HDMA -- so it is
   * forwarded even from there. */
  {
    int i;
    for (i = 0; i < f->skip && i < f->count; i++)
      if (f->e[i].reg == 0x420C) {
        s_raster_hdmaen = f->e[i].val;
        s_raster_hdmaen_pending = 1;
      }
    s_raster_next = f->skip < f->count ? f->skip : f->count;
  }
""",
        """  s_raster_port.oamAdr = ppu->oamAdr;
  s_raster_port.oamInHigh = ppu->oamInHigh;
  s_raster_port.oamSecondWrite = ppu->oamSecondWrite;
  s_raster_port.oamBuffer = ppu->oamBuffer;
  memcpy(s_raster_port.cgram, ppu->cgram, sizeof(s_raster_port.cgram));
  s_raster_port.cgramPointer = ppu->cgramPointer;
  s_raster_port.cgramSecondWrite = ppu->cgramSecondWrite;
  s_raster_port.cgramBuffer = ppu->cgramBuffer;
  memcpy(&ppu->inidisp, f->regs, PPU_SAVESTATE_REGS_SIZE);
  ppu->scrollPrev = f->scrollPrev;
  ppu->scrollPrev2 = f->scrollPrev2;
  ppu->m7prev = f->m7prev;
  memcpy(ppu->cgram, f->cgram, sizeof(ppu->cgram));
  ppu->cgramPointer = f->cgramPointer;
  ppu->cgramSecondWrite = f->cgramSecondWrite;
  ppu->cgramBuffer = f->cgramBuffer;
  s_raster_render = f;
  /* Always forward the V=0 HDMAEN baseline to the host before dma_initHdma
   * runs, including when $420C is 0 at V=0 after a mid-frame split. */
  s_raster_hdmaen = f->hdmaen;
  s_raster_hdmaen_pending = 1;
  s_raster_next = f->skip < f->count ? f->skip : f->count;
""",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """  if (s_raster_have_completed) {
    f = &s_field[s_raster_cur];
    for (i = 0; i < f->count; i++)
      if (f->e[i].reg != 0x420C)
        raster_replay(ppu, f->e[i].reg, f->e[i].val);
  }
  ppu->oamAdr = s_raster_port.oamAdr;
  ppu->oamInHigh = s_raster_port.oamInHigh;
  ppu->oamSecondWrite = s_raster_port.oamSecondWrite;
  ppu->oamBuffer = s_raster_port.oamBuffer;
""",
        """  if (s_raster_have_completed) {
    f = &s_field[s_raster_cur];
    for (i = 0; i < f->count; i++)
      if (f->e[i].reg != 0x420C && f->e[i].reg != 0x2121 && f->e[i].reg != 0x2122)
        raster_replay(ppu, f->e[i].reg, f->e[i].val);
  }
  ppu->oamAdr = s_raster_port.oamAdr;
  ppu->oamInHigh = s_raster_port.oamInHigh;
  ppu->oamSecondWrite = s_raster_port.oamSecondWrite;
  ppu->oamBuffer = s_raster_port.oamBuffer;
  memcpy(ppu->cgram, s_raster_port.cgram, sizeof(ppu->cgram));
  ppu->cgramPointer = s_raster_port.cgramPointer;
  ppu->cgramSecondWrite = s_raster_port.cgramSecondWrite;
  ppu->cgramBuffer = s_raster_port.cgramBuffer;
""",
    )

    # 3. Apply the V=0 HDMAEN baseline before dma_initHdma/dma_doHdma and
    # preserve live DMA HDMA channel state across the render pass.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  snes_set_hdma_beam_enabled(g_snes, false);
  ppu_rasterRenderBegin(g_ppu);
  rr_frame_trace_state(g_ppu, "raster-baseline");
  dma_initHdma(g_snes->dma);
""",
        """  snes_set_hdma_beam_enabled(g_snes, false);
  DmaChannel rr_saved_dma_ch[8];
  uint8_t rr_saved_hdma_pending = 0;
  if (g_snes && g_snes->dma) {
    memcpy(rr_saved_dma_ch, g_snes->dma->channel, sizeof(rr_saved_dma_ch));
    rr_saved_hdma_pending = g_snes->dma->hdmaPendingInit;
  }
  ppu_rasterRenderBegin(g_ppu);
  rr_frame_trace_state(g_ppu, "raster-baseline");
  {
    uint8_t hdmaen;
    if (g_snes && g_snes->dma && ppu_rasterTakeHdmaen(&hdmaen)) {
      dma_startDma(g_snes->dma, hdmaen, true);
      g_snes->dma->hdmaPendingInit = 0;
    }
  }
  dma_initHdma(g_snes->dma);
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_frame_trace_pixels(g_ppu);
  ppu_rasterRenderEnd(g_ppu);
""",
        """  rr_frame_trace_pixels(g_ppu);
  ppu_rasterRenderEnd(g_ppu);
  if (g_snes && g_snes->dma) {
    memcpy(g_snes->dma->channel, rr_saved_dma_ch, sizeof(rr_saved_dma_ch));
    g_snes->dma->hdmaPendingInit = rr_saved_hdma_pending;
  }
""",
    )


def patch_framework_frame_cycle_trace(framework: pathlib.Path) -> None:
    """Name the pixels that alternate between two frames.

    A two-frame strobe is visible on the screen and, in the log, is only two
    hashes in a 1,2,1,2 cycle. That is not enough to fix it: the picture can be
    rendered two ways by the field model (whole rows), by HDMA or the raster
    journal (a band), or by a sprite or the OAM ring (a small box), and the
    three have nothing in common. The last log carried exactly that -- two
    hashes alternating for a hundred fields on a screen whose display registers
    and raster journal never changed -- and no way to tell which.

    So the last two pictures are kept and, once a cycle is confirmed, the pair
    that alternates is diffed: how many rows differ, which ones, and the column
    span each differs over. Bounded to eight reports per process and gated on
    the frame trace, so a support log gains a handful of lines.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''#include "beam_frame_driver.h"
''',
        '''#include "beam_frame_driver.h"

#include <string.h>
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        "static void rr_frame_trace_pixels(const Ppu *ppu) {\n",
        '''/* Retro Roulette: name the pixels that alternate between two frames.
 *
 * Two hashes in a 1,2,1,2 cycle on a screen whose display registers and raster
 * journal never change is one picture rendered two ways. WHICH pixels differ
 * names the owner: every row points at the field model, a band at HDMA or the
 * raster journal, a small box at a sprite or the OAM ring. The hash says only
 * that the picture moved, and the three cases have nothing in common.
 *
 * The last two pictures are kept and, once the cycle is confirmed, the pair
 * that alternates is diffed and the rows that differ are reported with the
 * column span each differs over. Bounded: eight reports per process, and it
 * only runs inside the frame-trace window. */
static uint8_t *s_rr_cycle_prev;    /* the field before this one            */
static uint8_t *s_rr_cycle_prev2;   /* ...and the field before that         */
static size_t   s_rr_cycle_bytes;
static unsigned long long s_rr_cycle_hash[4];   /* newest first */
static unsigned s_rr_cycle_n[4];
static unsigned s_rr_cycle_seen;
static unsigned s_rr_cycle_reports;

static void rr_frame_cycle_observe(const Ppu *ppu, uint64_t hash, size_t bytes) {
  const unsigned pitch = ppu ? (unsigned)ppu->renderPitch : 0u;
  const uint8_t *cur = ppu ? ppu->renderBuffer : NULL;
  unsigned i;
  if (!ppu || !cur || pitch < 256u || bytes == 0) return;
  if (s_rr_cycle_reports >= 8u) return;
  if (s_rr_cycle_bytes != bytes) {
    free(s_rr_cycle_prev);
    free(s_rr_cycle_prev2);
    s_rr_cycle_prev = (uint8_t *)malloc(bytes);
    s_rr_cycle_prev2 = (uint8_t *)malloc(bytes);
    if (!s_rr_cycle_prev || !s_rr_cycle_prev2) {
      free(s_rr_cycle_prev);
      free(s_rr_cycle_prev2);
      s_rr_cycle_prev = NULL;
      s_rr_cycle_prev2 = NULL;
      s_rr_cycle_bytes = 0;
      return;
    }
    s_rr_cycle_bytes = bytes;
    s_rr_cycle_seen = 0;
  }
  for (i = 3; i > 0; --i) {
    s_rr_cycle_hash[i] = s_rr_cycle_hash[i - 1];
    s_rr_cycle_n[i] = s_rr_cycle_n[i - 1];
  }
  s_rr_cycle_hash[0] = hash;
  s_rr_cycle_n[0] = s_rr_trace_frame;
  if (++s_rr_cycle_seen >= 4u &&
      s_rr_cycle_n[1] + 1u == s_rr_cycle_n[0] &&
      s_rr_cycle_n[2] + 2u == s_rr_cycle_n[0] &&
      s_rr_cycle_n[3] + 3u == s_rr_cycle_n[0] &&
      s_rr_cycle_hash[0] == s_rr_cycle_hash[2] &&
      s_rr_cycle_hash[1] == s_rr_cycle_hash[3] &&
      s_rr_cycle_hash[0] != s_rr_cycle_hash[1]) {
    const unsigned per_pixel = pitch / 256u;   /* four bytes per pixel here */
    const unsigned rows = (unsigned)(bytes / (size_t)pitch);
    unsigned row, rows_diff = 0, first_row = 0, last_row = 0, printed = 0;
    unsigned long total = 0;
    s_rr_cycle_reports++;
    for (row = 0; row < rows; ++row) {
      const size_t base = (size_t)row * (size_t)pitch;
      unsigned col, n_diff = 0, first_col = 0, last_col = 0;
      for (col = 0; col < pitch; ++col) {
        if (s_rr_cycle_prev[base + col] == s_rr_cycle_prev2[base + col]) continue;
        if (!n_diff) first_col = col;
        last_col = col;
        n_diff++;
      }
      if (!n_diff) continue;
      total += n_diff;
      if (!rows_diff) first_row = row;
      last_row = row;
      rows_diff++;
      if (printed < 8u) {
        printed++;
        fprintf(stderr, "[frame-cycle] row=%u x=%u..%u bytes=%u\\n",
                row, first_col / per_pixel, last_col / per_pixel, n_diff);
      }
    }
    fprintf(stderr,
            "[frame-cycle] n=%u pair=%016llx/%016llx rows=%u of %u bytes=%lu "
            "first_row=%u last_row=%u\\n",
            s_rr_cycle_n[0], (unsigned long long)s_rr_cycle_hash[0],
            (unsigned long long)s_rr_cycle_hash[1], rows_diff, rows, total,
            first_row, last_row);
    fflush(stderr);
    /* One report per screen: the next cycle is a new question. */
    s_rr_cycle_seen = 0;
  }
  /* Rotate: the previous picture becomes prev2, this one becomes previous. */
  memcpy(s_rr_cycle_prev2, s_rr_cycle_prev, bytes);
  memcpy(s_rr_cycle_prev, cur, bytes);
}

static void rr_frame_trace_pixels(const Ppu *ppu) {
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  {
    /* Retro Roulette: a frozen hash repeated every frame is the log's bulk.
''',
        '''  rr_frame_cycle_observe(ppu, hash, bytes);
  {
    /* Retro Roulette: a frozen hash repeated every frame is the log's bulk.
''',
    )


def patch_framework_apu_poll_trace(framework: pathlib.Path) -> None:
    """Report an APU port poll that stops changing value.

    Callers cannot tell a guest spinning on an SPC acknowledgement from a guest
    that is genuinely stuck: both leave the interpreter at its step cap with no
    output. The poll itself is cheap to watch, and the state it reports names
    which side stopped moving.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """static int bridge_apu_port_diag_enabled(void) {
    static int enabled = -1;
    if (enabled < 0)
        enabled = getenv("SNESRECOMP_APU_PORT_DIAG") != NULL;
    return enabled;
}
""",
        """static int bridge_apu_port_diag_enabled(void) {
    static int enabled = -1;
    if (enabled < 0)
        enabled = getenv("SNESRECOMP_APU_PORT_DIAG") != NULL;
    return enabled;
}
""" + APU_POLL_TRACE_HELPER,
    )
    # Every guest read of an APU port lands here, however it is executed.
    replace_once(
        "runner/src/snes/snes.c",
        """    uint8_t v = snes->apu->outPorts[adr & 0x3];
    v = rtl_apu_port_observers_read(0x2100 + adr, v);
""",
        """    uint8_t v = snes->apu->outPorts[adr & 0x3];
    v = rtl_apu_port_observers_read(0x2100 + adr, v);
    { void rr_apu_read_observe(uint16_t adr, uint8_t value);
      rr_apu_read_observe((uint16_t)(0x2100 + adr), v); }
""",
    )


RASTER_TRACE_HELPER = r"""/* Retro Roulette: bounded raster-journal trace (RR_VERBOSE).
 *
 * A host that presents one good field and then a blank one alternates between
 * two journals, and the journal is the only place the answer is visible. The
 * render replays the last COMPLETED field; the recording journal is the one the
 * CPU is writing into. So:
 *
 *   repeat=1            two renders named the same journal with no field
 *                       boundary between them -- the beam never reached V=225,
 *                       and the same field was presented twice;
 *   closed_entries=0    a boundary closed a field that recorded nothing, so the
 *                       next render has only a baseline to draw from -- and if
 *                       that baseline was captured while the guest held forced
 *                       blank, the frame is black.
 *
 * The baseline printed is the register file the render restored, i.e. what the
 * picture was built from. Window: RR_FRAME_TRACE frames from
 * RR_FRAME_TRACE_START, the same window as [frame-state], so one flag traces
 * both halves of the question. */
static unsigned s_rr_raster_frame;
static unsigned s_rr_raster_boundaries;
static int s_rr_raster_on = -1;
static unsigned s_rr_raster_limit = 240;
static unsigned s_rr_raster_start;
static int s_rr_raster_last_field = -1;

static int rr_raster_trace_enabled(void) {
  if (s_rr_raster_on < 0) {
    const char *limit = getenv("RR_FRAME_TRACE");
    const char *start = getenv("RR_FRAME_TRACE_START");
    s_rr_raster_on = getenv("RR_VERBOSE") != NULL;
    if (limit && *limit) s_rr_raster_limit = (unsigned)strtoul(limit, NULL, 10);
    if (start && *start) s_rr_raster_start = (unsigned)strtoul(start, NULL, 10);
  }
  return s_rr_raster_on;
}

static int rr_raster_trace_wanted(void) {
  return rr_raster_trace_enabled() && s_rr_raster_frame >= s_rr_raster_start &&
         s_rr_raster_frame - s_rr_raster_start < s_rr_raster_limit;
}

static void rr_raster_trace_render(const Ppu *ppu, int field, int entries,
                                   unsigned dropped, int completed) {
  const int repeat = field == s_rr_raster_last_field;
  if (rr_raster_trace_wanted()) {
    fprintf(stderr,
            "[raster] n=%u field=%d entries=%d dropped=%u base_inidisp=$%02X "
            "base_tm=$%02X bnd=%u repeat=%d completed=%d\n",
            s_rr_raster_frame, field, entries, dropped, (unsigned)ppu->inidisp,
            (unsigned)ppu->screenEnabled[0], s_rr_raster_boundaries, repeat,
            completed);
    fflush(stderr);
  }
  s_rr_raster_last_field = field;
  s_rr_raster_frame++;
}

static void rr_raster_trace_boundary(int next_field, int closed_entries,
                                     unsigned closed_dropped) {
  s_rr_raster_boundaries++;
  if (!rr_raster_trace_wanted())
    return;
  fprintf(stderr,
          "[raster] boundary next_field=%d closed_entries=%d closed_dropped=%u bnd=%u\n",
          next_field, closed_entries, closed_dropped, s_rr_raster_boundaries);
  fflush(stderr);
}

"""


def patch_framework_raster_trace(framework: pathlib.Path) -> None:
    """Report which raster journal each render replays, and every boundary.

    The beam driver reconstructs a field from a per-field journal plus the
    register state captured when that field began. Two ways that goes wrong are
    invisible from the outside: a field boundary missed (the same field is
    presented twice), or a boundary that closes an empty journal (the next
    render has nothing but a baseline, which may be a forced-blank snapshot).
    Print the journal index, its entry count, the restored baseline and the
    boundary counter for every render, and the closed journal's entry count at
    every boundary.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/ppu.c",
        """static struct {
  uint8_t oamAdr, oamInHigh, oamSecondWrite, oamBuffer;
} s_raster_port;
""",
        """static struct {
  uint8_t oamAdr, oamInHigh, oamSecondWrite, oamBuffer;
} s_raster_port;
""" + RASTER_TRACE_HELPER,
    )
    replace_once(
        "runner/src/snes/ppu.c",
        """  s_raster_rendering = 0;
  s_raster_cur ^= 1;
  s_raster_have_completed = 1;
  raster_snapshot(&s_field[s_raster_cur], ppu);
""",
        """  s_raster_rendering = 0;
  s_raster_cur ^= 1;
  s_raster_have_completed = 1;
  rr_raster_trace_boundary(s_raster_cur, s_field[s_raster_cur ^ 1].count,
                           s_field[s_raster_cur ^ 1].dropped);
  raster_snapshot(&s_field[s_raster_cur], ppu);
""",
    )
    replace_once(
        "runner/src/snes/ppu.c",
        """  s_raster_render = f;
  s_raster_next = 0;
  s_raster_hdmaen_pending = 0;
  s_raster_rendering = 1;
}
""",
        """  s_raster_render = f;
  s_raster_next = 0;
  s_raster_hdmaen_pending = 0;
  s_raster_rendering = 1;
  rr_raster_trace_render(ppu, (int)(f - s_field), f->count, f->dropped,
                         s_raster_have_completed);
}
""",
    )


APU_PORT_RING_HELPER = r"""/* Retro Roulette: bounded APU port-event ring (RR_VERBOSE).
 *
 * The last 64 port events -- CPU writes into $2140-$2143 as they are applied,
 * and the SPC's own writes to and reads of $F4-$F7 -- with the SPC's clock and
 * program counter at each. A handshake that desynchronises is a short story:
 * one token the SPC echoed twice, one CPU byte the SPC never saw, one read that
 * came back before the write that preceded it landed. Printing the tail of that
 * story at the moment the guest stalls names the event instead of the symptom.
 * Dumped by rr_port_ring_dump(), called from the spin trace in interp_bridge.c.
 */
#define RR_PORT_RING 256
typedef struct {
  uint8_t kind;   /* 'c' CPU write, 'w' SPC write, 'r' SPC read */
  uint8_t port;
  uint8_t val;
  uint8_t spc_op; /* the SPC instruction in progress, to tell a receive loop
                   * from a delay loop */
  uint16_t spc_pc;
  uint64_t clock;    /* the SPC's time base (apu->portClock) */
  uint64_t exec;     /* SPC cycles actually EXECUTED (apu->cycles) */
} RrPortEvent;
static RrPortEvent s_rr_port_ring[RR_PORT_RING];
static unsigned s_rr_port_ring_n;
static int s_rr_port_ring_on = -1;

static int rr_port_ring_enabled(void) {
  if (s_rr_port_ring_on < 0) s_rr_port_ring_on = getenv("RR_VERBOSE") != NULL;
  return s_rr_port_ring_on;
}

/* Retro Roulette: total port traffic, counted whether or not the ring is on.
 * The spin trace snapshots it to answer the one question the poll cannot: did
 * the SPC look at this port at all while the guest was waiting on it? */
static unsigned long long s_rr_port_reads, s_rr_port_writes;

static void rr_port_event(Apu *apu, char kind, unsigned port, uint8_t val) {
  RrPortEvent *e;
  if (kind == 'r') s_rr_port_reads++;
  else if (kind == 'w') s_rr_port_writes++;
  if (!rr_port_ring_enabled()) return;
  e = &s_rr_port_ring[s_rr_port_ring_n++ & (RR_PORT_RING - 1)];
  e->kind = (uint8_t)kind;
  e->port = (uint8_t)port;
  e->val = val;
  e->spc_pc = (apu && apu->spc) ? (uint16_t)apu->spc->opPc : 0;
  e->spc_op = (apu && apu->spc) ? apu->spc->op : 0;
  e->clock = apu ? apu->portClock + apu->spc->accessCycle : 0;
  e->exec = apu ? (uint64_t)apu->cycles : 0;
}

/* Oldest first. The newest event is the one the dump ends on, so it sits
 * adjacent to the [apu_spin] line that asked for it. */
void rr_port_ring_dump(const char *tag) {
  unsigned i, n = s_rr_port_ring_n < RR_PORT_RING ? s_rr_port_ring_n : RR_PORT_RING;
  if (!rr_port_ring_enabled() || !n) return;
  for (i = 0; i < n; i++) {
    const RrPortEvent *e =
        &s_rr_port_ring[(s_rr_port_ring_n - n + i) & (RR_PORT_RING - 1)];
    /* exec is what the SPC actually ran; clock is the time base its ports are
     * stamped with. A clock gap far ahead of the exec gap means SPC time is
     * being skipped rather than executed, which throttles every handshake. */
    fprintf(stderr,
            "[apu_ring] %s %c port=%u val=$%02X spc=$%04X/$%02X clk=%llu "
            "exec=%llu\n",
            tag, (char)e->kind, (unsigned)e->port, (unsigned)e->val,
            (unsigned)e->spc_pc, (unsigned)e->spc_op,
            (unsigned long long)e->clock, (unsigned long long)e->exec);
  }
  fflush(stderr);
}

void rr_port_event_counts(unsigned long long *reads,
                          unsigned long long *writes) {
  if (reads) *reads = s_rr_port_reads;
  if (writes) *writes = s_rr_port_writes;
}

"""


def patch_framework_apu_port_ring(framework: pathlib.Path) -> None:
    """Keep the last 64 APU port events and dump them when a guest stalls.

    The spin trace knows where the guest is waiting; it cannot know what the two
    sides last told each other. Recording CPU writes as they take effect and the
    SPC's own port traffic costs a few instructions per event and turns the
    stall into a sequence: token written, token echoed, token echoed again.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/apu.c",
        "static int s_read_bias, s_write_bias;\n",
        APU_PORT_RING_HELPER + "static int s_read_bias, s_write_bias;\n",
    )
    # CPU -> APU, at the point the write becomes visible to the SPC.
    replace_once(
        "runner/src/snes/apu.c",
        """void apu_writePortNow(Apu* apu, uint8_t port, uint8_t val) {
  port &= 3;
  apu->inPorts[port] = val;
""",
        """void apu_writePortNow(Apu* apu, uint8_t port, uint8_t val) {
  port &= 3;
  apu->inPorts[port] = val;
  rr_port_event(apu, 'c', port, val);
""",
    )
    # SPC -> CPU.
    replace_once(
        "runner/src/snes/apu.c",
        """      apu_portLog(apu, 'W', val, adr - 0xf4u);
      audio_trace_on_spc_port_write((uint8_t)(adr - 0xf4), val);
""",
        """      apu_portLog(apu, 'W', val, adr - 0xf4u);
      rr_port_event(apu, 'w', (unsigned)(adr - 0xf4u), val);
      audio_trace_on_spc_port_write((uint8_t)(adr - 0xf4), val);
""",
    )
    # SPC reading the CPU's latch -- the other half of every handshake.
    replace_once(
        "runner/src/snes/apu.c",
        """      apu_portLog(apu, 'R', v, adr - 0xf4u);
      audio_trace_on_spc_port_read((uint8_t)(adr - 0xf4), v);
""",
        """      apu_portLog(apu, 'R', v, adr - 0xf4u);
      rr_port_event(apu, 'r', (unsigned)(adr - 0xf4u), v);
      audio_trace_on_spc_port_read((uint8_t)(adr - 0xf4), v);
""",
    )


GUEST_HEARTBEAT_HELPER = r"""/* Retro Roulette: bounded guest heartbeat (RR_VERBOSE).
 *
 * When a title stops drawing, the log only ever says that nothing was drawn --
 * every register trace is silent because the guest wrote nothing. The question
 * that decides where to look next is where the guest IS: halted in WAI waiting
 * for an interrupt that never arrives, spinning somewhere, or running with an
 * interrupt handler that never returns. Once every 60 fields this prints the
 * resume position the driver will restart from, whether the CPU is WAI-halted,
 * and how many NMIs and IRQs were delivered in that window. A window with zero
 * NMIs at a static picture is a delivery problem; a window with 60 NMIs at a
 * static picture is a handler that never finishes. */
static unsigned s_rr_beat_frames, s_rr_beat_nmi, s_rr_beat_irq;
static bool s_rr_seen_nmi;
static int s_rr_beat_on = -1;

static void rr_beat_frame(void) {
  if (s_rr_beat_on < 0) s_rr_beat_on = getenv("RR_VERBOSE") != NULL;
  if (!s_rr_beat_on) return;
  if (++s_rr_beat_frames < 60u) return;
  fprintf(stderr,
          "[heartbeat] frames=%u pc=$%06X wai=%d nmi=%u irq=%u master=%llu\n",
          s_rr_beat_frames, (unsigned)s_resume_pc, (int)s_wai_halted,
          s_rr_beat_nmi, s_rr_beat_irq,
          (unsigned long long)g_cpu.master_cycles);
  fflush(stderr);
  s_rr_beat_frames = 0;
  s_rr_beat_nmi = 0;
  s_rr_beat_irq = 0;
}

"""


def patch_framework_guest_heartbeat(framework: pathlib.Path) -> None:
    """Report where the guest is every 60 fields, with its interrupt counts.

    A title that stops drawing leaves every other trace silent, and the two
    causes -- interrupts not delivered, or a handler that never returns -- need
    opposite work. The count separates them; the resume pc says where the CPU
    will restart, and stays put for a handler that is stuck inside itself.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    # After the driver's own state, which the heartbeat reports: the resume
    # pc, the WAI latch and the CPU clock all have to be in scope.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """/* The CPU executed WAI and is halted until an interrupt line asserts. */
static bool s_wai_halted;
""",
        """/* The CPU executed WAI and is halted until an interrupt line asserts. */
static bool s_wai_halted;
""" + GUEST_HEARTBEAT_HELPER,
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        "    run_interrupt(nmi_vector(), frame_end);\n",
        "    s_rr_beat_nmi++;\n    s_rr_seen_nmi = true;\n    run_interrupt(nmi_vector(), frame_end);\n",
    )
    # The WAI-unwind patch adds a second IRQ delivery, indented one level
    # deeper, so both are counted; each anchor carries its own indentation and
    # the statement after it.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """        run_interrupt(irq_vector(), frame_end);
        continue;
""",
        """        s_rr_beat_irq++;
        run_interrupt(irq_vector(), frame_end);
        continue;
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """      s_wai_halted = false;
      run_interrupt(irq_vector(), frame_end);
""",
        """      s_wai_halted = false;
      s_rr_beat_irq++;
      run_interrupt(irq_vector(), frame_end);
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    cart_sync_coprocessors(g_snes->cart, g_cpu.master_cycles);
  }
}
""",
        """    cart_sync_coprocessors(g_snes->cart, g_cpu.master_cycles);
  }
  rr_beat_frame();
}
""",
    )


def patch_framework_smw_host(framework: pathlib.Path) -> None:
    """Hosted Super Mario World: level injection, lives, and one report line.

    One module with one entry point. The previous shape had this scattered
    across two other patches and four blocks of file-scope state: level
    injection and the lives counter each carried their own statics, the game
    addresses were bare hex, and the call sat inside the heartbeat's verbose
    gate, so a run without logging did none of it. The module below is a small
    guest-state machine -- environment once, then one named function per
    concern, all driven by rr_smw_step -- and it owns its own call site.

    It owns nothing in host_main.c any more. Presenting a frame the guest did
    not draw is not this module's to decide, and every version of it read as
    the flicker it was meant to hide; the presenter uploads the guest's field
    and the controller is the player's on every field.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new, 1), encoding="utf-8")

    module = r'''/* ── Retro Roulette: hosted Super Mario World ───────────────────────────────
 *
 * The launcher names one level per stage (RR_SMW_TARGET_LEVEL). While the
 * player is on the map this module writes that room into the overworld's own
 * position table ($7E:D000) and the submap byte that decides the room's ninth
 * bit, so walking into any level plays the named one -- no teleport, no forced
 * game mode, the guest's own transition -- and around that it does two things a
 * roulette run needs:
 *
 *   lives    the run's lives are the game's lives. They are written once, then
 *            the game owns the counter.
 *   clear    a level clear is reported, for the launcher's auto-advance.
 *
 * Nothing here touches the picture. Three revisions substituted frames for the
 * guest's -- the title transition, a one-field flash, and a level's fade-in --
 * and every one of them was the flicker it was meant to hide, because a
 * substituted frame and a drawn frame cannot be told apart by the player. What
 * the screen shows is now the guest's own field, and the controller is the
 * player's on every field.
 *
 * Every game address below was read out of the exact catalogued ROM; the table
 * in docs/SNES_PORT_STATUS.md ("Hosted Super Mario World") names the
 * instruction that establishes each one. Nothing here guesses at an encoding:
 * three lives were once written into the level timer by guessing.
 *
 * This is guest-state work, not interrupt work. It runs once per field from
 * rr_beat_frame, before any diagnostic decides to stay quiet: it is a feature,
 * and it used to run only under RR_VERBOSE.
 */
/* The game mode, and the four values this module acts on. $0B is what the
 * death routine stores to go back to the map ($D0F8), so it means "the map is
 * being loaded" as surely as $0F means "a level is". */
#define RR_SMW_MODE            0x0100u
#define RR_SMW_MODE_MAP_LOAD   0x0Bu
#define RR_SMW_MODE_MAP        0x0Eu
#define RR_SMW_MODE_LEVEL_LOAD 0x0Fu
#define RR_SMW_MODE_LEVEL      0x14u

/* The live lives counter, stored as lives MINUS ONE: $0F48 draws it as INC A,
 * $D0D8 decrements it on a death, and $20C4 copies it into the per-character
 * slots $0DB4/$0DB5 at map entry. The counter is the one a host may write, and
 * only once; the two copies are written with it so the map's own status bar
 * agrees with the level's before the first level, since the copy is made at map
 * entry, before this module has ever seen a field. */
#define RR_SMW_LIVES_CURRENT   0x0DBEu
#define RR_SMW_LIVES_COPY      0x0DB4u
#define RR_SMW_LIVES_COPIES    2u

/* What the loader reads when it picks a level, and the mode window it reads it
 * in. $141A decides which of its two room sources runs; $19B8 is the exit table
 * (one byte per screen, the room's low 8 bits); $1F11 is the room's ninth bit,
 * one byte PER PLAYER, indexed by $0DD6>>2 -- and the same byte decides which
 * half of the position table is read; $95 is the screen the exit table is read
 * at; $0E/$0F is where the loader assembles the room number. */
#define RR_SMW_ROOM            0x000Eu
#define RR_SMW_ROOM_HI         0x000Fu
#define RR_SMW_ENTRY           0x141Au
#define RR_SMW_POS_DATA        0x1F1Fu   /* the position's level bits, 4 bytes apart */
#define RR_SMW_OW_LEVELS       0xD000u   /* $7E:D000: position -> translevel       */
#define RR_SMW_OW_SUBMAP_BIAS  0x0400u
#define RR_SMW_MUSIC           0x0DDAu
#define RR_SMW_MUSIC_REQUEST   0x1DFBu   /* the queue the NMI empties         */
#define RR_SMW_MUSIC_SENT      0x1DFFu   /* what the NMI last handed the SPC  */
#define RR_SMW_MUSIC_CHECKS    4u
#define RR_SMW_CLOCK           0x0F31u   /* hundreds, tens, ones of the timer      */
#define RR_SMW_CLOCK_DEFAULT   300u
#define RR_SMW_EXIT_TABLE      0x19B8u   /* read only, for the load trace      */
#define RR_SMW_SUB_EXIT        0x1B93u   /* what the map chose for this level  */
#define RR_SMW_SUB_EXIT2       0x1B95u   /* what the level chose for its exit  */
#define RR_SMW_SCREEN          0x0095u
#define RR_SMW_SUBMAP          0x1F11u
/* The ninth bit's other half. $1F11 is only the CACHE: the overworld's own
 * submap setup copies $13C3 into it -- $04:9A93 LDA $0DD6 / LSR / LSR / TAX /
 * LDA $1F11,X / AND #$FF00 / ORA $13C3 / STA $1F11,X -- so a ninth bit written
 * into $1F11 alone is undone the next time the guest syncs the cache, and the
 * room that loads is the low one. $38 for Valley Ghost House becomes $14, and
 * $014 is the yellow switch palace. */
#define RR_SMW_SUBMAP_HIGH     0x13C3u
#define RR_SMW_POS             0x0DD6u
#define RR_SMW_TRANSLEVEL      0x13BFu
#define RR_SMW_LOAD_LAST       0x13u

/* Where the level was entered from. Zero routes the level-init music routine at
 * $9717 through the music the loader chose; $E9 makes it force its own. */
#define RR_SMW_LOAD_ORIGIN     0x0109u

/* A clear: $1493 is the goaltape/keyhole, $0DD5 the level's exit type. */
#define RR_SMW_CLEAR_FLAG      0x1493u
#define RR_SMW_EXIT_TYPE       0x0DD5u

/* The mode machine's own state, read only.
 *
 * $0100's table at $00:9329 sends $0F and $13 to the SAME routine, the mosaic
 * fade at $00:9F37 (CE B1 0D = DEC $0DB1, then $0DAE stepped by $9F31/$9F2F
 * until it equals $9F33/$9F34, then EE 00 01 = INC $0100). Which end of the
 * walk a field is at is therefore not in the mode at all: it is $0DAF, whose
 * value picks the direction. That is why a load that never becomes a level
 * looks exactly like a load on its way in, and why these bytes are printed
 * together: every one of them is read by the routine that decides the next
 * mode.
 *
 *   $141A  $05:DBA5 increments it for a pipe or a door; $00:968E (mode $10)
 *          skips the level's start routine when it is set
 *   $141D  $00:C8FB increments it for a transition -- a door, a goal tape, a
 *          boss door -- and then stores $0F in $0100
 *   $1425  $00:9691 reads it first and takes the start routine when set
 *   $1B9B  $00:C90A stores $01, "this load entered from inside a level"
 *   $13C1  $00:96A1 compares it with $56 before the start routine
 *   $0D9B  the level/NMI mode: $00 level, $01 intro, $02 map, $8x boss
 *   $0DAE  the fade's counter, $0DB0 the $2106 size it writes, $0DAF its
 *          direction (see above)
 */
#define RR_SMW_END_LEVEL       0x0Cu /* the mode a level ends in, see below    */
#define RR_SMW_END_LOAD        0x0Du /* ...and the fade that follows it        */
#define RR_SMW_MIDWAY          0x13CEu /* the midway point, NOT a clear (below)  */
#define RR_SMW_COINS           0x0DBFu /* the coin counter, for the trace       */
#define RR_SMW_LENT_SLOTS      4u   /* position slots lent at once, see below */
#define RR_SMW_ROOM_RECORD     0x17BBu /* $05:D8A9: the room the loader chose */
#define RR_SMW_TRANSITION      0x141Du
#define RR_SMW_START_FLAG      0x1425u
#define RR_SMW_SUB_ENTERED     0x1B9Bu
#define RR_SMW_LEVEL_ID        0x13C1u
#define RR_SMW_GAME_MODE       0x0D9Bu
#define RR_SMW_FADE_STEP       0x0DAEu
#define RR_SMW_FADE_DIR        0x0DAFu
#define RR_SMW_MOSAIC          0x0DB0u

typedef struct RrSmw {
  bool loaded;          /* the environment has been read                  */
  bool enabled;         /* the launcher named a level                     */
  bool auto_advance;    /* report a clear so the launcher can move on      */
  int  target_level;    /* the level this stage plays, 0..$1FF            */
  int  lives;           /* lives to hold the run to, 0 = the game's own   */
  bool seen_map;        /* the guest has been on the map at least once    */
  bool from_map;        /* the last screen before this load was the map   */
  bool ours;            /* this level entry is the one this module aimed  */
  bool level_logged;    /* this entry's level number has been reported    */
  bool exit_noted;      /* this exit entry's bytes have been reported     */
  bool aimed;           /* the loader's inputs are ours, and saved        */
  bool submap_saved;    /* $1F11's bytes are ours, and saved              */
  bool submap_high_saved; /* $13C3/$13C4 are ours, and saved              */
  uint8_t submap_high_lo; /* $13C3 before we wrote it                     */
  uint8_t submap_high_hi; /* ...and $13C4                                 */
  unsigned submap_sub;  /* ...at this index, the one the loader reads     */
  uint8_t submap_real;  /* $1F11 before we wrote it ($0109 route's ninth) */
  uint8_t submap_sub_real; /* ...and $1F11 + index, before we wrote it    */
  unsigned pos_real;    /* ...and their own position index                */
  bool lent_used[RR_SMW_LENT_SLOTS];   /* the position slots lent out       */
  unsigned lent_slot[RR_SMW_LENT_SLOTS]; /* ...which ones                   */
  uint8_t lent_real[RR_SMW_LENT_SLOTS]; /* ...and what they said before     */
  bool held;            /* the aim is still the loader's, in the level    */
  uint8_t held_ninth;   /* the ninth bit the hold re-asserts              */
  uint8_t held_translevel; /* ...and the translevel                          */
  uint8_t origin_real;  /* $0109 before this module touches it            */
  uint8_t raw_origin;   /* ...and what the game itself leaves there       */
  uint8_t raw_entry;    /* $141A before this module touches it            */
  unsigned music_checks;/* fields the level's music has been looked at     */
  bool clock_set;       /* the level's clock has been checked              */
  uint8_t trace_mode;   /* the mode the load trace last spoke for          */
  unsigned trace_count; /* fields traced in this mode                      */
  unsigned load_notes;  /* load lines already printed                      */
  bool trace_room_seen; /* the room of the last reported load is known     */
  uint8_t trace_room_lo;/* ...its low 8 bits                                */
  uint8_t trace_room_hi;/* ...and its ninth                                */
  unsigned level_fields;/* fields the running level has been given         */
  bool entry_checked;   /* the level's first field has been looked at      */
  uint8_t entry_exit_type; /* $0DD5 as the level found it                 */
  bool entry_exit_seen; /* ...recorded                                     */
  bool completed;       /* a clear has been reported                      */
  unsigned flow_notes;  /* mode transitions already reported             */
  bool flow_seen;       /* the last reported mode is known               */
  uint8_t flow_mode;    /* ...and it is this                             */
  bool lives_set;       /* the run's lives have been written, once        */
} RrSmw;

static RrSmw s_rr_smw;

static void rr_smw_step(void);

/* ── the environment, read once ─────────────────────────────────────────── */

static void rr_smw_load(void) {
  const char *env;
  if (s_rr_smw.loaded) return;
  s_rr_smw.loaded = true;
  s_rr_smw.target_level = -1;
  env = getenv("RR_SMW_TARGET_LEVEL");
  if (env && *env) {
    char *end = NULL;
    const long value = strtol(env, &end, 16);
    if (end != env && value >= 0 && value <= 0x1FF)
      s_rr_smw.target_level = (int)value;
  }
  s_rr_smw.enabled = s_rr_smw.target_level >= 0;
  if (!s_rr_smw.enabled) return;
  env = getenv("RR_SMW_AUTO_ADVANCE");
  s_rr_smw.auto_advance = env && *env && strcmp(env, "0") != 0;
  env = getenv("RR_SMW_LIVES");
  {
    long lives = (env && *env) ? strtol(env, NULL, 10) : 3L;
    if (lives < 0) lives = 0;
    if (lives > 99) lives = 99;
    s_rr_smw.lives = (int)lives;
  }
}

/* ── lives ──────────────────────────────────────────────────────────────── */

/* Written once, on the first field of the first map or level, and then the game
 * owns the counter.
 *
 * A per-field clamp cannot work here, and the run that tried it says why. The
 * HUD draws $0F48 -- LDA $0DBE / INC A / draw -- so the displayed number is the
 * live counter plus one; $0DB4/$0DB5 are only the per-character COPIES the map
 * keeps ($20C4 copies $0DBE into them at map entry). Holding all three at a
 * value therefore shows that value plus one -- four when three were asked for --
 * and, worse, it keeps the counter standing at the value a death just left it
 * at, so the displayed number never moves. One write, before the level starts,
 * is the whole requirement. */
static void rr_smw_apply_lives(void) {
  unsigned i;
  if (s_rr_smw.lives <= 0 || s_rr_smw.lives_set) return;
  s_rr_smw.lives_set = true;
  g_snes->ram[RR_SMW_LIVES_CURRENT] = (uint8_t)(s_rr_smw.lives - 1);
  for (i = 0; i < RR_SMW_LIVES_COPIES; ++i)
    g_snes->ram[RR_SMW_LIVES_COPY + i] = g_snes->ram[RR_SMW_LIVES_CURRENT];
  fprintf(stderr, "[rr_smw] lives: %d (counter $0DBE=$%02X, the HUD draws +1)\n",
          s_rr_smw.lives, g_snes->ram[RR_SMW_LIVES_CURRENT]);
  fflush(stderr);
}

/* ── the level ──────────────────────────────────────────────────────────── */

/* A level's number is chosen when the level is LOADED, not when the player
 * enters it. Mode $13 calls $05:D796 (JSL from $00:16F4), and that routine reads
 * two tables:
 *
 *   $D7AB   LDA $141A / BNE    entered from the map?  (no: $D83E, the pipe path)
 *   $D7B3   LDX $95            the player's screen ($97 when $5B bit 0 is set)
 *   $D7BD   LDA $19B8,X        the exit table: the room's LOW 8 BITS
 *   $D7C3   STA $0E
 *   $D7C5   LDA $0DD6 / LSR / LSR / TAY    the submap index
 *   $D7CB   LDA $1F11,Y        nonzero => bit 8 of the room
 *   $D7D2   STA $0F            so $0F = 1 exactly when the player is on a small map
 *   $D7D4   LDA $1B93 / BEQ    a secondary exit is remapped through $F800/$FA00
 *   $D7E0   LDY $0E            the 9-bit room number, now the level's identity
 *   $D89F   STA $13BF          and the translevel, derived from it
 *
 * Pointing those two tables at the room the launcher named is therefore the way
 * to play that level, and it is the game's own way: the map fills the exit slot
 * and $1B93 from the exit the player took ($0D:A52B), increments $141A and sets
 * $0100 = $0F ($00:D273), and the loader reads what the map wrote. Nothing about
 * the player moves.
 *
 * Writing $0E or $13BF directly cannot work, and an earlier version of this
 * module did exactly that: it wrote $0E, $13BF, $1B93 and $141A, re-pointed the
 * mode at $0F and let the game fade in. Both values are overwritten from these
 * two tables before the level is picked, so the load reproduced a plain entry
 * into whatever the current screen's exit pointed at -- the test level. There is
 * no forced mode here any more: the guest enters a level when it wants to.
 *
 * The ninth bit is the one part that is not in a table, so it is borrowed for
 * the length of the load: the submaps and the position index they are read
 * through are set from the fade to the moment the level runs, and the player's
 * own are put back on the first field of the level, so the map is drawn as they
 * left it afterwards.
 *
 * $19D8 is left alone on purpose: it says "this exit is a secondary one", not
 * part of the room number, and so are $0100, $1B93 and the exit table $19B8.
 * $141A is not written either: it is "entered through an exit", the flag a pipe
 * sets, and the loader's own test on it also gates the level's time limit. */

/* The overworld slot the loader would read for the player's position.
 *
 * $05:D84D-$D89B builds it: `$1F1F,X` and `$1F21,X` (X = $0DD6) carry four bits
 * each plus one high bit each, giving a ten-bit index, and `+$0400` is added
 * when the submap byte for the position is set. `LDA $7E:D000,X` then reads the
 * translevel the map has for that slot -- the level under Mario's feet. */
static unsigned rr_smw_ow_base(void) {
  unsigned pos = (unsigned)g_snes->ram[RR_SMW_POS] |
                 ((unsigned)g_snes->ram[RR_SMW_POS + 1] << 8);
  unsigned index;
  uint8_t lo;
  uint8_t hi;
  if (pos > 0x03FFu) pos = 0;              /* the two words are read at +0, +2 */
  lo = g_snes->ram[RR_SMW_POS_DATA + pos];
  hi = g_snes->ram[RR_SMW_POS_DATA + pos + 2u];
  index = (unsigned)(lo & 0x0Fu) | ((unsigned)(hi & 0x0Fu) << 4) |
          ((unsigned)(lo & 0x10u) << 4) | ((unsigned)(hi & 0x10u) << 5);
  return index;
}

static unsigned rr_smw_ow_slot(unsigned sub) {
  unsigned index = rr_smw_ow_base();
  if (g_snes->ram[RR_SMW_SUBMAP + sub] & 0x0Fu) index += RR_SMW_OW_SUBMAP_BIAS;
  return index;
}

/* Lend one position slot the stage's translevel, remembering what it said.
 *
 * Both halves of the slot are lent -- with and without the $0400 submap bias --
 * because which half the loader reads is decided by $1F11[$0DD6>>2] at the
 * moment it runs, and the guest clears that byte itself: $00:A0A0 is
 * `STZ $1F11`, one instruction before mode $10 starts the next load. A write
 * from this module happens at a field boundary, so it cannot win that race --
 * but it does not have to: whichever half is read, it holds the same room. */
static void rr_smw_lend_slot(unsigned slot, uint8_t value) {
  unsigned i;
  unsigned free_slot = RR_SMW_LENT_SLOTS;
  if (slot >= 0x800u) return;
  for (i = 0; i < RR_SMW_LENT_SLOTS; i++) {
    if (s_rr_smw.lent_used[i] && s_rr_smw.lent_slot[i] == slot) {
      g_snes->ram[RR_SMW_OW_LEVELS + slot] = value;
      return;
    }
    if (!s_rr_smw.lent_used[i] && free_slot == RR_SMW_LENT_SLOTS) free_slot = i;
  }
  if (free_slot == RR_SMW_LENT_SLOTS) return;   /* the budget is spent */
  s_rr_smw.lent_used[free_slot] = true;
  s_rr_smw.lent_slot[free_slot] = slot;
  s_rr_smw.lent_real[free_slot] = g_snes->ram[RR_SMW_OW_LEVELS + slot];
  g_snes->ram[RR_SMW_OW_LEVELS + slot] = value;
}

static void rr_smw_lend_room(void) {
  const unsigned base = rr_smw_ow_base();
  rr_smw_lend_slot(base, s_rr_smw.held_translevel);
  if (base + RR_SMW_OW_SUBMAP_BIAS < 0x800u)
    rr_smw_lend_slot(base + RR_SMW_OW_SUBMAP_BIAS, s_rr_smw.held_translevel);
}

static void rr_smw_unlend_slots(void) {
  unsigned i;
  for (i = 0; i < RR_SMW_LENT_SLOTS; i++) {
    if (!s_rr_smw.lent_used[i]) continue;
    s_rr_smw.lent_used[i] = false;
    if (s_rr_smw.lent_slot[i] < 0x800u)
      g_snes->ram[RR_SMW_OW_LEVELS + s_rr_smw.lent_slot[i]] = s_rr_smw.lent_real[i];
  }
}

/* Aim the loader at this stage's room, for the length of the transfer.
 *
 * The room reaches the loader along one of three routes, and the game -- not
 * this module -- picks which, out of $141A and $0109:
 *
 *   $141A != 0   the exit table ($19B8, one byte per screen in $95).
 *   $141A == 0   $0109 when it is non-zero -- the loader takes it and turns it
 *                into a room itself ($D8A2: room = $0109 < $25 ? $0109 : -$24).
 *   $141A == 0   otherwise $7E:D000, the overworld's own position table.
 *   and $0109 == 0
 *
 * The first and the third are filled, which between them cover both values of
 * $141A, so the second is never needed -- and $0109 is held at zero instead.
 * That is not tidiness: $0109 is also what the load reads to decide whether to
 * request the level's music ($00:971B: `LDA $0109 / BEQ` plays it, `CMP #$E9 /
 * BNE` skips it), so a $0109 that names the room is a level that starts silent
 * and keeps whatever was playing before it. Writing a translevel there is what
 * made the last revision play the title screen's music in the level.
 *
 * Forcing $141A to 1 for the first route is what emptied the clock: the level's
 * TIME LIMIT is only initialised when it is zero (`$05:857D LDA $141A / BNE`,
 * which skips `STA $0F31` entirely), and the same is true of the level-entrance
 * overworld setup at $00:96DB. So the exit table is still pointed -- it costs
 * nothing and it is right if the game ever does set the flag, as a pipe does --
 * but the flag itself is no longer ours to write.
 *
 * Bit 8 of the room, and which half of the position table the loader reads, are
 * ONE byte: $1F11[$0DD6>>2]. $05:D88B builds the slot index and adds $0400 when
 * `LDA $1F11,Y / AND #$000F` is not zero, and $05:D8AE makes $0F -- the room's
 * ninth bit -- out of the same byte. $0DD6 is the player's own offset in the
 * overworld tables (`$04:8E55 LDA $0DB3 / AND #$00FF / ASL A / ASL A / STA
 * $0DD6`, $0DB3 being the character), so $1F11 is one byte per PLAYER and not
 * one per world: $1F13 onwards is something else entirely -- $1F17, $1F19,
 * $1F1F and $1F21 are the position words `$04:8540` fills, four bytes apart. An
 * earlier revision saved and restored seven bytes from $1F11, which put those
 * back where they were when the load started.
 *
 * The $0109 route indexes the same table with Y = 0 ($05:D8AE runs with the
 * Y of `LDY #$00` at $D840), so both bytes are written -- and rewritten on
 * every field of the window, because the overworld's own setup merges $13C3
 * into $1F11 ($04:9A93) and a byte that is put back after this module's last
 * write is a room whose ninth bit is gone: $38 becomes $14, and the yellow
 * switch palace is room $014.
 *
 * $13C3 is where that bit really lives -- $04:9AA2 is `ORA $13C3` -- and $1F11
 * is only its cache, refilled from it by that same routine. Pinning $1F11 alone
 * therefore lasted only until the guest next synced the cache, which is why the
 * switch palace kept winning; both are pinned now, to the same value.
 *
 * Everything touched here belongs to the map, and the map gets it back -- but
 * not on the level's first field: the level derives its own next room out of
 * these same bytes, so they stay lent until the run is back on the map. See
 * rr_smw_hold_aim. */
static void rr_smw_aim_load(void) {
  const bool high = s_rr_smw.target_level >= 0x100;
  const uint8_t ninth = high ? 1u : 0u;
  const unsigned room_low = (unsigned)s_rr_smw.target_level & 0xFFu;
  /* The loader turns a translevel back into a room itself -- $D8A2: subtract
   * $24 unless the byte is below $25 -- so a room above $0FF is a translevel of
   * at least $25, and a room below it is its own byte. The one byte that cannot
   * say $100 is $24 itself (the loader would not subtract it), so that room
   * travels as zero: position slot, submap byte and $0109 all zero. */
  const unsigned translevel = (high && room_low == 0) ? 0u
                             : high ? room_low + 0x24u
                                    : room_low;
  unsigned sub;

  if (!s_rr_smw.aimed) {
    s_rr_smw.pos_real = (unsigned)g_snes->ram[RR_SMW_POS] |
                        ((unsigned)g_snes->ram[RR_SMW_POS + 1] << 8);
    s_rr_smw.origin_real = g_snes->ram[RR_SMW_LOAD_ORIGIN];
    s_rr_smw.aimed = true;
  }
  if (!s_rr_smw.submap_saved) {
    /* The loader's own index: `$0DD6 & $00FF / LSR A / LSR A` at $05:D88B. */
    s_rr_smw.submap_sub = ((unsigned)g_snes->ram[RR_SMW_POS] & 0xFFu) >> 2;
    s_rr_smw.submap_real = g_snes->ram[RR_SMW_SUBMAP];
    s_rr_smw.submap_sub_real = g_snes->ram[RR_SMW_SUBMAP + s_rr_smw.submap_sub];
    s_rr_smw.submap_high_saved = true;
    s_rr_smw.submap_high_lo = g_snes->ram[RR_SMW_SUBMAP_HIGH];
    s_rr_smw.submap_high_hi = g_snes->ram[RR_SMW_SUBMAP_HIGH + 1u];
    s_rr_smw.submap_saved = true;
  }
  sub = s_rr_smw.submap_sub;

  g_snes->ram[RR_SMW_SUBMAP + sub] = ninth;
  g_snes->ram[RR_SMW_SUBMAP] = ninth;   /* the $0109 route's ninth bit */
  /* ...and the byte $1F11 is a cache of, or the cache is refilled from the
   * submap's own value and the room loses its ninth bit. Written every field of
   * the window for the same reason the byte above is. */
  g_snes->ram[RR_SMW_SUBMAP_HIGH] = ninth;
  g_snes->ram[RR_SMW_SUBMAP_HIGH + 1u] = 0;

  s_rr_smw.held_ninth = ninth;
  s_rr_smw.held_translevel = (uint8_t)translevel;
  s_rr_smw.held = true;
  rr_smw_lend_room();                     /* both halves of the position slot */
  g_snes->ram[RR_SMW_LOAD_ORIGIN] = 0;    /* "no level named here": plays the music */
}

/* Hold the room the whole time the run is in it.
 *
 * The aim used to be released on the level's first field, on the argument that
 * everything it touches belongs to the map and the map is what draws next. The
 * loader does not agree: a level that loads a room for ITSELF -- a door, a pipe,
 * a boss door, a death -- runs the same room derivation again, out of the same
 * three bytes, and it runs it while the run is still inside the level. Released,
 * those bytes say what the map said, and the derivation gives a different room.
 *
 * The Valley Ghost House log is that in one byte. Room $114 travels as
 * translevel $38 with the ninth bit set; the loader reads $1F11[$0DD6>>2] twice,
 * once to add $0400 to the position slot ($05:D88B) and once as the room's
 * ninth bit ($05:D8B7 LDA $1F11,Y / BEQ / LDA #$01 / STA $0F). The aimed load
 * carries sub[$0]=$01 slot=$476 and stores $13BF=$38, and the level reports
 * "makes the room $114". Every one of the twenty loads after it -- the door the
 * player opens four seconds in, and everything the load then loops through --
 * carries sub[$0]=$00 slot=$076: the ninth bit is back to the map's zero, the
 * slot falls back to the map's own $D076, and the room is $014, the yellow
 * switch palace, which is already beaten and therefore ends itself at once.
 *
 * So the two bytes stay lent until the run is back on the map: the position
 * slot, $1F11 at both indices the loader uses, and $13C3 (the byte $1F11 is a
 * cache of). They are re-asserted on every field of the stay, because the
 * overworld's setup merges $13C3 into $1F11 ($04:9A93) and a byte put back
 * after this module's last write is a room whose ninth bit is gone. */
static void rr_smw_hold_aim(void) {
  unsigned index;
  if (!s_rr_smw.held) return;
  /* The index is $0DD6's ($05:D88B), and it is the level's own while the level
   * runs -- the position is zero there, so index 0 is the one a reload reads.
   * Both it and 0 are written, and 0 is written first because that is the one
   * the $0109 route uses ($05:D8AE runs with LDY #$00). */
  index = ((unsigned)g_snes->ram[RR_SMW_POS] & 0xFFu) >> 2;
  if (index > 7u) index = 0;
  g_snes->ram[RR_SMW_SUBMAP] = s_rr_smw.held_ninth;
  g_snes->ram[RR_SMW_SUBMAP + index] = s_rr_smw.held_ninth;
  g_snes->ram[RR_SMW_SUBMAP + s_rr_smw.submap_sub] = s_rr_smw.held_ninth;
  g_snes->ram[RR_SMW_SUBMAP_HIGH] = s_rr_smw.held_ninth;
  g_snes->ram[RR_SMW_SUBMAP_HIGH + 1u] = 0;
  /* $0109 stays zero for the whole stay, and it is the byte that decides which
   * room a load inside the level gets.
   *
   *   $05:D842  LDY #$00 / LDA $0109 / BNE $D8A2
   *             nonzero: $0109 IS the room, and the overworld table is not read
   *             zero: the room comes from $7E:D000, which is lent above
   *
   *   $00:A096  mode $0C (the transition a level makes when it ends)
   *             nonzero: STZ $1F11 (the ninth bit), STA $0100 = $10 -- it
   *                      re-enters the same level with the bit wiped
   *             zero:    $00:A0B0, the return-to-overworld setup
   *
   * Restored on the level's first field, the game's own $E9 was both: room
   * $0C5 ($E9 - $24, which the load trace shows as $0E=$C5) for every door,
   * pipe and death inside the level, and the re-entry branch above for every
   * clear. Zero is also the value the music wants -- $00:96BE and $00:971A both
   * play on zero, only $E9 is the other one -- so a level entered this way
   * starts with its own track. */
  g_snes->ram[RR_SMW_LOAD_ORIGIN] = 0;
  rr_smw_lend_room();
}

/* The run is back on the map: the loader's levers are the map's again, and the
 * map is about to read $1F11 itself ($05:D88B adds $0400 out of it). */
static void rr_smw_release_aim(void) {
  s_rr_smw.held = false;
  rr_smw_unlend_slots();
  g_snes->ram[RR_SMW_POS] = (uint8_t)(s_rr_smw.pos_real & 0xFFu);
  g_snes->ram[RR_SMW_POS + 1] = (uint8_t)(s_rr_smw.pos_real >> 8);
  g_snes->ram[RR_SMW_LOAD_ORIGIN] = s_rr_smw.origin_real;
  if (s_rr_smw.submap_saved) {
    s_rr_smw.submap_saved = false;
    g_snes->ram[RR_SMW_SUBMAP + s_rr_smw.submap_sub] = s_rr_smw.submap_sub_real;
    g_snes->ram[RR_SMW_SUBMAP] = s_rr_smw.submap_real;
  }
  if (s_rr_smw.submap_high_saved) {
    s_rr_smw.submap_high_saved = false;
    g_snes->ram[RR_SMW_SUBMAP_HIGH] = s_rr_smw.submap_high_lo;
    g_snes->ram[RR_SMW_SUBMAP_HIGH + 1u] = s_rr_smw.submap_high_hi;
  }
}

/* The level's first field.
 *
 * Nothing is written here any more, and that is the whole of it. This used to be
 * where the aim was handed back: $0109 and the overworld position to the map,
 * and $1F11/$13C3 either here (slice 67) or on the map (slice 69). Every one of
 * those restores was a room the level would then load for itself and get wrong,
 * because the loader and the mode machine both read these bytes while the run is
 * inside the level: see rr_smw_hold_aim. The map gets them back on the map. */
static void rr_smw_release_load(void) {
  s_rr_smw.aimed = false;
}

/* One line per change of $0100: the mode machine's own inputs.
 *
 * A load that never becomes a level was the whole of the castle report: the
 * mode walked $0F -> $10 -> $11 -> $12 -> $13 and began again at $0F instead of
 * reaching $14, six times in seven seconds, and the only line the log had for
 * it was the load trace's, which cannot see the difference between the two
 * ends of the walk because $0F and $13 are the same routine. The bytes that do
 * carry the difference are all read by the mode handlers themselves ($00:968E
 * for $10, $00:96D5 for $11, $00:A59C for $12, $00:9F37 for $0F/$13), so one
 * line per transition names every input of the step that follows it.
 *
 * Nothing here is written. The cap is generous on purpose: a healthy entry
 * costs about ten lines, and a stalled one repeats far more than that. */
static void rr_smw_trace_flow(uint8_t mode) {
  if (s_rr_smw.flow_seen && mode == s_rr_smw.flow_mode) return;
  s_rr_smw.flow_seen = true;
  if (s_rr_smw.flow_notes >= 600u) return;
  s_rr_smw.flow_notes++;
  fprintf(stderr,
          "[rr_smw] flow: mode=$%02X was=$%02X trans=$%02X/%02X start=$%02X "
          "sub=$%02X id=$%02X game=$%02X fade=$%02X/%02X/%02X "
          "$13BF=$%02X $1493=$%02X $0DD5=$%02X $0109=$%02X\n",
          mode, s_rr_smw.flow_mode,
          (unsigned)g_snes->ram[RR_SMW_ENTRY],
          (unsigned)g_snes->ram[RR_SMW_TRANSITION],
          (unsigned)g_snes->ram[RR_SMW_START_FLAG],
          (unsigned)g_snes->ram[RR_SMW_SUB_ENTERED],
          (unsigned)g_snes->ram[RR_SMW_LEVEL_ID],
          (unsigned)g_snes->ram[RR_SMW_GAME_MODE],
          (unsigned)g_snes->ram[RR_SMW_FADE_STEP],
          (unsigned)g_snes->ram[RR_SMW_FADE_DIR],
          (unsigned)g_snes->ram[RR_SMW_MOSAIC],
          (unsigned)g_snes->ram[RR_SMW_TRANSLEVEL],
          (unsigned)g_snes->ram[RR_SMW_CLEAR_FLAG],
          (unsigned)g_snes->ram[RR_SMW_EXIT_TYPE],
          (unsigned)g_snes->ram[RR_SMW_LOAD_ORIGIN]);
  fflush(stderr);
  s_rr_smw.flow_mode = mode;
}

/* A load that starts inside a level begins a new entry, exactly as a load from
 * the map does.
 *
 * The entry's guard -- the field count the clear test needs and the two flags
 * that make $1493 safe take back -- re-armed only on the map, so every load a
 * level made for itself inherited the previous entry's state: $1493 standing
 * from the exit that caused the load was never cleared, the room reloaded with
 * a clear already latched on its first field, and the run looped $0F..$13
 * without ever reaching the level again. A pipe, a door, a boss door and a
 * death all enter through this window, and all of them are entries. */
static void rr_smw_rearm_entry(void) {
  s_rr_smw.level_fields = 0;
  s_rr_smw.entry_checked = false;
  s_rr_smw.entry_exit_seen = false;
  s_rr_smw.entry_exit_type = 0;
  s_rr_smw.completed = false;
  s_rr_smw.level_logged = false;
}

/* What the loader was looking at, in the fields it looks.
 *
 * Three lines per mode used to be the whole budget, and the mode is the same
 * for every load the level makes: a room chosen LATER in the same mode was
 * dropped, which is exactly the case the palace report needs -- the load that
 * decides a fortress is over and hands the run to a switch palace happens in
 * the same mode as the fortress's own entry. A log could therefore show a room
 * nobody asked for with no line saying which load chose it. A load that moves
 * the room is now always reported; the per-mode cap only quiets a load that
 * repeats itself, which is the case it was written for. */
static void rr_smw_trace_load(uint8_t mode) {
  const unsigned pos = (unsigned)g_snes->ram[RR_SMW_POS] |
                       ((unsigned)g_snes->ram[RR_SMW_POS + 1] << 8);
  const unsigned index = (pos >> 2) & 0x07u;
  const uint8_t screen = g_snes->ram[RR_SMW_SCREEN];
  const uint8_t room_lo = g_snes->ram[RR_SMW_ROOM];
  const uint8_t room_hi = g_snes->ram[RR_SMW_ROOM_HI];
  const bool room_changed = !s_rr_smw.trace_room_seen ||
                            room_lo != s_rr_smw.trace_room_lo ||
                            room_hi != s_rr_smw.trace_room_hi;
  if (mode != s_rr_smw.trace_mode) {
    s_rr_smw.trace_mode = mode;
    s_rr_smw.trace_count = 0;
  }
  if (!room_changed && s_rr_smw.trace_count >= 3u) return;
  if (s_rr_smw.load_notes >= 512u) return;
  s_rr_smw.trace_count++;
  s_rr_smw.load_notes++;
  s_rr_smw.trace_room_seen = true;
  s_rr_smw.trace_room_lo = room_lo;
  s_rr_smw.trace_room_hi = room_hi;
  fprintf(stderr,
          "[rr_smw] load%s: mode=$%02X game[$141A=$%02X $0109=$%02X "
          "sec=$%02X/$%02X] pos=$%04X "
          "sub[$%u]=$%02X slot=$%03X screen=$%02X exit=$%02X $0E=$%02X $0F=$%02X "
          "$13BF=$%02X $17BB=$%02X $0DDA=$%02X $1DFF=$%02X%s\n",
          s_rr_smw.from_map ? "" : " (not the map's)",
          mode, s_rr_smw.raw_entry, s_rr_smw.raw_origin,
          (unsigned)g_snes->ram[RR_SMW_SUB_EXIT],
          (unsigned)g_snes->ram[RR_SMW_SUB_EXIT2],
          pos, index,
          g_snes->ram[RR_SMW_SUBMAP + index], rr_smw_ow_slot(index), screen,
          g_snes->ram[RR_SMW_EXIT_TABLE + screen], room_lo,
          room_hi, g_snes->ram[RR_SMW_TRANSLEVEL],
          (unsigned)g_snes->ram[RR_SMW_ROOM_RECORD],
          g_snes->ram[RR_SMW_MUSIC], g_snes->ram[RR_SMW_MUSIC_SENT],
          room_changed ? "" : " (same room as the last load)");
  fflush(stderr);
}

/* A load that came from inside a level -- a pipe, a bonus area, a death.
 *
 * The level writes its own exit byte: $05:DBA5 is the in-level twin of the map's
 * $0D:A52B. It reads $1B95, takes one of the two bytes in the table at $05:DBA9
 * ({ $00, $C8 }), stores it in $19B8 for the player's screen and sets $141A
 * (`INC $141A`). A pipe therefore never needed this module to point that table,
 * and writing it from the load window used to hijack one: the aim rewrote all 32
 * bytes at the end of the very field the pipe had written its own in.
 *
 * Nothing here is written. This line records what the game chose, so "did the
 * pipe go where that level meant?" can be read off a log: $13BF is the level the
 * run is in and should be unchanged, and $19B8[$95] is the byte the level stored. */
static void rr_smw_note_exit(void) {
  const unsigned screen = (unsigned)g_snes->ram[RR_SMW_SCREEN] & 0x1Fu;
  if (s_rr_smw.exit_noted) return;
  s_rr_smw.exit_noted = true;
  fprintf(stderr,
          "[rr_smw] exit entry: the level's own -- $141A=$%02X, exit[$%02X]=$%02X "
          "($1B93=$%02X $1B95=$%02X), $13BF=$%02X kept; trans=$%02X start=$%02X "
          "sub=$%02X id=$%02X game=$%02X fade=$%02X/%02X/%02X "
          "$1493=$%02X $0DD5=$%02X\n",
          (unsigned)g_snes->ram[RR_SMW_ENTRY], screen,
          (unsigned)g_snes->ram[RR_SMW_EXIT_TABLE + screen],
          (unsigned)g_snes->ram[RR_SMW_SUB_EXIT],
          (unsigned)g_snes->ram[RR_SMW_SUB_EXIT2],
          (unsigned)g_snes->ram[RR_SMW_TRANSLEVEL],
          (unsigned)g_snes->ram[RR_SMW_TRANSITION],
          (unsigned)g_snes->ram[RR_SMW_START_FLAG],
          (unsigned)g_snes->ram[RR_SMW_SUB_ENTERED],
          (unsigned)g_snes->ram[RR_SMW_LEVEL_ID],
          (unsigned)g_snes->ram[RR_SMW_GAME_MODE],
          (unsigned)g_snes->ram[RR_SMW_FADE_STEP],
          (unsigned)g_snes->ram[RR_SMW_FADE_DIR],
          (unsigned)g_snes->ram[RR_SMW_MOSAIC],
          (unsigned)g_snes->ram[RR_SMW_CLEAR_FLAG],
          (unsigned)g_snes->ram[RR_SMW_EXIT_TYPE]);
  fflush(stderr);
}

/* The translevel the loader computed, back into a room: $05:D8A2 subtracts the
 * $24 that a room above $0FF carries, so the inverse is the same step. */
static unsigned rr_smw_room_of_translevel(unsigned translevel) {
  return translevel < 0x25u ? translevel : (translevel - 0x24u) + 0x100u;
}

/* What the load did with it, on the level's first field -- before the loader's
 * levers are released, because $1F11 still holds the byte the load was given
 * until then, and that byte is half the answer.
 *
 * $13BF is the translevel the loader stored and nothing else writes, so it says
 * which level number was read out of $7E:D000. It does NOT say which room the
 * level data came from: $05:D89B stores $13BF first and only then strips the
 * $24 the number carries, and $05:D8AE adds the room's ninth bit from $1F11. A
 * ninth bit that did not survive therefore leaves $13BF looking right -- $38 for
 * Valley Ghost House -- while the room the game actually loads is $014, the
 * yellow switch palace: its message screen, and a level that is already beaten,
 * which is why it ends by itself. So the line reports both halves. */
static void rr_smw_note_level(uint8_t mode) {
  const unsigned ninth_index = s_rr_smw.submap_sub;
  unsigned translevel;
  unsigned room;
  unsigned ninth;
  unsigned ninth_room;
  if (mode != RR_SMW_MODE_LEVEL || s_rr_smw.level_logged) return;
  s_rr_smw.level_logged = true;
  if (!s_rr_smw.ours) {
    fprintf(stderr, "[rr_smw] level: a pipe, a bonus area or a death -- "
                    "the game's own, left alone\n");
    fflush(stderr);
    return;
  }
  translevel = (unsigned)g_snes->ram[RR_SMW_TRANSLEVEL];
  room = rr_smw_room_of_translevel(translevel);
  ninth = g_snes->ram[RR_SMW_SUBMAP + ninth_index] ? 1u : 0u;
  ninth_room = ((translevel < 0x25u ? translevel : translevel - 0x24u) |
                (ninth << 8));
  fprintf(stderr,
          "[rr_smw] level: asked $%03X, $13BF=$%02X -> $%03X (%s); ninth bit "
          "$1F11[$%X]=$%02X ($13C3=$%02X) makes the room $%03X, $17BB=$%02X, "
          "midway=$%02X coins=$%02X%s\n",
          s_rr_smw.target_level, translevel, room,
          room == (unsigned)s_rr_smw.target_level ? "match" : "MISMATCH",
          ninth_index, (unsigned)g_snes->ram[RR_SMW_SUBMAP + ninth_index],
          (unsigned)g_snes->ram[RR_SMW_SUBMAP_HIGH],
          ninth_room, (unsigned)g_snes->ram[RR_SMW_ROOM_RECORD],
          (unsigned)g_snes->ram[RR_SMW_MIDWAY],
          (unsigned)g_snes->ram[RR_SMW_COINS],
          ninth_room == (unsigned)s_rr_smw.target_level ? "" : "  <- not this stage's");
  fflush(stderr);
}

/* The level's music.
 *
 * The loader works out the level's music and stores it, with two flags, in
 * $0DDA ($05:854E-$8560: the number out of the table at $05:84DB, bit 7 carried
 * over from what was there, bit 6 set when the number is the one that was
 * already loaded -- "do not restart it"). The request is made at $00:9729, and
 * that block is skipped when the byte is $40 or more (`CMP #$40 / BCS`) and when
 * $0109 is neither zero nor $E9 ($00:971B). The module keeps $0109 at zero for
 * exactly that reason, so the game's own request is the one that runs.
 *
 * What it cannot know from outside is whether the request *arrived*: $1DFB is a
 * queue that the NMI empties into the sound port a frame later ($00:8179:
 * `LDA $1DFB / STA $2142 / STA $1DFF / STZ $1DFB`), so an empty $1DFB says
 * nothing at all. $1DFF is the value last handed over, and that is the one worth
 * comparing: if it does not carry the level's track a few fields into the level,
 * the request the game made was lost and is made again here.
 *
 * Bit 7 of $0DDA is the star/P-switch flag and is left alone. */
static void rr_smw_apply_music(uint8_t mode) {
  uint8_t flags;
  uint8_t track;

  if (mode != RR_SMW_MODE_LEVEL || !s_rr_smw.ours) return;
  if (s_rr_smw.music_checks >= RR_SMW_MUSIC_CHECKS) return;
  s_rr_smw.music_checks++;
  flags = g_snes->ram[RR_SMW_MUSIC];
  track = (uint8_t)(flags & 0x3Fu);
  if (s_rr_smw.music_checks == 1u) {
    /* The first field only reports: the game queued its request in the load and
     * the NMI that takes it out of the queue runs after this hook, so $1DFF
     * cannot have moved yet. */
    fprintf(stderr, "[rr_smw] music: $0DDA=$%02X (track $%02X) $1DFF=$%02X "
                    "$1DFB=$%02X\n",
            flags, track, g_snes->ram[RR_SMW_MUSIC_SENT],
            g_snes->ram[RR_SMW_MUSIC_REQUEST]);
    return;
  }
  if (track == 0 || g_snes->ram[RR_SMW_MUSIC_SENT] == track) return;
  g_snes->ram[RR_SMW_MUSIC_REQUEST] = track;
  g_snes->ram[RR_SMW_MUSIC] = (uint8_t)((flags & 0x80u) | track);
  fprintf(stderr, "[rr_smw] music: track $%02X was never handed over "
                  "($1DFF=$%02X), asking again\n",
          track, g_snes->ram[RR_SMW_MUSIC_SENT]);
  fflush(stderr);
}

/* The level's TIME LIMIT, looked at once, on its first field.
 *
 * The load initialises it from the level's own header: $05:857D reads the header
 * byte, keeps its bottom two bits as an index into the table at $05:84D7
 * (00 02 03 04 -- no hundreds, or 200, 300, 400) and stores that in $0F31 with
 * $0F32/$0F33 cleared. $0F31 is the hundreds digit, so 300 is 03 00 00.
 *
 * Every bit of that is skipped when $141A is set, which is what left the clock
 * at 000 for a whole level. The flag is no longer written here, so this is a
 * backstop: a clock still at 000 after a load that the game itself flags as an
 * exit entry never got initialised, and 300 is put in its place. A clock at 000
 * after a map entry is the level's own answer -- index 0 is "no time limit" --
 * and is left alone. */
static void rr_smw_apply_clock(uint8_t mode) {
  if (mode != RR_SMW_MODE_LEVEL || !s_rr_smw.ours || s_rr_smw.clock_set) return;
  s_rr_smw.clock_set = true;
  if (g_snes->ram[RR_SMW_CLOCK] || g_snes->ram[RR_SMW_CLOCK + 1] ||
      g_snes->ram[RR_SMW_CLOCK + 2]) {
    fprintf(stderr, "[rr_smw] clock: %u%u%u from the level's header\n",
            (unsigned)g_snes->ram[RR_SMW_CLOCK],
            (unsigned)g_snes->ram[RR_SMW_CLOCK + 1],
            (unsigned)g_snes->ram[RR_SMW_CLOCK + 2]);
    fflush(stderr);
    return;
  }
  if (s_rr_smw.raw_entry == 0) {
    fprintf(stderr, "[rr_smw] clock: 000, and the level asks for no limit\n");
    fflush(stderr);
    return;
  }
  g_snes->ram[RR_SMW_CLOCK] = (uint8_t)((RR_SMW_CLOCK_DEFAULT / 100u) % 10u);
  g_snes->ram[RR_SMW_CLOCK + 1] = (uint8_t)((RR_SMW_CLOCK_DEFAULT / 10u) % 10u);
  g_snes->ram[RR_SMW_CLOCK + 2] = (uint8_t)(RR_SMW_CLOCK_DEFAULT % 10u);
  fprintf(stderr, "[rr_smw] clock: 000 after an exit entry ($141A=$%02X), "
                  "set %u\n", s_rr_smw.raw_entry, RR_SMW_CLOCK_DEFAULT);
  fflush(stderr);
}

/* ── the map ────────────────────────────────────────────────────────────── */

static void rr_smw_track_map(uint8_t mode) {
  if (mode == RR_SMW_MODE_MAP || mode == RR_SMW_MODE_MAP_LOAD) {
    rr_smw_release_aim();          /* the map reads $1F11 itself            */
    s_rr_smw.seen_map = true;
    s_rr_smw.from_map = true;      /* the next load is a level from the map  */
    s_rr_smw.ours = false;
  }
  /* Inside a level -- or being handed to a pipe, a bonus area or a death -- the
   * next load is not this stage's, and nothing here is ours to aim or repair. */
  if (mode == RR_SMW_MODE_LEVEL) {
    s_rr_smw.from_map = false;
    s_rr_smw.exit_noted = false;   /* the next exit entry gets its own line */
  }
  /* $0109 is one of the loader's own room sources and is written in the load
   * window and put back on the level's first field; nothing is written to it
   * here. $0DDA is never written outside the music check: bit 7 of it is the
   * star/P-switch flag, and $4535 is LDA $0DDA / BMI / STA $1DFB, so a value
   * left there silences the map and every level after it. */
  /* Back on the map -- after a death, or after a clear -- the next level
   * entered is this stage's room again, and it has not been reported yet. */
  if (mode == RR_SMW_MODE_MAP) {
    s_rr_smw.level_logged = false;
    s_rr_smw.completed = false;
    s_rr_smw.music_checks = 0;
    s_rr_smw.clock_set = false;
    /* A new entry: its own field count and its own first field. */
    s_rr_smw.level_fields = 0;
    s_rr_smw.entry_checked = false;
    s_rr_smw.entry_exit_seen = false;
    s_rr_smw.entry_exit_type = 0;
  }
}

/* ── a clear ────────────────────────────────────────────────────────────── */

/* A level that reports a clear before it has played one is not a clear.
 *
 * $1493 is the goaltape/keyhole flag and $0DD5 is the level's exit type; the
 * level sets both at its own end and the launcher advances on them. Nothing
 * checked that the level had actually run, so a value left standing from the
 * previous level -- or the map's own exit type -- read as "this level is
 * finished" on its first field. That is the shape of the report this run
 * carries: a stage that ends by itself a second after it starts. Half a second
 * is the smallest window that cannot be a load: the level has faded in and
 * taken input by then. */
static void rr_smw_note_clear(uint8_t mode) {
  if (!s_rr_smw.auto_advance || s_rr_smw.completed) return;
  /* The level and the two modes its end passes through -- never the map.
   *
   * The answer used to be read in mode $14 only, and a level that ends can leave
   * $14 in the same field it records the clear: the 0.14.63 run ends the level
   * at 00:47:25 with $1493=$01 $0DD5=$01, and the first field this module sees
   * after that is already mode $0C. Nothing was reported, so nothing advanced,
   * and a player who is never advanced walks back into the level they just beat
   * -- with its Yoshi coins restocked, which is the infinite-coin report.
   *
   * $00:A283 is `LDA #$0B / STA $0100`, so the modes after a clear are $0C, $0D
   * and then the map ($0E). The map is excluded on purpose: $0DD5 stands at 1 or
   * 2 for the whole visit there, and a report made from it would be the previous
   * $13CE is NOT one of the signals, and was for one release: it is the MIDWAY
   * POINT. `STA $13CE` at $05:B155 sits in the gate's own timed routine ($B13F
   * is `LDA $13 / AND #$03 / BNE`, a frame gate; $B145 `DEC $1DF5`), and the
   * overworld reads it back at $04:8F35 beside $0DD5 -- so a checkpoint sets it,
   * and reading it as a clear advanced the run the moment a player touched a
   * midpoint. It stays in the level line, where it says whether the level found
   * its own checkpoint already passed. */
  if (mode != RR_SMW_MODE_LEVEL && mode != RR_SMW_END_LEVEL &&
      mode != RR_SMW_END_LOAD)
    return;
  if (s_rr_smw.level_fields < 30u) return;
  if (g_snes->ram[RR_SMW_CLEAR_FLAG] == 0 &&
      g_snes->ram[RR_SMW_EXIT_TYPE] != 0x01 &&
      g_snes->ram[RR_SMW_EXIT_TYPE] != 0x02)
    return;
  /* $0DD5 is not only the level's answer. $80 is how a death is entered, $E0 a
   * keyhole, and both the level-end routine ($00:A269) and the map read it back
   * -- so a value the level found standing when it started is not this level's
   * answer, and the exit type it carries is not ours to clear. That is the whole
   * difference between this and the previous rule: a life lost into a ghost
   * house or a castle used to start with its death flag wiped. */
  if (s_rr_smw.entry_exit_seen &&
      g_snes->ram[RR_SMW_EXIT_TYPE] == s_rr_smw.entry_exit_type)
    return;
  s_rr_smw.completed = true;
  printf("[rr_smw] level_complete\n");
  fflush(stdout);
}

/* The level's first field: remember what the level found, and take back the one
 * value that is safe to take back.
 *
 * $1493 is the goaltape/keyhole timer and reads zero on a healthy entry, so a
 * nonzero value standing here is the previous level's and is cleared -- that is
 * the whole of the write, and a normal entry writes nothing at all.
 *
 * $0DD5 is not cleared any more, because it is not only a result. It carries the
 * entry as well as the exit: $80 is what the death routine stores ($00:D0CE),
 * $E0 what a keyhole stores ($04:E624), and the level-end routine ($00:A269) and
 * the map both read it back. Wiping it on the level's first field therefore told
 * a level entered after a death -- the commonest way into a ghost house or a
 * castle once the run has started -- that it had been entered cleanly. Its value
 * is recorded instead, and the clear test asks whether the level changed it. */
static void rr_smw_note_entry(uint8_t mode) {
  if (mode != RR_SMW_MODE_LEVEL) return;
  s_rr_smw.level_fields++;
  if (s_rr_smw.entry_checked) return;
  s_rr_smw.entry_checked = true;
  /* Always, not only when something is standing: the value the level found is
   * what the clear test compares against. */
  s_rr_smw.entry_exit_type = g_snes->ram[RR_SMW_EXIT_TYPE];
  s_rr_smw.entry_exit_seen = true;
  if (g_snes->ram[RR_SMW_CLEAR_FLAG] == 0 &&
      g_snes->ram[RR_SMW_EXIT_TYPE] == 0)
    return;
  fprintf(stderr,
          "[rr_smw] entry: a clear was standing before the level started "
          "($1493=$%02X $0DD5=$%02X); $1493 cleared, $0DD5 remembered\n",
          (unsigned)g_snes->ram[RR_SMW_CLEAR_FLAG],
          (unsigned)g_snes->ram[RR_SMW_EXIT_TYPE]);
  fflush(stderr);
  g_snes->ram[RR_SMW_CLEAR_FLAG] = 0;
}

/* ── one field ──────────────────────────────────────────────────────────── */

static void rr_smw_step(void) {
  uint8_t mode;
  rr_smw_load();
  if (!s_rr_smw.enabled) return;
  if (!g_snes || !g_snes->ram) return;
  mode = g_snes->ram[RR_SMW_MODE];
  rr_smw_track_map(mode);
  rr_smw_hold_aim();
  rr_smw_trace_flow(mode);

  /* The player is on the map: the run's lives are written once, and that is all
   * that happens here. The exit table ($19B8) used to be pointed from this field
   * so the loader would read this stage's room out of it, and that turned out to
   * be the worst kind of lever: a map entry never reads it ($141A is zero there,
   * as the load trace shows), but a PIPE inside a level does -- so every pipe in
   * every stage led back to this stage's room, and Mario arrived at a position
   * that was never a pipe exit. That is the "entering a pipe insta killed me"
   * report, and the table is not touched at all any more. */
  if (mode == RR_SMW_MODE_MAP || mode == RR_SMW_MODE_MAP_LOAD)
    rr_smw_apply_lives();

  /* The game's own transfer into a level, whatever the player walked into: the
   * loader's two questions are answered in here, in the field it asks them in --
   * but only for a load that came from the map. A pipe inside a level runs the
   * same handler with $141A set, and aiming that one rebuilds the pipe's room
   * out of the exit table: the pipe then leads wherever this stage's room is,
   * and Mario arrives in it at a position that was never a pipe exit. That is
   * the "entering a pipe insta killed me" report, and a pipe is the game's own
   * business. */
  if (mode >= RR_SMW_MODE_LEVEL_LOAD && mode <= RR_SMW_LOAD_LAST) {
    if (!s_rr_smw.aimed) {
      s_rr_smw.raw_entry = g_snes->ram[RR_SMW_ENTRY];
      s_rr_smw.raw_origin = g_snes->ram[RR_SMW_LOAD_ORIGIN];
    }
    if (s_rr_smw.from_map) {
      rr_smw_aim_load();
      s_rr_smw.ours = true;
    } else {
      s_rr_smw.ours = false;   /* a pipe's entry is not this stage's */
      rr_smw_note_exit();
      rr_smw_rearm_entry();    /* ...but it is an entry all the same */
    }
    rr_smw_trace_load(mode);
  }

  /* The level is running: the answer is reported first -- $1F11 is still the
   * byte the load was given, and whether the game left it alone is what says if
   * the room's ninth bit survived -- then the loader's levers are the player's
   * again, before the map is ever drawn. */
  if (mode == RR_SMW_MODE_LEVEL) {
    rr_smw_note_level(mode);
    rr_smw_release_load();
    rr_smw_apply_lives();
    rr_smw_apply_music(mode);
    rr_smw_apply_clock(mode);
    rr_smw_note_entry(mode);
  }

  rr_smw_note_clear(mode);
}
'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
  if (s_rr_beat_on < 0) s_rr_beat_on = getenv("RR_VERBOSE") != NULL;
""",
        """static void rr_beat_frame(void) {
  /* Before the diagnostic gate: the hosted-game flow is a feature, not a
   * trace, and a run without RR_VERBOSE used to inject nothing at all. */
  rr_smw_step();
  if (s_rr_beat_on < 0) s_rr_beat_on = getenv("RR_VERBOSE") != NULL;
""",
    )

def patch_framework_dkc_host(framework: pathlib.Path) -> None:
    """Hosted Donkey Kong Country: one level per stage, and one report line.

    DKC has no translevel byte and no overworld position table of the kind
    Super Mario World has. What it has is an ENTRANCE ID: `$7E:003E` is the byte
    the level loader reads, and every level, bonus room, Cranky's Cabin and
    save point of the game shares that 8-bit space (the disassembly's
    !Define_DKC1_EntranceID_* constants name all of it; the forty levels the
    launcher picks from are the `_Main` ones).

    Two writes make a stage's level the one the loader loads, and the reason
    there are two is `$00:80827B`:

      $8082A2  LDA $3E / JSL $BCBAAD / LDA $40 / STA $3E     the file/boot path
      $8082B0  LDX $3E / LDA $7EF9FC,X / STA $3E             the map's path

    The map's path runs when `$0527` is set -- `$80E165` is `LDA #$0001 / STA
    $0527` on the way into the map, and it is the "the map named an entrance"
    flag, cleared by the loader. The other path overwrites `$3E` with `$40`, the
    "ID of last exit taken" byte the map also carries. So this holds `$3E`,
    `$40` and `$0527` together while the world map is up: whichever path the
    loader takes, it lands on the target. `$3F` is cleared with `$3E` because
    the map's path reads them as one 16-bit index.

    "A level is running" is sprite slot 0: `$7E:0000` holds
    `NorSpr01_DonkeyKong` ($01) or `NorSpr02_DiddyKong` ($02) in a level and
    `OWSpr10_MapDK` ($10) / `OWSpr12_MapDiddy` ($12) on the map. `$050A` looks
    like the mode byte and is not one: `$8081C9` is `STA $050A / STZ $050C`
    resolving a per-frame handler from a table based at `$050A`, the map's table
    is `DATA_8081EF` in this Rev 2 image (`$81F1` in v1.0 -- `$C0:81B8` is
    `LDA #$81EF`), and only the continue-barrel path `$8081B6` installs it, so a
    level that ends leaves the level's own table in `$050A`. The module reads it
    for the trace only.

    A clear is `$057D` bit 4. `$BCB912` sets it (`LDA #$0010 / TSB $057D`) on the
    exit door's first use, and `$80E296` plays
    `!Define_DKC1_MusicID_BeatLevel` off it; `$80CF21` clears it (`TRB #$0010`)
    on the way into a level, so it cannot be stale. Bit 0 of the same word is
    "an exit was taken" of any kind (`$B88383`), and the title screen uses the
    whole word as a cheat-code counter -- which is why the report needs the map
    handler to have been left behind and a level to have started under this
    module's aim.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new, 1), encoding="utf-8")

    module = r'''/* ── Retro Roulette: hosted Donkey Kong Country ─────────────────────────────
 *
 * A stage is one level, chosen by the launcher (RR_DKC_TARGET_LEVEL). The module
 * holds the entrance and hands the game's own frame routine the level start,
 * from a state the game is already in. See patch_framework_dkc_host in
 * scripts/build_snes.py for the ROM behind every constant.
 *
 * `$7E:0508` is the routine the game calls once a frame: the NMI prologue at
 * `$A976` is `REP #$30 / PHA / PHX / PHY / LDA $4210 / LDA #$8F / STA $2100 /
 * REP #$20 / JMP ($001C)`, and when `$1C` holds `$80A9` the frame routine runs
 * `LDX.w #$0000 / JSR.w ($0508,x)`. `$8081C9` is what normally fills it from a
 * table based at `$050A`; writing it directly is the same lever one lookup
 * earlier.
 *
 * **Do not write `$1C`.** 0.14.69 wrote it once and the intro took it back;
 * 0.14.70 rewrote it every field, which started the level one second after
 * power-on -- while the boot sequence was still running. `$8070` sets
 * `$051A = $0080` (the blank `$2100` is restored from it on every idle NMI) and
 * then never returns, so the run ended with `inidisp=$80`, `pc=$00C223` parked
 * on a `WAI` loop and an `$1C` of `$A98E` for a hundred and sixty seconds. The
 * module now *waits* for the game's own frame machine: `$1C == $80A9` (or a
 * handler from the level tables already in `$0508`), and only then takes the
 * level. That is the state the map's A press runs in.
 *
 * The entrance has to be standing when the loader reads it, and that is later
 * than it looks. `$8279` is the loader -- `$80827B` in v1.0 -- and the field its
 * handler appears in is the field it runs in, not the field it is installed in:
 *
 *   $8082E8  LDA $40 / ASL / TAX / LDA.l DATA_81D102,x / STA $1E15
 *   $8082A2  LDA $3E / JSL $BCBAAD / LDA $40 / STA $3E     <- $3E becomes $40
 *   $8082AC  LDA $3E / BNE ... / LDA #EntranceID_JungleHijinxs_Main / STA $3E
 *
 * 0.14.69 stopped aiming a fixed thirty fields after the jump; the loader ran
 * two seconds later, so `$3E` became whatever `$40` held and `$8082AC` supplied
 * its default -- the first level in the game. The aim is written on every field
 * from the jump until the level is actually running.
 *
 * **The intro is pressed through.** From power-on to the first field a level
 * start survives, Donkey Kong Country spends about thirty seconds on its logos,
 * its title screen and the file select -- and the longest part of it is the game
 * waiting for a human who is not there: the title screen sits on its own, and
 * the file select never picks a file. Nothing about that wait needs a human and
 * nothing about it needs a write to the game's memory: the module answers
 * `rr_boot_press()` with the pad bits the intro asks for -- Start, then A, in
 * taps -- and `host_main.c` ORs them into the word it already hands the guest,
 * so the game sees exactly what a player's hand would send. The presses stop on
 * the field the game's own frame routine comes up.
 *
 * **One stage per process.** A process owns the single stage the launcher drew
 * for it: the entrance is held until the level runs, the clear is reported, and
 * the game's job is over -- the launcher ends it and moves the run on. A stage
 * used to be handed to the running game instead, started over the exit sequence
 * of the stage just cleared, which is what "i think at the end i got sent into
 * another level. Dont do that" was. `RR_DKC_SEQUENCE` still exists as the
 * module's own multi-stage mode (the harness drives it, and it is how a clear
 * is proven to arm exactly one stage); the launcher sends one entrance.
 *
 * **The clear is not a field the level owns.** `$057D` bit 4 is set by the exit
 * door (`$BCB912`) and the game's own exit sequence takes `$0508` off the level
 * set before the tally -- so bit 4 is ordinarily spent while the module is
 * looking at something that is *not* the level's frame routine. It used to be
 * read only from inside `$9723`, which missed it and started the same stage
 * again from the map: "auto advance did not work and I'm in 1-1 for the second
 * time". The clear is now read before the handler is dispatched, in every state
 * the module can be in.
 *
 * **`$9723` is not proof of a level.** The world map's table is `$81F0 =
 * `{$82D2, $9723}`, the same frame routine a level runs, and DKC's own load of
 * the map -- and of the level the map's A press picks -- goes through the level
 * tables under it. 0.14.76 took any `$9723` for "a level of ours is playing",
 * so the map that came up at boot counted as one: the module then waited for a
 * stage to end that had never started, and every stage the run asked for
 * arrived as the map's own 1-1. What is running is ours only when the entrance
 * it dispatches is the stage's; anything else that runs `$9723` is the game's,
 * and a stage is started over it -- at boot, or after a clear.
 *
 * **The stage is decided at the load, not at the level.** `$8082A2` is
 * `LDA $40 / STA $3E` and `$8082AC` puts `$16` (Jungle Hijinxs) there when `$40`
 * is zero, and both run in the loader's own field, `$8279`. The game's own level
 * start walks through the same two fields (`$822C`, then `$8279`): its boot
 * load, a game over's, the map's A press. 0.14.77 waited for a level that was
 * not ours to *run* and started the stage over that, which is a level change
 * from inside a level -- the boot's own 1-1 was played first ("it shouldn't
 * need to complete 1-1") and the second start came out as a square that is not
 * a level. The aim now stands on the load itself, so the boot's own load is
 * asked for the stage the run picked and 1-1 never comes up.
 *
 * **A clear ends the game's job.** One stage per process: the launcher draws the
 * stage, this module holds that entrance until the level runs, and the clear is
 * reported to the launcher, which ends the game and starts the next drawn stage
 * itself. The next stage is never started from inside the running game -- the
 * exit sequence of the stage just played is not a door into another level
 * ("i think at the end i got sent into another level. Dont do that"). The
 * `RR_DKC_SEQUENCE` run below is the module's own multi-stage mode, which the
 * harness drives; the launcher no longer uses it.
 *
 * **Every stage re-arms the clear.** The exit door's bit (`$057D` bit 4) is
 * cleared by the game on the way into a level (`$80CF21` is `TRB #$0010`), and
 * a stage started over the exit sequence does not pass through it -- so the bit
 * stays set, `beat_armed` (which needs it clear) never comes back, and the next
 * clear is never read. The stage the run was moved into became a dead end; the
 * flag is now re-armed with the start, which is what the game itself does.
 *
 * **A cleared stage is left in a fifth of a second.** DKC's way back to the
 * world map does not complete in this host: after the exit door the game runs
 * the exit sequence and then drops into its sound-engine handshake -- `$8AB517`
 * spinning on `$2140`, "expected $01, last $81", tens of thousands of reads --
 * and from there into an IRQ storm (`irq=61440` per sixty frames). The map's
 * own load (`$82D2`) never comes, so waiting for it is waiting forever, and
 * 0.14.79 waited six seconds before taking the stage anyway. The next stage is
 * now started while the exit animation is still playing: twelve fields after
 * the clear. The transition is never entered, so it cannot swallow the run.
 *
 * **A start the game throws away has to be asked for again.** `$82D2` is the
 * map's loader and its own init ends by installing the map's frame routine over
 * whatever `$0508` held, so a level start written into it can be replaced before
 * it is ever called. 0.14.78 cleared its "a start is in flight" flag on the
 * first field it saw something else running, and from then on nothing was owed
 * and the module left the map alone for good -- *"auto advance still dowant
 * work"*. The flag is now spent only when nothing is owed at all, so the start
 * is asked for again 45 fields later, and the settle that starts a stage from
 * the map counts *map frames* (90 of them) instead of whatever the exit
 * sequence had already accumulated.
 *
 * What is written where follows from the same reading:
 *
 *   `$822C`, `$8279`   a stage that is owed is asked for here, over the load
 *                      the game is running for itself
 *   `$82D2`            the map's own load -- `LDA $40 / STA $3E`, the square
 *                      the Kong stands on. Never written; the map coming up is
 *                      the stage's end, and the next stage starts from it
 *   `$9723`, `$9ADA`   the running level: ours only if the entrance is the
 *                      stage's *and* a load ran since the last start; the map's
 *                      frames dispatch the square, not a level
 *   anything else      the boot, the intro, a game over screen -- the last
 *                      resort `$8070`, as before
 *
 * **A clear owes the next stage.** DKC's world map runs the second entry of its
 * own table -- `$81F0` is `{$82D2, $9723}` -- so the map's frame routine is the
 * same `$9723` a level runs. The outside-a-level branch therefore cannot see the
 * map arrive: `$82D2` is up for about a field and `$9723` follows. A clear arms
 * the next entrance and, from then on, the module takes the first opportunity
 * it gets -- any field outside the level set at all, not after the boot grace --
 * and, if the level set never lets go (`$9723` still running because it is the
 * map), starts the next stage itself once the exit sequence has had its time
 * (`RR_DKC_ADVANCE_TIMEOUT`). Without that, a cleared stage put the Kong on the
 * map and left him there: "completing the stage did not auto advance".
 *
 * **The aim belongs to the stage start, not to the level.** A bonus area is a
 * level like any other in this game: the barrel runs the same loader (`$8279`)
 * with the subarea's own entrance, and the way out of it runs the loader again
 * with the level's *from-bonus* entrance -- the one that puts the Kong back at
 * the barrel's exit instead of at the start. Writing this stage's entrance over
 * `$3E`/`$40` in either of those loads is what made a subarea "put me at the
 * beginning of a stage". The aim is therefore written only from the moment a
 * stage start is written until the level's own frame routine takes over; after
 * that the game owns `$3E` for the rest of the stage, and a load it runs by
 * itself is described once and left alone.
 *
 * "The level is running" is `$9723` (v1.0 `$9713`, `CODE_809713`): the second
 * entry of both level tables -- `$81E4` is `{$8279, $9723}` and `$81F0` is the
 * map's `{$82D2, $9723}` -- and it dispatches `$3E` through `DATA_80C5BD`, two
 * words per entrance, which is why `$3E` at that moment is the level actually
 * being played and is what the trace reports.
 */

#define RR_DKC_ENTRANCE      0x003Eu  /* $8082A2: the byte the loader reads   */
#define RR_DKC_ENTRANCE_HI   0x003Fu  /* ...and the high half of its index    */
#define RR_DKC_EXIT_ID       0x0040u  /* "ID of last exit taken", same byte   */
#define RR_DKC_MAP_ASK       0x0527u  /* $80827B reads $3E as an index if set */
#define RR_DKC_NEXT_ID       0x0565u  /* the entrance an exit hands over to   */
#define RR_DKC_NMI           0x001Cu  /* $A98B: JMP ($001C), the frame switch */
#define RR_DKC_FRAME         0x80A9u  /* ...and the value that runs a frame   */
#define RR_DKC_HANDLER       0x0508u  /* the frame routine calls this         */
#define RR_DKC_HANDLER_BASE  0x050Au  /* $8081C9: the table it came from      */
#define RR_DKC_LEVEL_START   0x8070u  /* CODE_80806F in v1.0: level start     */
#define RR_DKC_LEVEL_INIT    0x822Cu  /* $81E1[0]; $80822E in v1.0            */
#define RR_DKC_LEVEL_LOADER  0x8279u  /* $81E4[0]; $80827B in v1.0            */
#define RR_DKC_LEVEL_RUN     0x9723u  /* $81E4[1]; $809713 in v1.0            */
#define RR_DKC_LEVEL_ALT     0x9ADAu  /* $81E8[1]; $809ACC in v1.0            */
#define RR_DKC_MAP           0x82D2u  /* $81F0[0]; $8082CF in v1.0            */
#define RR_DKC_FLAGS         0x057Du  /* the game's global flag word          */
#define RR_DKC_BEAT          0x0010u  /* $BCB912: this level's exit was used  */
#define RR_DKC_LEVEL_FLAGS   0x1E15u  /* $8082E8: DATA_81D102[$40]            */
#define RR_DKC_LIVES         0x0575u  /* the life counter                     */
#define RR_DKC_SLOT0         0x0000u  /* sprite slot 0, for the trace         */
#define RR_DKC_BOOT_GRACE    45u      /* fields before a start is considered   */
#define RR_DKC_WAIT_MAX      3600u    /* fields waiting for the frame machine  */
#define RR_DKC_WAIT_LOG      300u     /* fields between waiting lines          */
#define RR_DKC_PENDING_MAX   900u     /* fields a start may stay uncalled      */
#define RR_DKC_JUMPS_MAX     12u      /* level-start writes before giving up   */
#define RR_DKC_STATE_FIELDS  600u     /* one state line every ten seconds      */
#define RR_DKC_SEQ_MAX       64u      /* entrances this process may play      */
#define RR_DKC_RESTART_GRACE 1800u    /* fields outside a level before a start
                                       * that nothing asked for is taken      */
#define RR_DKC_LEAVE_SETTLE  12u      /* fields a cleared level is given before
                                       * the next one is started: the game's own
                                       * way back to the map does not finish in
                                       * this host (see the notes above)      */
#define RR_DKC_HURRY_MAX     3600u    /* guest fields the intro may be pressed
                                       * through before the presses stop (a
                                       * minute of game time)                */
#define RR_DKC_PRESS_HOLD    3u       /* fields a tap is held                 */
#define RR_DKC_PRESS_PERIOD  30u      /* fields between taps (half a second)  */
#define RR_DKC_PRESS_MAX     40u      /* taps before the module gives up      */
#define RR_DKC_PRESS_LOG     600u     /* fields before a silent intro is noted */
#define RR_DKC_PAD_START     0x0008u  /* snes_overlay_draw.h: SNES_PAD_START  */
#define RR_DKC_PAD_A         0x0100u  /* ...and SNES_PAD_A                    */
#define RR_DKC_MAP_SETTLE    90u      /* map frames before a stage is started
                                       * from it: its own init runs under the
                                       * frame routine for a moment and the last
                                       * thing it does is install it again      */
#define RR_DKC_LIVES_DEFAULT 5

typedef struct RrDkc {
  bool loaded;            /* the environment has been read                 */
  bool enabled;           /* the launcher named an entrance                */
  bool auto_advance;      /* report a clear so the launcher can move on    */
  int  target;            /* the entrance this stage plays, 0..$FF         */
  int  seq[RR_DKC_SEQ_MAX]; /* RR_DKC_SEQUENCE: the stages this process owns */
  unsigned seq_len;       /* ...how many there are                        */
  unsigned seq_index;     /* ...and which one is playing                  */
  int  lives;             /* lives to leave the game, written once         */
  bool lives_written;     /* ...and it has been                           */
  bool aim_logged;        /* the aim has been reported once                */
  bool in_game;           /* the handler was in or entering a level        */
  unsigned out_fields;    /* consecutive fields outside a level            */
  unsigned pending;       /* consecutive fields a start has gone uncalled  */
  unsigned waited;        /* consecutive fields without a frame machine    */
  unsigned jumps;         /* level-start writes made                       */
  bool gave_up;           /* the budget is spent                           */
  bool level_logged;      /* the running level has been described          */
  bool ended_logged;      /* ...and the frame it stopped has been          */
  bool beat_armed;        /* $057D bit 4 was clear while the level ran     */
  bool completed;         /* a clear has been reported                     */
  bool advance_pending;   /* a clear owes the next stage                   */
  unsigned foreign_fields;/* fields a level that is not ours has been      */
  bool hold_logged;       /* a start was declined and why, once            */
  bool aiming;            /* the aim is ours until the level takes it      */
  bool started;           /* a level has run in this process               */
  bool own_load_logged;   /* the game's own load has been described        */
  bool load_logged;       /* the game's own level start has been described */
  bool load_seen;         /* a level load has run since the last start     */
  bool map_seen;          /* the map's load has run: the stage is over     */
  bool map_logged;        /* ...and it has been described                  */
  bool hurrying;          /* the intro is being pressed through            */
  unsigned hurry_fields;  /* guest fields spent pressing it through        */
  bool press_logged;      /* the first press has been described            */
  int  why;               /* 0 the stage start, 1 a clear, 2 the map       */
  unsigned level_fields;  /* fields the level has been given               */
  unsigned state_fields;  /* fields since the last state line              */
} RrDkc;

static RrDkc s_rr_dkc;

static void rr_dkc_step(void);

/* The intro is pressed through, not written into. `host_main.c` ORs what this
 * answers into the pad word it hands the guest every frame, so the presses are
 * the game's own input: Start on the title screen, then A on the file select,
 * in taps, until the game's own frame routine comes up. */
static void rr_dkc_hurry_off(const char *why) {
  if (!s_rr_dkc.hurrying) return;
  s_rr_dkc.hurrying = false;
  fprintf(stderr,
          "[rr_dkc] press: %s -- %u field(s), %u tap(s)\n",
          why, s_rr_dkc.hurry_fields,
          s_rr_dkc.hurry_fields / RR_DKC_PRESS_PERIOD);
  fflush(stderr);
}

/* host_main.c asks this once a frame, with the pad word it builds. */
uint32 rr_boot_press(void);

uint32 rr_boot_press(void) {
  unsigned tap;
  if (!s_rr_dkc.hurrying) return 0;
  if (s_rr_dkc.hurry_fields % RR_DKC_PRESS_PERIOD >= RR_DKC_PRESS_HOLD) return 0;
  tap = s_rr_dkc.hurry_fields / RR_DKC_PRESS_PERIOD;
  if (tap >= RR_DKC_PRESS_MAX) return 0;
  /* Start takes the title screen, A takes the file select: alternating taps are
   * what a player does, and one of them always lands on what is waiting. */
  return (tap & 1u) ? RR_DKC_PAD_A : RR_DKC_PAD_START;
}

static unsigned rr_dkc_word(uint16_t address) {
  return (unsigned)g_snes->ram[address] | ((unsigned)g_snes->ram[address + 1] << 8);
}

/* The level tables of this image, both halves. `$822C` is the init the level
 * start installs, `$8279` the loader, `$9723` the running level and `$9ADA` its
 * variant entry; the map's `$82D2` is in neither set. */
static bool rr_dkc_in_game(unsigned handler) {
  return handler == RR_DKC_LEVEL_INIT || handler == RR_DKC_LEVEL_LOADER ||
         handler == RR_DKC_LEVEL_RUN || handler == RR_DKC_LEVEL_ALT;
}

static bool rr_dkc_level_running(unsigned handler) {
  return handler == RR_DKC_LEVEL_RUN || handler == RR_DKC_LEVEL_ALT;
}

/* The two fields a level is decided in: `$822C` (the init) and `$8279` (the
 * loader), one field each. */
static bool rr_dkc_loading(unsigned handler) {
  return handler == RR_DKC_LEVEL_INIT || handler == RR_DKC_LEVEL_LOADER;
}

/* The game's frame machine is live: its own NMI routine is armed (`$A97A`
 * jumps through `$1C`), or it has already installed a handler from one of its
 * tables. Anything earlier is the boot sequence, and the level start does not
 * survive being run from inside it. */
static bool rr_dkc_ready(unsigned handler) {
  return rr_dkc_word(RR_DKC_NMI) == RR_DKC_FRAME ||
         handler == RR_DKC_MAP || rr_dkc_in_game(handler);
}

static void rr_dkc_load(void) {
  const char *env;
  if (s_rr_dkc.loaded) return;
  s_rr_dkc.loaded = true;
  s_rr_dkc.target = -1;
  s_rr_dkc.lives = RR_DKC_LIVES_DEFAULT;
  env = getenv("RR_DKC_TARGET_LEVEL");
  if (env && *env) {
    char *end = NULL;
    const long value = strtol(env, &end, 16);
    if (end != env && value >= 0 && value <= 0xFF) s_rr_dkc.target = (int)value;
  }
  env = getenv("RR_DKC_SEQUENCE");
  if (env && *env) {
    /* "0D,01,27" -- a run of consecutive stages the launcher gave this process.
     * The first one is the stage the launcher is on; the rest follow each clear. */
    const char *cursor = env;
    while (*cursor && s_rr_dkc.seq_len < RR_DKC_SEQ_MAX) {
      char *end = NULL;
      const long value = strtol(cursor, &end, 16);
      if (end == cursor) break;
      if (value >= 0 && value <= 0xFF) s_rr_dkc.seq[s_rr_dkc.seq_len++] = (int)value;
      cursor = end;
      while (*cursor == ',' || *cursor == ' ' || *cursor == ';') ++cursor;
    }
    if (s_rr_dkc.seq_len > 0) {
      s_rr_dkc.target = s_rr_dkc.seq[0];
      fprintf(stderr, "[rr_dkc] levels: %u stage(s) in this process:", s_rr_dkc.seq_len);
      for (unsigned i = 0; i < s_rr_dkc.seq_len && i < 16u; ++i)
        fprintf(stderr, " $%02X", (unsigned)s_rr_dkc.seq[i]);
      if (s_rr_dkc.seq_len > 16u) fprintf(stderr, " ...");
      fprintf(stderr, "\n");
      fflush(stderr);
    }
  }
  s_rr_dkc.enabled = s_rr_dkc.target >= 0;
  if (!s_rr_dkc.enabled) return;
  /* The intro -- the logos, the title screen, the file select -- is about
   * thirty seconds of game time and none of it is the run. What it waits for is
   * a hand on the pad; it gets one. */
  s_rr_dkc.hurrying = true;
  fprintf(stderr,
          "[rr_dkc] press: pressing through the intro (Start, then A) until "
          "entrance $%02X runs\n",
          (unsigned)s_rr_dkc.target);
  fflush(stderr);
  env = getenv("RR_DKC_AUTO_ADVANCE");
  s_rr_dkc.auto_advance = env && *env && strcmp(env, "0") != 0;
  env = getenv("RR_DKC_LIVES");
  if (env && *env) {
    const long lives = strtol(env, NULL, 10);
    if (lives > 0 && lives < 100) s_rr_dkc.lives = (int)lives;
  }
}

/* `$0527` is cleared because it is what makes the loader read `$3E` as an index
 * into `$7EF9FC` (a level's continue barrel) instead of as an entrance. */
static void rr_dkc_aim(void) {
  g_snes->ram[RR_DKC_ENTRANCE] = (uint8_t)s_rr_dkc.target;
  g_snes->ram[RR_DKC_ENTRANCE_HI] = 0x00u;
  g_snes->ram[RR_DKC_EXIT_ID] = (uint8_t)s_rr_dkc.target;
  g_snes->ram[RR_DKC_MAP_ASK] = 0x00u;
  if (!s_rr_dkc.lives_written) {
    s_rr_dkc.lives_written = true;
    g_snes->ram[RR_DKC_LIVES] = (uint8_t)s_rr_dkc.lives;
  }
}

/* Hand the frame routine the level start for the stage this module is on. The
 * aim is armed here and stays armed until the level's own frame routine takes
 * over; everything the stage counts is reset, so a clear spends exactly one. */
/* The clear: `$057D` bit 4 (`$BCB912` is `LDA #$0010 / TSB $057D`), reported
 * once per level. It is checked before the handler is dispatched, because it
 * does not always arrive with the level's routine still running -- the exit
 * door's own sequence takes `$0508` off the level set before the tally, so a
 * module that only looked for bit 4 from inside `$9723` never saw it, started
 * the same stage again from the map and left the run on 1-1 a second time. */
static void rr_dkc_beat(unsigned flags) {
  if (!s_rr_dkc.auto_advance || s_rr_dkc.completed || s_rr_dkc.gave_up) return;
  if (!s_rr_dkc.beat_armed || !(flags & RR_DKC_BEAT)) return;
  printf("[rr_dkc] level_complete\n");
  fflush(stdout);
  s_rr_dkc.beat_armed = false;
  if (s_rr_dkc.seq_index + 1u < s_rr_dkc.seq_len) {
    /* Another stage is ours: the next field the game is willing to start one, it
     * gets this entrance. `beat_armed` stays down until `$80CF21` clears bit 4
     * on the way into it, so this cannot fire twice. */
    ++s_rr_dkc.seq_index;
    s_rr_dkc.target = s_rr_dkc.seq[s_rr_dkc.seq_index];
    s_rr_dkc.advance_pending = true;
    s_rr_dkc.why = 1;             /* ...and it is the clear that owes it */
    s_rr_dkc.foreign_fields = 0;
    s_rr_dkc.load_seen = false;   /* the next stage has to be loaded again */
    fprintf(stderr,
            "[rr_dkc] next: entrance $%02X (stage %u of %u in this process)\n",
            (unsigned)s_rr_dkc.target, s_rr_dkc.seq_index + 1u, s_rr_dkc.seq_len);
  } else {
    /* This process owns one stage -- the launcher draws the stage and starts a
     * process for it -- so the clear is the end of the game's job. Nothing else
     * is written: the next stage is never started over this level's exit
     * sequence ("i think at the end i got sent into another level. Dont do
     * that"), the launcher ends the game and moves the run on. */
    s_rr_dkc.completed = true;
    fprintf(stderr,
            "[rr_dkc] done: the stage is cleared -- the launcher moves the run on\n");
  }
  fflush(stderr);
}

static void rr_dkc_start(unsigned handler, const char *why) {
  rr_dkc_aim();
  s_rr_dkc.out_fields = 0;
  s_rr_dkc.ended_logged = false;
  s_rr_dkc.level_logged = false;
  s_rr_dkc.beat_armed = false;
  s_rr_dkc.aiming = true;
  s_rr_dkc.own_load_logged = false;
  s_rr_dkc.hold_logged = false;
  s_rr_dkc.advance_pending = false;
  s_rr_dkc.foreign_fields = 0;
  s_rr_dkc.load_logged = false;
  s_rr_dkc.map_logged = false;
  s_rr_dkc.load_seen = false;
  s_rr_dkc.map_seen = false;
  s_rr_dkc.level_fields = 0;
  s_rr_dkc.state_fields = 0;
  s_rr_dkc.pending = 0;
  /* The game re-arms its own clear flag on the way into a level -- `$80CF21` is
   * `TRB #$0010` on `$057D` -- and a stage taken over the exit sequence never
   * walks through that door: the bit the exit door set is still standing when
   * the next level starts. `beat_armed` needs it clear, so it is never armed
   * again and the next clear is never read: the level the run was sent into is
   * a dead end. (The 142542 log has exactly that: `$01` started with
   * `$057D=$0010` and still had it six hundred fields later.) Re-arm it here,
   * the way the game would. */
  g_snes->ram[RR_DKC_FLAGS] &= (uint8_t)~RR_DKC_BEAT;
  g_snes->ram[RR_DKC_HANDLER] = (uint8_t)(RR_DKC_LEVEL_START & 0xFFu);
  g_snes->ram[RR_DKC_HANDLER + 1] = (uint8_t)(RR_DKC_LEVEL_START >> 8);
  fprintf(stderr,
          "[rr_dkc] start: handler $%04X -> $%04X (the frame routine calls it), "
          "entrance $%02X, lives $%02X (%s, jump %u)\n",
          handler, (unsigned)RR_DKC_LEVEL_START, (unsigned)s_rr_dkc.target,
          (unsigned)g_snes->ram[RR_DKC_LIVES], why, s_rr_dkc.jumps);
  fflush(stderr);
}

/* The stage that is owed: the first of this process (`!started`), the one a
 * clear owes (`advance_pending`), a restart after the map came up without one
 * (`map_seen` -- a game over), or a start of ours still in flight (`aiming`,
 * which is what keeps the load that start causes asked for our entrance). This
 * is the only condition under which
 * `$3E`/`$40` are written. A load, or a level, that the game runs for itself
 * while nothing is owed is a bonus barrel's and is never touched. */
static bool rr_dkc_owed(void) {
  return !s_rr_dkc.started || s_rr_dkc.advance_pending || s_rr_dkc.map_seen ||
         s_rr_dkc.aiming;
}

/* Why a stage is owed: what the trace calls the start, and how long it gives
 * the game before asking again. */
static const char *rr_dkc_reason(void) {
  return s_rr_dkc.why == 1 ? "the clear"
       : s_rr_dkc.why == 2 ? "the map"
                           : "the stage start";
}

/* Take the stage: one more jump out of the budget, then the level start. */
static void rr_dkc_take(unsigned handler) {
  if (++s_rr_dkc.jumps > RR_DKC_JUMPS_MAX) {
    s_rr_dkc.gave_up = true;
    fprintf(stderr,
            "[rr_dkc] start: giving up after %u level starts (handler=$%04X "
            "$3E=$%02X $1C=$%04X, asked $%02X)\n",
            RR_DKC_JUMPS_MAX, handler,
            (unsigned)g_snes->ram[RR_DKC_ENTRANCE], rr_dkc_word(RR_DKC_NMI),
            (unsigned)s_rr_dkc.target);
    fflush(stderr);
    return;
  }
  rr_dkc_start(handler, rr_dkc_reason());
}

static void rr_dkc_step(void) {
  unsigned handler;
  unsigned flags;
  unsigned entrance;

  rr_dkc_load();
  if (!s_rr_dkc.enabled) return;
  if (s_rr_dkc.hurrying) {
    ++s_rr_dkc.hurry_fields;
    if (!s_rr_dkc.press_logged && s_rr_dkc.hurry_fields >= RR_DKC_PRESS_LOG) {
      s_rr_dkc.press_logged = true;
      fprintf(stderr,
              "[rr_dkc] press: %u tap(s) in and the game is still on its intro "
              "(handler=$%04X $1C=$%04X)\n",
              s_rr_dkc.hurry_fields / RR_DKC_PRESS_PERIOD,
              (unsigned)rr_dkc_word(RR_DKC_HANDLER),
              (unsigned)rr_dkc_word(RR_DKC_NMI));
      fflush(stderr);
    }
    if (s_rr_dkc.hurry_fields >= RR_DKC_HURRY_MAX)
      rr_dkc_hurry_off("the game never came up");
  }
  handler = rr_dkc_word(RR_DKC_HANDLER);
  /* The moment the game's own frame routine is up, the intro is over and the
   * pad belongs to the player again. */
  if (s_rr_dkc.hurrying && rr_dkc_ready(handler)) rr_dkc_hurry_off("the intro is over");
  flags = rr_dkc_word(RR_DKC_FLAGS);
  /* Bit 4 clear while the level is ours arms the clear; bit 4 set spends it,
   * wherever the game is at that moment. */
  if (rr_dkc_in_game(handler) && !(flags & RR_DKC_BEAT)) s_rr_dkc.beat_armed = true;
  rr_dkc_beat(flags);
  if (s_rr_dkc.completed) return;

  /* The start has been written and not called yet. */
  if (handler == RR_DKC_LEVEL_START) {
    if (s_rr_dkc.gave_up) return;
    if (s_rr_dkc.aiming) rr_dkc_aim();
    if (++s_rr_dkc.pending >= RR_DKC_PENDING_MAX) {
      s_rr_dkc.gave_up = true;
      fprintf(stderr,
              "[rr_dkc] start: giving up after %u fields on an uncalled level start "
              "(handler=$%04X $1C=$%04X $050A=$%04X)\n",
              s_rr_dkc.pending, handler, rr_dkc_word(RR_DKC_NMI),
              rr_dkc_word(RR_DKC_HANDLER_BASE));
      fflush(stderr);
    }
    return;
  }
  if (s_rr_dkc.pending > 0 && !rr_dkc_loading(handler)) {
    /* `$8070` was written and the game replaced it without ever calling it --
     * the map's own init ends by installing its frame routine again, which is
     * exactly that. Not a failure: the start is asked for again below, on the
     * load that follows, and the map settles before it is asked at all. */
    fprintf(stderr,
            "[rr_dkc] start: the level start was replaced after %u fields "
            "(handler=$%04X $050A=$%04X) -- asking again\n",
            s_rr_dkc.pending, handler, rr_dkc_word(RR_DKC_HANDLER_BASE));
    fflush(stderr);
  }
  s_rr_dkc.pending = 0;

  /* `$822C` and then `$8279`, one field each, is where a level is decided:
   * `$8082A2` copies `$40` into `$3E` (`LDA $40 / STA $3E`) and `$8082AC` puts
   * `$16` there when that is zero -- Jungle Hijinxs, the first level. The
   * game's own level start walks through these same two fields: its boot load,
   * a game over's, the map's A press. So a stage that is owed is taken *here*,
   * standing on the load, and the game's own entrance is asked for ours
   * instead. That is the difference between a run that opens on 1-1 -- "it
   * shouldn't need to complete 1-1" -- and one that opens on the stage it
   * picked. Mid-stage the same two fields are a bonus barrel's subarea, or the
   * way back out of one, and the game's entrance has to survive them. */
  if (rr_dkc_loading(handler)) {
    s_rr_dkc.out_fields = 0;
    s_rr_dkc.waited = 0;
    s_rr_dkc.in_game = true;
    s_rr_dkc.load_seen = true;
    if (rr_dkc_owed()) {
      if (!s_rr_dkc.aiming && !s_rr_dkc.load_logged) {
        s_rr_dkc.load_logged = true;
        fprintf(stderr,
                "[rr_dkc] load: the game is loading entrance $%02X for itself "
                "(handler=$%04X $40=$%02X) -- asking for $%02X instead\n",
                (unsigned)g_snes->ram[RR_DKC_ENTRANCE], handler,
                (unsigned)g_snes->ram[RR_DKC_EXIT_ID],
                (unsigned)s_rr_dkc.target);
        fflush(stderr);
      }
      rr_dkc_aim();
      s_rr_dkc.aiming = true;
      s_rr_dkc.foreign_fields = 0;
    } else if (!s_rr_dkc.own_load_logged) {
      s_rr_dkc.own_load_logged = true;
      fprintf(stderr,
              "[rr_dkc] subarea: the game is loading its own level (handler=$%04X "
              "$3E=$%02X $40=$%02X, asked $%02X) -- left alone\n",
              handler, (unsigned)g_snes->ram[RR_DKC_ENTRANCE],
              (unsigned)g_snes->ram[RR_DKC_EXIT_ID],
              (unsigned)s_rr_dkc.target);
      fflush(stderr);
    }
    return;
  }

  /* The map's own load. `$82D2` is `LDA $40 / STA $3E` and then `$8344`, the
   * map's setup: `$40` here is the square the Kong stands on, and putting the
   * stage's entrance over it leaves the Kong on a square that is not a level.
   * Nothing is written on this field. The map coming up means the stage is over
   * -- a clear, or a game over -- and the next one is started from the map once
   * it is up, exactly as its A press would. */
  if (handler == RR_DKC_MAP) {
    s_rr_dkc.in_game = false;
    s_rr_dkc.aiming = false;
    s_rr_dkc.map_seen = true;
    s_rr_dkc.foreign_fields = 0;   /* the settle counts map frames, not the tally */
    if (s_rr_dkc.why == 0) s_rr_dkc.why = 2;
    if (!s_rr_dkc.map_logged) {
      s_rr_dkc.map_logged = true;
      fprintf(stderr,
              "[rr_dkc] map: the game is loading its map (handler=$%04X $3E=$%02X "
              "$40=$%02X, asked $%02X) -- left alone, the next stage starts "
              "from it\n",
              handler, (unsigned)g_snes->ram[RR_DKC_ENTRANCE],
              (unsigned)g_snes->ram[RR_DKC_EXIT_ID],
              (unsigned)s_rr_dkc.target);
      fflush(stderr);
    }
    return;
  }

  if (rr_dkc_level_running(handler)) {
    s_rr_dkc.out_fields = 0;
    s_rr_dkc.waited = 0;
    s_rr_dkc.in_game = true;
    ++s_rr_dkc.level_fields;
    /* `$9723` is a level's frame routine *and* the world map's -- `$81F0` is
     * `{$82D2, $9723}` -- so what is running has to be told apart by the
     * entrance it dispatches (`LDA $3E / ASL / ASL / TAX / JSR.w
     * (DATA_80C5BD,x)`), and the entrance only proves anything if a level load
     * has run since the last start. The map's own frames dispatch the square
     * the Kong stands on, which is not a level either. */
    entrance = (unsigned)g_snes->ram[RR_DKC_ENTRANCE];
    if (entrance == (unsigned)s_rr_dkc.target && s_rr_dkc.load_seen &&
        !s_rr_dkc.map_seen) {
      s_rr_dkc.aiming = false;
      s_rr_dkc.started = true;
      s_rr_dkc.advance_pending = false;
      s_rr_dkc.why = 0;
      s_rr_dkc.foreign_fields = 0;
      if (s_rr_dkc.own_load_logged) {
        s_rr_dkc.own_load_logged = false;
        fprintf(stderr,
                "[rr_dkc] subarea: back in the level (handler=$%04X $3E=$%02X)\n",
                handler, entrance);
        fflush(stderr);
      }
      if (!s_rr_dkc.level_logged) {
        s_rr_dkc.level_logged = true;
        fprintf(stderr,
                "[rr_dkc] level: entrance $%02X (asked $%02X) handler=$%04X "
                "$1E15=$%04X $0527=$%02X $0565=$%02X slot0=$%02X $057D=$%04X "
                "lives=$%02X seq=%u/%u\n",
                entrance, (unsigned)s_rr_dkc.target,
                handler, rr_dkc_word(RR_DKC_LEVEL_FLAGS),
                (unsigned)g_snes->ram[RR_DKC_MAP_ASK],
                (unsigned)g_snes->ram[RR_DKC_NEXT_ID],
                (unsigned)g_snes->ram[RR_DKC_SLOT0], flags,
                (unsigned)g_snes->ram[RR_DKC_LIVES],
                s_rr_dkc.seq_len ? s_rr_dkc.seq_index + 1u : 0u, s_rr_dkc.seq_len);
        fflush(stderr);
      }
      if (++s_rr_dkc.state_fields >= RR_DKC_STATE_FIELDS) {
        s_rr_dkc.state_fields = 0;
        fprintf(stderr,
                "[rr_dkc] state: entrance $%02X handler=$%04X slot0=$%02X "
                "$1E15=$%04X $057D=$%04X lives=$%02X fields=%u\n",
                entrance, handler, (unsigned)g_snes->ram[RR_DKC_SLOT0],
                rr_dkc_word(RR_DKC_LEVEL_FLAGS), flags,
                (unsigned)g_snes->ram[RR_DKC_LIVES], s_rr_dkc.level_fields);
        fflush(stderr);
      }
      return;
    }
    /* Something else is running the level routine: the world map's own frames,
     * an exit scene, or a level the game loaded for itself. When nothing is owed
     * it is a bonus barrel's or the way out of one and it is left alone. */
    {
      const bool owed = rr_dkc_owed();
      if (!owed) {
        /* Nothing is owed, so the aim is spent: this is a bonus barrel's level,
         * or the way back out of one, and the game owns `$3E` from here. */
        s_rr_dkc.aiming = false;
        if (!s_rr_dkc.own_load_logged) {
          s_rr_dkc.own_load_logged = true;
          fprintf(stderr,
                  "[rr_dkc] subarea: the game is running its own level (handler=$%04X "
                  "$3E=$%02X, asked $%02X) -- left alone\n",
                  handler, entrance, (unsigned)s_rr_dkc.target);
          fflush(stderr);
        }
        return;
      }
    }
    {
      const unsigned foreign = ++s_rr_dkc.foreign_fields;
      unsigned limit;
      if (s_rr_dkc.map_seen) {
        /* The map is up and a stage is owed: this is its A press. It gets a
         * second and a half to finish coming up first. */
        limit = RR_DKC_MAP_SETTLE;
      } else if (s_rr_dkc.aiming) {
        /* Our own start is in flight and something else is running -- the
         * game replaced it, or the load went somewhere else. Ask again soon. */
        limit = RR_DKC_BOOT_GRACE;
      } else if (s_rr_dkc.why == 1) {
        /* The level is over. DKC's own way back -- the exit sequence, the
         * tally, the map -- does not finish here: the game drops into its
         * sound-engine handshake (`$8AB517` reading `$2140`, tens of thousands
         * of times) and from there into an IRQ storm, and the map never comes.
         * That is in every log of a cleared stage, on every version, and it is
         * why waiting for the map is not an option: the next stage is started
         * while the exit animation is still playing, a fifth of a second in. */
        limit = RR_DKC_LEAVE_SETTLE;
      } else {
        limit = RR_DKC_BOOT_GRACE;
      }
      if (foreign < limit) return;
      fprintf(stderr,
              "[rr_dkc] %s: the game is running entrance $%02X on its own "
              "(handler=$%04X, after %u fields) -- starting $%02X\n",
              s_rr_dkc.why == 1 ? "advance" : s_rr_dkc.why == 2 ? "map" : "first",
              entrance, handler, foreign, (unsigned)s_rr_dkc.target);
      fflush(stderr);
      rr_dkc_take(handler);
    }
    return;
  }

  /* Outside a level: the boot, the intro, the title screen, a game over screen,
   * or a level that ended. Whatever the running-level branch was counting is
   * over -- the settle that starts a stage from the map counts its frames, not
   * the exit sequence's. */
  s_rr_dkc.foreign_fields = 0;
  ++s_rr_dkc.out_fields;
  if (s_rr_dkc.in_game && !s_rr_dkc.ended_logged) {
    s_rr_dkc.ended_logged = true;
    fprintf(stderr,
            "[rr_dkc] level ended: handler=$%04X $057D=$%04X (beat=%u exit=%u) "
            "lives=$%02X completed=%u\n",
            handler, flags, (flags & RR_DKC_BEAT) ? 1u : 0u,
            (flags & 0x0001u) ? 1u : 0u,
            (unsigned)g_snes->ram[RR_DKC_LIVES], s_rr_dkc.completed ? 1u : 0u);
    fflush(stderr);
  }
  s_rr_dkc.in_game = false;
  if (s_rr_dkc.completed || s_rr_dkc.gave_up) return;
  if (s_rr_dkc.out_fields < (s_rr_dkc.advance_pending ? 1u : RR_DKC_BOOT_GRACE)) return;
  /* Not until the game is running its own frames: the level start driven from
   * the boot sequence leaves the display blank and the CPU parked. */
  if (!rr_dkc_ready(handler)) {
    if (++s_rr_dkc.waited == 1 || s_rr_dkc.waited % RR_DKC_WAIT_LOG == 0) {
      fprintf(stderr,
              "[rr_dkc] wait: the game is still booting (handler=$%04X $1C=$%04X "
              "$050A=$%04X) after %u fields\n",
              handler, rr_dkc_word(RR_DKC_NMI), rr_dkc_word(RR_DKC_HANDLER_BASE),
              s_rr_dkc.waited);
      fflush(stderr);
    }
    if (s_rr_dkc.waited >= RR_DKC_WAIT_MAX) {
      s_rr_dkc.gave_up = true;
      rr_dkc_hurry_off("the game never armed its frame routine");
      fprintf(stderr,
              "[rr_dkc] wait: giving up after %u fields -- the game never armed its "
              "frame routine (handler=$%04X $1C=$%04X)\n",
              s_rr_dkc.waited, handler, rr_dkc_word(RR_DKC_NMI));
      fflush(stderr);
    }
    return;
  }
  s_rr_dkc.waited = 0;
  /* Only a stage start that is actually owed is taken. A level that steps out
   * of the level tables for a moment on its own, which is what the way out of a
   * bonus subarea does, is not a reason to put the Kong back at the start. */
  if (s_rr_dkc.started && !rr_dkc_owed() && s_rr_dkc.out_fields < RR_DKC_RESTART_GRACE) {
    if (!s_rr_dkc.hold_logged) {
      s_rr_dkc.hold_logged = true;
      fprintf(stderr,
              "[rr_dkc] hold: handler=$%04X after %u fields -- no start is owed "
              "(completed=%u advance=%u)\n",
              handler, s_rr_dkc.out_fields, s_rr_dkc.completed ? 1u : 0u,
              s_rr_dkc.advance_pending ? 1u : 0u);
      fflush(stderr);
    }
    return;
  }
  if (!s_rr_dkc.aim_logged) {
    s_rr_dkc.aim_logged = true;
    fprintf(stderr,
            "[rr_dkc] aim: holding entrance $%02X in $003E/$0040 with $0527 clear "
            "(handler=$%04X $050A=$%04X $1C=$%04X lives=$%02X seq=%u/%u)\n",
            (unsigned)s_rr_dkc.target, handler,
            rr_dkc_word(RR_DKC_HANDLER_BASE), rr_dkc_word(RR_DKC_NMI),
            (unsigned)g_snes->ram[RR_DKC_LIVES],
            s_rr_dkc.seq_len ? s_rr_dkc.seq_index + 1u : 0u, s_rr_dkc.seq_len);
    fflush(stderr);
  }
  rr_dkc_take(handler);
}

'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_smw_step();
""",
        """  rr_smw_step();
  rr_dkc_step();
""",
    )


def patch_framework_boot_press(framework: pathlib.Path) -> None:
    """Let the hosted module press the buttons the intro is waiting for.

    Donkey Kong Country spends about thirty seconds between power-on and a frame
    the level start survives, and a good part of that is the game sitting on its
    title screen and its file select waiting for a human. Nothing about that
    wait needs a human, and nothing about it needs the host to write the game's
    memory: the pad word the guest reads is built here, every frame, and the
    module adds the presses the intro asks for.

    `host_main.c` builds that word as `human | (gamepad ...)` and hands it to
    `RtlRunFrame`; this ORs the module's answer in. The bits are the framework's
    own (`SNES_PAD_START`, `SNES_PAD_A` in snes_overlay_draw.h), so a press is a
    press -- exactly what a player's hand would send.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/beam_frame_driver.c",
        """uint32 rr_boot_press(void) {
  unsigned tap;""",
        """uint32 rr_tmnt4_boot_press(void);
uint32 rr_yi_boot_press(void);
uint32 rr_boot_press(void) {
  unsigned tap;
  const uint32 tmnt = rr_tmnt4_boot_press();
  if (tmnt) return tmnt;
  const uint32 yi = rr_yi_boot_press();
  if (yi) return yi;""",
    )

    replace_once(
        "runner/src/desktop/host_main.c",
        """static uint8 g_paused, g_turbo, g_cursor = true;""",
        """/* Retro Roulette: the pad bits the hosted module presses for itself while
 * the intro is still waiting for a human. Defined in beam_frame_driver.c, where
 * the hosted state lives; it answers 0 for every other game and every other
 * moment. */
uint32 rr_boot_press(void);
static uint8 g_paused, g_turbo, g_cursor = true;""",
    )

    replace_once(
        "runner/src/desktop/host_main.c",
        """    inputs |= TickScript();""",
        """    /* Only poll hosted startup input once a guest frame is admitted.
     * Modal windows, focus pauses and window dragging must not eat taps. */
    inputs |= rr_boot_press();
    inputs |= TickScript();""",
    )


def patch_framework_interrupt_slice(framework: pathlib.Path) -> None:
    """Bound a host-invoked interrupt handler to one field and continue it.

    An architectural handler owns the CPU until its RTI, and nothing bounded
    that run to a field. Donkey Kong Country's NMI transfers a sound block byte
    by byte through the $2140 handshake and ran two million interpreted steps --
    223 million master clocks, ten seconds of guest time -- inside a single
    delivery, so the host could not present a frame until the step cap fired.
    The cap then discarded the handler with its interrupt frame still on the
    guest stack, and the handler had already written $4200 with the NMI bit
    clear, so no later field was delivered either: the guest waited on a vblank
    that never came, with the last picture still on screen.

    Two rules fix that, and neither changes what the guest executes:

    * A handler that outlives the field yields at an instruction boundary, with
      registers, clocks, APU time and the pushed frame untouched, and is
      continued from that PC on the next field.
    * A step-cap bail continues the handler the same way instead of discarding
      it, so a cap hit can no longer strand a guest that masks NMI while it
      works. The interrupt cap is far smaller than the coverage-gap cap because
      the slice, not the cap, is what bounds a healthy handler.

    The heartbeat grows the fields that name this state: whether NMI was still
    enabled when a field began (a handler that masks it and never returns is
    invisible otherwise), how many fields continued a handler instead of taking
    a fresh NMI, and how many pauses were slices versus cap bails.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    # Slice state, next to the deadline it mirrors: the step loop tests both at
    # the same point, before an opcode runs.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        "static uint64_t s_lle_master_deadline = 0;\n",
        r"""static uint64_t s_lle_master_deadline = 0;
/* Retro Roulette: field slice and continuation of a host-invoked interrupt run
 * (see interp_bridge_set_interrupt_slice). */
static uint64_t s_interrupt_slice_deadline = 0;
static uint32_t s_interrupt_stop_pc24 = 0;
static int      s_interrupt_stop_reason = 0;
""",
    )

    # A second, smaller step cap for interrupt runs. The cap is a backstop here
    # rather than a bound: a handler is bounded by its field slice, and a cap hit
    # pauses it instead of discarding it, so the only thing a large cap buys is a
    # longer freeze on a wedged handler.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        r"""        v = e ? atol(e) : 2000000L;
        if (v < 1000) v = 1000;
    }
    return v;
}
""",
        r"""        v = e ? atol(e) : 2000000L;
        if (v < 1000) v = 1000;
    }
    return v;
}

/* Cap for a host-invoked interrupt run. It is only reached by a handler that is
 * wedged (a working one yields at its field slice first), and the host now
 * continues it, so the value trades "how long one field can stall" against
 * "how often a genuinely long handler is interrupted": 262144 steps is a
 * fraction of a second per field. SNESRECOMP_INTERRUPT_STEP_CAP overrides. */
static long interp_interrupt_step_cap(void) {
    static long v = 0;
    if (v == 0) {
        const char *e = getenv("SNESRECOMP_INTERRUPT_STEP_CAP");
        v = e ? atol(e) : 262144L;
        if (v < 1000) v = 1000;
    }
    return v;
}
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        "    const long step_cap = interp_step_cap();\n",
        """    const long step_cap = stop_on_rti ? interp_interrupt_step_cap()
                                      : interp_step_cap();
""",
    )

    # The slice point: one test per interpreted opcode, taken before the opcode
    # runs so the continuation PC is the instruction that has not executed yet.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        """        const uint32_t pc_before = ((uint32_t)in.k << 16) | in.pc;
""",
        r"""        const uint32_t pc_before = ((uint32_t)in.k << 16) | in.pc;
        /* Retro Roulette: a host-invoked interrupt handler runs on one field's
         * slice. Yielding here leaves the pushed interrupt frame, the master
         * clock, the APU's position and every register exactly where an
         * uninterrupted run would be, so the host can present the field and
         * continue the handler from s_interrupt_stop_pc24. */
        if (stop_on_rti && s_interrupt_slice_deadline &&
            cpu->master_cycles >= s_interrupt_slice_deadline) {
            s_interrupt_stop_pc24 = pc_before;
            s_interrupt_stop_reason = 1;
            sync_interp_to_cpu(&in, cpu);
            bridge_apu_flush(cpu);
            return 0;
        }
""",
    )

    # A capped interrupt run is continued, not discarded: its PC is the resume
    # point the host needs, and nothing else unwinds the frame.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        """    if (!stop_on_rti)
        lle_resume_set(((uint32_t)in.k << 16) | in.pc, INTERP_RESUME_SITE_STEP_CAP, in.sp);
""",
        """    if (!stop_on_rti)
        lle_resume_set(((uint32_t)in.k << 16) | in.pc, INTERP_RESUME_SITE_STEP_CAP, in.sp);
    else {
        s_interrupt_stop_pc24 = ((uint32_t)in.k << 16) | in.pc;
        s_interrupt_stop_reason = 2;
    }
""",
    )

    # The host-facing controls, above the entry point that uses them.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        "int interp_bridge_run_interrupt(CpuState *cpu, uint32_t entry_pc24) {\n",
        r"""void interp_bridge_set_interrupt_slice(uint64_t master_clock) {
    s_interrupt_slice_deadline = master_clock;
}

uint32_t interp_bridge_interrupt_stop_pc(void) {
    return s_interrupt_stop_pc24;
}

int interp_bridge_interrupt_stop_reason(void) {
    return s_interrupt_stop_reason;
}

int interp_bridge_run_interrupt(CpuState *cpu, uint32_t entry_pc24) {
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """    ppudma_note_interrupt(g_snes && g_snes->inNmi);
    static unsigned s_interrupt_trace_count;
""",
        """    ppudma_note_interrupt(g_snes && g_snes->inNmi);
    /* Fresh run: the continuation is only meaningful for the run that set it. */
    s_interrupt_stop_pc24 = 0;
    s_interrupt_stop_reason = 0;
    static unsigned s_interrupt_trace_count;
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.h",
        """/* Execute an architectural interrupt handler through its terminal RTI. The
 * caller has already materialized the hardware interrupt frame. */
int interp_bridge_run_interrupt(CpuState *cpu, uint32_t entry_pc24);
""",
        r"""/* Execute an architectural interrupt handler through its terminal RTI. The
 * caller has already materialized the hardware interrupt frame. */
int interp_bridge_run_interrupt(CpuState *cpu, uint32_t entry_pc24);

/* ── Bounded interrupt runs ───────────────────────────────────────────────
 * A handler owns the CPU until its RTI, so a handler that transfers a sound
 * block (DKC's NMI upload) or waits on the SPC can hold a field -- and the
 * host -- for as long as the step cap allows. Arm a master-clock slice before
 * the run: the run then returns 0 at the first instruction boundary at or past
 * it, and interp_bridge_interrupt_stop_pc() names the PC to continue from. The
 * yield touches no guest state -- the interrupt frame stays on the stack and
 * the clocks stay where they are -- so continuing from that PC next field runs
 * exactly what an uninterrupted handler would have run. 0 disarms the slice. */
void interp_bridge_set_interrupt_slice(uint64_t master_clock);
uint32_t interp_bridge_interrupt_stop_pc(void);
/* Why the last run stopped short of its RTI: 1 = slice reached, 2 = step cap,
 * 0 = neither (it completed, or it returned for another reason). */
int interp_bridge_interrupt_stop_reason(void);
""",
    )

    # Interrupt bookkeeping the heartbeat reports. Declared with the heartbeat's
    # own counters, which sit above run_interrupt().
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static unsigned s_rr_beat_frames, s_rr_beat_nmi, s_rr_beat_irq;
static bool s_rr_seen_nmi;
static int s_rr_beat_on = -1;
""",
        """static unsigned s_rr_beat_frames, s_rr_beat_nmi, s_rr_beat_irq;
static bool s_rr_seen_nmi;
static int s_rr_beat_on = -1;
/* Retro Roulette: a handler paused at its field slice. Its frame is still on
 * the guest stack, so the mainline must not run until it returns -- and the
 * resume must not depend on NMITIMEN, which the handler itself may have masked
 * (DKC's does while it uploads). */
static bool s_interrupt_slice_pause;
static unsigned s_rr_beat_nmi_skipped;   /* fields that continued a handler  */
static unsigned s_rr_beat_slice;         /* slice pauses in this window     */
static unsigned s_rr_beat_caps;          /* interrupt step-cap bails        */
static int rr_interrupt_state(void);
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        r'''          "[heartbeat] frames=%u pc=$%06X wai=%d nmi=%u irq=%u master=%llu\n",
          s_rr_beat_frames, (unsigned)s_resume_pc, (int)s_wai_halted,
          s_rr_beat_nmi, s_rr_beat_irq,
          (unsigned long long)g_cpu.master_cycles);
''',
        r'''          "[heartbeat] frames=%u pc=$%06X wai=%d nmi=%u irq=%u master=%llu "
          "nmi_en=%d irq_line=%d handler=%d hresume=%u hslice=%u hcap=%u\n",
          s_rr_beat_frames, (unsigned)s_resume_pc, (int)s_wai_halted,
          s_rr_beat_nmi, s_rr_beat_irq,
          (unsigned long long)g_cpu.master_cycles,
          (int)g_snes->nmiEnabled, (int)g_snes->inIrq,
          rr_interrupt_state(), s_rr_beat_nmi_skipped,
          s_rr_beat_slice, s_rr_beat_caps);
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """  s_rr_beat_frames = 0;
  s_rr_beat_nmi = 0;
  s_rr_beat_irq = 0;
}
""",
        """  s_rr_beat_frames = 0;
  s_rr_beat_nmi = 0;
  s_rr_beat_irq = 0;
  s_rr_beat_nmi_skipped = 0;
  s_rr_beat_slice = 0;
  s_rr_beat_caps = 0;
}
""",
    )

    # A handler that suspends on WAI after a slice pause is waiting on an
    # interrupt again, so the IRQ-line wake applies to it once more.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
  } else if (took_wai) {
""",
        """    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  } else if (took_wai) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    /* The interrupt that brought us here is not a wake for this WAI. */
    s_interrupt_wake_armed = false;
  } else if (resuming && completed) {
""",
        """    /* The interrupt that brought us here is not a wake for this WAI. */
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  } else if (resuming && completed) {
""",
    )

    # Arm the slice around the run and keep the continuation.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  interp_bridge_set_master_deadline(deadline);
  const int completed = interp_bridge_run_interrupt(&g_cpu, vector);
""",
        """  /* Never arm a slice that is already spent: the run would yield without
   * executing an instruction and the field would make no progress at all.
   * Keep at least a 65536-clock (~48 scanline) floor so bottom-of-screen
   * raster IRQs that DMA through VBlank (e.g. Yoshi's Island V=216 IRQ)
   * finish updating VRAM/OAM before the frame is drawn. */
  const uint64_t slice = deadline > g_cpu.master_cycles + 65536u
                             ? deadline
                             : g_cpu.master_cycles + 65536u;
  interp_bridge_set_interrupt_slice(slice);
  interp_bridge_set_master_deadline(slice);
  const uint64_t run_enter_master = g_cpu.master_cycles;
  const int completed = interp_bridge_run_interrupt(&g_cpu, vector);
  /* Guest time this run consumed. A resumed handler that returns after a few
   * clocks has not advanced, however much parked time the field adds. */
  const uint64_t ran = g_cpu.master_cycles - run_enter_master;
  const uint32_t stop_pc = interp_bridge_interrupt_stop_pc();
  const int stop_reason = interp_bridge_interrupt_stop_reason();
  interp_bridge_set_interrupt_slice(0);
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """  } else if (resuming && completed) {
""",
        """  } else if (!completed && stop_pc) {
    /* Retro Roulette: the handler outlived its field slice, or hit the step
     * cap. Nothing is unwound -- its frame is still on the guest stack and the
     * clocks are where it left them -- so the next field continues it from
     * stop_pc before any mainline code runs. */
    if (stop_reason == 2) s_rr_beat_caps++; else s_rr_beat_slice++;
    /* A handler with nowhere to run is ended here rather than carried into the
     * next field, so this field presents only work the guest finished. */
    if (!rr_interrupt_slice_enabled()) {
      rr_suspension_drop();
      return;
    }
    s_interrupt_suspended = true;
    s_interrupt_resume_pc = stop_pc;
    s_interrupt_entry_s = entry_s;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = true;
    if (trace)
      fprintf(stderr,
              "[interrupt_slice] pause reason=%s resume=$%06X sp=$%04X "
              "cycles=%llu deadline=%llu\\n",
              stop_reason == 2 ? "step-cap" : "slice", (unsigned)stop_pc,
              (unsigned)g_cpu.S, (unsigned long long)g_cpu.master_cycles,
              (unsigned long long)slice);
  } else if (resuming && completed) {
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
  }
""",
        """  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
    s_interrupt_slice_pause = false;
  }
""",
    )

    # The heartbeat above the suspension state reads it through an accessor,
    # because the state itself is declared below the heartbeat.
    replace_once(
        "runner/src/beam_frame_driver.c",
        "static bool s_interrupt_wake_armed;\n",
        """static bool s_interrupt_wake_armed;

/* Whether an interrupt handler is mid-flight across frames. Reported by the
 * heartbeat, which sits above this declaration. */
static int rr_interrupt_state(void) { return (int)s_interrupt_suspended; }
""",
    )

    # A paused handler is continued first, and independently of NMITIMEN: a
    # handler that masked NMI and did not return would otherwise never run
    # again, which is the freeze this patch removes.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  if (!booting && g_snes->nmiEnabled) {
    g_snes->inNmi = true;
    s_wai_halted = false;
    s_rr_beat_nmi++;
    s_rr_seen_nmi = true;
    run_interrupt(nmi_vector(), frame_end);
    g_snes->inNmi = false;
  }
""",
        """  if (booting) {
    /* Nothing to deliver: there is no instruction stream to interrupt yet. */
  } else if (s_interrupt_suspended) {
    g_snes->inNmi = true;
    s_wai_halted = false;
    s_rr_beat_nmi_skipped++;
    run_interrupt(0, frame_end);
    g_snes->inNmi = false;
  } else if (g_snes->nmiEnabled) {
    g_snes->inNmi = true;
    s_wai_halted = false;
    s_rr_beat_nmi++;
    s_rr_seen_nmi = true;
    run_interrupt(nmi_vector(), frame_end);
    g_snes->inNmi = false;
  }
""",
    )

    # A slice-paused handler is not waiting on the IRQ line, so an assertion
    # must not resume it mid-field: it continues at the next field boundary.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    if (s_interrupt_suspended) {
      if (!irq_line_asserted()) s_interrupt_wake_armed = true;
""",
        """    if (s_interrupt_suspended && !s_interrupt_slice_pause) {
      if (!irq_line_asserted()) s_interrupt_wake_armed = true;
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """void snes_beam_frame_driver_reset(void) {
  s_resume_pc = 0;
  s_wai_halted = false;
  s_interrupt_resume_pc = 0;
  s_interrupt_suspended = false;
  s_interrupt_entry_s = 0;
  s_interrupt_wake_armed = false;
}
""",
        """void snes_beam_frame_driver_reset(void) {
  s_resume_pc = 0;
  s_wai_halted = false;
  s_interrupt_resume_pc = 0;
  s_interrupt_suspended = false;
  s_interrupt_entry_s = 0;
  s_interrupt_wake_armed = false;
  s_interrupt_slice_pause = false;
}
""",
    )

    # ── rr-interrupt-slice-2: a resumed handler must make progress ─────────
    #
    # The first slice build removed the eight-second stall and the permanent
    # nmi_en=0 dead end, but DKC then sat with `handler=1 hresume=60 hslice=0`
    # for a thousand fields: the handler was resumed every field and did
    # nothing -- it neither returned, nor paused at a new point, nor advanced
    # the clock. Three shapes can leave that state, and none of them may persist:
    #
    #   * The handler's RTI ran inside compiled code, so the bridge never saw
    #     opcode $40 and kept interpreting mainline code until the slice. The
    #     guest stack is the witness: cpu_push_interrupt_frame_at() moved S
    #     below its pre-interrupt value, so S back at or above entry_s means
    #     the frame is gone and the run is finished, whatever the bridge
    #     reported.
    #   * The run returned an outcome the driver has no branch for, which
    #     silently kept the suspension. That is now an explicit abandon.
    #   * The same PC is resumed and consumes almost no guest time, field after
    #     field. Bounded to a few fields, then abandoned.
    #
    # Abandoning restores the guest stack and re-enables interrupts, so a
    # handler that cannot be continued costs a few fields instead of the run.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static bool s_interrupt_slice_pause;
''',
        '''static bool s_interrupt_slice_pause;
/* A resumed handler that repeats one PC without consuming guest time is not
 * making progress; it is abandoned after a few fields. */
static uint32_t s_interrupt_last_pc;
static unsigned s_interrupt_stalled_fields;
static uint16_t s_interrupt_last_a, s_interrupt_last_x, s_interrupt_last_y, s_interrupt_last_s;
static unsigned s_rr_beat_abandoned;     /* suspensions abandoned           */
static unsigned s_rr_beat_frame_gone;    /* RTI seen only via the stack     */
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  const int took_wai = interp_bridge_lle_took_wai();
  if (took_wai && g_cpu.S == entry_s) {
''',
        '''  const int took_wai = interp_bridge_lle_took_wai();
  /* Retro Roulette: is the handler still on the guest stack? The push moved S
   * below its pre-interrupt value, so S at or above entry_s means the frame was
   * popped -- an RTI that ran inside compiled code, which the bridge cannot
   * report because it never sees the opcode. */
  const bool frame_gone = g_cpu.S >= entry_s;
  if (took_wai && (frame_gone || g_cpu.S == entry_s)) {
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  } else if (!completed && stop_pc) {
    /* Retro Roulette: the handler outlived its field slice, or hit the step
     * cap. Nothing is unwound -- its frame is still on the guest stack and the
     * clocks are where it left them -- so the next field continues it from
     * stop_pc before any mainline code runs. */
''',
        '''  } else if (!completed && stop_pc && frame_gone) {
    /* The handler returned through compiled code and the interpreter carried
     * on into the mainline until the slice: this stop point is mainline code,
     * not a handler continuation. Adopt it and stay unsuspended. */
    s_rr_beat_frame_gone++;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_resume_pc = stop_pc;
    if (trace)
      fprintf(stderr,
              "[interrupt_slice] returned-in-compiled resume=$%06X "
              "sp=$%04X entry_sp=$%04X cycles=%llu\\n",
              (unsigned)stop_pc, (unsigned)g_cpu.S, (unsigned)entry_s,
              (unsigned long long)g_cpu.master_cycles);
  } else if (!completed && stop_pc) {
    /* Retro Roulette: the handler outlived its field slice, or hit the step
     * cap. Nothing is unwound -- its frame is still on the guest stack and the
     * clocks are where it left them -- so the next field continues it from
     * stop_pc before any mainline code runs. */
''',
    )

    # The stall guard and the catch-all abandonment, appended to the chain.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
    s_interrupt_slice_pause = false;
  }
''',
        '''  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
    s_interrupt_slice_pause = false;
  } else {
    /* No outcome the driver knows: leaving the suspension in place would
     * resume the same PC forever. Restore the guest stack and the interrupt
     * mask so the machine runs, and say so once in a while. */
    s_rr_beat_abandoned++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  }
  /* A handler resumed at the same PC is not going to make progress on the next
   * field either -- and the measure of progress is the stop PC, nothing else.
   * This used to also require `ran < 1024u`, i.e. that the handler consumed no
   * guest time; a handler spinning on a flag that no delivered interrupt can
   * clear burns a WHOLE FIELD of guest time at every resume, so it looked
   * busier than a healthy one and the net never fired. TMNT IV's `LDA $003C /
   * BMI` at $008334 spun for the remaining 300 fields of the run with the
   * mainline never scheduled, sp collapsing to $017C and the CPU executing
   * $84:5406. Three fields is well past the one field a vblank wait needs. */
  if (s_interrupt_suspended) {
    if (resuming && vector == s_interrupt_last_pc &&
        g_cpu.A == s_interrupt_last_a && g_cpu.X == s_interrupt_last_x &&
        g_cpu.Y == s_interrupt_last_y && g_cpu.S == s_interrupt_last_s)
      s_interrupt_stalled_fields++;
    else
      s_interrupt_stalled_fields = 0;
    if (s_interrupt_stalled_fields >= (g_snes->nmiEnabled ? 3u : 30u)) {
      s_rr_beat_abandoned++;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      s_interrupt_suspended = false;
      s_interrupt_resume_pc = 0;
      s_interrupt_entry_s = 0;
      s_interrupt_wake_armed = false;
      s_interrupt_slice_pause = false;
      s_interrupt_stalled_fields = 0;
      s_interrupt_last_pc = 0;
      if (trace)
        fprintf(stderr,
                "[interrupt_slice] stalled resume=$%06X ran=%llu clocks "
                "over %u fields - abandoned\\n",
                (unsigned)vector, (unsigned long long)ran,
                g_snes->nmiEnabled ? 3u : 30u);
    } else {
      s_interrupt_last_pc = vector;
      s_interrupt_last_a = g_cpu.A;
      s_interrupt_last_x = g_cpu.X;
      s_interrupt_last_y = g_cpu.Y;
      s_interrupt_last_s = g_cpu.S;
    }
  } else {
    s_interrupt_last_pc = 0;
    s_interrupt_stalled_fields = 0;
  }
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_interrupt_wake_armed = false;
  s_interrupt_slice_pause = false;
}
''',
        '''  s_interrupt_wake_armed = false;
  s_interrupt_slice_pause = false;
  s_interrupt_last_pc = 0;
  s_interrupt_stalled_fields = 0;
}
''',
    )

    # The heartbeat carries the state that distinguishes the shapes above, on
    # the line it already prints: where a suspended handler resumes from, where
    # the guest stack sits against the pre-interrupt level, and how many
    # suspensions ended in an abandon or turned out to have returned already.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          "nmi_en=%d irq_line=%d handler=%d hresume=%u hslice=%u hcap=%u\\n",
          s_rr_beat_frames, (unsigned)s_resume_pc, (int)s_wai_halted,
          s_rr_beat_nmi, s_rr_beat_irq,
          (unsigned long long)g_cpu.master_cycles,
          (int)g_snes->nmiEnabled, (int)g_snes->inIrq,
          rr_interrupt_state(), s_rr_beat_nmi_skipped,
          s_rr_beat_slice, s_rr_beat_caps);
''',
        '''          "nmi_en=%d irq_line=%d handler=%d hresume=%u hslice=%u hcap=%u "
          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u\\n",
          s_rr_beat_frames, (unsigned)s_resume_pc, (int)s_wai_halted,
          s_rr_beat_nmi, s_rr_beat_irq,
          (unsigned long long)g_cpu.master_cycles,
          (int)g_snes->nmiEnabled, (int)g_snes->inIrq,
          rr_interrupt_state(), s_rr_beat_nmi_skipped,
          s_rr_beat_slice, s_rr_beat_caps,
          (unsigned)rr_interrupt_resume_pc(), (unsigned)g_cpu.S,
          s_rr_beat_frame_gone, s_rr_beat_abandoned);
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_rr_beat_nmi_skipped = 0;
  s_rr_beat_slice = 0;
  s_rr_beat_caps = 0;
}
''',
        '''  s_rr_beat_nmi_skipped = 0;
  s_rr_beat_slice = 0;
  s_rr_beat_caps = 0;
  s_rr_beat_frame_gone = 0;
  s_rr_beat_abandoned = 0;
}
''',
    )

    # The suspension state is declared below the heartbeat, so it is reported
    # through accessors.
    replace_once(
        "runner/src/beam_frame_driver.c",
        "static int rr_interrupt_state(void);\n",
        "static int rr_interrupt_state(void);\nstatic unsigned rr_interrupt_resume_pc(void);\n",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        "static int rr_interrupt_state(void) { return (int)s_interrupt_suspended; }\n",
        '''static int rr_interrupt_state(void) { return (int)s_interrupt_suspended; }
static unsigned rr_interrupt_resume_pc(void) {
  return (unsigned)s_interrupt_resume_pc;
}
''',
    )

    # ── Log volume ────────────────────────────────────────────────────────
    # The port ring is 64 events per spin report; three reports per stuck
    # instruction drowns the rest of the log now that the upload completes.
    # Keep the summary line, make the ring opt-in.
    replace_once(
        "runner/src/snes/interp_bridge.c",
        '''        { void rr_port_ring_dump(const char *tag); rr_port_ring_dump("apu_spin"); }
''',
        '''        /* The ring is 64 lines per report: opt-in, not verbose default. */
        if (getenv("RR_APU_RING"))
            { void rr_port_ring_dump(const char *tag); rr_port_ring_dump("apu_spin"); }
''',
    )

    # SPC opcode counter: the spin trace reports how much SPC work happened in a
    # window, which separates "the driver is slow" (many opcodes) from "the SPC
    # is held at the CPU's clock" (almost none).
    replace_once(
        "runner/src/snes/apu.c",
        "    apu->cpuCyclesLeft = spc_runOpcode(apu->spc);\n",
        """    apu->cpuCyclesLeft = spc_runOpcode(apu->spc);
    g_rr_spc_ops++;
""",
    )

    replace_once(
        "runner/src/snes/apu.c",
        "void apu_cycle(Apu* apu) {\n",
        """/* Retro Roulette: SPC opcodes executed since power-on, reported by the
 * APU-handshake spin trace. */
uint64_t g_rr_spc_ops;

void apu_cycle(Apu* apu) {
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        r'''                "spc_pc=$%04X spc_clk=%llu master=%llu span=%llu q=%u "
                "spc_rd=%llu spc_wr=%llu\n",
''',
        r'''                "spc_pc=$%04X spc_clk=%llu spcop=%llu master=%llu "
                "span=%llu q=%u spc_rd=%llu spc_wr=%llu "
                "spcb=%02X%02X%02X spc_y=%02X\n",
''',
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """                apu->spc ? (unsigned)apu->spc->pc : 0u,
                (unsigned long long)apu->portClock,
                (unsigned long long)cpu->master_cycles,
                (unsigned long long)(cpu->master_cycles - spin_master_start),
""",
        """                apu->spc ? (unsigned)apu->spc->pc : 0u,
                (unsigned long long)apu->portClock,
                (unsigned long long)rr_spc_ops(),
                (unsigned long long)cpu->master_cycles,
                (unsigned long long)(cpu->master_cycles - spin_master_start),
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        "/* Retro Roulette: bounded APU-handshake trace (RR_VERBOSE).\n",
        """/* SPC opcodes executed so far. Consecutive spin checkpoints differ by the
 * work the driver did in between: thousands of opcodes mean the driver is slow,
 * a handful mean the SPC is being held at the CPU's clock. */
static unsigned long long rr_spc_ops(void) {
    extern uint64_t g_rr_spc_ops;
    return (unsigned long long)g_rr_spc_ops;
}

/* Retro Roulette: bounded APU-handshake trace (RR_VERBOSE).
""",
    )


    # ── rr-interrupt-slice-4: diagnose the WAI wait ─────────────────────────
    #
    # 0.13.26 tried to continue a WAI'd handler inside its own field: park
    # hardware time a line at a time and resume the handler as soon as a line is
    # asserted. DKC then stopped at its player-select screen and never left it,
    # with no interrupt delivered for 62 seconds of host time -- nmi=0 irq=0,
    # hresume=60 hslice=60, hnap=15360 (= 256 parks x 60 fields, the cap every
    # single field). The handler re-executed its WAI on every wake, so the field
    # was spent before anything else could run. That attempt is reverted here: a
    # wedge is worse than the slow field it was meant to fix.
    #
    # What is left is the instrument that answers why a handler waits across
    # fields at all. The framework only yields a WAI from a scheduler or
    # quiescent run ("never from a host interrupt handler, where nested delivery
    # isn't set up"), so a WAI seen after an interrupt run either came from a
    # nested scheduler run inside compiled code or is a leftover flag. One line
    # per suspension names the continuation, the stack, and how much guest time
    # the resumed runs actually consume; the first line also dumps the resume
    # ring, which is where the site that wrote the continuation is recorded.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  } else if (took_wai) {
    s_interrupt_suspended = true;
    s_interrupt_resume_pc = interp_bridge_lle_resume_pc();
''',
        '''  } else if (took_wai) {
    s_interrupt_suspended = true;
    s_interrupt_resume_pc = interp_bridge_lle_resume_pc();
    /* Retro Roulette: a WAI seen after an interrupt run. resuming=1 with a tiny
     * ran and the same resume PC is a wait that never ends; resuming=0 is a
     * handler that WAI'd on its own field. */
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
      static unsigned s_wai_diag;
      if (s_wai_diag < 64u) {
        fprintf(stderr,
                "[slice_wai] n=%u resume=$%06X sp=$%04X entry=$%04X "
                "ran=%llu resuming=%d handler_pc=$%06X frames=%u cycles=%llu\\n",
                s_wai_diag, (unsigned)s_interrupt_resume_pc, (unsigned)g_cpu.S,
                (unsigned)entry_s, (unsigned long long)ran, (int)resuming,
                (unsigned)stop_pc, s_rr_beat_frames,
                (unsigned long long)g_cpu.master_cycles);
        if (s_wai_diag == 0) {
          void interp_bridge_dump_resume_ring(int n, FILE *out);
          interp_bridge_dump_resume_ring(12, stderr);
        }
        s_wai_diag++;
      }
    }
''',
    )

    # A resume that consumes guest time and still ends in the same WAI is the
    # shape to look for next: report it once per field window.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  if (trace)
    fprintf(stderr,
            "[interrupt_driver] end completed=%d wai=%d balanced_wai=%d "
''',
        '''  if (getenv("RR_INTERRUPT_DIAG") && resuming && took_wai && ran < 1024u) {
    static unsigned s_wai_stall;
    if (s_wai_stall < 32u) {
      fprintf(stderr,
              "[slice_wai] stall resume=$%06X sp=$%04X ran=%llu "
              "frames=%u cycles=%llu\\n",
              (unsigned)vector, (unsigned)g_cpu.S, (unsigned long long)ran,
              s_rr_beat_frames, (unsigned long long)g_cpu.master_cycles);
      s_wai_stall++;
    }
  }
  if (trace)
    fprintf(stderr,
            "[interrupt_driver] end completed=%d wai=%d balanced_wai=%d "
''',
    )

    # ── rr-interrupt-slice-5: a suspension without its frame is mainline ────
    #
    # 0.13.27 restored the 0.13.25 behaviour and DKC was in game again -- but the
    # heartbeat says where the speed goes: nmi=6 per 60 fields with hresume=54,
    # and, crucially, hsp=$01FF. S is back at its pre-interrupt level, so the
    # interrupt frame is NOT on the guest stack: the thing being continued is
    # mainline code, and every field spent continuing it is a field whose vblank
    # NMI is not delivered. habandon=6 == nmi=6 is the same story told twice --
    # each stale record was resumed 8 fields until the stall guard dropped it,
    # and only then did the next field deliver an NMI.
    #
    # Mainline must never suppress the vblank. A suspension whose frame is back
    # on the stack is adopted as a mainline continuation instead of being
    # resumed as a handler, and a record that has survived four fields is not a
    # handler either.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static unsigned s_interrupt_stalled_fields;
''',
        '''static unsigned s_interrupt_stalled_fields;
static unsigned s_interrupt_age;        /* fields this record has been resumed */
static unsigned s_rr_beat_stale;        /* stale records adopted as mainline  */
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  const bool resuming = s_interrupt_suspended;
  const uint16_t entry_s = resuming ? s_interrupt_entry_s : g_cpu.S;
''',
        '''  const bool resuming = s_interrupt_suspended;
  const uint16_t entry_s = resuming ? s_interrupt_entry_s : g_cpu.S;
  if (resuming) s_interrupt_age++;
''',
    )

    # A freshly created record starts its life at zero.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = true;
''',
        '''    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = true;
    s_interrupt_age = 0;
''',
    )

    # The field-start decision is where the vblank is either delivered or spent.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  /* NMITIMEN gates NMI; nothing is delivered before reset has run, since
   * there is no instruction stream to interrupt yet. */
  if (booting) {
''',
        '''  /* Retro Roulette: a suspension means a handler is holding the interrupt
   * frame. If the frame is already back on the guest stack (S at or above its
   * pre-interrupt level), what is being continued is mainline code, and
   * mainline must never suppress the vblank -- DKC lost 54 of every 60 fields
   * that way. Adopt the continuation as mainline and let this field deliver its
   * NMI. The same goes for a record that has been resumed four times over: a
   * handler that has not finished by then is not going to. */
  if (s_interrupt_suspended && s_interrupt_entry_s &&
      (g_cpu.S >= s_interrupt_entry_s || s_interrupt_age >= 4u)) {
    const unsigned age = s_interrupt_age;
    const unsigned entry_sp = (unsigned)s_interrupt_entry_s;
    s_resume_pc = s_interrupt_resume_pc;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_stalled_fields = 0;
    s_interrupt_last_pc = 0;
    s_interrupt_age = 0;
    s_rr_beat_stale++;
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
      static unsigned s_stale_diag;
      if (s_stale_diag < 32u) {
        fprintf(stderr,
                "[slice_stale] age=%u sp=$%04X entry=$%04X adopt=$%06X "
                "frames=%u cycles=%llu\\n",
                age, (unsigned)g_cpu.S, entry_sp,
                (unsigned)s_resume_pc, s_rr_beat_frames,
                (unsigned long long)g_cpu.master_cycles);
        s_stale_diag++;
      }
    }
  }

  /* NMITIMEN gates NMI; nothing is delivered before reset has run, since
   * there is no instruction stream to interrupt yet. */
  if (booting) {
''',
    )

    # Report it: a heartbeat with hresume near 60 and hstale at 0 means the stale
    # path is not what is holding the fields back.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u\\n",
''',
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u hstale=%u\\n",
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          s_rr_beat_frame_gone, s_rr_beat_abandoned);
''',
        '''          s_rr_beat_frame_gone, s_rr_beat_abandoned, s_rr_beat_stale);
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_rr_beat_frame_gone = 0;
  s_rr_beat_abandoned = 0;
}
''',
        '''  s_rr_beat_frame_gone = 0;
  s_rr_beat_abandoned = 0;
  s_rr_beat_stale = 0;
}
''',
    )

    # Every place a record dies takes the age with it.
    for _old, _new in (
        ('''    s_interrupt_slice_pause = false;
  } else if (took_wai) {
''', '''    s_interrupt_slice_pause = false;
    s_interrupt_age = 0;
  } else if (took_wai) {
'''),
        ('''    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  } else if (!completed && stop_pc && frame_gone) {
''', '''    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_age = 0;
  } else if (!completed && stop_pc && frame_gone) {
'''),
        ('''      s_interrupt_stalled_fields = 0;
      s_interrupt_last_pc = 0;
      if (trace)
''', '''      s_interrupt_stalled_fields = 0;
      s_interrupt_last_pc = 0;
      s_interrupt_age = 0;
      if (trace)
'''),
        ('''  s_interrupt_slice_pause = false;
  s_interrupt_last_pc = 0;
  s_interrupt_stalled_fields = 0;
}
''', '''  s_interrupt_slice_pause = false;
  s_interrupt_last_pc = 0;
  s_interrupt_stalled_fields = 0;
  s_interrupt_age = 0;
}
'''),
    ):
        replace_once("runner/src/beam_frame_driver.c", _old, _new)

    # ── rr-interrupt-slice-6: a WAI inside a handler is an idle wait ───────
    #
    # The 0.13.28 diagnostics answered it. The resumed handler is at
    #   $80E128 CB     WAI
    #   $80E129 80 FD  BRA $80E128
    # -- a plain wait-for-interrupt loop -- and the runs say how it is entered
    # and how it is resumed:
    #   [slice_wai] n=0 resume=$80E129 sp=$01FF entry=$02FE ran=6190 resuming=0
    #   [slice_wai] n=1 resume=$80E129 sp=$01FF entry=$02FE ran=36  resuming=1
    #   ... eight more resumes at ran=36, then habandon, then one NMI.
    # Resuming the record re-executes the WAI and yields again 36 master clocks
    # later, so the field is spent to no purpose -- 54 of every 60 vblanks. The
    # interrupt the loop waits for cannot be delivered either, because a second
    # frame cannot be nested inside this one.
    #
    # So a WAI inside a host-invoked handler is the end of that handler for this
    # field: pop the frame, drop the record, and let the field deliver its own
    # interrupt. The handler runs again from the vector next field, which is
    # exactly what a wait-for-interrupt loop is waiting for.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  } else if (took_wai) {
    s_interrupt_suspended = true;
    s_interrupt_resume_pc = interp_bridge_lle_resume_pc();
    /* Retro Roulette: a WAI seen after an interrupt run. resuming=1 with a tiny
     * ran and the same resume PC is a wait that never ends; resuming=0 is a
     * handler that WAI'd on its own field. */
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
      static unsigned s_wai_diag;
      if (s_wai_diag < 64u) {
        fprintf(stderr,
                "[slice_wai] n=%u resume=$%06X sp=$%04X entry=$%04X "
                "ran=%llu resuming=%d handler_pc=$%06X frames=%u cycles=%llu\\n",
                s_wai_diag, (unsigned)s_interrupt_resume_pc, (unsigned)g_cpu.S,
                (unsigned)entry_s, (unsigned long long)ran, (int)resuming,
                (unsigned)stop_pc, s_rr_beat_frames,
                (unsigned long long)g_cpu.master_cycles);
        if (s_wai_diag == 0) {
          void interp_bridge_dump_resume_ring(int n, FILE *out);
          interp_bridge_dump_resume_ring(12, stderr);
        }
        s_wai_diag++;
      }
    }
    s_interrupt_entry_s = entry_s;
    /* The interrupt that brought us here is not a wake for this WAI. */
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_age = 0;
''',
        '''  } else if (took_wai) {
    /* Retro Roulette: a WAI inside a host-invoked handler is the guest's
     * wait-for-interrupt idle. DKC's in-game code is literally that:
     *   $80E128 CB     WAI
     *   $80E129 80 FD  BRA $80E128
     * entered after the frame's work (ran=6190 master clocks) and re-entered
     * on every resume within 36. It cannot be continued: resuming the record
     * next field re-executes the WAI and yields again, so the field is spent
     * to no purpose -- 54 of every 60 vblanks, measured. The interrupt the
     * loop waits for cannot be delivered either, because a second frame
     * cannot be nested inside this one. So pop the frame, drop the record,
     * and let this field deliver its own interrupt: the handler runs again
     * from the vector next field, which is what the wait is waiting for. */
    const uint32_t idle_pc = interp_bridge_lle_resume_pc();
    s_rr_beat_idle++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_stalled_fields = 0;
    s_interrupt_last_pc = 0;
    s_interrupt_age = 0;
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
      static unsigned s_idle_diag;
      if (s_idle_diag < 32u) {
        fprintf(stderr,
                "[slice_idle] n=%u resume=$%06X sp=$%04X entry=$%04X "
                "ran=%llu resuming=%d frames=%u cycles=%llu\\n",
                s_idle_diag, (unsigned)idle_pc, (unsigned)g_cpu.S,
                (unsigned)entry_s, (unsigned long long)ran, (int)resuming,
                s_rr_beat_frames, (unsigned long long)g_cpu.master_cycles);
        if (s_idle_diag == 0) {
          void interp_bridge_dump_resume_ring(int n, FILE *out);
          interp_bridge_dump_resume_ring(8, stderr);
        }
        s_idle_diag++;
      }
    }
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static unsigned s_rr_beat_stale;        /* stale records adopted as mainline  */
''',
        '''static unsigned s_rr_beat_stale;        /* stale records adopted as mainline  */
static unsigned s_rr_beat_idle;         /* WAI waits dropped as idle halts    */
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u hstale=%u\\n",
''',
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u hstale=%u hidle=%u\\n",
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          s_rr_beat_frame_gone, s_rr_beat_abandoned, s_rr_beat_stale);
''',
        '''          s_rr_beat_frame_gone, s_rr_beat_abandoned, s_rr_beat_stale,
          s_rr_beat_idle);
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_rr_beat_abandoned = 0;
  s_rr_beat_stale = 0;
}
''',
        '''  s_rr_beat_abandoned = 0;
  s_rr_beat_stale = 0;
  s_rr_beat_idle = 0;
}
''',
    )

    # ── rr-interrupt-slice-7: consolidation and cost ────────────────────────
    #
    # Six revisions built the interrupt state machine incrementally, and the
    # result worked but carried the marks of that: the same eight-field
    # suspension clear written out eight times, `getenv` on the per-interrupt
    # path, a diagnostic block for a code path that no longer exists, and three
    # trace lines per frame. A record that is cleared by hand in eight places is
    # how DKC was wedged twice -- once with the frame still pushed, once with a
    # record that outlived its frame -- so the clear is one function now, and
    # every path that ends a suspension ends in it.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''/* Whether an interrupt handler is mid-flight across frames. Reported by the
 * heartbeat, which sits above this declaration. */
''',
        '''/* Retro Roulette: end the current suspension record. Every path that ends a
 * suspension goes through here. A record left half-cleared -- frame still on
 * the guest stack, slice-pause still set, age still counting -- is what wedged
 * DKC twice, so there is exactly one place that clears it. */
static void rr_suspension_drop(void) {
  s_interrupt_suspended = false;
  s_interrupt_resume_pc = 0;
  s_interrupt_entry_s = 0;
  s_interrupt_wake_armed = false;
  s_interrupt_slice_pause = false;
  s_interrupt_stalled_fields = 0;
  s_interrupt_last_pc = 0;
  s_interrupt_age = 0;
}

/* Retro Roulette: are the interrupt diagnostics on? This is asked once per
 * interrupt run -- a hundred times a frame while raster IRQs are flying -- so
 * the environment is read once and remembered. */
static int rr_interrupt_diag(void) {
  static int on = -1;
  if (on < 0)
    on = (getenv("RR_VERBOSE") || getenv("RR_INTERRUPT_DIAG")) ? 1 : 0;
  return on;
}

/* Retro Roulette: whether a handler may be continued across fields at all.
 *
 * The slice exists for titles that cannot finish a handler inside one field --
 * DKC's sound upload, DKC3's multi-field decompression -- and for those it is
 * the difference between a running game and a wedge. But a sustained handler is
 * not free: a field it holds is a field that reaches the picture without the
 * work that handler was doing. Yoshi's Island's SCROLLS2/SCROLLS3 pair is
 * written by the V=216 IRQ handler straight into the PPU scroll registers, so a
 * handler spanning fields leaves the band between its own split points drawing
 * with a half-updated scroll pair -- the picture lurches vertically, and two
 * fixed splits on screen give a lower band the content slides through.
 *
 * The same mechanism cannot be right for both titles, so it is switchable.
 * Default stays on: it is what made DKC playable. RR_INTERRUPT_SLICE=0 runs
 * each handler to completion inside its own field, so the field presents only
 * work the guest finished. On a title that responds, hnested=/hresume= drop to
 * zero in the heartbeat, which is the whole experiment.
 */
static int s_rr_interrupt_slice = -1;

static int rr_interrupt_slice_enabled(void) {
  if (s_rr_interrupt_slice < 0) {
    const char *env = getenv("RR_INTERRUPT_SLICE");
    s_rr_interrupt_slice = (env && env[0] == '0') ? 0 : 1;
  }
  return s_rr_interrupt_slice;
}

/* Whether an interrupt handler is mid-flight across frames. Reported by the
 * heartbeat, which sits above this declaration. */
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  const int trace = getenv("RR_VERBOSE") != NULL && s_trace_count < 128;
''',
        '''  const int trace = rr_interrupt_diag() && s_trace_count < 128;
''',
    )

    # ── one clear, eight paths ──────────────────────────────────────────────
    _drops = (
        # the cooperative frame boundary (handler restored its own stack, then WAI)
        ('''    /* A handler that restored its entry stack before WAI is using the wait as
     * a cooperative frame boundary, not a suspended IRQ frame. */
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_age = 0;
''', '''    /* A handler that restored its entry stack before WAI is using the wait as
     * a cooperative frame boundary, not a suspended IRQ frame. */
    rr_suspension_drop();
'''),
        # the idle halt: pop the frame, restore S and the mask, drop the record
        ('''    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_stalled_fields = 0;
    s_interrupt_last_pc = 0;
    s_interrupt_age = 0;
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
''', '''    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    rr_suspension_drop();
    if (rr_interrupt_diag()) {
'''),
        # RTI ran inside compiled code: adopt the stop point as mainline
        ('''    s_rr_beat_frame_gone++;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_resume_pc = stop_pc;
''', '''    s_rr_beat_frame_gone++;
    rr_suspension_drop();
    s_resume_pc = stop_pc;
'''),
        # a resumed handler returned
        ('''    /* RTI has now consumed the original interrupt frame. Do not replace the
     * interrupted mainline PC with the old handler continuation. */
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
''', '''    /* RTI has now consumed the original interrupt frame. Do not replace the
     * interrupted mainline PC with the old handler continuation. */
    rr_suspension_drop();
'''),
        # a fresh handler ran to its RTI
        ('''  } else if (!resuming && completed) {
    update_resume_pc();
    s_interrupt_entry_s = 0;
    s_interrupt_slice_pause = false;
''', '''  } else if (!resuming && completed) {
    update_resume_pc();
    rr_suspension_drop();
'''),
        # nothing the driver knows: restore the machine and drop the record
        ('''    s_rr_beat_abandoned++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
  }
''', '''    s_rr_beat_abandoned++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    rr_suspension_drop();
  }
'''),
        # the stall guard
        ('''      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      s_interrupt_suspended = false;
      s_interrupt_resume_pc = 0;
      s_interrupt_entry_s = 0;
      s_interrupt_wake_armed = false;
      s_interrupt_slice_pause = false;
      s_interrupt_stalled_fields = 0;
      s_interrupt_last_pc = 0;
      s_interrupt_age = 0;
      if (trace)
''', '''      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_suspension_drop();
      if (trace)
'''),
        # the field-start check for a record that outlived its frame
        ('''    s_resume_pc = s_interrupt_resume_pc;
    s_interrupt_suspended = false;
    s_interrupt_resume_pc = 0;
    s_interrupt_entry_s = 0;
    s_interrupt_wake_armed = false;
    s_interrupt_slice_pause = false;
    s_interrupt_stalled_fields = 0;
    s_interrupt_last_pc = 0;
    s_interrupt_age = 0;
    s_rr_beat_stale++;
    if (getenv("RR_INTERRUPT_DIAG") || getenv("RR_VERBOSE")) {
''', '''    s_resume_pc = s_interrupt_resume_pc;
    rr_suspension_drop();
    s_rr_beat_stale++;
    if (rr_interrupt_diag()) {
'''),
    )
    for _old, _new in _drops:
        replace_once("runner/src/beam_frame_driver.c", _old, _new)

    # A WAI is now dropped on the spot, so a record can never be suspended *and*
    # have taken a WAI: this diagnostic described the behaviour that was
    # removed in slice-6 and would only ever print a misleading "stall".
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  if (getenv("RR_INTERRUPT_DIAG") && resuming && took_wai && ran < 1024u) {
    static unsigned s_wai_stall;
    if (s_wai_stall < 32u) {
      fprintf(stderr,
              "[slice_wai] stall resume=$%06X sp=$%04X ran=%llu "
              "frames=%u cycles=%llu\\n",
              (unsigned)vector, (unsigned)g_cpu.S, (unsigned long long)ran,
              s_rr_beat_frames, (unsigned long long)g_cpu.master_cycles);
      s_wai_stall++;
    }
  }
''',
        '',
    )

    # frame_gone is already "S at or above entry_s", so the second half of this
    # test could never decide anything.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  if (took_wai && (frame_gone || g_cpu.S == entry_s)) {
''',
        '''  if (took_wai && frame_gone) {
''',
    )

    # ── log volume: print a summary line when it changes ────────────────────
    # Three trace lines per frame is seven thousand lines in a forty-second
    # window, and the heartbeat -- the line that actually answers questions --
    # arrives once a second. Both summaries are byte-identical across long
    # stretches of a stable scene, so they are printed when they change and once
    # a second otherwise. RR_TRACE_ALL=1 restores every frame.
    replace_once(
        "runner/src/snes/ppu.c",
        '''  const int repeat = field == s_rr_raster_last_field;
  if (rr_raster_trace_wanted()) {
''',
        '''  const int repeat = field == s_rr_raster_last_field;
  if (rr_raster_trace_wanted()) {
    /* Retro Roulette: this line repeats verbatim while the scene is stable.
     * Print it when the summary changes, and once a second otherwise. */
    static int s_rr_last_entries = -1, s_rr_last_repeat = -1;
    static unsigned s_rr_last_dropped, s_rr_last_inidisp, s_rr_last_tm;
    static int s_rr_last_completed = -1;
    static int s_rr_all = -1;
    static unsigned s_rr_since;
    if (s_rr_all < 0) s_rr_all = getenv("RR_TRACE_ALL") != NULL;
    /* The field number alternates every frame by construction, so it is
     * repeat= that carries the signal (the same field presented twice). */
    const int changed = repeat != s_rr_last_repeat ||
                        entries != s_rr_last_entries ||
                        dropped != s_rr_last_dropped ||
                        (unsigned)ppu->inidisp != s_rr_last_inidisp ||
                        (unsigned)ppu->screenEnabled[0] != s_rr_last_tm ||
                        completed != s_rr_last_completed;
    if (changed || ++s_rr_since >= 60u || s_rr_all) {
      s_rr_since = 0;
      s_rr_last_repeat = repeat;
      s_rr_last_entries = entries;
      s_rr_last_dropped = dropped;
      s_rr_last_inidisp = (unsigned)ppu->inidisp;
      s_rr_last_tm = (unsigned)ppu->screenEnabled[0];
      s_rr_last_completed = completed;
''',
    )
    # close the sampling block after the line that was there
    replace_once(
        "runner/src/snes/ppu.c",
        '''    fprintf(stderr,
            "[raster] n=%u field=%d entries=%d dropped=%u base_inidisp=$%02X "
            "base_tm=$%02X bnd=%u repeat=%d completed=%d\\n",
            s_rr_raster_frame, field, entries, dropped, (unsigned)ppu->inidisp,
            (unsigned)ppu->screenEnabled[0], s_rr_raster_boundaries, repeat,
            completed);
    fflush(stderr);
  }
''',
        '''      fprintf(stderr,
              "[raster] n=%u field=%d entries=%d dropped=%u base_inidisp=$%02X "
              "base_tm=$%02X bnd=%u repeat=%d completed=%d\\n",
              s_rr_raster_frame, field, entries, dropped,
              (unsigned)ppu->inidisp, (unsigned)ppu->screenEnabled[0],
              s_rr_raster_boundaries, repeat, completed);
      fflush(stderr);
    }
  }
''',
    )

    # The per-frame register summary: same treatment, keyed on the registers it
    # reports, so a scene that stops changing stops printing.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  fprintf(stderr,
          "[frame-state] n=%u at=%s inidisp=$%02X tm=$%02X ts=$%02X "
          "bgmode=$%02X cgwsel=$%02X cgadsub=$%02X win=$%02X/$%02X even=%u\\n",
          s_rr_trace_frame, tag, (unsigned)ppu->inidisp,
          (unsigned)ppu->screenEnabled[0], (unsigned)ppu->screenEnabled[1],
          (unsigned)ppu->bgmode, (unsigned)ppu->cgwsel, (unsigned)ppu->cgadsub,
          (unsigned)ppu->screenWindowed[0], (unsigned)ppu->screenWindowed[1],
          (unsigned)ppu->evenFrame);
  fflush(stderr);
''',
        '''  {
    /* Retro Roulette: print the frame the reported registers change on, and one
     * a second otherwise. RR_TRACE_ALL=1 restores every frame. */
    static unsigned s_rr_last_inidisp, s_rr_last_tm, s_rr_last_ts;
    static unsigned s_rr_last_bgmode, s_rr_last_cgwsel, s_rr_last_cgadsub;
    static unsigned s_rr_last_win0, s_rr_last_win1;
    static int s_rr_seen = 0, s_rr_all = -1;
    static unsigned s_rr_since;
    const unsigned inidisp = (unsigned)ppu->inidisp;
    const unsigned tm = (unsigned)ppu->screenEnabled[0];
    const unsigned ts = (unsigned)ppu->screenEnabled[1];
    const unsigned bgmode = (unsigned)ppu->bgmode;
    const unsigned cgwsel = (unsigned)ppu->cgwsel;
    const unsigned cgadsub = (unsigned)ppu->cgadsub;
    const unsigned win0 = (unsigned)ppu->screenWindowed[0];
    const unsigned win1 = (unsigned)ppu->screenWindowed[1];
    const unsigned even = (unsigned)ppu->evenFrame;
    if (s_rr_all < 0) s_rr_all = getenv("RR_TRACE_ALL") != NULL;
    /* Field parity alternates every frame by construction, so it is printed but
     * not part of the signature -- otherwise nothing would ever be sampled. */
    if (!s_rr_seen || inidisp != s_rr_last_inidisp || tm != s_rr_last_tm ||
        ts != s_rr_last_ts || bgmode != s_rr_last_bgmode ||
        cgwsel != s_rr_last_cgwsel || cgadsub != s_rr_last_cgadsub ||
        win0 != s_rr_last_win0 || win1 != s_rr_last_win1 ||
        ++s_rr_since >= 60u || s_rr_all) {
      s_rr_seen = 1;
      s_rr_since = 0;
      s_rr_last_inidisp = inidisp;
      s_rr_last_tm = tm;
      s_rr_last_ts = ts;
      s_rr_last_bgmode = bgmode;
      s_rr_last_cgwsel = cgwsel;
      s_rr_last_cgadsub = cgadsub;
      s_rr_last_win0 = win0;
      s_rr_last_win1 = win1;
      fprintf(stderr,
              "[frame-state] n=%u at=%s inidisp=$%02X tm=$%02X ts=$%02X "
              "bgmode=$%02X cgwsel=$%02X cgadsub=$%02X win=$%02X/$%02X "
              "even=%u\\n",
              s_rr_trace_frame, tag, inidisp, tm, ts, bgmode, cgwsel, cgadsub,
              win0, win1, even);
      fflush(stderr);
    }
  }
''',
    )

    # The frame hash is over 224 KiB of pixels: keep computing it only while the
    # trace is wanted, but print it when it changes rather than every frame.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  fprintf(stderr, "[frame-pixels] n=%u hash=%016llx pitch=%u\\n",
          s_rr_trace_frame++, (unsigned long long)hash,
          (unsigned)ppu->renderPitch);
  fflush(stderr);
''',
        '''  {
    /* Retro Roulette: a frozen hash repeated every frame is the log's bulk.
     * Print the frame the picture changes on, and one a second otherwise. */
    static unsigned long long s_rr_last_hash;
    static int s_rr_hash_seen = 0;
    static int s_rr_all = -1;
    static unsigned s_rr_since;
    if (s_rr_all < 0) s_rr_all = getenv("RR_TRACE_ALL") != NULL;
    if (!s_rr_hash_seen || hash != s_rr_last_hash || ++s_rr_since >= 60u ||
        s_rr_all) {
      s_rr_since = 0;
      s_rr_hash_seen = 1;
      s_rr_last_hash = hash;
      fprintf(stderr, "[frame-pixels] n=%u hash=%016llx pitch=%u\\n",
              s_rr_trace_frame, (unsigned long long)hash,
              (unsigned)ppu->renderPitch);
      fflush(stderr);
    }
  }
  s_rr_trace_frame++;
''',
    )

    # ── rr-interrupt-slice-8: bound how long a handler may hold a field ─────
    #
    # Slice 6 ended a handler that reached a WAI. This one ends the other half:
    # a handler that never yields at all. The field-start check has always
    # carried an age test -- "a record resumed four times over: a handler that
    # has not finished by then is not going to" -- but the slice-pause branch
    # zeroed the age on every re-suspend, so a continued record never aged past
    # one and the test could not fire. DKC's sound upload is exactly the case
    # it was written for: an SPC handshake spin (`LDA $2140 / EOR $00 / BNE`)
    # that never WAIs, continued field after field with nmi=0, hresume=60 and
    # hidle=0 while INIDISP sat at $8F -- minutes of force-blanked picture and
    # flicker that only closing the game cleared.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''    s_interrupt_slice_pause = true;
    s_interrupt_age = 0;
''',
        '''    s_interrupt_slice_pause = true;
    /* The age belongs to the RECORD, not to this run: a handler continued
     * field after field keeps counting, and that count is what the
     * field-start cap reads. Clearing it here is what kept a handler that
     * never yields invisible to it. */
    if (!resuming) s_interrupt_age = 0;
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''/* Retro Roulette: end the current suspension record. Every path that ends a
''',
        '''/* Retro Roulette: how many fields a suspended handler may be continued
 * without APU port progress before the driver ends it. 180 fields (~3s) is
 * long enough for multi-field level decompression (e.g. DKC3's $BB86C5) and
 * still ends a runaway non-APU handler well before the 600-field hard cap.
 * RR_SUSPEND_FIELD_CAP overrides it; 0 disables the cap. */
static int s_rr_suspend_cap = -1;

static unsigned rr_suspend_field_cap(void) {
  if (s_rr_suspend_cap < 0) {
    const char *env = getenv("RR_SUSPEND_FIELD_CAP");
    long value = (env && *env) ? strtol(env, NULL, 10) : 180L;
    if (value < 0) value = 0;
    if (value > 100000L) value = 100000L;
    s_rr_suspend_cap = (int)value;
  }
  return (unsigned)s_rr_suspend_cap;
}

/* Retro Roulette: end the current suspension record. Every path that ends a
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''   * NMI. The same goes for a record that has been resumed four times over: a
   * handler that has not finished by then is not going to. */
''',
        '''   * NMI. The other end is the cap: a record continued for
   * rr_suspend_field_cap() fields is ended rather than continued again, because
   * every field it holds is a field whose vblank is not delivered -- DKC's
   * sound upload spun on the SPC handshake for minutes with nmi=0, hresume=60,
   * hidle=0 and the screen forced blank. Ending it pops the frame and lets the
   * field interrupt the mainline, so the handler restarts from the vector. */
''',
    )

    # The field-start check, now with both ends: the frame is gone, or the
    # record has held the field for longer than the cap allows.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  if (s_interrupt_suspended && s_interrupt_entry_s &&
      (g_cpu.S >= s_interrupt_entry_s || s_interrupt_age >= 4u)) {
    const unsigned age = s_interrupt_age;
    const unsigned entry_sp = (unsigned)s_interrupt_entry_s;
    s_resume_pc = s_interrupt_resume_pc;
    rr_suspension_drop();
    s_rr_beat_stale++;
    if (rr_interrupt_diag()) {
      static unsigned s_stale_diag;
      if (s_stale_diag < 32u) {
        fprintf(stderr,
                "[slice_stale] age=%u sp=$%04X entry=$%04X adopt=$%06X "
                "frames=%u cycles=%llu\\n",
                age, (unsigned)g_cpu.S, entry_sp,
                (unsigned)s_resume_pc, s_rr_beat_frames,
                (unsigned long long)g_cpu.master_cycles);
        s_stale_diag++;
      }
    }
  }
''',
        '''  if (s_interrupt_suspended && s_interrupt_entry_s) {
    const unsigned age = s_interrupt_age;
    const unsigned entry_sp = (unsigned)s_interrupt_entry_s;
    const unsigned cap = rr_suspend_field_cap();
    if (g_cpu.S >= s_interrupt_entry_s) {
      /* What is being continued is mainline code: adopt it. */
      s_resume_pc = s_interrupt_resume_pc;
      rr_suspension_drop();
      s_rr_beat_stale++;
      if (rr_interrupt_diag()) {
        static unsigned s_stale_diag;
        if (s_stale_diag < 32u) {
          fprintf(stderr,
                  "[slice_stale] age=%u sp=$%04X entry=$%04X adopt=$%06X "
                  "frames=%u cycles=%llu\\n",
                  age, (unsigned)g_cpu.S, entry_sp,
                  (unsigned)s_resume_pc, s_rr_beat_frames,
                  (unsigned long long)g_cpu.master_cycles);
          s_stale_diag++;
        }
      }
    } else if (cap && age >= cap) {
      /* The handler has held the field for longer than the cap allows: end it
       * the way an idle halt ends, so this field delivers its own interrupt
       * and the handler restarts from the vector. */
      const uint32_t dropped_pc = s_interrupt_resume_pc;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_suspension_drop();
      s_rr_beat_age++;
      if (rr_interrupt_diag()) {
        static unsigned s_age_diag;
        if (s_age_diag < 32u) {
          fprintf(stderr,
                  "[slice_age] age=%u cap=%u dropped=$%06X sp=$%04X "
                  "entry=$%04X frames=%u nmi_en=%d cycles=%llu\\n",
                  age, cap, (unsigned)dropped_pc, (unsigned)g_cpu.S, entry_sp,
                  s_rr_beat_frames, (int)g_snes->nmiEnabled,
                  (unsigned long long)g_cpu.master_cycles);
          s_age_diag++;
        }
      }
    }
  }
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static unsigned s_rr_beat_idle;         /* WAI waits dropped as idle halts    */
''',
        '''static unsigned s_rr_beat_idle;         /* WAI waits dropped as idle halts    */
static unsigned s_rr_beat_age;          /* long suspensions ended by the cap  */
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u hstale=%u hidle=%u\\n",
''',
        '''          "hpc=$%06X hsp=$%04X hgone=%u habandon=%u hstale=%u hidle=%u "
          "hage=%u\\n",
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          s_rr_beat_idle);
''',
        '''          s_rr_beat_idle, s_rr_beat_age);
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_rr_beat_idle = 0;
}
''',
        '''  s_rr_beat_idle = 0;
  s_rr_beat_age = 0;
}
''',
    )

    # ── rr-interrupt-slice-9: a field must keep something able to wake it ───
    #
    # Slice 8 bounded how long a handler may hold a field, and it fires: DKC's
    # upload spin is ended after eight fields. But ending it is only half the
    # job. The handler it ends had cleared NMITIMEN's NMI bit to own the
    # upload, and nothing put the bit back, so the mainline it fell back into --
    # DKC's own `WAI` field loop at $00C223 -- had no interrupt left to wake it
    # and no code left that could set the bit. The log says it plainly:
    #
    #   [slice_age] age=8 cap=8 dropped=$8AB51C sp=$01FF entry=$01FF ... nmi_en=0
    #   [heartbeat] frames=60 pc=$00C224 wai=1 nmi=0 irq=0 nmi_en=0 handler=0 ...
    #
    # repeated for two thousand fields at one frame hash, with no raster entry
    # at all. Two things close that hole:
    #
    #   * A record remembers the mask it was adopted with, and every path that
    #     ABANDONS one restores it. A handler resumed to completion keeps
    #     whatever it set; a handler the driver ends out from under the guest
    #     does not get to leave the machine dark.
    #   * A WAI park with the NMI bit clear and no interrupt delivered for four
    #     fields is a permanent halt -- on hardware too, since no code is left
    #     running that could set the bit. Four quiet fields also prove no raster
    #     match, cart IRQ or coprocessor stop is armed, so the field's own
    #     vblank is put back and the guest's handler runs again. It re-masks at
    #     its next upload, and the cap above bounds that one.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''/* Retro Roulette: end the current suspension record. Every path that ends a
''',
        '''/* Retro Roulette: the NMITIMEN NMI bit as a record found it.
 *
 * A handler that clears the mask for an upload and then dies inside the
 * critical section leaves the field with no interrupt to deliver and no code
 * left that could set the bit again. DKC did exactly that, so ending a record
 * puts the mask back the way the record found it. A handler that returns
 * normally keeps whatever it set: that is the guest's decision, not ours. */
static int s_interrupt_mask_at_entry;

static void rr_restore_interrupt_mask(void) {
  if (s_interrupt_mask_at_entry && !g_snes->nmiEnabled) {
    g_snes->nmiEnabled = true;
    s_rr_beat_mask++;
  }
}

/* Retro Roulette: end the current suspension record. Every path that ends a
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_interrupt_stalled_fields = 0;
  s_interrupt_last_pc = 0;
  s_interrupt_age = 0;
}
''',
        '''  s_interrupt_stalled_fields = 0;
  s_interrupt_last_pc = 0;
  s_interrupt_age = 0;
  s_interrupt_mask_at_entry = 0;
}
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static unsigned s_rr_beat_caps;          /* interrupt step-cap bails        */
''',
        '''static unsigned s_rr_beat_caps;          /* interrupt step-cap bails        */
static unsigned s_rr_beat_mask;          /* abandoned records' mask restored */
static unsigned s_rr_beat_park;          /* dead WAI parks woken by force    */
static unsigned s_rr_dead_park;          /* fields parked with nothing armed */
static unsigned s_rr_field_interrupts;   /* interrupts delivered this field  */
static unsigned s_rr_park_still;         /* fields in one 64-byte pc window  */
static uint32_t s_rr_park_pc;            /* mainline pc at the field's start */
''',
    )

    # The mask the record was adopted with, read before the handler runs.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''    s_interrupt_entry_s = g_cpu.S;
    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
''',
        '''    s_interrupt_entry_s = g_cpu.S;
    s_interrupt_mask_at_entry = g_snes->nmiEnabled ? 1 : 0;
    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);
''',
    )

    # Every abandon path restores it. The cap, the stall guard and the
    # no-known-outcome path are the three that end a record while its frame is
    # still on the guest stack; the stale path adopts a continuation whose
    # handler is gone, which is the same situation from the mask's point of view.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''      const uint32_t dropped_pc = s_interrupt_resume_pc;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_suspension_drop();
''',
        '''      const uint32_t dropped_pc = s_interrupt_resume_pc;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_restore_interrupt_mask();
      rr_suspension_drop();
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''      s_rr_beat_abandoned++;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_suspension_drop();
''',
        '''      s_rr_beat_abandoned++;
      if (g_cpu.S < s_interrupt_entry_s) g_cpu.S = s_interrupt_entry_s;
      g_cpu._flag_I = 0;
      g_cpu._flag_D = 0;
      rr_restore_interrupt_mask();
      rr_suspension_drop();
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''    s_rr_beat_abandoned++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    rr_suspension_drop();
''',
        '''    s_rr_beat_abandoned++;
    if (g_cpu.S < entry_s) g_cpu.S = entry_s;
    g_cpu._flag_I = 0;
    g_cpu._flag_D = 0;
    rr_restore_interrupt_mask();
    rr_suspension_drop();
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''      /* What is being continued is mainline code: adopt it. */
      s_resume_pc = s_interrupt_resume_pc;
      rr_suspension_drop();
''',
        '''      /* What is being continued is mainline code: adopt it. */
      s_resume_pc = s_interrupt_resume_pc;
      rr_restore_interrupt_mask();
      rr_suspension_drop();
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''void snes_beam_frame_driver_run_frame(void) {
  const bool booting = s_resume_pc == 0;
  int slices = 0;
  uint64_t frame_end;
''',
        '''void snes_beam_frame_driver_run_frame(void) {
  const bool booting = s_resume_pc == 0;
  int slices = 0;
  uint64_t frame_end;
  s_rr_field_interrupts = 0;
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''static void run_interrupt(uint32_t vector, uint64_t deadline) {
  static unsigned s_trace_count;
''',
        '''static void run_interrupt(uint32_t vector, uint64_t deadline) {
  static unsigned s_trace_count;
  s_rr_field_interrupts++;
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  rr_beat_frame();
}
''',
        '''  /* Retro Roulette: a park with no interrupt left to wake it.
   *
   * Clearing NMITIMEN's NMI bit and then waiting for an NMI is a permanent halt
   * on hardware: nothing is left running that could set the bit again. The
   * driver only ever gets there after ending a handler out from under the
   * guest, and honouring the mask costs the whole run -- DKC sat at
   * `pc=$00C224 wai=1 nmi_en=0` for two thousand fields with one frozen
   * picture. Four fields with not one interrupt delivered also rules out a
   * raster match, a cart IRQ or a coprocessor stop, so the field gets its own
   * vblank back and the guest's handler runs again. That is not free either,
   * but it is bounded and it draws.
   *
   * The spin need not be a WAI. TMNT IV's main loop is
   * `JSL $009D16 / LDA $94 / ADC $3A / STA $94 / BRA` at $008154, and it only
   * ever queues work for the vblank handler, so with $4200 left at $00 it spins
   * in eight bytes for as long as the window is open -- ten seconds and six
   * hundred fields in the 0.14.102 run, at `pc=$00815E nmi_en=0 nmi=0`, with
   * the picture frozen on twelve fields. A mainline pc that has not left a
   * 64-byte window for four fields, with no interrupt delivered, is the same
   * dead end and takes the same kick. */
  {
    static unsigned long long s_rr_park_port_events;
    unsigned long long port_reads = 0, port_writes = 0;
    rr_port_event_counts(&port_reads, &port_writes);
    const unsigned long long port_events = port_reads + port_writes;
    if (port_events != s_rr_park_port_events) {
      s_rr_park_port_events = port_events;
      s_rr_park_still = 0;
    } else if (!s_rr_field_interrupts && s_resume_pc &&
               (s_resume_pc >> 6) == (s_rr_park_pc >> 6)) {
      s_rr_park_still++;
    } else {
      s_rr_park_still = 0;
    }
    s_rr_park_pc = s_resume_pc;
    if (!booting && s_rr_seen_nmi && !g_snes->nmiEnabled &&
        !s_rr_field_interrupts &&
        (s_wai_halted || s_rr_park_still >= 4u)) {
    if (++s_rr_dead_park >= 4u) {
      s_rr_dead_park = 0;
      g_snes->nmiEnabled = true;
      s_rr_beat_park++;
      if (rr_interrupt_diag()) {
        static unsigned s_park_diag;
        if (s_park_diag < 32u) {
          fprintf(stderr,
                  "[slice_park] n=%u pc=$%06X sp=$%04X frames=%u "
                  "cycles=%llu\\n",
                  s_park_diag, (unsigned)s_resume_pc, (unsigned)g_cpu.S,
                  s_rr_beat_frames, (unsigned long long)g_cpu.master_cycles);
          s_park_diag++;
        }
      }
    }
  } else {
    s_rr_dead_park = 0;
  }
  }
  rr_beat_frame();
}
''',
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          "hage=%u\\n",
''',
        '''          "hage=%u hmask=%u hpark=%u\\n",
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''          s_rr_beat_idle, s_rr_beat_age);
''',
        '''          s_rr_beat_idle, s_rr_beat_age, s_rr_beat_mask, s_rr_beat_park);
''',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        '''  s_rr_beat_idle = 0;
  s_rr_beat_age = 0;
}
''',
        '''  s_rr_beat_idle = 0;
  s_rr_beat_age = 0;
  s_rr_beat_mask = 0;
  s_rr_beat_park = 0;
}
''',
    )


    # ── rr-interrupt-slice-10: name the SPC loop a handshake dies in ─────────
    #
    # Every SPC-handshake diagnosis so far has been an argument from the CPU
    # side: the guest polled, the latch carried the wrong value, the SPC wrote
    # nothing. What is missing is where the SPC actually is. Its PC at one
    # instant is not enough -- a driver that has left its receive loop is stuck
    # in some other loop, and a loop is only readable as a sequence. So keep the
    # last 16 distinct SPC program counters the core executed, with the bytes at
    # each, and print them when a spin checkpoint is taken and the SPC has
    # written NOTHING to the polled port since the spin began. Those bytes are
    # the loop, and SPC700 opcodes can be read straight out of them.
    #
    # Capped at six dumps per run: a stuck instruction reports three times, and
    # a title that stalls in several places does not need to reproduce the ring
    # for each of them.
    replace_once(
        "runner/src/snes/apu.c",
        """uint64_t g_rr_spc_ops;

void apu_cycle(Apu* apu) {
""",
        """uint64_t g_rr_spc_ops;

/* Retro Roulette: the last distinct SPC program counters executed, with the
 * bytes at each, so a driver that has left its port loop can be read out of its
 * own code. Ring of 16; consecutive repeats are dropped. */
static uint16_t s_rr_spc_pc_ring[16];
static unsigned s_rr_spc_pc_n;
static uint16_t s_rr_spc_pc_last;

static void rr_spc_pc_note(uint16_t pc) {
  if (pc == s_rr_spc_pc_last) return;
  s_rr_spc_pc_last = pc;
  s_rr_spc_pc_ring[s_rr_spc_pc_n++ & 15u] = pc;
}

void rr_spc_pc_dump(const Apu *apu, const char *tag) {
  unsigned i;
  unsigned n = s_rr_spc_pc_n < 16u ? s_rr_spc_pc_n : 16u;
  for (i = 0; i < n; i++) {
    unsigned pc = s_rr_spc_pc_ring[(s_rr_spc_pc_n - n + i) & 15u];
    const uint8_t *ram = apu->ram;
    fprintf(stderr, "[spc_pc] %s %u pc=$%04X op=$%02X %02X %02X %02X a=%02X x=%02X y=%02X sp=$%02X\\n",
            tag, i, pc, ram[pc], ram[(pc + 1) & 0xffff], ram[(pc + 2) & 0xffff],
            ram[(pc + 3) & 0xffff], apu->spc->a, apu->spc->x, apu->spc->y,
            apu->spc->sp);
  }
  fflush(stderr);
}

void apu_cycle(Apu* apu) {
""",
    )

    replace_once(
        "runner/src/snes/apu.c",
        """    apu->cpuCyclesLeft = spc_runOpcode(apu->spc);
    g_rr_spc_ops++;
""",
        """    apu->cpuCyclesLeft = spc_runOpcode(apu->spc);
    g_rr_spc_ops++;
    rr_spc_pc_note(apu->spc->pc);
    rr_spc_lost_note(apu);
""",
    )

    # ── rr-spc-lost-74: name what the losing instruction consumed ─────────────
    #
    # rr-interrupt-slice-10 answers where the SPC is at a stall checkpoint, and
    # for DKC3 that answer is unmistakable but incomplete: at the checkpoint the
    # SPC is at $FFDB with $FFD0..$FFFA and $0000..$0042 all zeros, i.e. it is
    # sliding through a field of NOPs in a region its own driver cannot occupy
    # ($FFC0..$FFFF belongs to the IPL ROM, and romReadable is false there, so
    # the area reads back as whatever RAM holds; zero page is data). The guest
    # meanwhile spins at $B28489 on $2140 waiting for a token (`EC 40 21 D0 FB`
    # = CPX $2140 / BNE), the latch still carries the previous byte ($E9), and
    # not one SPC port read or write happens again. So the transfer was not
    # slow and the handshake was not desynchronised -- the driver was executed
    # off its own code and never came back.
    #
    # A PC sample cannot say which instruction did that: by the time anyone
    # looks, the ring of distinct PCs has already been overwritten by the NOP
    # slide. Keep the last 32 EXECUTED instructions -- address, opcode byte and
    # the register file after it -- and print that history once, at the moment
    # control first reaches a region no loaded driver can own. The last entry
    # that is still inside the driver is the instruction that lost the PC, and
    # its operands (a JMP [$nnnn+X], an indirect branch through a zeroed
    # pointer, a RTS from a stack that was never pushed to) say why.
    #
    # Four reports per run: a title that loses the SPC once at boot and again
    # per upload needs each entry named, not the same one reproduced.
    replace_once(
        "runner/src/snes/apu.c",
        """static void rr_spc_pc_note(uint16_t pc) {
  if (pc == s_rr_spc_pc_last) return;
""",
        r"""/* Retro Roulette (rr-spc-lost-73): the last executed SPC instructions, and
 * the first proof that the core left its driver.
 *
 * rr-spc-lost-72 watched for a program counter outside driver memory, and that
 * fired far too late to be of use. DKC3's slide reaches $FFC0 -- the first
 * address the old gate rejected -- only after it has already walked
 * $FFA0..$FFBF, a zero-filled stretch the gate accepted as driver code. By the
 * time it reported, all 32 recorded entries were NOPs and the branch that
 * started the slide had long been overwritten.
 *
 * Watch the opcode stream instead. No 65816-family driver executes eight NOPs
 * in a row: a run that long is a program counter walking through erased RAM,
 * wherever the RAM happens to be. Report on the eighth one, with a ring deep
 * enough to still hold the instruction that branched into the void. One report
 * per slide -- a slide ends only when real code runs again -- so the four
 * reports a run gets name four separate losses, not the same one four times. */
#define RR_SPC_LOST_RING 128u
typedef struct {
  uint16_t op_pc;
  uint8_t op;
  uint8_t a, x, y, sp;
} RrSpcStep;
static RrSpcStep s_rr_spc_lost[RR_SPC_LOST_RING];
static unsigned s_rr_spc_lost_n;
/* Every indirect dispatch, with the dp pair it was built from, as it was AT
 * THE DISPATCH. The [spc_lost] state line cannot answer this: it is printed
 * after the NOP slide, and the slide overwrites exactly these addresses
 * ($44 held $8B at the jump and $4F eight NOPs later). Sample at the jump. */
#define RR_SPC_LOST_DISPATCH_RING 16u
typedef struct {
  uint16_t op_pc;
  uint16_t base;
  uint16_t target;
  uint8_t x;
  uint8_t dp44;
  uint8_t dp54;
  uint8_t tgt_byte;
} RrSpcDispatch;
static RrSpcDispatch s_rr_spc_lost_dispatches[RR_SPC_LOST_DISPATCH_RING];
static unsigned s_rr_spc_lost_dispatch_n;
/* Set once the core has executed code a loaded driver owns. Until then a NOP
 * run belongs to the IPL handshake, not to a driver that lost its way. */
static int s_rr_spc_lost_driver_seen;
static unsigned s_rr_spc_lost_nops;
static int s_rr_spc_lost_in_slide;
static unsigned s_rr_spc_lost_reports;
/* Fires once, on the first dispatch that leaves the table. */
static int s_rr_spc_lost_table_probe_done;

static uint8_t rr_spc_lost_byte(const Apu *apu, uint16_t adr) {
  return apu->ram[adr];
}

/* An indirect dispatch: `JMP [abs+X]` ($1F) or `CALL [abs+X]` ($3F). The
 * recorder below and the ring scan in the report ask the same question, so it
 * is answered once and by name. */
static int rr_spc_lost_is_dispatch(uint8_t op) {
  return op == 0x1fu || op == 0x3fu;
}

static void rr_spc_lost_note(Apu *apu) {
  /* Nothing here writes to the SPC: the -76 probe only reads. */
  const Spc *spc = apu->spc;
  if (!spc) return;
  {
    RrSpcStep *s = &s_rr_spc_lost[s_rr_spc_lost_n++ % RR_SPC_LOST_RING];
    s->op_pc = spc->opPc;
    s->op = spc->op;
    s->a = spc->a;
    s->x = spc->x;
    s->y = spc->y;
    s->sp = spc->sp;
  }
  /* Above $0200 and below $FFC0 is where a loaded driver keeps its code, so
   * reaching it once means a driver is running. */
  if (spc->opPc >= 0x0200u && spc->opPc < 0xffc0u) s_rr_spc_lost_driver_seen = 1;
  if (spc->op == 0x00u) {
    ++s_rr_spc_lost_nops;
  } else {
    s_rr_spc_lost_nops = 0;
    s_rr_spc_lost_in_slide = 0;
  }
  if (!s_rr_spc_lost_driver_seen) return;
  /* Retro Roulette (rr-spc-lost-76): record the dispatch, do not block it.
   *
   * -75 held a dispatch whose table slot "held no code" and re-ran it, on the
   * theory that the table was still being uploaded. The run refuted that in a
   * way that is easy to check: report #1 lands on the same pc in both builds,
   * 384 clocks later than -74's, and 384 = 64 holds x 6 clocks -- one indirect
   * JMP re-executed, no other work. All 64 printed the identical
   * `x=$68 -> $ECC4 holds $00`, and all four reports print the identical
   * `slot0FAF=$340D slot100D=$C4EC`. A table being written fills in over time;
   * this one does not change at all. Holding it again cannot help, because
   * nothing the hold waits for is moving.
   *
   * So "half-written table" was the wrong reading. Slot $100D holds $C4EC --
   * bytes $C4,$EC -- which is a WELL-FORMED pointer. -75 tested whether the
   * byte AT the target was zero, which is true of $ECC4, and read that as an
   * unwritten slot. It was a written slot pointing into empty RAM.
   *
   * What is actually wrong is the index. Entries 0..9 of this table form a
   * dense ascending cluster, $0B18 $0B72 $0BB6 $0CD7 $0CE6 $0D34 $0D70 $0D8F
   * $0D9B $0DA2, i.e. every real target lives in the low half of driver
   * memory. Entry 52 ($0FA5+$68) points at $C4EC, far outside that cluster.
   * The index did not drift -- it jumped from 5 to 52 while the table stood
   * still.
   *
   * Where it comes from is the five instructions before the jump:
   *   $0850 F4 44    MOV A,$44      A=$8B
   *   $0852 FB 54    MOV Y,$54      Y=$11
   *   $0854 DA 00    MOVW $00,YA    dp[$00]=$8B dp[$01]=$11
   *   $0856 8D 00    MOV Y,#$00
   *   $0858 F7 00    MOV A,[$00]+Y  A=ram[$118B]=$34  <- the index
   *   $085D 1C       ASL A          A=$68             <- the byte offset
   * A plausible index is read from $118B; the healthy pass reads $05 from
   * $221D. A static, out-of-range index means the dispatch ran against state
   * that was never initialised for it -- not an upload that was late.
   *
   * Two candidates remain and the ring cannot separate them: either the dp
   * pointer pair ($44/$54) is stale, or $118B itself holds garbage. So sample
   * both AT THE JUMP, where they still hold what the dispatch consumed. The
   * [spc_lost] state line cannot do this job: it prints after the slide, and
   * the slide is what overwrites these addresses ($44 is $8B at the jump and
   * $4F eight NOPs later). Record, and let the report compare. */
  if (rr_spc_lost_is_dispatch(spc->op)) {
    RrSpcDispatch *d =
        &s_rr_spc_lost_dispatches[s_rr_spc_lost_dispatch_n++ %
                                  RR_SPC_LOST_DISPATCH_RING];
    d->op_pc = spc->opPc;
    d->base = (uint16_t)(rr_spc_lost_byte(apu, (uint16_t)(spc->opPc + 1u)) |
                         ((uint16_t)rr_spc_lost_byte(
                              apu, (uint16_t)(spc->opPc + 2u)) << 8));
    d->x = spc->x;
    d->dp44 = rr_spc_lost_byte(apu, 0x0044);
    d->dp54 = rr_spc_lost_byte(apu, 0x0054);
    d->target = (uint16_t)(rr_spc_lost_byte(apu, (uint16_t)(d->base + d->x)) |
                           ((uint16_t)rr_spc_lost_byte(
                                apu, (uint16_t)(d->base + d->x + 1u)) << 8));
    d->tgt_byte = rr_spc_lost_byte(apu, d->target);
  }
  if (s_rr_spc_lost_in_slide || s_rr_spc_lost_nops < 8u) return;
  if (s_rr_spc_lost_reports >= 4u) return;
  ++s_rr_spc_lost_reports;
  s_rr_spc_lost_in_slide = 1;
  {
    unsigned i;
    const unsigned n = s_rr_spc_lost_n < RR_SPC_LOST_RING
        ? s_rr_spc_lost_n : RR_SPC_LOST_RING;
    fprintf(stderr,
            "[spc_lost] #%u nop_run=%u pc=$%04X from=$%04X a=%02X x=%02X "
            "y=%02X sp=%02X clk=%llu romReadable=%d\n",
            s_rr_spc_lost_reports, s_rr_spc_lost_nops, (unsigned)spc->pc,
            (unsigned)spc->opPc, (unsigned)spc->a, (unsigned)spc->x,
            (unsigned)spc->y, (unsigned)spc->sp,
            (unsigned long long)apu->portClock, apu->romReadable ? 1 : 0);
    for (i = 0; i < n; i++) {
      const RrSpcStep *s =
          &s_rr_spc_lost[(s_rr_spc_lost_n - n + i) % RR_SPC_LOST_RING];
      fprintf(stderr, "[spc_lost]   $%04X %02X %02X %02X %02X a=%02X x=%02X "
              "y=%02X sp=%02X\n",
              (unsigned)s->op_pc, (unsigned)s->op,
              (unsigned)rr_spc_lost_byte(apu, (uint16_t)(s->op_pc + 1u)),
              (unsigned)rr_spc_lost_byte(apu, (uint16_t)(s->op_pc + 2u)),
              (unsigned)rr_spc_lost_byte(apu, (uint16_t)(s->op_pc + 3u)),
              (unsigned)s->a, (unsigned)s->x, (unsigned)s->y,
              (unsigned)s->sp);
    }
    /* Retro Roulette (rr-spc-lost-74): what the losing instruction CONSUMED.
     *
     * The ring shows the code that ran, not the bytes it read. For DKC3 that is
     * the whole question: $085F is `JMP [$0FA5+X]`, a lawful indirect jump that
     * reaches $0D34 when X=$0A and erased RAM at $ECC4 when X=$68. Same code,
     * same operands, one different register -- and that register came from
     * `MOV A,[$00]+Y` at $0858, i.e. from a table index in RAM.
     *
     * The report fires on a run of NOPs, so the losing opcode is a NOP by
     * definition and `spc->op` is never the jump. Keying this on `spc->op` was
     * why the first -74 build printed the state line and no jump line at all.
     * The jump that lost the PC is the last indirect one in the ring, so find
     * that and analyse what it read.
     */
    {
      unsigned j;
      unsigned jump_at = RR_SPC_LOST_RING;
      unsigned entry_at = 0;
      unsigned indirect = 0;
      const unsigned ring_n = s_rr_spc_lost_n < RR_SPC_LOST_RING
          ? s_rr_spc_lost_n : RR_SPC_LOST_RING;
      for (j = 0; j < ring_n; j++) {
        const unsigned at = (s_rr_spc_lost_n - ring_n + j) % RR_SPC_LOST_RING;
        if (rr_spc_lost_is_dispatch(s_rr_spc_lost[at].op)) {
          jump_at = at;
          entry_at = j;
          ++indirect;
        }
      }
      if (jump_at == RR_SPC_LOST_RING) {
        fprintf(stderr,
                "[spc_lost] jump: no indirect jump in the last %u instructions"
                " -- the PC was lost some other way\n", ring_n);
      } else {
        const RrSpcStep *js = &s_rr_spc_lost[jump_at];
        const uint16_t base = (uint16_t)(
            rr_spc_lost_byte(apu, (uint16_t)(js->op_pc + 1u)) |
            ((uint16_t)rr_spc_lost_byte(apu, (uint16_t)(js->op_pc + 2u)) << 8));
        const uint16_t slot = (uint16_t)(base + js->x);
        const uint16_t got = (uint16_t)(
            rr_spc_lost_byte(apu, slot) |
            ((uint16_t)rr_spc_lost_byte(apu, (uint16_t)(slot + 1u)) << 8));
        /* The target ADDRESS is not the discriminator: DKC3's bad slot points
         * at $ECC4, which lies inside the address range driver code occupies
         * but holds nothing but $00. What separates a good jump from a fatal
         * one is whether the target actually contains an instruction. */
        fprintf(stderr,
                "[spc_lost] jump: JMP [$%04X+X] at $%04X x=$%02X slot=$%04X"
                " -> $%04X tgt=%02X%02X%02X%s (entry %u of %u, %u indirect)\n",
                (unsigned)base, (unsigned)js->op_pc, (unsigned)js->x,
                (unsigned)slot, (unsigned)got,
                (unsigned)rr_spc_lost_byte(apu, got),
                (unsigned)rr_spc_lost_byte(apu, (uint16_t)(got + 1u)),
                (unsigned)rr_spc_lost_byte(apu, (uint16_t)(got + 2u)),
                rr_spc_lost_byte(apu, got) == 0u
                    ? " (ZEROED - no code here)" : "",
                entry_at, ring_n, indirect);
        {
          unsigned k;
          fprintf(stderr, "[spc_lost] table $%04X:",
                  (unsigned)(base & 0xfff0u));
          for (k = 0; k < 24u; k++) {
            const uint16_t a = (uint16_t)((base & 0xfff0u) + k);
            fprintf(stderr, " %02X", (unsigned)rr_spc_lost_byte(apu, a));
          }
          fprintf(stderr, "\n");
        }
      }
      /* How much of driver memory is populated. A jump table that is half
       * erased means the driver dispatched into itself while its own upload
       * was still running -- a sequencing fault, not a corrupt index. */
      {
        unsigned k, zero = 0, nonzero = 0;
        for (k = 0x0200u; k < 0x1000u; k++) {
          if (rr_spc_lost_byte(apu, (uint16_t)k) == 0u) ++zero; else ++nonzero;
        }
        fprintf(stderr,
                "[spc_lost] ram $0200-$0FFF: %u code bytes, %u zero bytes\n",
                nonzero, zero);
      }
    }
    /* Deliberately labelled "after slide": this sample is taken once the PC is
     * already walking NOPs, and that walk overwrites $44/$54. It cannot
     * describe the dispatch -- $44 reads $8B at the jump and $4F here. Do not
     * read these as the jump's inputs; the dispatch ring below has those. */
    fprintf(stderr, "[spc_lost] state(after slide) dp44=$%02X dp54=$%02X "
            "dp00=$%02X%02X slot0FAF=$%02X%02X slot100D=$%02X%02X\n",
            (unsigned)rr_spc_lost_byte(apu, 0x0044),
            (unsigned)rr_spc_lost_byte(apu, 0x0054),
            (unsigned)rr_spc_lost_byte(apu, 0x0001),
            (unsigned)rr_spc_lost_byte(apu, 0x0000),
            (unsigned)rr_spc_lost_byte(apu, 0x0faf),
            (unsigned)rr_spc_lost_byte(apu, 0x0fb0),
            (unsigned)rr_spc_lost_byte(apu, 0x100d),
            (unsigned)rr_spc_lost_byte(apu, 0x100e));
    /* Retro Roulette (rr-spc-lost-76): the dispatches, as they happened.
     *
     * Two or more entries are two or more passes through the same jump.
     * Comparing them answers what the last three revisions could not: does a
     * good pass differ from a bad one in the INDEX, in the dp pointer that
     * feeds it, or in neither? */
    {
      const unsigned dn = s_rr_spc_lost_dispatch_n < RR_SPC_LOST_DISPATCH_RING
          ? s_rr_spc_lost_dispatch_n : RR_SPC_LOST_DISPATCH_RING;
      unsigned d;
      fprintf(stderr, "[spc_lost] dispatches: %u recorded (showing %u)\n",
              s_rr_spc_lost_dispatch_n, dn);
      for (d = 0; d < dn; d++) {
        const RrSpcDispatch *e =
            &s_rr_spc_lost_dispatches[(s_rr_spc_lost_dispatch_n - dn + d) %
                                      RR_SPC_LOST_DISPATCH_RING];
        const uint16_t ptr = (uint16_t)(((uint16_t)e->dp54 << 8) | e->dp44);
        fprintf(stderr,
                "[spc_lost]   #%u at $%04X x=$%02X(base $%04X entry %u)"
                " dp44=$%02X dp54=$%02X ptr=$%04X slot=$%04X -> $%04X"
                " byte=$%02X%s\n",
                d, (unsigned)e->op_pc, (unsigned)e->x, (unsigned)e->base,
                (unsigned)((e->base + e->x) >> 1), (unsigned)e->dp44,
                (unsigned)e->dp54, (unsigned)ptr,
                (unsigned)(uint16_t)(e->base + e->x), (unsigned)e->target,
                (unsigned)e->tgt_byte,
                e->tgt_byte == 0u ? " (EMPTY TARGET)" : "");
      }
      if (dn >= 2u) {
        const RrSpcDispatch *last =
            &s_rr_spc_lost_dispatches[(s_rr_spc_lost_dispatch_n - 1u) %
                                      RR_SPC_LOST_DISPATCH_RING];
        const RrSpcDispatch *prev =
            &s_rr_spc_lost_dispatches[(s_rr_spc_lost_dispatch_n - 2u) %
                                      RR_SPC_LOST_DISPATCH_RING];
        const uint16_t lptr =
            (uint16_t)(((uint16_t)last->dp54 << 8) | last->dp44);
        const uint16_t pptr =
            (uint16_t)(((uint16_t)prev->dp54 << 8) | prev->dp44);
        fprintf(stderr,
                "[spc_lost] dispatch delta: ptr $%04X -> $%04X (%s),"
                " x $%02X -> $%02X (%s), base %s\n",
                (unsigned)pptr, (unsigned)lptr,
                pptr == lptr ? "same" : "MOVED",
                (unsigned)prev->x, (unsigned)last->x,
                prev->x == last->x ? "same" : "MOVED",
                prev->base == last->base ? "same" : "MOVED");
      }
    }
    fflush(stderr);
  }
}

static void rr_spc_pc_note(uint16_t pc) {
  if (pc == s_rr_spc_pc_last) return;
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """    static unsigned spin_reads, spin_reports, spin_threshold;
""",
        """    static unsigned spin_reads, spin_reports, spin_threshold;
    static unsigned spin_pc_dumps;
""",
    )

    replace_once(
        "runner/src/snes/interp_bridge.c",
        """        fflush(stderr);
        /* The ring is 64 lines per report: opt-in, not verbose default. */
""",
        """        fflush(stderr);
        /* Where the SPC has been. A checkpoint that is not the first one is a
         * guest that has read this same instruction tens of thousands of times:
         * that is the stall worth documenting, and it is documented completely
         * -- the SPC's own loop and the port events that led to it. Four dumps
         * per run keeps a healthy upload's first checkpoint quiet. */
        if (spin_reads >= 4096u && spin_pc_dumps < 12u) {
            void rr_spc_pc_dump(const Apu *apu, const char *tag);
            void rr_port_ring_dump(const char *tag);
            spin_pc_dumps++;
            rr_spc_pc_dump(apu, "apu_spin");
            rr_port_ring_dump("apu_spin");
        }
        /* The ring is 64 lines per report: opt-in, not verbose default. */
""",
    )


    # ── rr-interrupt-slice-12: cap a handler that stalls, not one that works ─
    #
    # Slice 8 ends a suspended handler after eight fields, because a handler
    # that never yields spends the field and the vblank with it. The first run
    # with the SPC program counter dump showed what that does to a handler that
    # is NOT stuck: DKC's sound upload runs inside the NMI handler, handshakes
    # one byte at a time through $2140, and legitimately needs several fields.
    # The cap ended it mid-transfer:
    #
    #   [slice_age] age=8 cap=8 dropped=$8AB51C sp=$01FF entry=$01FF ... nmi_en=1
    #
    # and the field then resumes mainline code at a point inside the upload with
    # the handler's own frame gone. The port ring from the same run shows the
    # handshake working the whole time -- every CPU byte is read by the SPC and
    # echoed back a few dozen SPC cycles later -- so "eight fields" was never the
    # right measure. Progress is.
    #
    # A field in which the SPC touched its ports at all is a field the handler
    # spent doing protocol work: keep counting the record's age, but do not end
    # it. A field with no port traffic at all is the case slice 8 was written
    # for, and eight of those still end the record. A hard cap keeps a handler
    # that dribbles out one byte per field from running for a minute.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  return (unsigned)s_rr_suspend_cap;
}
""",
        """  return (unsigned)s_rr_suspend_cap;
}

/* Retro Roulette: the absolute limit, in fields, for a suspended handler that
 * keeps making APU progress: 600 fields is ten seconds, long enough for a real
 * transfer and short enough that a guest cannot hide in one forever. */
static int s_rr_suspend_hard = -1;

static unsigned rr_suspend_hard_cap(void) {
  if (s_rr_suspend_hard < 0) {
    const char *env = getenv("RR_SUSPEND_HARD_CAP");
    long value = (env && *env) ? strtol(env, NULL, 10) : 600L;
    if (value < 0) value = 0;
    if (value > 100000L) value = 100000L;
    s_rr_suspend_hard = (int)value;
  }
  return (unsigned)s_rr_suspend_hard;
}
""",
    )

    # Retire the build marker for the helper that supplies the counters.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """/* Retro Roulette: the NMITIMEN NMI bit as a record found it.
""",
        """/* Retro Roulette: APU port traffic, counted in apu.c. A field that moved
 * these counters is a field the handler spent on the handshake. */
void rr_port_event_counts(unsigned long long *reads, unsigned long long *writes);

/* Retro Roulette: the same total, as of the previous field. Handlers do not
 * exist before the first one, so it starts clear. */
static unsigned long long s_rr_age_port_events;
static unsigned s_rr_idle_age = 0;

/* Retro Roulette: the NMITIMEN NMI bit as a record found it.
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """    const unsigned cap = rr_suspend_field_cap();
    if (g_cpu.S >= s_interrupt_entry_s) {
""",
        """    const unsigned cap = rr_suspend_field_cap();
    const unsigned hard = rr_suspend_hard_cap();
    unsigned long long port_reads = 0, port_writes = 0;
    rr_port_event_counts(&port_reads, &port_writes);
    const unsigned long long port_events = port_reads + port_writes;
    const int port_progress = s_rr_age_port_events != port_events;
    s_rr_age_port_events = port_events;
    if (port_progress) {
        s_rr_idle_age = 0;
    } else {
        ++s_rr_idle_age;
    }
    if (g_cpu.S >= s_interrupt_entry_s) {
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """    } else if (cap && age >= cap) {
""",
        """    } else if ((cap && s_rr_idle_age >= cap) || (hard && age >= hard)) {
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """                  \"[slice_age] age=%u cap=%u dropped=$%06X sp=$%04X \"
                  \"entry=$%04X frames=%u nmi_en=%d cycles=%llu\\n\",
                  age, cap, (unsigned)dropped_pc, (unsigned)g_cpu.S, entry_sp,
                  s_rr_beat_frames, (int)g_snes->nmiEnabled,
                  (unsigned long long)g_cpu.master_cycles);
""",
        """                  \"[slice_age] age=%u cap=%u hard=%u dropped=$%06X sp=$%04X \"
                  \"entry=$%04X frames=%u nmi_en=%d events=%llu cycles=%llu\\n\",
                  age, cap, hard, (unsigned)dropped_pc, (unsigned)g_cpu.S,
                  entry_sp, s_rr_beat_frames, (int)g_snes->nmiEnabled,
                  port_events, (unsigned long long)g_cpu.master_cycles);
""",
    )

    # A new record starts its own accounting: whatever the ports did before it
    # existed is not progress it made.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    s_interrupt_entry_s = g_cpu.S;
    s_interrupt_mask_at_entry = g_snes->nmiEnabled ? 1 : 0;
""",
        """    s_interrupt_entry_s = g_cpu.S;
    s_interrupt_mask_at_entry = g_snes->nmiEnabled ? 1 : 0;
    { unsigned long long r = 0, w = 0;
      rr_port_event_counts(&r, &w);
      s_rr_age_port_events = r + w;
      s_rr_idle_age = 0; }
""",
    )


APU_HANDSHAKE_HELPER = r"""/* Retro Roulette: the port handshake, in order (RR_VERBOSE / RR_APU_HS).
 *
 * The event ring answers what the two sides last said to each other at the
 * moment the guest stalled. This answers the other question -- what happened
 * from power-on. One line per CHANGE on either side, in order, with the SPC
 * program counter that made it: an IPL upload reads as $AA, $CC, the transfer
 * address, then data and echoes, and the first line that never appears is
 * where it stopped.
 *
 * Consecutive repeats fold into nothing and the whole trace is capped, so a
 * latch polled 32,000 times costs one line. That is what lets it stay on in a
 * verbose run instead of being a one-off experiment.
 *
 * The $AA count is the tell for a title that never gets past its upload: the
 * IPL ROM writes $AA exactly once per boot, so a second one means the SPC was
 * reset again (or re-entered the ROM), and every handshake before it was lost.
 */
static unsigned s_rr_hs_lines, s_rr_hs_boots, s_rr_hs_aa;
static unsigned s_rr_hs_cpu_w[4], s_rr_hs_spc_r[4];
static int s_rr_hs_on = -1;
static uint8_t s_rr_hs_in[4], s_rr_hs_out[4], s_rr_hs_rd[4];
static int s_rr_hs_in_seen[4], s_rr_hs_out_seen[4], s_rr_hs_rd_seen[4];

static int rr_hs_on(void) {
  if (s_rr_hs_on < 0)
    s_rr_hs_on = (getenv("RR_VERBOSE") || getenv("RR_APU_HS")) ? 1 : 0;
  return s_rr_hs_on;
}

static int rr_hs_room(void) {
  if (!rr_hs_on()) return 0;
  if (s_rr_hs_lines >= 600u) return 0;
  s_rr_hs_lines++;
  return 1;
}

/* The IPL ROM is not in apu->ram, so a dump that reads RAM shows zeros for
 * every address the boot ROM answers -- and the boot ROM is exactly what an
 * upload stall executes. Read through the mapping the core itself uses. */
static uint8_t rr_hs_mem(const Apu* apu, uint16_t adr) {
  if (apu->romReadable && adr >= 0xffc0) return bootRom[adr - 0xffc0];
  return apu->ram[adr];
}

"""


def patch_framework_nested_nmi(framework: pathlib.Path) -> None:
    r"""Deliver the vblank NMI while a handler is suspended, as hardware does.

    The driver had exactly one interrupt record: a handler that outlived its
    field was continued from where it stopped, and no field could deliver
    another NMI until it returned. That is not what the console does -- I does
    not mask NMI, only NMITIMEN does -- and TMNT IV depends on the difference.
    Its NMI at $008174 writes $01 to $003C and takes the long path; the long
    path reaches $008324, writes $80 there and spins on it:

        $008331 AD 3C 00  LDA $003C
        $008334 30 FB     BMI $008331

    The release is the NEXT vblank's NMI, which finds the flag busy, takes the
    short service path, clears $003C and RTIs into the older handler. With one
    record the spin can only run to the field cap, which is why the run sat in
    the handler at $008331 with nmi=0 and a frozen picture.

    So a slice-paused handler holds its frame on the guest stack and the next
    field may push one more frame above it. The records nest: an inner run that
    reaches its RTI puts the CPU back into the older handler, and the older
    record becomes the suspension again, continuing at the instruction the RTI
    returned to. Nothing is unwound and no guest state is invented -- the stack
    the handler sees is the one hardware would build.

    Nesting is limited to slice-paused handlers (a WAI-suspended one is waiting
    for the very interrupt the field would deliver, and is woken by the idle
    path), starts one field after the pause so a handler that finishes right
    away is never cut into, and is capped in depth so a pathological guest
    cannot grow the guest stack without bound.

    The heartbeat names the result: hnested is the second deliveries, hnestret
    the ones that returned into the older handler, depth how many outer records
    are held. A log that shows hnested=0 while handler=1 says the field never
    nested; one that shows hnested=60 hnestret=60 with the picture still frozen
    says the game is waiting for something else.
    """
    def replace_once(relative: str, old: str, new_text: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new_text), encoding="utf-8")

    replace_once(
        "runner/src/beam_frame_driver.c",
        """static unsigned s_rr_beat_park;          /* dead WAI parks woken by force    */
""",
        r"""static unsigned s_rr_beat_park;          /* dead WAI parks woken by force    */
/* Retro Roulette: nested interrupt frames. Hardware takes the next vblank's
 * NMI even while a handler is running (I does not mask NMI, NMITIMEN does), so
 * the older handler's frame stays on the guest stack and a second frame is
 * pushed above it. One record per suspended handler keeps the inner run's RTI
 * pointing back into the older one. */
#define RR_IRQ_NEST_MAX 4
typedef struct {
  uint32_t resume_pc;      /* the older handler's continuation             */
  uint16_t entry_s;        /* its S before its own frame was pushed        */
  int      mask_at_entry;  /* its NMITIMEN NMI bit                         */
  int      is_nmi;         /* 1 if the suspended outer handler was NMI     */
  unsigned age;            /* fields it had been continued for             */
} rr_irq_outer;
static rr_irq_outer s_rr_irq_outer[RR_IRQ_NEST_MAX];
static int s_interrupt_is_nmi;        /* 1 if current suspended handler is NMI */
static unsigned s_rr_irq_nested;      /* outer records saved                    */
static bool s_rr_deliver_nested;      /* the run in flight is a nested delivery */
static unsigned s_rr_beat_nested;     /* nested deliveries this window          */
static unsigned s_rr_beat_nest_ret;   /* nested runs that RTI'd into the outer  */
""",
    )

    # One place ends a suspension, so one place clears the nesting with it.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  s_interrupt_age = 0;
  s_interrupt_mask_at_entry = 0;
}
""",
        r"""  s_interrupt_age = 0;
  s_interrupt_mask_at_entry = 0;
  s_interrupt_is_nmi = 0;
  /* Retro Roulette: nothing is left to return into. The frames of any saved
   * outer records are abandoned with the record that held them. */
  s_rr_irq_nested = 0;
  s_rr_deliver_nested = false;
}
""",
    )

    # Track whether the freshly entered handler is an NMI or an IRQ.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """    s_interrupt_entry_s = g_cpu.S;
    s_interrupt_mask_at_entry = g_snes->nmiEnabled ? 1 : 0;
""",
        """    s_interrupt_entry_s = g_cpu.S;
    s_interrupt_mask_at_entry = g_snes->nmiEnabled ? 1 : 0;
    s_interrupt_is_nmi = g_snes->inNmi ? 1 : 0;
""",
    )

    # The nesting helpers, next to the record they save and restore.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """/* Retro Roulette: are the interrupt diagnostics on? This is asked once per
""",
        r"""/* Retro Roulette: save the record of the handler a nested delivery is about
 * to interrupt, so its RTI has somewhere to return to. Called before the run,
 * while the older record is still the current one. */
static int rr_nested_save(void) {
  if (s_rr_irq_nested >= (unsigned)RR_IRQ_NEST_MAX) return 0;
  rr_irq_outer *outer = &s_rr_irq_outer[s_rr_irq_nested++];
  outer->resume_pc = s_interrupt_resume_pc;
  outer->entry_s = s_interrupt_entry_s;
  outer->mask_at_entry = s_interrupt_mask_at_entry;
  outer->is_nmi = s_interrupt_is_nmi;
  outer->age = s_interrupt_age;
  return 1;
}

/* Retro Roulette: the nested delivery is over and its frame is gone, so the
 * older handler is the suspension again -- at the pc IT was suspended at.
 *
 * This used to take the continuation from interp_bridge_lle_resume_pc(), on the
 * reading that the inner RTI leaves the CPU on the older handler's next
 * instruction. That accessor is the MAINLINE continuation, not the interrupt's
 * return address, so the record came back pointing at mainline code. The next
 * field then ran the mainline as if it were the handler, reported `completed`
 * when that code hit its own RTS/RTL, and unwound an interrupt frame nobody had
 * pushed: sp fell 6 bytes, the pc came back as $E39FE4, and TMNT IV executed
 * unmapped addresses ($6B0097, $540001) and BRK-stormed through $00:0097 before
 * limping into its idle loop with NMITIMEN still clear. The saved resume pc is
 * the only correct answer -- the nested frame is pushed AT it (see
 * run_interrupt), so the inner RTI provably returns there. */
static int rr_nested_restore(void) {
  if (!s_rr_irq_nested) return 0;
  const rr_irq_outer outer = s_rr_irq_outer[--s_rr_irq_nested];
  s_interrupt_suspended = true;
  s_interrupt_resume_pc = outer.resume_pc;
  s_interrupt_entry_s = outer.entry_s;
  s_interrupt_mask_at_entry = outer.mask_at_entry;
  s_interrupt_is_nmi = outer.is_nmi;
  s_interrupt_age = outer.age;
  s_interrupt_slice_pause = true;
  s_interrupt_wake_armed = false;
  s_interrupt_last_pc = s_interrupt_resume_pc;
  s_interrupt_stalled_fields = 0;
  s_rr_beat_nest_ret++;
  return 1;
}

/* Retro Roulette: are the interrupt diagnostics on? This is asked once per
""",
    )

    # A nested run delivers a fresh vector instead of continuing the record.
    replace_once(
        "runner/src/beam_frame_driver.c",
        "  const bool resuming = s_interrupt_suspended;\n",
        r"""  /* A nested delivery is not a continuation: it enters the vector afresh on
   * top of the suspended handler's frame. */
  const bool resuming = s_interrupt_suspended && !s_rr_deliver_nested;
""",
    )

    # Its return address is the older handler, not the mainline.
    replace_once(
        "runner/src/beam_frame_driver.c",
        "    cpu_push_interrupt_frame_at(&g_cpu, s_resume_pc);\n",
        r"""    /* Nested: the frame returns into the handler that is already running.
     * Otherwise it returns to the mainline. */
    cpu_push_interrupt_frame_at(&g_cpu,
                                s_rr_deliver_nested ? s_interrupt_resume_pc
                                                    : s_resume_pc);
""",
    )

    # A nested run that ends returns control to the older handler, whatever
    # ended it: an RTI, a WAI inside the inner handler, or an outcome the
    # driver has no branch for. The branches below then only ever see the
    # outermost record, which is what they were written for.
    replace_once(
        "runner/src/beam_frame_driver.c",
        "  if (took_wai && frame_gone) {\n",
        r"""  /* Retro Roulette: an inner delivery that is over returns into the older
   * handler. Its frame says so: an RTI already popped it, while a WAI or an
   * unknown outcome left it behind and it is popped here, because the older
   * frame is the one that must survive. */
  if (s_rr_deliver_nested && s_rr_irq_nested &&
      (completed || took_wai || !stop_pc)) {
    if (!completed && g_cpu.S < entry_s) {
      g_cpu.S = entry_s;
      g_cpu._flag_I = 1;
      g_cpu._flag_D = 0;
    }
    if (rr_nested_restore()) {
      if (trace)
        fprintf(stderr,
                "[interrupt_nest] return resume=$%06X sp=$%04X depth=%u "
                "ran=%llu cycles=%llu\n",
                (unsigned)s_interrupt_resume_pc, (unsigned)g_cpu.S,
                s_rr_irq_nested, (unsigned long long)ran,
                (unsigned long long)g_cpu.master_cycles);
      return;
    }
  }
  if (took_wai && frame_gone) {
""",
    )

    # The field start: a slice-paused handler is interrupted by this field's
    # NMI, exactly as the latch does on hardware.
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  } else if (s_interrupt_suspended) {
    g_snes->inNmi = true;
    s_wai_halted = false;
    s_rr_beat_nmi_skipped++;
    run_interrupt(0, frame_end);
    g_snes->inNmi = false;
""",
        r"""  } else if (s_interrupt_suspended) {
    const int suspended_nmi = s_interrupt_is_nmi;
    g_snes->inNmi = (suspended_nmi != 0);
    s_wai_halted = false;
    /* Retro Roulette: hardware latches this field's NMI and takes it even
     * though a handler is still running, pushing a second frame above the
     * suspended one. TMNT IV's NMI waits at $008324 for exactly that delivery:
     * the short path clears $003C and RTIs into the older handler, which then
     * continues. Only a slice pause nests -- a WAI-suspended handler is waiting
     * for this very interrupt and is woken by the idle path. A suspended NMI
     * nests from the second field so a handler that finishes at once is never
     * cut into, while a suspended IRQ crossing VBlank (like Yoshi's Island's
     * V=216 DMA) lets VBlank NMI fire as soon as NMITIMEN enables it.
     *
     * When the guest has cleared NMITIMEN ($4200), respect the mask while the
     * handler is still making progress (e.g. DKC's multi-field $8A:B517 SPC
     * upload right after the Nintendo logo, which leaves NMI off and would
     * otherwise re-enter $80:A97A and reset S=$01FF via $80A9). Only fall back
     * to s_interrupt_mask_at_entry when the suspended NMI is actually stalled
     * at the same PC with no APU port progress (TMNT IV's $008331 wait). */
    if (s_interrupt_slice_pause &&
        (suspended_nmi
             ? ((g_snes->nmiEnabled ||
                 (s_interrupt_mask_at_entry &&
                  s_rr_idle_age >= 16u &&
                  s_interrupt_stalled_fields >= 16u)) &&
                s_interrupt_age >= 1u)
             : g_snes->nmiEnabled) &&
        rr_nested_save()) {
      g_snes->inNmi = true;
      s_rr_beat_nested++;
      if (!suspended_nmi) {
        s_rr_beat_nmi++;
        s_rr_seen_nmi = true;
      }
      s_rr_deliver_nested = true;
      run_interrupt(nmi_vector(), frame_end);
      s_rr_deliver_nested = false;
      /* The inner delivery returned into the older handler, which then owns
       * the rest of this field -- on hardware it keeps running until the next
       * vblank. Without this the older handler would never advance again: the
       * next field would nest into it a second time. */
      if (s_interrupt_suspended) {
        g_snes->inNmi = (s_interrupt_is_nmi != 0);
        if (s_interrupt_is_nmi) s_rr_beat_nmi_skipped++;
        run_interrupt(0, frame_end);
      }
    } else {
      if (suspended_nmi) s_rr_beat_nmi_skipped++;
      run_interrupt(0, frame_end);
    }
    g_snes->inNmi = false;
""",
    )

    # The heartbeat names the nesting, so a log says whether the second
    # delivery happened and whether it returned into the older handler.
    replace_once(
        "runner/src/beam_frame_driver.c",
        '"hage=%u hmask=%u hpark=%u\\n",',
        '"hage=%u hmask=%u hpark=%u hnested=%u hnestret=%u depth=%u\\n",',
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """          s_rr_beat_idle, s_rr_beat_age, s_rr_beat_mask, s_rr_beat_park);
""",
        """          s_rr_beat_idle, s_rr_beat_age, s_rr_beat_mask, s_rr_beat_park,
          s_rr_beat_nested, s_rr_beat_nest_ret, s_rr_irq_nested);
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  s_rr_beat_park = 0;
}
""",
        """  s_rr_beat_park = 0;
  s_rr_beat_nested = 0;
  s_rr_beat_nest_ret = 0;
}
""",
    )

    replace_once(
        "runner/src/beam_frame_driver.c",
        """  s_interrupt_last_pc = 0;
  s_interrupt_stalled_fields = 0;
  s_interrupt_age = 0;
}
""",
        """  s_interrupt_last_pc = 0;
  s_interrupt_stalled_fields = 0;
  s_interrupt_age = 0;
  s_interrupt_is_nmi = 0;
  s_rr_irq_nested = 0;
  s_rr_deliver_nested = false;
}
""",
    )


def patch_framework_apu_handshake(framework: pathlib.Path) -> None:
    """Record the CPU/SPC port handshake in order, and read the IPL ROM in dumps.

    Every handshake diagnosis so far argued from one side of the latch: the
    guest polled, the latch held the wrong byte, the SPC wrote nothing. This
    puts both directions in one ordered stream with the reset count, and makes
    the existing SPC programme-counter dump read the boot ROM instead of the
    zeroed work RAM underneath it.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/apu.c",
        r"static int s_read_bias, s_write_bias;" "\n",
        APU_HANDSHAKE_HELPER + r"static int s_read_bias, s_write_bias;" "\n",
    )
    # Every boot restarts the IPL handshake; the count is the whole diagnosis
    # for a guest that keeps seeing $AA.
    replace_once(
        "runner/src/snes/apu.c",
        r"""  memset(apu->inPorts, 0, sizeof(apu->inPorts));
  memset(apu->outPorts, 0, sizeof(apu->outPorts));
""",
        r"""  memset(apu->inPorts, 0, sizeof(apu->inPorts));
  memset(apu->outPorts, 0, sizeof(apu->outPorts));
  s_rr_hs_boots++;
  memset(s_rr_hs_in_seen, 0, sizeof(s_rr_hs_in_seen));
  memset(s_rr_hs_out_seen, 0, sizeof(s_rr_hs_out_seen));
  memset(s_rr_hs_rd_seen, 0, sizeof(s_rr_hs_rd_seen));
  if (rr_hs_room()) fprintf(stderr, "[apu_hs] boot #%u\n", s_rr_hs_boots);
""",
    )
    # CPU -> SPC, where the write becomes visible to the SPC.
    replace_once(
        "runner/src/snes/apu.c",
        r"""  rr_port_event(apu, 'c', port, val);
""",
        r"""  rr_port_event(apu, 'c', port, val);
  s_rr_hs_cpu_w[port]++;
  if (!s_rr_hs_in_seen[port] || s_rr_hs_in[port] != val) {
    s_rr_hs_in_seen[port] = 1;
    s_rr_hs_in[port] = val;
    if (port >= 2u ? (s_rr_hs_lines < 1200u) : rr_hs_room())
      fprintf(stderr, "[apu_hs] cpu>spc p%u=$%02X y=%02X clk=%llu q=%u\n",
              (unsigned)port, (unsigned)val,
              apu->spc ? (unsigned)apu->spc->y : 0u,
              (unsigned long long)apu->portClock,
              (unsigned)apu_portQueueDepth(apu));
  }
""",
    )
    # SPC -> CPU.
    replace_once(
        "runner/src/snes/apu.c",
        r"""      rr_port_event(apu, 'w', (unsigned)(adr - 0xf4u), val);
""",
        r"""      rr_port_event(apu, 'w', (unsigned)(adr - 0xf4u), val);
      {
        unsigned p = (unsigned)(adr - 0xf4u);
        if (!s_rr_hs_out_seen[p] || s_rr_hs_out[p] != val) {
          s_rr_hs_out_seen[p] = 1;
          s_rr_hs_out[p] = val;
          if (rr_hs_room())
            fprintf(stderr, "[apu_hs] spc>cpu p%u=$%02X pc=$%04X clk=%llu\n",
                    p, (unsigned)val, (unsigned)apu->spc->pc,
                    (unsigned long long)(apu->portClock + apu->spc->accessCycle));
        }
        if (p == 0 && val == 0xaa && ++s_rr_hs_aa > 1u) {
          /* $AA on port 0 has two sources and the message used to name the
           * wrong one. Only a write from $FFC0..$FFFF is the IPL ROM running
           * from its entry again; an SPC driver is free to echo $AA from its
           * own upload loop, and DKC3 does exactly that from $0538. Saying
           * "the IPL ROM ran again" for that case sent one investigation
           * looking for a reset that never happened, so name the source by
           * the program counter that produced it. */
          const int ipl = apu->spc->pc >= 0xffc0u;
          if (s_rr_hs_aa <= 4u) rr_spc_pc_dump(apu, "aa_again");
          fprintf(stderr,
                  ipl
                      ? "[apu_hs] spc wrote $AA again (#%u) from pc=$%04X: the "
                        "IPL ROM ran from its entry again, so the SPC was reset "
                        "or re-entered\n"
                      : "[apu_hs] spc wrote $AA again (#%u) from pc=$%04X: the "
                        "driver's own upload loop echoed it, not the IPL ROM\n",
                  s_rr_hs_aa, (unsigned)apu->spc->pc);
        }
      }
""",
    )
    # SPC reading the CPU's latch: the other half of every handshake.
    replace_once(
        "runner/src/snes/apu.c",
        r"""      rr_port_event(apu, 'r', (unsigned)(adr - 0xf4u), v);
""",
        r"""      rr_port_event(apu, 'r', (unsigned)(adr - 0xf4u), v);
      s_rr_hs_spc_r[adr - 0xf4u]++;
      {
        unsigned p = (unsigned)(adr - 0xf4u);
        if (!s_rr_hs_rd_seen[p] || s_rr_hs_rd[p] != v) {
          s_rr_hs_rd_seen[p] = 1;
          s_rr_hs_rd[p] = v;
          if (rr_hs_room())
            /* y= is the index the boot ROM will accept next, base= the pointer
             * it is writing through. A guest counter that y has already passed
             * is a transfer that lost a byte, and waiting never recovers it. */
            fprintf(stderr,
                    "[apu_hs] spc< p%u=$%02X pc=$%04X y=%02X base=%02X%02X clk=%llu\n",
                    p, (unsigned)v, (unsigned)apu->spc->pc,
                    (unsigned)apu->spc->y, (unsigned)apu->ram[1],
                    (unsigned)apu->ram[0],
                    (unsigned long long)(apu->portClock + apu->spc->accessCycle));
        }
      }
""",
    )
    # The pc dump printed zeros for every IPL address it visited: it read work
    # RAM, and $FFC0-$FFFF is the boot ROM. Print the real bytes plus both
    # latches, which is what the loop compares.
    replace_once(
        "runner/src/snes/apu.c",
        r"""    const uint8_t *ram = apu->ram;
    fprintf(stderr, "[spc_pc] %s %u pc=$%04X op=$%02X %02X %02X %02X a=%02X x=%02X y=%02X sp=$%02X\n",
            tag, i, pc, ram[pc], ram[(pc + 1) & 0xffff], ram[(pc + 2) & 0xffff],
            ram[(pc + 3) & 0xffff], apu->spc->a, apu->spc->x, apu->spc->y,
            apu->spc->sp);
""",
        r"""    fprintf(stderr,
            "[spc_pc] %s %u pc=$%04X op=$%02X %02X %02X %02X a=%02X x=%02X y=%02X sp=$%02X in=$%02X%02X out=$%02X%02X base=$%02X%02X\n",
            tag, i, pc, rr_hs_mem(apu, pc), rr_hs_mem(apu, (uint16_t)(pc + 1)),
            rr_hs_mem(apu, (uint16_t)(pc + 2)), rr_hs_mem(apu, (uint16_t)(pc + 3)),
            apu->spc->a, apu->spc->x, apu->spc->y, apu->spc->sp,
            apu->inPorts[0], apu->inPorts[1], apu->outPorts[0],
            apu->outPorts[1], apu->ram[1], apu->ram[0]);
""",
    )
    replace_once(
        "runner/src/snes/spc.c",
        r"""    case 0x1f: { // jmp iax
      uint16_t pointer = spc_readOpcodeWord(spc);
      spc->pc = spc_readWord(spc, (pointer + spc->x) & 0xffff, (pointer + spc->x + 1) & 0xffff);
      break;
    }
""",
        r"""    case 0x1f: { // jmp iax
      uint16_t pointer = spc_readOpcodeWord(spc);
      uint16_t rr_target = spc_readWord(spc, (pointer + spc->x) & 0xffff,
                                        (pointer + spc->x + 1) & 0xffff);
      {
        static int rr_jmp_on = -1;
        static unsigned rr_jmp_n;
        if (rr_jmp_on < 0)
          rr_jmp_on = (getenv("RR_VERBOSE") || getenv("RR_APU_HS")) ? 1 : 0;
        if (rr_jmp_on && rr_jmp_n < 16u) {
          rr_jmp_n++;
          fprintf(stderr,
                  "[spc_jmp] from=$%04X ptr=$%04X x=$%02X target=$%04X dp00=$%02X%02X\n",
                  (unsigned)spc->opPc, (unsigned)pointer, (unsigned)spc->x,
                  (unsigned)rr_target, apu_cpuRead(spc->apu, 0x0001),
                  apu_cpuRead(spc->apu, 0x0000));
        }
      }
      spc->pc = rr_target;
      break;
    }
""",
    )

    # ── rr-apu-hist-15: where the SPC spends its time ───────────────────────
    #
    # Every handshake argument so far has been about single sightings: the SPC
    # was here, then there. A histogram answers what those cannot -- whether the
    # driver is running at all, and which loop is running it. A driver stuck in
    # its receive loop, one waiting on a DSP register and a boot ROM spinning on
    # a latch look identical in one pc sample and completely different as a
    # distribution. Consumed on print, so each dump is the interval since the
    # last one, not the whole run.
    replace_once(
        "runner/src/snes/apu.c",
        r"""static uint16_t s_rr_spc_pc_ring[16];""",
        r"""static uint16_t s_rr_spc_pc_ring[16];
/* Retro Roulette: opcodes executed per SPC pc (rr-apu-hist-15). */
static unsigned long long s_rr_spc_hits[0x10000];

void rr_spc_hist_dump(void) {
  unsigned k, i;
  fprintf(stderr, "[spc_hist]");
  for (k = 0; k < 8u; k++) {
    unsigned best = 0;
    unsigned long long bestn = 0;
    for (i = 0; i < 0x10000u; i++) {
      if (s_rr_spc_hits[i] > bestn) { bestn = s_rr_spc_hits[i]; best = i; }
    }
    if (!bestn) break;
    fprintf(stderr, " $%04X=%llu", best, bestn);
    s_rr_spc_hits[best] = 0;
  }
  fprintf(stderr, "\n");
  fflush(stderr);
}""",
    )
    replace_once(
        "runner/src/snes/apu.c",
        r"""static void rr_spc_pc_note(uint16_t pc) {""",
        r"""static void rr_spc_pc_note(uint16_t pc) {
  s_rr_spc_hits[pc]++;""",
    )
    replace_once(
        "runner/src/snes/interp_bridge.c",
        r"""            rr_port_ring_dump("apu_spin");""",
        r"""            rr_port_ring_dump("apu_spin");
            { void rr_spc_hist_dump(void); rr_spc_hist_dump(); }""",
    )
    replace_once(
        "runner/src/snes/apu.c",
        r"""  fflush(stderr);
}

void apu_cycle(Apu* apu) {
""",
        r"""  fprintf(stderr,
          "[apu_hs] totals: boots=%u lines=%u spc_aa=%u cpu_w=%u,%u,%u,%u spc_r=%u,%u,%u,%u\n",
          s_rr_hs_boots, s_rr_hs_lines, s_rr_hs_aa,
          s_rr_hs_cpu_w[0], s_rr_hs_cpu_w[1], s_rr_hs_cpu_w[2], s_rr_hs_cpu_w[3],
          s_rr_hs_spc_r[0], s_rr_hs_spc_r[1], s_rr_hs_spc_r[2], s_rr_hs_spc_r[3]);
  fflush(stderr);
}

void apu_cycle(Apu* apu) {
""",
    )


def patch_framework_apu_write_lockstep(framework: pathlib.Path) -> None:
    """Let a CPU port write land only once the SPC has run to that guest cycle.

    Reads already do this (rtl_sync_apu_for_access_locked on every $2140-$217f
    read); writes did not: on the frame timeline they were queued for later and
    on the maser-clock timeline they were enqueued at a target cycle. Either way
    the SPC can be a field behind the CPU while the CPU streams a sound driver
    through the port latch -- and the latch holds one byte. The CPU writes byte
    100, the SPC eventually consumes it; meanwhile the CPU has written 101..300
    into the same latch, so the boot ROM's transfer loop sees an index it never
    echoed, the two sides step out of phase, and the upload never completes.

    That is exactly TMNT's signature: [apu_hs] counts 517 CPU writes against 518
    SPC reads -- nothing is lost -- yet the guest polls $2140 for a driver reply
    that can never come, with both sides waiting on $2143. Syncing first makes
    the write land at the point the CPU made it, which is the only model in
    which a per-byte handshake can work.
    """
    path = framework / "runner/src/common_rtl.c"
    source = path.read_text(encoding="utf-8")
    old = (
        "  if (!g_apu_frame_time_valid) {\n"
        "    /* Reset/IPL handshakes actively advance the SPC through their poll loops;\n"
        "     * there is no host frame timeline yet, so current-cycle visibility is the\n"
        "     * faithful model. */\n"
        "    apu_writePortNow(g_snes->apu, port, val);\n"
        "  } else {\n"
        "    uint64_t guest_cycle = rtl_apu_guest_cycle();\n"
        "    while (!apu_schedulePortWrite(g_snes->apu, port, val, guest_cycle))\n"
        "      apu_cycle(g_snes->apu);\n"
        "  }"
    )
    new = (
        "  if (!g_apu_frame_time_valid) {\n"
        "    /* Reset/IPL handshakes actively advance the SPC through their poll loops;\n"
        "     * there is no host frame timeline yet, so current-cycle visibility is the\n"
        "     * faithful model. */\n"
        "    rtl_accumulate_apu_catchup();\n"
        "    snes_catchupApu(g_snes);\n"
        "    apu_writePortNow(g_snes->apu, port, val);\n"
        "  } else {\n"
        "    /* Retro Roulette: queue the write at the guest cycle that made it, and\n"
        "     * run the sound CPU to that cycle right here.\n"
        "     *\n"
        "     * apu_schedulePortWrite is also what establishes the guest-cycle to\n"
        "     * SPC-cycle anchor that apu_runToGuestCycle (and therefore every read\n"
        "     * sync) depends on. Without that call each sync returned immediately and\n"
        "     * the SPC advanced only on the coarse per-frame catch-up; the meter at\n"
        "     * the end of this branch measured the result. Scheduling keeps the\n"
        "     * anchor, running to the target makes the latch visible at the cycle\n"
        "     * that wrote it rather than at the next access. */\n"
        "    uint64_t guest_cycle = rtl_apu_guest_cycle();\n"
        "    while (!apu_schedulePortWrite(g_snes->apu, port, val, guest_cycle))\n"
        "      apu_cycle(g_snes->apu);\n"
        "    if (!apu_runToGuestCycle(g_snes->apu, guest_cycle, 1u << 20))\n"
        "      fprintf(stderr, \"[apu] CPU-port write sync timed out\\n\");\n"
        "  }\n"
        "  { /* Retro Roulette: how far the sound CPU still is from guest time when\n"
        "     * a write lands. A positive figure that keeps growing is a sound CPU\n"
        "     * that cannot keep up with the CPU's handshake, whatever else the log\n"
        "     * says. */\n"
        "    static int on = -1;\n"
        "    static unsigned n;\n"
        "    static long long worst;\n"
        "    if (on < 0) on = getenv(\"RR_VERBOSE\") != NULL;\n"
        "    if (on) {\n"
        "      long long lag = (long long)rtl_apu_guest_cycle() - (long long)g_snes->apu->portClock;\n"
        "      if (lag > worst) worst = lag;\n"
        "      if ((++n & 8191u) == 0u)\n"
        "        fprintf(stderr, \"[apu_lag] writes=%u lag_now=%lld lag_worst=%lld\\n\",\n"
        "                n, lag, worst);\n"
        "    } }"
    )
    count = source.count(old)
    if count != 1:
        raise RuntimeError(
            f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
        )
    path.write_text(source.replace(old, new), encoding="utf-8")


def patch_framework_apu_f1_drain(framework: pathlib.Path) -> None:
    """Drain queued CPU->APU port writes up to $F1's write cycle before clearing inPorts.

    apu_cpuRead ($F4-$F7) already drains portQueue up to portClock + accessCycle +
    bias so an SPC instruction sees CPU writes that landed earlier in the same
    opcode. apu_cpuWrite ($F1 with bits $10/$20) cleared inPorts at opcode start
    (portClock) instead of its write cycle (portClock + accessCycle), leaving
    a queued CPU write from cycles 0..accessCycle-1 in portQueue to overwrite
    inPorts after $F1 cleared it -- causing games like Super Bomberman 4 to
    re-read a stale handshake byte in their poll loop and hang on boot.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/apu.c",
        """    case 0xf1: {
      apu_timersTo(apu, apu->spc->accessCycle);""",
        """    case 0xf1: {
      if (apu_accessCycles() && apu->spc->accessCycle && !apu->spc->dry && (val & 0x30)) {
        int64_t at = (int64_t)apu->portClock + apu->spc->accessCycle + s_write_bias;
        if (at > (int64_t)apu->portClock) apu_drainPortQueueTo(apu, (uint64_t)at);
      }
      apu_timersTo(apu, apu->spc->accessCycle);""",
    )
    replace_once(
        "runner/src/snes/spc.c",
        """  if (spc->dry) {
    if (adr >= 0xf4 && adr <= 0xf7 && spc->dryPortWrites < 4)
      spc->dryPortWrite[spc->dryPortWrites++] = (int8_t)spc->dryWrites;""",
        """  if (spc->dry) {
    if (((adr >= 0xf4 && adr <= 0xf7) || (adr == 0xf1 && (val & 0x30))) &&
        spc->dryPortWrites < 4)
      spc->dryPortWrite[spc->dryPortWrites++] = (int8_t)spc->dryWrites;""",
    )


def patch_framework_off_rails(framework: pathlib.Path) -> None:
    """Name the instruction that takes the guest out of mapped memory.

    A guest that jumps into an unmapped bank reads open bus, which is $00, which
    is BRK: the existing [brk] line reports that consequence and nothing about
    the cause. TMNT IV reaches $84:5406 that way twenty seconds into a run and
    the picture it leaves on screen looks exactly like a hang, so the report has
    to say which instruction jumped there. The check runs per interpreted
    instruction, costs one comparison, and reports the landing site plus the
    instruction that made the jump.
    """

    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/interp816.c",
        "  g_interp816_cur_pc = _pcb;\n",
        r"""  g_interp816_cur_pc = _pcb;
  /* Retro Roulette: report the first instructions executed where no memory is
   * mapped, with the instruction that jumped there. Open bus reads $00, so the
   * next thing the guest does is BRK and [brk] can only report the symptom. */
  { static int s_rr_off = -2;
    static unsigned s_rr_off_n;
    static uint32_t s_rr_from;
    if (s_rr_off == -2)
      s_rr_off = (getenv("RR_VERBOSE") || getenv("RR_OFF_RAILS")) ? 1 : 0;
    if (s_rr_off && s_rr_off_n < 16u) {
      const unsigned rr_b = (unsigned)((_pcb >> 16) & 0xFFu);
      const unsigned rr_a = (unsigned)(_pcb & 0xFFFFu);
      int rr_mapped = 0;
      if (rr_b == 0x7E || rr_b == 0x7F)
        rr_mapped = 1;                                  /* work RAM            */
      else if (rr_a < 0x2000)
        rr_mapped = rr_b < 0x40 || (rr_b >= 0x80 && rr_b < 0xC0);
      else if (rr_a >= 0x8000)
        rr_mapped = 1;                                  /* cartridge           */
      else if (rr_a >= 0x2100 && rr_a < 0x2200)
        rr_mapped = 1;                                  /* B-bus               */
      else if (rr_a >= 0x4200 && rr_a < 0x4400)
        rr_mapped = 1;                                  /* CPU registers, DMA  */
      if (!rr_mapped) {
        s_rr_off_n++;
        fprintf(stderr,
                "[off_rails] executing at $%06X (byte $%02X, sp=$%04X) after "
                "$%06X\n",
                (unsigned)_pcb, (unsigned)opcode, (unsigned)cpu->sp,
                (unsigned)s_rr_from);
      }
    }
    s_rr_from = _pcb; }
"""
    )


def patch_framework_windows_stack(framework: pathlib.Path) -> None:
    """Give MSVC desktop executables an 8 MiB thread stack like Linux.

    Windows defaults to a 1 MiB stack while _interp_run_core allocates ~10 KiB
    per nested call and RecompStackPush recurses through AOT <-> interpreter
    bridges (especially in HiROM titles like Donkey Kong Country with sparse CFG
    hints). Without an explicit /STACK reserve, deep post-logo dispatches hit
    0xC00000FD (STATUS_STACK_OVERFLOW).
    """
    path = framework / "runner" / "runner.cmake"
    source = path.read_text(encoding="utf-8")
    old = """    if(NOT MSVC)
        target_link_libraries(${target} PRIVATE m)
    endif()
    snesrecomp_guard_header_shadowing(${target})"""
    new = """    if(MSVC)
        target_link_options(${target} PRIVATE "/STACK:8388608")
    else()
        target_link_libraries(${target} PRIVATE m)
    endif()
    snesrecomp_guard_header_shadowing(${target})"""
    if source.count(old) != 1:
        raise RuntimeError(
            f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one MSVC link site in {path}, found {source.count(old)}"
        )
    path.write_text(source.replace(old, new, 1), encoding="utf-8")


def patch_framework_exit_ram_dump(framework: pathlib.Path) -> None:
    """Dump 128 KiB SNES WRAM ($7E/$7F) to RR_MEM_DUMP_DIR/last-game-ram.txt on close."""
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    exit_dump_fn = r"""/* Retro Roulette: dump SNES WRAM ($7E:0000-$7F:FFFF) on exit so the last
 * closed game's RAM is always preserved in RR_MEM_DUMP_DIR/last-game-ram.txt. */
void rr_snes_dump_ram_on_exit(void) {
  const char *dir = getenv("RR_MEM_DUMP_DIR");
  char path[4096];
  FILE *f;
  unsigned at;
  if (!dir || !dir[0] || !g_snes || !g_snes->ram) return;
  snprintf(path, sizeof path, "%s/last-game-ram.txt", dir);
  f = fopen(path, "w");
  if (!f) return;
  fprintf(f,
          "console: SNES\n"
          "cpu: A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X PB=%02X P=%02X "
          "m=%d x=%d\n"
          "wram: 131072 bytes ($7E:0000 first, then $7F:0000)\n",
          g_cpu.A, g_cpu.X, g_cpu.Y, g_cpu.S, g_cpu.D, g_cpu.DB, g_cpu.PB,
          g_cpu.P, g_cpu.m_flag & 1, g_cpu.x_flag & 1);
  {
    unsigned skipped = 0;
    for (at = 0; at < 0x20000u; at += 32u) {
      unsigned i, zero = 1;
      if (at >= 0x10000u) {
        for (i = 0; i < 32u; i++) {
          if (g_snes->ram[at + i] != 0u) { zero = 0; break; }
        }
        if (zero) { skipped++; continue; }
      }
      if (skipped) {
        fprintf(f, "   (%u zero row(s) skipped)\n", skipped);
        skipped = 0;
      }
      if ((at & 0xFFFFu) == 0u)
        fprintf(f, "\n$%s:0000:", at < 0x10000u ? "7E" : "7F");
      else
        fprintf(f, "   $%04X:", at & 0xFFFFu);
      for (i = 0; i < 32u; i++) fprintf(f, " %02X", g_snes->ram[at + i]);
      fprintf(f, "\n");
    }
    if (skipped) fprintf(f, "   (%u zero row(s) skipped to the end)\n", skipped);
  }
  fclose(f);
}

"""
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        exit_dump_fn + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """uint32 rr_boot_press(void);""",
        """uint32 rr_boot_press(void);
void rr_snes_dump_ram_on_exit(void);""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """  if (game->on_shutdown) game->on_shutdown();""",
        """  rr_snes_dump_ram_on_exit();
  if (game->on_shutdown) game->on_shutdown();""",
    )


def patch_framework_rewind_and_savestates(framework: pathlib.Path) -> None:
    """Fix SNES rewind re-open loop / button latching and gate savestates behind 1337."""
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    # 1. Seed RunRewindLoop's edge detector from currently held pad buttons so a
    # held A/B press at the moment rewind opens does not exit on pump 0.
    # Also support live rewind enable/disable & remote trigger polling via
    # RR_REWIND_CONTROL_FILE (matching RR_AUDIO_CONTROL_FILE / RR_INVINCIBILITY_CONTROL_FILE).
    replace_once(
        "runner/src/snes_rewind.h",
        """void snes_rewind_commit(void);""",
        """void snes_rewind_commit(void);
int snes_rewind_back_seconds(int seconds);""",
    )
    replace_once(
        "runner/src/snes_rewind.c",
        """    if (s_host_enabled == 0) { s_enabled = 0; return; }
    off = getenv("SNESRECOMP_REWIND");
    if (off && off[0] == '0') { s_enabled = 0; return; }

    s_depth = env_int("SNESRECOMP_REWIND_DEPTH", def_depth,
                      RW_DEPTH_MIN, RW_DEPTH_MAX);
    s_interval = env_int("SNESRECOMP_REWIND_INTERVAL", def_interval,
                         RW_INTERVAL_MIN, RW_INTERVAL_MAX);""",
        """    if (s_host_enabled == 0) { s_enabled = 0; return; }
    if (s_host_enabled < 0) {
        off = getenv("SNESRECOMP_REWIND");
        if (off && off[0] == '0') { s_enabled = 0; return; }
    }

    s_depth = (s_host_enabled > 0 && s_host_depth > 0)
        ? def_depth
        : env_int("SNESRECOMP_REWIND_DEPTH", def_depth, RW_DEPTH_MIN, RW_DEPTH_MAX);
    s_interval = (s_host_enabled > 0 && s_host_interval > 0)
        ? def_interval
        : env_int("SNESRECOMP_REWIND_INTERVAL", def_interval, RW_INTERVAL_MIN, RW_INTERVAL_MAX);
    if (s_depth < RW_DEPTH_MIN) s_depth = RW_DEPTH_MIN;
    if (s_depth > RW_DEPTH_MAX) s_depth = RW_DEPTH_MAX;
    if (s_interval < RW_INTERVAL_MIN) s_interval = RW_INTERVAL_MIN;
    if (s_interval > RW_INTERVAL_MAX) s_interval = RW_INTERVAL_MAX;""",
    )
    replace_once(
        "runner/src/snes_rewind.c",
        """void snes_rewind_close(void) { s_open = 0; s_sel = 0; }""",
        """int snes_rewind_back_seconds(int seconds) {
    int target_sel;
    int interval = s_interval > 0 ? s_interval : RW_INTERVAL_DEFAULT;
    if (seconds < 1 || !snes_rewind_open()) return 0;
    target_sel = (seconds * 60 + (interval / 2)) / interval;
    if (target_sel < 1) target_sel = 1;
    if (target_sel >= s_count) target_sel = s_count - 1;
    s_sel = target_sel;
    snes_rewind_commit();
    return 1;
}

void snes_rewind_close(void) { s_open = 0; s_sel = 0; }""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """  if (game->state_menu_hotkeys) ConfigUseStateMenuDefaults();""",
        """  ConfigUseStateMenuDefaults();""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """  if (g_game->state_menu_hotkeys) {""",
        """  if (1 || g_game->state_menu_hotkeys) {""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """static void RunRewindLoop(bool *running) {
  uint32 prev_pad = 0;""",
        """static bool SnesSavestatesUnlocked(void) {
  const char *v = getenv("RR_SAVESTATES_UNLOCKED");
  return v && v[0] == '1';
}

static int s_rr_snes_rewind_override = -1;
static int s_rr_snes_rewind_depth = 0;
static int s_rr_snes_rewind_interval = 0;
static long long s_rr_snes_rewind_last_seq = -1;
static long long s_rr_snes_rewind_last_trigger = 0;
static unsigned s_rr_snes_rewind_poll_div = 0;
static int s_rr_snes_rewind_pending_seconds = 0;

static bool SnesRewindUnlocked(void) {
  if (s_rr_snes_rewind_override >= 0)
    return s_rr_snes_rewind_override != 0;
  const char *v = getenv("RR_REWIND_UNLOCKED");
  return v && v[0] == '1';
}

static void rr_snes_rewind_poll(void) {
  if ((s_rr_snes_rewind_poll_div++ & 7u) != 0u) return;
  const char *cf = getenv("RR_REWIND_CONTROL_FILE");
  if (!cf || !cf[0]) return;
  FILE *fp = fopen(cf, "rb");
  if (!fp) return;
  char buf[512];
  size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  buf[rd] = '\\0';
  long long seq = -1;
  int enabled = SnesRewindUnlocked() ? 1 : 0;
  int depth = s_rr_snes_rewind_depth;
  int interval = s_rr_snes_rewind_interval;
  long long trigger = -1;
  int trigger_seconds = 0;
  char *p = buf;
  while (p && *p) {
    char *nl = strchr(p, '\\n');
    if (nl) *nl = '\\0';
    char *cr = strchr(p, '\\r');
    if (cr) *cr = '\\0';
    if (strncmp(p, "seq=", 4) == 0) seq = strtoll(p + 4, NULL, 10);
    else if (strncmp(p, "enabled=", 8) == 0) enabled = atoi(p + 8) ? 1 : 0;
    else if (strncmp(p, "depth=", 6) == 0) depth = atoi(p + 6);
    else if (strncmp(p, "interval=", 9) == 0) interval = atoi(p + 9);
    else if (strncmp(p, "trigger=", 8) == 0) trigger = strtoll(p + 8, NULL, 10);
    else if (strncmp(p, "trigger_seconds=", 16) == 0) trigger_seconds = atoi(p + 16);
    p = nl ? (nl + 1) : NULL;
  }
  if (seq < 0 || seq == s_rr_snes_rewind_last_seq) return;
  s_rr_snes_rewind_last_seq = seq;
  const int prev_enabled = SnesRewindUnlocked() ? 1 : 0;
  const int prev_depth = s_rr_snes_rewind_depth;
  const int prev_interval = s_rr_snes_rewind_interval;
  s_rr_snes_rewind_override = enabled ? 1 : 0;
  if (depth > 0) s_rr_snes_rewind_depth = depth;
  if (interval > 0) s_rr_snes_rewind_interval = interval;
  if (enabled != prev_enabled ||
      (enabled && (s_rr_snes_rewind_depth != prev_depth ||
                   s_rr_snes_rewind_interval != prev_interval)) ||
      (enabled && !snes_rewind_enabled())) {
    snes_rewind_shutdown();
    snes_rewind_set_defaults(enabled, s_rr_snes_rewind_depth, s_rr_snes_rewind_interval);
    if (enabled) snes_rewind_configure();
  }
  if (trigger > s_rr_snes_rewind_last_trigger) {
    s_rr_snes_rewind_last_trigger = trigger;
    if (SnesRewindUnlocked() && snes_rewind_enabled() &&
        !snes_rewind_is_open() && !snes_savestate_menu_is_open()) {
      if (trigger_seconds > 0) {
        s_rr_snes_rewind_pending_seconds = trigger_seconds;
      } else {
        g_rewind_hotkey = 1;
      }
    }
  }
}

static void RunRewindLoop(bool *running) {
  uint32 prev_pad = OverlayNavInputs();""",
    )

    # 2. Clear g_rewind_hotkey BEFORE RunRewindLoop; previously `continue;`
    # skipped `g_rewind_hotkey = 0`, causing rewind to reopen on the very next
    # frame whenever the player tried to close or commit it. Also gate rewind
    # behind 1337 (RR_REWIND_UNLOCKED) just like save states.
    replace_once(
        "runner/src/desktop/host_main.c",
        """    if ((g_rewind_hotkey || PadGesturePressed(&g_rewind_gesture)) && !snes_rewind_is_open() &&
        !snes_savestate_menu_is_open()) {
      /* Refused during netplay by snes_rewind_open() itself: one machine
       * cannot move its own clock backwards while a peer is watching. */
      if (snes_rewind_open()) {
        RunRewindLoop(&running);
        continue;   /* guest was frozen: no frame to run or present */
      }
    }
    g_rewind_hotkey = 0;
    /* Exactly ONE poll_open per frame: it latches the previous word to edge
     * detect on, so a second call in the same frame eats the edge. */
    (void)snes_savestate_menu_poll_open(human);
    if (g_savestate_menu_hotkey) {
      g_savestate_menu_hotkey = 0;
      if (!snes_savestate_menu_is_open())
        (void)snes_savestate_menu_poll_open(SNES_PAD_SELECT | SNES_PAD_R);
    }""",
        """    rr_snes_rewind_poll();
    if (SnesRewindUnlocked() && s_rr_snes_rewind_pending_seconds > 0 &&
        !snes_rewind_is_open() && !snes_savestate_menu_is_open()) {
      const int secs = s_rr_snes_rewind_pending_seconds;
      s_rr_snes_rewind_pending_seconds = 0;
      if (snes_rewind_back_seconds(secs)) {
        ResetAudioTimeline();
        g_state_generation = RtlStateGeneration();
        GameReset();
        continue;
      }
    }
    s_rr_snes_rewind_pending_seconds = 0;
    if (SnesRewindUnlocked() &&
        (g_rewind_hotkey || PadGesturePressed(&g_rewind_gesture)) &&
        !snes_rewind_is_open() && !snes_savestate_menu_is_open()) {
      g_rewind_hotkey = 0;
      /* Refused during netplay by snes_rewind_open() itself: one machine
       * cannot move its own clock backwards while a peer is watching. */
      if (snes_rewind_open()) {
        RunRewindLoop(&running);
        continue;   /* guest was frozen: no frame to run or present */
      }
    }
    g_rewind_hotkey = 0;
    /* Exactly ONE poll_open per frame: it latches the previous word to edge
     * detect on, so a second call in the same frame eats the edge. */
    if (SnesSavestatesUnlocked()) {
      (void)snes_savestate_menu_poll_open(human);
      if (g_savestate_menu_hotkey) {
        g_savestate_menu_hotkey = 0;
        if (!snes_savestate_menu_is_open())
          (void)snes_savestate_menu_poll_open(SNES_PAD_SELECT | SNES_PAD_R);
      }
    } else {
      g_savestate_menu_hotkey = 0;
    }""",
    )

    # 3. Gate autosave load and keyboard/hotkey savestate commands behind 1337.
    replace_once(
        "runner/src/desktop/host_main.c",
        """  if (g_config.autosave && !g_netplay_session)
    HandleCommand(kKeys_Load + 0, true);""",
        """  if (g_config.autosave && !g_netplay_session && SnesSavestatesUnlocked())
    HandleCommand(kKeys_Load + 0, true);""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """  if (!pressed)
    return;
  if (j <= kKeys_Load_Last) {
    RtlSaveLoad(kSaveLoad_Load, j - kKeys_Load);
    GameReset();
  } else if (j <= kKeys_Save_Last) {
    RtlSaveLoad(kSaveLoad_Save, j - kKeys_Save);""",
        """  if (!pressed)
    return;
  if (j <= kKeys_Load_Last) {
    if (!SnesSavestatesUnlocked()) return;
    RtlSaveLoad(kSaveLoad_Load, j - kKeys_Load);
    GameReset();
  } else if (j <= kKeys_Save_Last) {
    if (!SnesSavestatesUnlocked()) return;
    RtlSaveLoad(kSaveLoad_Save, j - kKeys_Save);""",
    )
    replace_once(
        "runner/src/desktop/host_main.c",
        """    case kKeys_SaveStateMenu: g_savestate_menu_hotkey = 1; break;""",
        """    case kKeys_SaveStateMenu:
      if (SnesSavestatesUnlocked()) g_savestate_menu_hotkey = 1;
      break;""",
    )


@contextlib.contextmanager
def _framework_cache_lock(lock: pathlib.Path, timeout: float = 900.0):
    """Cross-process lock for building the shared framework cache.

    A directory rather than a lock file: `mkdir` is atomic and fails with
    EEXIST on POSIX and on Windows, which `O_EXCL` is not guaranteed to be on
    every filesystem Windows targets. A launcher killed mid-build must not wedge
    the next one, so the wait is bounded and the lock is broken after `timeout`.
    """
    deadline = time.monotonic() + timeout
    while True:
        try:
            lock.mkdir()
            break
        except FileExistsError:
            if time.monotonic() > deadline:
                rmtree_safe(lock)   # the holder is gone; taking it beats hanging
                lock.mkdir()
                break
            time.sleep(0.1)
    try:
        yield
    finally:
        rmtree_safe(lock)


def _patch_source_digest() -> bytes:
    """Digest of every patch function's own source.

    A cached framework must not outlive the patch code that produced it, and an
    edit inside a patch changes the revision string only when somebody
    remembers to bump it. This is what makes a warm cache safe.
    """
    import inspect

    digest = hashlib.sha256()
    # The embedded effect runtime is a FILE those patch functions read, so its
    # contents are invisible to getsource(). Without this, editing
    # runner_effects_console.c left the cache key identical and a warm framework
    # cache kept serving the old runtime -- so a fix to the filters never
    # reached a single SNES build.
    runtime = pathlib.Path(__file__).resolve().parent / "runner_effects_console.c"
    try:
        digest.update(runtime.read_bytes())
    except OSError:
        digest.update(b"<no console effects runtime>")
    else:
        digest.update(b"\0runner_effects_console.c\0")
    for name in sorted(globals()):
        if not name.startswith("patch_framework_"):
            continue
        function = globals()[name]
        if not callable(function):
            continue
        try:
            digest.update(name.encode("utf-8"))
            digest.update(inspect.getsource(function).encode("utf-8"))
        except (OSError, TypeError):
            continue
    return digest.digest()


def _framework_cache_key(source: pathlib.Path, revision: str) -> str:
    """Identity of the patched framework tree.

    The copy is expensive -- 483 files, then thirty-odd textual patches -- and
    every one of those patches takes the framework path and nothing else, so the
    result is the same for every title on the console. Keying the cache on the
    source tree plus the patch code lets twenty-five titles share one copy.

    The digest walks mtimes and sizes rather than contents: hashing 23 MB on each
    of twenty-five builds would trade a copy for a scan. Edits that preserve both
    are still caught, because the patch source is folded in.
    """
    digest = hashlib.sha256()
    digest.update(revision.encode("utf-8"))
    digest.update(_FRAMEWORK_PATCH_REVISION.encode("utf-8"))
    for path in sorted(source.rglob("*")):
        rel = path.relative_to(source)
        if any(part in {".git", "docs", "tests", "cosim", "fuzz", "__pycache__",
                        "target"} for part in rel.parts):
            continue
        if path.suffix == ".pyc" or not path.is_file():
            continue
        try:
            stat = path.stat()
        except OSError:
            continue
        digest.update(f"{rel}\0{stat.st_size}\0{stat.st_mtime_ns}\n".encode("utf-8"))
    digest.update(_patch_source_digest())
    return digest.hexdigest()[:16]


def writable_framework(source: pathlib.Path, cache: pathlib.Path, revision: str) -> pathlib.Path:
    effective_revision = f"{revision}-{_FRAMEWORK_PATCH_REVISION}"
    effective_revision = f"{effective_revision}-{_framework_cache_key(source, revision)}"
    marker = cache / ".retro-roulette-framework-ref"

    def cache_is_ready() -> bool:
        return (marker.is_file() and
                marker.read_text(encoding="ascii").strip() == effective_revision and
                (cache / "runner" / "runner.cmake").is_file())

    if cache_is_ready():
        return cache
    # One writer, the rest wait for the rename. Without this, several builds
    # starting at once each copy the same 483 files into the same `.copying`
    # directory and all but one fail.
    lock = cache.with_name(cache.name + ".lock")
    lock.parent.mkdir(parents=True, exist_ok=True)
    with _framework_cache_lock(lock):
        if cache_is_ready():
            return cache
        if cache.exists():
            rmtree_safe(cache)
        temporary = cache.with_name(cache.name + ".copying")
        if temporary.exists():
            rmtree_safe(temporary)
        ignore = shutil.ignore_patterns(
            ".git", ".github", "docs", "tests", "_triage", "cosim", "fuzz",
            "__pycache__", "*.pyc", "target",
        )
        temporary.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(source, temporary, ignore=ignore)
        patch_framework_wai_unwind(temporary)
        patch_framework_frame_state_trace(temporary)
        patch_framework_apu_poll_trace(temporary)
        patch_framework_raster_trace(temporary)
        patch_framework_apu_port_ring(temporary)
        patch_framework_guest_heartbeat(temporary)
        patch_framework_smw_host(temporary)
        patch_framework_dkc_host(temporary)
        patch_framework_tmnt4_store_filter(temporary)
        patch_framework_tmnt4_load_filter(temporary)
        patch_framework_block_move_filters(temporary)
        patch_framework_tmnt4_stage(temporary)
        patch_framework_boot_press(temporary)
        patch_framework_interrupt_slice(temporary)
        patch_framework_nested_nmi(temporary)
        patch_framework_apu_handshake(temporary)
        patch_framework_apu_write_lockstep(temporary)
        patch_framework_apu_f1_drain(temporary)
        patch_framework_off_rails(temporary)
        patch_framework_frame_cycle_trace(temporary)
        patch_framework_field_baseline(temporary)
        patch_framework_raster_cgram_and_hdma(temporary)
        patch_framework_superfx_and_ppu(temporary)
        patch_framework_yi_host(temporary)
        patch_framework_windows_stack(temporary)
        patch_framework_exit_ram_dump(temporary)
        patch_framework_rewind_and_savestates(temporary)
        patch_framework_background_controller_input(temporary)
        patch_framework_audio_controller(temporary)
        patch_framework_invincibility(temporary)
        patch_framework_super_bomberman_host(temporary)
        patch_framework_new_snes_host(temporary)
        patch_framework_viewer_effects(temporary)
        (temporary / ".retro-roulette-framework-ref").write_text(
            effective_revision + "\n", encoding="ascii")
        temporary.rename(cache)
    emit(f"Applied SNES runtime compatibility patch: {_FRAMEWORK_PATCH_REVISION}")
    return cache


def patch_framework_tmnt4_store_filter(framework: pathlib.Path) -> None:
    """Let a title substitute a WRAM store before it lands.

    The guest's stores do not pass through snes_write: cpu_write8/16 write
    cpu->ram directly, so a hook installed from outside cannot see them and a
    host module that runs between fields is always a frame late. The framework
    already calls a title hook from inside the store (g_stage_window_store_hook,
    for one fixed address window); this gives that seam the one thing it lacks --
    the right to change the value -- so a title can put its own value in place
    in the same instruction the guest writes its own. The filter is NULL unless
    a host module installs it, so every other title pays one predictable branch
    per store.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new, 1), encoding="utf-8")

    replace_once(
        "runner/src/cpu_state.c",
        """CpuState g_cpu;
static CpuStageWindowStoreHook g_stage_window_store_hook;
""",
        """CpuState g_cpu;
static CpuStageWindowStoreHook g_stage_window_store_hook;

/* Retro Roulette: a host module may substitute a WRAM store before it lands.
 * Called with the WRAM offset and the value about to be stored; returns the
 * value to store. NULL for every title that does not install one. */
uint8 (*g_rr_host_store_filter)(int off, uint8 value);
""",
    )
    replace_once(
        "runner/src/cpu_state.c",
        """    int off = cpu_wram_offset(bank, addr);
    if (off >= 0) {
        uint8 old = cpu->ram[off];
        cpu->ram[off] = v;""",
        """    int off = cpu_wram_offset(bank, addr);
    if (off >= 0) {
        if (g_rr_host_store_filter) {
            v = g_rr_host_store_filter(off, v);
            cpu->open_bus = v;
        }
        uint8 old = cpu->ram[off];
        cpu->ram[off] = v;""",
    )
    replace_once(
        "runner/src/cpu_state.c",
        """    if (off >= 0 && off + 1 < 0x20000) {
        uint16 old = (uint16)cpu->ram[off]
                   | ((uint16)cpu->ram[off + 1] << 8);
        cpu->ram[off]     = (uint8)(v & 0xFF);
        cpu->ram[off + 1] = (uint8)(v >> 8);""",
        """    if (off >= 0 && off + 1 < 0x20000) {
        if (g_rr_host_store_filter) {
            const uint8 flo = g_rr_host_store_filter(off, (uint8)(v & 0xFF));
            const uint8 fhi = g_rr_host_store_filter(off + 1, (uint8)(v >> 8));
            v = (uint16)(flo | ((uint16)fhi << 8));
        }
        uint16 old = (uint16)cpu->ram[off]
                   | ((uint16)cpu->ram[off + 1] << 8);
        cpu->ram[off]     = (uint8)(v & 0xFF);
        cpu->ram[off + 1] = (uint8)(v >> 8);""",
    )


def patch_framework_tmnt4_load_filter(framework: pathlib.Path) -> None:
    """Let a title substitute a WRAM *read*.

    A title whose stage number is only ever read -- never stored, because the
    engine increments it and everything downstream derives from it -- cannot be
    steered by a store filter at all: three releases of one saw nothing, and the
    recorder showed why (a whole run contained a single store to the address,
    the boot clear, and no stage assignment). Reads are the other half of the
    same seam, and they are where the value actually decides something.

    g_rr_host_load_filter is called with the WRAM offset and the byte in memory
    and returns what the guest will see, so a module can make every reader of a
    word observe its value while memory keeps the game's own. That matters here:
    block moves (MVN/MVP) explicitly bypass title filters, so the
    engine's own clear-and-spread still copies the game's bytes and the state
    block is never seeded with a stage whose data was not loaded.

    NULL unless a host module installs one: one predictable branch per WRAM read
    for every other title.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new, 1), encoding="utf-8")

    replace_once(
        "runner/src/cpu_state.c",
        """uint8 (*g_rr_host_store_filter)(int off, uint8 value);
""",
        """uint8 (*g_rr_host_store_filter)(int off, uint8 value);

/* Retro Roulette: a host module may substitute what a WRAM read returns, so a
 * word the engine only ever reads can still be steered. Called with the WRAM
 * offset and the byte in memory; returns the value the guest will see. NULL for
 * every title that does not install one. */
uint8 (*g_rr_host_load_filter)(int off, uint8 value);
""",
    )
    replace_once(
        "runner/src/cpu_state.c",
        """    int off = cpu_wram_offset(bank, addr);
    if (off >= 0) return cpu_latch_read8(cpu, cpu->ram[off]);
    if (is_hw_reg(bank, addr)) {""",
        """    int off = cpu_wram_offset(bank, addr);
    if (off >= 0) {
        uint8 v = cpu->ram[off];
        if (g_rr_host_load_filter) v = g_rr_host_load_filter(off, v);
        return cpu_latch_read8(cpu, v);
    }
    if (is_hw_reg(bank, addr)) {""",
    )
    replace_once(
        "runner/src/cpu_state.c",
        """        uint8 lo = cpu->ram[off];
        cpu->open_bus = lo;
        uint8 hi = (hi_off >= 0)
            ? cpu->ram[hi_off]
            : cpu_read8(cpu, bank, hi_addr);""",
        """        uint8 lo = cpu->ram[off];
        if (g_rr_host_load_filter) lo = g_rr_host_load_filter(off, lo);
        cpu->open_bus = lo;
        uint8 hi;
        if (hi_off >= 0) {
            hi = cpu->ram[hi_off];
            if (g_rr_host_load_filter) hi = g_rr_host_load_filter(hi_off, hi);
        } else {
            hi = cpu_read8(cpu, bank, hi_addr);
        }""",
    )



def patch_framework_block_move_filters(framework: pathlib.Path) -> None:
    """Block moves copy guest bytes, not title-selected scalar read values.

    Scope each byte transfer (not the whole instruction) so a deadline yield
    or interrupt cannot leave filtering disabled on resume. Cover both tiers.
    """
    def replace(relative: str, old: str, new: str, count: int = 1) -> None:
        path = framework / relative
        text = path.read_text(encoding="utf-8")
        if text.count(old) != count:
            raise RuntimeError(f"Cannot patch block moves in {path}")
        path.write_text(text.replace(old, new), encoding="utf-8")

    replace("runner/src/cpu_state.c", "CpuState g_cpu;",
            "CpuState g_cpu;\nunsigned g_rr_host_block_move_depth;")
    replace("runner/src/cpu_state.h", "extern uint32_t g_interp816_cur_pc;",
            "extern uint32_t g_interp816_cur_pc;\n"
            "extern unsigned g_rr_host_block_move_depth;")
    path = framework / "runner/src/cpu_state.c"
    text = path.read_text(encoding="utf-8")
    for hook in ("g_rr_host_load_filter", "g_rr_host_store_filter"):
        text = text.replace(f"if ({hook})", f"if (!g_rr_host_block_move_depth && {hook})")
    path.write_text(text, encoding="utf-8")
    replace("runner/src/snes/interp816.c", '#include "interp816.h"',
            '#include "interp816.h"\nextern unsigned g_rr_host_block_move_depth;')
    transfer = "      interp816_write(cpu, (dest << 16) | cpu->y, interp816_read(cpu, (src << 16) | cpu->x));"
    replace("runner/src/snes/interp816.c", transfer,
            "      g_rr_host_block_move_depth++;\n" + transfer +
            "\n      g_rr_host_block_move_depth--;", count=2)
    replace("recompiler/v2/codegen.py",
            '        "    uint8 _b = cpu_read8(cpu, _src_b, cpu->X);",\n'
            '        "    cpu_write8(cpu, _dst_b, cpu->Y, _b);",',
            '        "    g_rr_host_block_move_depth++;",\n'
            '        "    uint8 _b = cpu_read8(cpu, _src_b, cpu->X);",\n'
            '        "    cpu_write8(cpu, _dst_b, cpu->Y, _b);",\n'
            '        "    g_rr_host_block_move_depth--;",')


def patch_framework_tmnt4_stage(framework: pathlib.Path) -> None:
    """Host normal controller startup and read-only scene selection.

    Start taps request the guest's menu/new-game path for non-zero draws;
    neither the area dispatcher nor the scene's backing RAM is overwritten.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new, 1), encoding="utf-8")

    module = r'''/* ── Retro Roulette: Teenage Mutant Ninja Turtles IV: Turtles in Time ───────
 *
 * The launcher names one stage per stage (RR_TMNT4_TARGET_STAGE, zero-based
 * index into the game's own stage table; unset, 0 or out of range leaves the
 * game's own start alone). Every address below was read out of the exact
 * catalogued ROM -- see docs/SNES_PORT_STATUS.md ("Hosted TMNT IV") for the
 * instruction that establishes each one.
 *
 * Live revision-47 traces identify $7E:0082 reads at $04:C501 before the
 * scene card, then $02:9358 and gameplay consumers. The former $1786
 * hypothesis never gets a scalar read in those runs. Other watched addresses
 * below remain diagnostics, not asserted scene selectors.
 *
 * Scalar scene reads deliver the draw; bounded Start taps request the normal
 * new-game path. Stores remain guest-owned, and MVN/MVP bypass the scalar
 * filters so overlapping boot clears cannot spread a substituted value.
 */
#define RR_TMNT4_SCENE       0x0082u  /* observed scalar scene selector       */
#define RR_TMNT4_SUB         0x1788u  /* the sub-scene beside it               */
#define RR_TMNT4_STATE       0x1782u  /* the state $84:AE00 dispatches on      */
#define RR_TMNT4_MODE        0x1784u  /* the mode $84:AA16 dispatches on       */
#define RR_TMNT4_SECTION     0x1BE2u  /* index into the engine's pair table    */
#define RR_TMNT4_SCREEN      0x0072u  /* the screen id the level engine takes  */
#define RR_TMNT4_AREA        0x0070u  /* the id beside it                      */
#define RR_TMNT4_PAIRS       0xFACEu  /* WRAM table of (scene, sub) pairs      */
#define RR_TMNT4_SCENE_LAST  9
#define RR_TMNT4_TRACE_FROM  60ull   /* fields before a scene store is "real"  */
#define RR_TMNT4_TRACE_MAX   150u    /* stores recorded over the whole run      */
#define RR_TMNT4_DUMP_POLL   20u     /* fields between request-file checks      */
#define RR_TMNT4_DUMP_BYTES  0x20000u /* $7E:0000-$7F:FFFF, the whole 128 KiB    */
#define RR_TMNT4_DIFF_MAX    700u     /* differing bytes reported per dump       */
#define RR_TMNT4_HOLD        120u

typedef struct {
  bool loaded;                 /* the environment has been read once        */
  bool enabled;                /* a scene was asked for                     */
  bool filter_set;             /* the store filter has been installed       */
  bool load_set;               /* the read filter has been installed         */
  unsigned load_hits;          /* reads answered with the drawn stage        */
  bool scene_seen;             /* one setup handoff per process              */
  bool scene_active;           /* guest still has its initial zero selector  */
  bool gameplay_seen;          /* observed gameplay selector consumer        */
  bool auto_advance;
  bool completion_reported;
  bool manual_menu;            /* waiting for native turtle confirmation     */
  bool startup_done;           /* never send Start after gameplay begins     */
  unsigned long long press_origin; /* resume clock excludes character wait */
  bool tracing;                /* recording the guest's own scene start     */
  unsigned trace_n;            /* stores recorded so far                    */
  unsigned dumps;               /* memory dumps written this run            */
  unsigned dump_poll;           /* fields since the last request-file check */
  bool auto_dumped;             /* boot dump taken                          */
  bool level_dumped;            /* first in-level dump taken                */
  bool level_reported;          /* the in-level state has been reported      */
  bool hook_reported;          /* the first in-store substitution is logged */
  int target;                  /* zero-based scene, or -1 for the game's own */
  unsigned long long field;    /* fields this module has run in             */
  unsigned written;            /* stores it has made                        */
  unsigned changes;            /* trace lines printed                       */
  unsigned last_scene;         /* the scene as of the previous field        */
  unsigned hook_stores;        /* stores the filter has been asked about    */
  unsigned hook_writes;        /* substitutions it has made                 */
  bool watch_init;
  unsigned w_scene, w_sub, w_state, w_mode, w_section, w_screen, w_area;
  bool pair_pending;
  unsigned long long pair_field;
} RrTmnt4;

static RrTmnt4 s_rr_tmnt4;

extern uint8 (*g_rr_host_store_filter)(int off, uint8 value);
extern uint8 (*g_rr_host_load_filter)(int off, uint8 value);
static uint8 rr_tmnt4_load_filter(int off, uint8 value);
static uint8 rr_tmnt4_store_filter(int off, uint8 value);

/* Install observers before the guest starts. Stores are trace-only; scalar
 * scene reads deliver the draw. Area reads and all guest RAM stay untouched. */
#if defined(__GNUC__)
__attribute__((constructor))
#endif
static void rr_tmnt4_ctor(void) {
  const char *env = getenv("RR_TMNT4_TARGET_STAGE");
  if (env && *env) {
    char *end = NULL;
    const long value = strtol(env, &end, 10);
    if (end != env && value >= 0 && value <= RR_TMNT4_SCENE_LAST) {
      s_rr_tmnt4.target = (int)value;
      s_rr_tmnt4.enabled = true;
      g_rr_host_load_filter = rr_tmnt4_load_filter;
      g_rr_host_store_filter = rr_tmnt4_store_filter;
    }
  }
}

static int rr_tmnt4_diag(void) {
  static int on = -1;
  if (on < 0)
    on = (getenv("RR_TMNT4_DIAG") || getenv("RR_VERBOSE") ||
          getenv("RR_INTERRUPT_DIAG")) ? 1 : 0;
  return on;
}

static void rr_tmnt4_load(void) {
  const char *env;
  if (s_rr_tmnt4.loaded) return;
  s_rr_tmnt4.loaded = true;
  env = getenv("RR_TMNT4_AUTO_ADVANCE");
  s_rr_tmnt4.auto_advance = env && *env && strcmp(env, "0") != 0;
  s_rr_tmnt4.target = -1;
  env = getenv("RR_TMNT4_TARGET_STAGE");
  if (env && *env) {
    char *end = NULL;
    const long value = strtol(env, &end, 10);
    if (end != env && value >= 0 && value <= RR_TMNT4_SCENE_LAST)
      s_rr_tmnt4.target = (int)value;
    else
      fprintf(stderr,
              "[tmnt4] RR_TMNT4_TARGET_STAGE=%s is not a scene index 0..%d; "
              "the game's own start is left alone\n",
              env, RR_TMNT4_SCENE_LAST);
  }
  /* Index 0 is a real draw -- it is scene 1, the game's own start -- so the
   * module still runs and still answers reads, which is the only way a run of
   * index 0 proves anything. */
  s_rr_tmnt4.enabled = s_rr_tmnt4.target >= 0;
  s_rr_tmnt4.last_scene = 0xFFu;
  if (s_rr_tmnt4.enabled)
    fprintf(stderr,
            "[tmnt4] scene index %d of %d requested: setup reads of $0082 will select "
            "%d\n",
            s_rr_tmnt4.target, RR_TMNT4_SCENE_LAST + 1, s_rr_tmnt4.target);
}

/* The engine keeps its own table of (scene, sub-scene) pairs in WRAM at
 * $7E:FACE, indexed by $7E:1BE2 -- $82:9B2C does exactly that read:
 *
 *   LDA $1BE2 / ASL / TAY / LDA $7E:FACE,Y -> STA $82
 *                         LDA $7E:FACF,Y -> STA $8A
 *
 * Dumping it once says, in the game's own numbers, which sections belong to
 * which scene. That is the map the switch needs, and it is the game's answer
 * rather than an inference from its code. */
static void rr_tmnt4_dump_pairs(void) {
  char line[3 * 48 + 8];
  unsigned i;
  if (!g_snes || !g_snes->ram) return;
  for (i = 0; i < 48u; ++i) {
    static const char kHex[] = "0123456789abcdef";
    const uint8_t b = g_snes->ram[RR_TMNT4_PAIRS + i];
    line[i * 3u] = ' ';
    line[i * 3u + 1u] = kHex[b >> 4];
    line[i * 3u + 2u] = kHex[b & 0x0Fu];
  }
  line[48u * 3u] = 0;
  fprintf(stderr, "[tmnt4] pair table $7E:%04X (24 scene/sub pairs):%s\n",
          RR_TMNT4_PAIRS, line);
}

static void rr_tmnt4_watch(void) {
  unsigned scene = g_snes->ram[RR_TMNT4_SCENE];
  unsigned sub = g_snes->ram[RR_TMNT4_SUB];
  unsigned state = g_snes->ram[RR_TMNT4_STATE];
  unsigned mode = g_snes->ram[RR_TMNT4_MODE];
  unsigned section = g_snes->ram[RR_TMNT4_SECTION];
  unsigned screen = g_snes->ram[RR_TMNT4_SCREEN];
  unsigned area = g_snes->ram[RR_TMNT4_AREA];
  if (!s_rr_tmnt4.watch_init) {
    s_rr_tmnt4.watch_init = true;
    s_rr_tmnt4.w_scene = scene;
    s_rr_tmnt4.w_sub = sub;
    s_rr_tmnt4.w_state = state;
    s_rr_tmnt4.w_mode = mode;
    s_rr_tmnt4.w_section = section;
    s_rr_tmnt4.w_screen = screen;
    s_rr_tmnt4.w_area = area;
    fprintf(stderr,
            "[tmnt4] watch field=%llu scene=%u sub=%u state=%u mode=%u "
            "section=%u screen=%u area=%u\n",
            s_rr_tmnt4.field, scene, sub, state, mode, section, screen, area);
    return;
  }
  if (scene == s_rr_tmnt4.w_scene && sub == s_rr_tmnt4.w_sub &&
      state == s_rr_tmnt4.w_state && mode == s_rr_tmnt4.w_mode &&
      section == s_rr_tmnt4.w_section && screen == s_rr_tmnt4.w_screen &&
      area == s_rr_tmnt4.w_area)
    return;
  if (s_rr_tmnt4.changes < 60u) {
    fprintf(stderr,
            "[tmnt4] watch field=%llu scene=%u sub=%u state=%u mode=%u "
            "section=%u screen=%u area=%u (was %u/%u/%u/%u/%u/%u/%u)\n",
            s_rr_tmnt4.field, scene, sub, state, mode, section, screen, area,
            s_rr_tmnt4.w_scene, s_rr_tmnt4.w_sub, s_rr_tmnt4.w_state,
            s_rr_tmnt4.w_mode, s_rr_tmnt4.w_section, s_rr_tmnt4.w_screen,
            s_rr_tmnt4.w_area);
    s_rr_tmnt4.changes++;
  }
  s_rr_tmnt4.w_scene = scene;
  s_rr_tmnt4.w_sub = sub;
  s_rr_tmnt4.w_state = state;
  s_rr_tmnt4.w_mode = mode;
  s_rr_tmnt4.w_section = section;
  s_rr_tmnt4.w_screen = screen;
  s_rr_tmnt4.w_area = area;
}

/* ── Whole-memory exit dump helpers ──────────────────────────────────────
 * Shared by the exit-dump hook in beam_frame_driver.c; TMNT IV also captures
 * boot state for optional variable diffing when inspecting dumps. */

static const char *rr_tmnt4_dump_dir(void) {
  const char *d = getenv("RR_MEM_DUMP_DIR");
  return (d && d[0]) ? d : NULL;
}

/* The .bin is 128 KiB and does not survive being sent anywhere useful, so the
 * dump also describes itself: a byte-for-byte diff against the boot image,
 * which is the one listing that names every variable the game built, plus the
 * windows the engine keeps its stage tables in. */
static uint8 rr_tmnt4_boot[RR_TMNT4_DUMP_BYTES];
static bool rr_tmnt4_have_boot;

static void rr_tmnt4_dump_hex(FILE *f, const char *what, unsigned from,
                              unsigned to) {
  unsigned at;
  fprintf(f, "-- %s $%04X-$%04X\n", what, from, to - 1u);
  for (at = from; at < to; at += 16u) {
    unsigned i;
    fprintf(f, "   $%04X:", at);
    for (i = 0; i < 16u && at + i < to; i++)
      fprintf(f, " %02X", g_snes->ram[at + i]);
    fprintf(f, "\n");
  }
}

static void rr_tmnt4_dump_diff(FILE *f) {
  unsigned at = 0, reported = 0, total = 0;
  if (!rr_tmnt4_have_boot) {
    fprintf(f, "-- no boot image to compare against\n");
    return;
  }
  for (at = 0; at < RR_TMNT4_DUMP_BYTES; at++)
    if (g_snes->ram[at] != rr_tmnt4_boot[at]) total++;
  fprintf(f, "-- %u byte(s) differ from the boot image\n", total);
  for (at = 0; at < RR_TMNT4_DUMP_BYTES; at++) {
    unsigned run = 0;
    if (g_snes->ram[at] == rr_tmnt4_boot[at]) continue;
    /* A run of consecutive differing bytes is reported as one line per byte
     * while it is short, and summarised once it is long: sprite buffers and
     * name tables change wholesale and say nothing about the stage. */
    while (at + run < RR_TMNT4_DUMP_BYTES &&
           g_snes->ram[at + run] != rr_tmnt4_boot[at + run])
      run++;
    if (run > 24u) {
      fprintf(f, "   $%05X-$%05X changed (%u bytes, first %02X->%02X)\n", at,
              at + run - 1u, run, rr_tmnt4_boot[at], g_snes->ram[at]);
    } else {
      unsigned i;
      for (i = 0; i < run; i++) {
        if (reported >= RR_TMNT4_DIFF_MAX) {
          fprintf(f, "   (stopped after %u of %u)\n", reported, total);
          return;
        }
        fprintf(f, "   $%05X %02X -> %02X\n", at + i, rr_tmnt4_boot[at + i],
                g_snes->ram[at + i]);
        reported++;
      }
    }
    at += run - 1u;
  }
}

/* A whole-memory dump as text. It used to be 128 KiB of raw bytes plus a small
 * sidecar, but a binary that size cannot be sent anywhere useful, so the dump is
 * one log: the header, the windows worth reading first, the diff against boot,
 * and then every byte of WRAM as hex. Text survives being attached. */
static void rr_tmnt4_dump(const char *why) {
  const char *dir = rr_tmnt4_dump_dir();
  char path[1024];
  char stem[1024];
  unsigned at;
  if (!dir || !g_snes || !g_snes->ram) return;
  snprintf(stem, sizeof stem, "%s/dump-%02u-field-%04llu", dir, s_rr_tmnt4.dumps,
           (unsigned long long)s_rr_tmnt4.field);
  snprintf(path, sizeof path, "%s.log", stem);
  FILE *f = fopen(path, "w");
  if (!f) {
    fprintf(stderr, "[tmnt4] memory dump: cannot write %s\n", path);
    return;
  }
  fprintf(f,
          "why: %s\nfield: %llu\n"
          "cpu: A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X PB=%02X P=%02X "
          "m=%d x=%d\n"
          "mode: $70=%02X $72=%02X $82=%02X $8A=%02X "
          "$1786=%02X $1788=%02X $1BE2=%02X $1BEA=%02X $1BEC=%02X\n"
          "wram: %u bytes below, $7E:0000 first, then $7F:0000\n",
          why, (unsigned long long)s_rr_tmnt4.field,
          g_cpu.A, g_cpu.X, g_cpu.Y, g_cpu.S, g_cpu.D, g_cpu.DB, g_cpu.PB,
          g_cpu.P, g_cpu.m_flag & 1, g_cpu.x_flag & 1,
          g_snes->ram[0x0070], g_snes->ram[0x0072], g_snes->ram[0x0082],
          g_snes->ram[0x008A], g_snes->ram[0x1786], g_snes->ram[0x1788],
          g_snes->ram[0x1BE2], g_snes->ram[0x1BEA], g_snes->ram[0x1BEC],
          RR_TMNT4_DUMP_BYTES);
  /* The stage tables first: DP, the section arrays the $84:9AB0 code indexes
   * ($1786/$1790/$17B4/$17C8/$17D4/$17D8), the progress block, and the runtime
   * table the RAM-resident engine reads at $D95A. */
  rr_tmnt4_dump_hex(f, "direct page", 0x0000, 0x0100);
  rr_tmnt4_dump_hex(f, "section arrays", 0x1780, 0x1800);
  rr_tmnt4_dump_hex(f, "D=$1E00 candidate window", 0x1E70, 0x1E90);
  rr_tmnt4_dump_hex(f, "progress block", 0x1BE0, 0x1C00);
  rr_tmnt4_dump_hex(f, "engine table", 0xD900, 0xDA80);
  rr_tmnt4_dump_diff(f);
  fprintf(f, "\n-- every byte of WRAM: 32 per line, $7E then $7F\n");
  {
    unsigned skipped = 0;
    for (at = 0; at < RR_TMNT4_DUMP_BYTES; at += 32u) {
      unsigned i, zero = 1;
      /* $7E is the half the game keeps its state in, so it goes out whole. A
       * row of the $7F half that is still all zero says nothing and would
       * double the file for nothing. */
      if (at >= 0x10000u) {
        for (i = 0; i < 32u; i++)
          if (g_snes->ram[at + i] != 0u) { zero = 0; break; }
        if (zero) { skipped++; continue; }
      }
      if (skipped) {
        fprintf(f, "   (%u zero row(s) skipped)\n", skipped);
        skipped = 0;
      }
      if ((at & 0xFFFFu) == 0u)
        fprintf(f, "\n$%s:0000:", at < 0x10000u ? "7E" : "7F");
      else
        fprintf(f, "   $%04X:", at & 0xFFFFu);
      for (i = 0; i < 32u; i++) fprintf(f, " %02X", g_snes->ram[at + i]);
      fprintf(f, "\n");
    }
    if (skipped) fprintf(f, "   (%u zero row(s) skipped to the end)\n", skipped);
  }
  fclose(f);
  if (!rr_tmnt4_have_boot && g_snes->ram) {
    memcpy(rr_tmnt4_boot, g_snes->ram, RR_TMNT4_DUMP_BYTES);
    rr_tmnt4_have_boot = true;
  }
  snprintf(path, sizeof path, "%s/manifest.txt", dir);
  if ((f = fopen(path, "a")) != NULL) {
    fprintf(f, "dump-%02u field=%llu why=%s\n", s_rr_tmnt4.dumps,
            (unsigned long long)s_rr_tmnt4.field, why);
    fclose(f);
  }
  fprintf(stderr, "[tmnt4] memory dump %02u at field=%llu (%s): %s.log\n",
          s_rr_tmnt4.dumps, (unsigned long long)s_rr_tmnt4.field, why, stem);
  s_rr_tmnt4.dumps++;
}

/* Never blocks on the request file: one stat-equivalent every 20 fields. */
static void rr_tmnt4_dump_poll(void) {
  const char *dir = rr_tmnt4_dump_dir();
  if (!dir) return;
  if ((++s_rr_tmnt4.dump_poll % RR_TMNT4_DUMP_POLL) != 0u) return;
  char req[1024];
  snprintf(req, sizeof req, "%s/request", dir);
  FILE *f = fopen(req, "rb");
  if (!f) return;
  fclose(f);
  remove(req);
  rr_tmnt4_dump("requested from the overlay");
}

/* Which stores are worth recording when a scene starts. Direct page $60-$9F is
 * where this engine keeps its current-mode words, $1780-$1793 is the state
 * block, and $1BE0-$1BFF is the progress block the checkpoint code reads. The
 * scene setup happens in the same frame as the store that starts it, so the
 * first few hundred stores after that store are the whole decision. */
/* Every store is made by a recompiled function whose name the runner keeps in
 * g_last_recomp_func, so the trace can say *which routine* wrote each byte and
 * the answer can be read out of the ROM instead of guessed at. */
#if defined(__GNUC__)
extern const char *g_last_recomp_func __attribute__((weak));
#else
extern const char *g_last_recomp_func;
#endif

/* The words that decide which scene starts, one line per store, all run long.
 * A block clear is a single MVN that arrives here one byte at a time, so the
 * window approach spent its whole budget on the clear and learned nothing;
 * these nine offsets are the ones that carry the decision. */
static int rr_tmnt4_traced(int off) {
  switch (off) {
    case 0x0070:   /* area / section the stage is built from                  */
    case 0x0072:   /* screen: the engine dispatcher $84:B1F9 switches on it   */
    case 0x0082:   /* scene index the record table $81:F429 is read with      */
    case 0x008A:   /* the record's second word                                */
    case 0x1786:   /* the word the guest clears and spreads                  */
    case 0x1788:   /* sub-scene                                              */
    case 0x1BEA:   /* section the pair table is indexed by                   */
    case 0x1BEC:   /* checkpoint the dispatcher restores                     */
    case 0x1BE2:   /* section the restart path compares with 4               */
      return 1;
    default:
      return 0;
  }
}

/* The live trace reaches $04:C501 -> $82 before the scene card, then
 * $02:9305/$02:9358 and gameplay readers of the same physical byte. The old
 * $1786 hypothesis never receives a scalar read. Arm only at the observed
 * setup read: boot, menus and demos are not reasons to seed guest memory. */
static uint8 rr_tmnt4_load_filter(int off, uint8 value) {
  /* Diagnostic only: the old $1786 assumption has no scalar hits in real
   * play. Record physical offsets and exact interpreter PCs, including the
   * D=$1E00 direct-page window seen in the supplied dumps. Separate budgets
   * keep menu traffic from consuming every gameplay trace slot. */
  if (s_rr_tmnt4.enabled) {
    extern uint32_t g_interp816_cur_pc;
    const unsigned pc = (unsigned)g_interp816_cur_pc & 0xFFFFFFu;
    const unsigned mirrored_pc = pc & 0x7FFFFFu;
    const int candidate = off == 0x0082 || off == 0x008A ||
        off == 0x1786 || off == 0x11786 ||
        (off >= 0x1E70 && off <= 0x1E8B) ||
        (off >= 0x11E70 && off <= 0x11E8B);
    const int consumer = mirrored_pc == 0x049B0Du ||
        mirrored_pc == 0x049B36u || mirrored_pc == 0x04ADF3u ||
        mirrored_pc == 0x029357u;
    if (candidate || consumer) {
      static struct { unsigned pc; int off; } seen[2][128];
      static unsigned counts[2];
      const unsigned phase = s_rr_tmnt4.field >= 900ull;
      unsigned i;
      for (i = 0; i < counts[phase]; ++i)
        if (seen[phase][i].pc == pc && seen[phase][i].off == off) break;
      if (i == counts[phase] && i < 128u) {
        seen[phase][i].pc = pc;
        seen[phase][i].off = off;
        counts[phase]++;
        fprintf(stderr,
                "[tmnt4-scene-read] field=%llu pc=$%06X wram=$%05X "
                "raw=%02X source=%s phase=%u site=%u\n",
                s_rr_tmnt4.field, pc, (unsigned)off, (unsigned)value,
                g_last_recomp_func ? g_last_recomp_func : "(none)",
                phase, i);
      }
    }
  }
  if (off == (int)RR_TMNT4_SCENE && s_rr_tmnt4.enabled &&
      s_rr_tmnt4.target >= 0) {
    extern uint32_t g_interp816_cur_pc;
    const unsigned pc = (unsigned)g_interp816_cur_pc & 0x7FFFFFu;
    if (!s_rr_tmnt4.scene_seen && value == 0u && pc == 0x04C501u) {
      s_rr_tmnt4.scene_seen = true;
      s_rr_tmnt4.scene_active = s_rr_tmnt4.target > 0;
      fprintf(stderr,
              "[tmnt4] scene handoff at pc=$%06X field=%llu: "
              "$0082 reads answer drawn index %d; RAM unchanged\n",
              (unsigned)g_interp816_cur_pc, s_rr_tmnt4.field, s_rr_tmnt4.target);
    }
    if (s_rr_tmnt4.scene_seen && pc == 0x0480F3u)
      s_rr_tmnt4.gameplay_seen = true;
    if (s_rr_tmnt4.scene_active) {
      if (value != 0u) {
        s_rr_tmnt4.scene_active = false;
        fprintf(stderr, "[tmnt4] scene handoff released: guest selector=%u\n",
                (unsigned)value);
      } else {
        s_rr_tmnt4.load_hits++;
        return (uint8)s_rr_tmnt4.target;
      }
    }
  }
  return value;
}

static uint8 rr_tmnt4_store_filter(int off, uint8 value) {
  /* Conservative experimental clear: after real setup AND the observed
   * gameplay consumer, the guest stores the next sequential scene. No marker
   * for resets, deaths, demos ($0B), arbitrary jumps or setup itself. */
  if (off == (int)RR_TMNT4_SCENE && s_rr_tmnt4.enabled &&
      s_rr_tmnt4.auto_advance && s_rr_tmnt4.scene_seen &&
      s_rr_tmnt4.gameplay_seen && !s_rr_tmnt4.completion_reported &&
      s_rr_tmnt4.target >= 0 && s_rr_tmnt4.target <= RR_TMNT4_SCENE_LAST &&
      value == (uint8)(s_rr_tmnt4.target + 1)) {
    s_rr_tmnt4.completion_reported = true;
    printf("[rr_tmnt4] level_complete\n");
    fflush(stdout);
  }
  if (off == (int)RR_TMNT4_SCENE && value != 0u &&
      value != (uint8)s_rr_tmnt4.target &&
      value != (uint8)(s_rr_tmnt4.target + 1))
    s_rr_tmnt4.gameplay_seen = false;
  /* Do not pin later stage progression. The store remains unchanged. */
  if (off == (int)RR_TMNT4_SCENE && s_rr_tmnt4.scene_active && value != 0u) {
    s_rr_tmnt4.scene_active = false;
    fprintf(stderr, "[tmnt4] scene handoff released by guest store=%u\n",
            (unsigned)value);
  }
  if (s_rr_tmnt4.enabled && s_rr_tmnt4.tracing &&
      s_rr_tmnt4.trace_n < RR_TMNT4_TRACE_MAX && rr_tmnt4_traced(off)) {
    fprintf(stderr, "[tmnt4] store +%03u $%04X=%02X by %s\n",
            s_rr_tmnt4.trace_n, off, value,
            g_last_recomp_func ? g_last_recomp_func : "(none)");
    s_rr_tmnt4.trace_n++;
    if (s_rr_tmnt4.trace_n == RR_TMNT4_TRACE_MAX)
      fprintf(stderr, "[tmnt4] store trace finished at field=%llu\n",
              s_rr_tmnt4.field);
  }
  if (s_rr_tmnt4.enabled && !s_rr_tmnt4.tracing) {
    s_rr_tmnt4.tracing = true;
    fprintf(stderr,
            "[tmnt4] recording every store to $70/$72/$82/$8A/$1786/$1788/"
            "$1BE2/$1BEA/$1BEC, up to %u, with the routine that made it\n",
            RR_TMNT4_TRACE_MAX);
  }

  /* Preserve $1786 stores, especially the boot clear that MVN spreads
   * through startup state. The drawn scene is delivered by reads only. */
  return value;
}
/* Navigate up to turtle selection, wait for the player, then continue.
 * Observed $70 menu sequence in ROM disassembly ($00:A56C) and runtime logs:
 *   0: logos, title & mode menu ($04:A774), 1: 1-field transition ($04:D2D4),
 *   2: character selection ($04:93DC; screen 0..4 fade-in, 5 input, 6..7 exit),
 *   3: opening newsroom cutscene ($04:F453; Start skips via $04:FA77),
 *   25 ($19): post-cutscene scene setup ($04:C501), 4: scene card ($02:9358).
 * Gameplay stops input permanently on observed $04:80F3 read (gameplay_seen)
 * or post-scene area 12. No writes to the selected turtle, controller or RAM.
 * ROM/scene selection remains independent of this input state machine. */
uint32 rr_tmnt4_boot_press(void) {
  unsigned area;
  unsigned long long origin;
  if (!s_rr_tmnt4.enabled || s_rr_tmnt4.target < 0 ||
      s_rr_tmnt4.startup_done) return 0;
  area = (g_snes && g_snes->ram) ? g_snes->ram[RR_TMNT4_AREA] : 0u;
  if (s_rr_tmnt4.gameplay_seen || (s_rr_tmnt4.scene_seen && area == 12u)) {
    s_rr_tmnt4.startup_done = true;
    s_rr_tmnt4.manual_menu = false;
    fprintf(stderr, "[tmnt4] gameplay started; automatic Start stopped\n");
    return 0;
  }
  if (area == 2u && !s_rr_tmnt4.scene_seen) {
    if (!s_rr_tmnt4.manual_menu)
      fprintf(stderr, "[tmnt4] choose your turtle; automatic Start paused\n");
    s_rr_tmnt4.manual_menu = true;
    return 0;
  }
  if (s_rr_tmnt4.manual_menu) {
    /* Only a forward post-turtle transition resumes automatic menus.
     * Returning to earlier menus (area 0..1) is not confirmation. Leave a
     * release gap so the player's confirming Start cannot blend into an
     * automatic hold. */
    if (area != 3u && area != 25u && area != 4u && !s_rr_tmnt4.scene_seen)
      return 0;
    s_rr_tmnt4.manual_menu = false;
    s_rr_tmnt4.press_origin = s_rr_tmnt4.field + 12ull;
    fprintf(stderr, "[tmnt4] turtle confirmed; resuming automatic menus\n");
  }
  origin = s_rr_tmnt4.press_origin ? s_rr_tmnt4.press_origin : 180ull;
  if (s_rr_tmnt4.field < origin || s_rr_tmnt4.field - origin >= 3420ull)
    return 0;
  return ((s_rr_tmnt4.field - origin) % 60ull < 8ull) ? 0x0008u : 0u;
}

static void rr_tmnt4_step(void) {
  unsigned scene, sub;
  rr_tmnt4_load();
  if (!s_rr_tmnt4.enabled && !rr_tmnt4_diag()) return;
  if (!g_snes || !g_snes->ram) return;
  s_rr_tmnt4.field++;
  if (s_rr_tmnt4.enabled && !s_rr_tmnt4.filter_set) {
    s_rr_tmnt4.filter_set = true;
    g_rr_host_store_filter = rr_tmnt4_store_filter;
  }
  if (s_rr_tmnt4.enabled && !s_rr_tmnt4.load_set) {
    s_rr_tmnt4.load_set = true;
    g_rr_host_load_filter = rr_tmnt4_load_filter;
  }
  scene = g_snes->ram[RR_TMNT4_SCENE];
  sub = (unsigned)g_snes->ram[RR_TMNT4_SUB] |
        ((unsigned)g_snes->ram[RR_TMNT4_SUB + 1u] << 8);
  if (rr_tmnt4_diag()) rr_tmnt4_watch();
  /* What the game actually ended up with, once it is playing: the stage word
   * it kept, next to the ones the new-game path also touches. */
  if (!s_rr_tmnt4.level_reported && s_rr_tmnt4.field > 200ull) {
    s_rr_tmnt4.level_reported = true;
    fprintf(stderr,
            "[tmnt4] field=%llu startup snapshot: $1786=%02X $1870=%02X $1794=%02X "
            "$82=%02X $72=%02X $70=%02X (%u read(s) answered)\n",
            (unsigned long long)s_rr_tmnt4.field, g_snes->ram[0x1786],
            g_snes->ram[0x1870], g_snes->ram[0x1794], g_snes->ram[0x0082],
            g_snes->ram[0x0072], g_snes->ram[0x0070], s_rr_tmnt4.load_hits);
  }
  if (!s_rr_tmnt4.enabled) return;
  if (s_rr_tmnt4.field == 180ull && s_rr_tmnt4.target > 0)
    fprintf(stderr, "[tmnt4] trying normal startup with bounded Start taps\n");
  if (s_rr_tmnt4.field ==
          (s_rr_tmnt4.press_origin ? s_rr_tmnt4.press_origin : 180ull) + 3420ull &&
      s_rr_tmnt4.target >= 0 && !s_rr_tmnt4.startup_done &&
      !s_rr_tmnt4.manual_menu && !s_rr_tmnt4.scene_seen &&
      s_rr_tmnt4.load_hits == 0u)
    fprintf(stderr, "[tmnt4] startup taps expired without a scene read; "
                    "automatic input stopped, scene loading unconfirmed\n");
  if (s_rr_tmnt4.field == 900ull && s_rr_tmnt4.load_hits == 0u)
    fprintf(stderr,
            "[tmnt4] 900 fields in and nothing has read $%04X yet: the stage "
            "is not being taken from the word this build answers reads on\n",
            RR_TMNT4_SCENE);
  if (scene != s_rr_tmnt4.last_scene) {
    if (s_rr_tmnt4.changes < 40u) {
      fprintf(stderr,
              "[tmnt4] scene field=%llu scene=%u from=%u sub=%u target=%d "
              "wrote=%u hook=%u\n",
              s_rr_tmnt4.field, scene, s_rr_tmnt4.last_scene, sub,
              s_rr_tmnt4.target, s_rr_tmnt4.written, s_rr_tmnt4.hook_writes);
      s_rr_tmnt4.changes++;
    }
    s_rr_tmnt4.last_scene = scene;
  }
  /* Nothing is written into guest memory. The read filter above is the whole
   * mechanism: memory keeps the game's own bytes, so its clear-and-spread, its
   * comparisons and its checkpoints all stay self-consistent, while every reader
   * of the stage word sees the stage the roulette drew. */
}

'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_dkc_step();
""",
        """  rr_dkc_step();
  rr_tmnt4_step();
""",
    )


def patch_framework_superfx_and_ppu(framework: pathlib.Path) -> None:
    """Fix SuperFX bus/ROM pointer paths and 16x16 BGMODE assertion.

    1. cart_getRomPtr lacked CART_SUPERFX, returning NULL for every GSU ROM
       address (breaking RomPtr/AOT prologue/SPC upload helpers).
    2. cart_read and cart_write omitted cart_sync_coprocessors() for
       CART_SUPERFX, leaving GSU RAM/I-O/ROM timing stale relative to the 65816.
    3. superfx_cpu_write_ram allowed CPU writes into Game Pak RAM while the GSU
       owned it (SFR_G && SCMR_RAN), unlike superfx_cpu_read_ram.
    4. ppu_write asserted (val & 0xf0) == 0 on BGMODE, aborting non-NDEBUG
       builds when Yoshi's Island enables 16x16 BG tile sizes ($10/$69).
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    replace_once(
        "runner/src/snes/cart.c",
        """    case CART_SA1:
      return sa1_cpu_memory_ptr(cart->sa1, bank, adr);
    default:""",
        """    case CART_SUPERFX: {
      if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) &&
          adr >= 0x3000 && adr <= 0x32ff)
        return NULL;
      if (bank == 0x70 || bank == 0x71 || bank == 0xf0 || bank == 0xf1)
        return NULL;
      if (cart_is_superfx_ram_window(cart, bank, adr))
        return NULL;
      if (cart->superfx && (cart->superfx->sfr & 0x20u) &&
          (cart->superfx->scmr & 0x10u))
        return NULL;
      if (adr >= 0x8000 || (bank & 0x7f) >= 0x40) {
        uint8_t b = bank & 0x7f;
        off = b < 0x40 ? ((uint32_t)b << 15) | (adr & 0x7fff)
                       : ((uint32_t)(b - 0x40) << 16) | adr;
        break;
      }
      return NULL;
    }
    case CART_SA1:
      return sa1_cpu_memory_ptr(cart->sa1, bank, adr);
    default:""",
    )

    replace_once(
        "runner/src/snes/cart.c",
        """      return cart_readLorom(cart, bank, adr);
    case CART_SUPERFX:
      if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) &&""",
        """      return cart_readLorom(cart, bank, adr);
    case CART_SUPERFX:
      cart_sync_coprocessors(cart, cart_master_clock(cart));
      if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) &&""",
    )

    replace_once(
        "runner/src/snes/cart.c",
        """        cart_writeLorom(cart, bank, adr, val);
      break;
    case CART_SUPERFX:
      if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) &&""",
        """        cart_writeLorom(cart, bank, adr, val);
      break;
    case CART_SUPERFX:
      cart_sync_coprocessors(cart, cart_master_clock(cart));
      if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) &&""",
    )

    replace_once(
        "runner/src/snes/superfx.c",
        "void superfx_cpu_write_ram(SuperFx *f,uint32_t a,uint8_t v){f->ram[a&f->ram_mask]=v;}\n",
        "void superfx_cpu_write_ram(SuperFx *f,uint32_t a,uint8_t v){if((f->sfr&SFR_G)&&scmr_ran(f))return;f->ram[a&f->ram_mask]=v;}\n",
    )

    replace_once(
        "runner/src/snes/ppu.c",
        """    case BGMODE & 0xff:
      assert((val & 0xf0) == 0);
      ppu->bgmode = val;
      break;""",
        """    case BGMODE & 0xff:
      ppu->bgmode = val;
      break;""",
    )


def patch_framework_yi_host(framework: pathlib.Path) -> None:
    """Hosted Super Mario World 2: Yoshi's Island: stage select and clear signal.

    Yoshi's Island runs through boot/title (gm=$00..$0A) and File Select
    (gm=$37/$38 -> $17:9956 initializes file state -> gm=$39 opening cutscene
    -> gm=$0B level load). Pressing Start+A+B through menus reaches gm=$39 cleanly
    with initialized file state, then setting $7E:021A (stage), $7E:0218 (world
    * 2), $7E:021B/$038C/$0220=0, $7E:0379=lives, and $7E:0118=$0B enters any of
    the 54 playable stages.

    Stage clears transition gm from $0F (gameplay) to $10 (Goal Ring / Boss
    tally, via $02:A93B or $02:DF3F/$02:E0A9 -> $01:E28E), which increments
    $7E:0220 ($01:BECC) on exit; final ending uses gm=$2C/$2E. Pit/Toady deaths
    ($12..$15 / $3A..$3E) leave $0220=0 and never enter gm=$10.
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    module = r'''/* ── Retro Roulette: hosted Super Mario World 2: Yoshi's Island ──────── */

#define RR_YI_GAME_MODE   0x0118
#define RR_YI_WORLD       0x0218
#define RR_YI_STAGE       0x021A
#define RR_YI_STAGE_HI    0x021B
#define RR_YI_CLEARED     0x0220
#define RR_YI_LIVES_RAM   0x0379
#define RR_YI_LOAD_TYPE   0x038C

#define RR_YI_PAD_B       0x0001u
#define RR_YI_PAD_START   0x0008u
#define RR_YI_PAD_A       0x0100u

static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool stage_entered;
  bool startup_done;
  bool gameplay_seen;
  bool completed;
  int target;
  int lives;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_yi = { 0, false, false, false, false, false, false, -1, 3, 0, 0 };

static int rr_yi_env_flag(const char *name) {
  const char *v = getenv(name);
  if (!v || !*v) return 0;
  return strcmp(v, "0") != 0 && strcmp(v, "false") != 0 &&
         strcmp(v, "no") != 0 && strcmp(v, "off") != 0;
}

static void rr_yi_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_yi.loaded) return;
  s_rr_yi.loaded = 1;
  env = getenv("RR_YI_TARGET_LEVEL");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0 || parsed > 0x47L) return;
  s_rr_yi.target = (int)parsed;
  s_rr_yi.enabled = true;
  s_rr_yi.auto_advance = rr_yi_env_flag("RR_YI_AUTO_ADVANCE") != 0;
  env = getenv("RR_YI_LIVES");
  if (env && *env) {
    parsed = strtol(env, &end, 10);
    if (end != env && *end == '\0' && parsed >= 1 && parsed <= 99)
      s_rr_yi.lives = (int)parsed;
  }
  fprintf(stderr,
          "[rr_yi] target=0x%02X world=%d auto_advance=%d lives=%d\n",
          s_rr_yi.target, (s_rr_yi.target / 12) + 1,
          s_rr_yi.auto_advance ? 1 : 0, s_rr_yi.lives);
  fflush(stderr);
}

static void rr_yi_enter_target(uint8 gm) {
  g_snes->ram[RR_YI_STAGE] = (uint8)s_rr_yi.target;
  g_snes->ram[RR_YI_STAGE_HI] = 0u;
  g_snes->ram[RR_YI_WORLD] = (uint8)((s_rr_yi.target / 12) * 2);
  g_snes->ram[RR_YI_LOAD_TYPE] = 0u;
  g_snes->ram[RR_YI_CLEARED] = 0u;
  g_snes->ram[RR_YI_LIVES_RAM] = (uint8)s_rr_yi.lives;
  g_snes->ram[RR_YI_GAME_MODE] = 0x0Bu;
  s_rr_yi.stage_entered = true;
  s_rr_yi.startup_done = true;
  s_rr_yi.gameplay_seen = false;
  s_rr_yi.gameplay_fields = 0u;
  fprintf(stderr,
          "[rr_yi] entered stage 0x%02X (world %d) at field=%llu from gm=$%02X\n",
          s_rr_yi.target, (s_rr_yi.target / 12) + 1,
          (unsigned long long)s_rr_yi.field, (unsigned)gm);
  fflush(stderr);
}

uint32 rr_yi_boot_press(void) {
  uint8 gm;
  rr_yi_load();
  if (!s_rr_yi.enabled || s_rr_yi.target < 0 ||
      s_rr_yi.stage_entered || s_rr_yi.startup_done)
    return 0;
  if (s_rr_yi.field < 120ull) return 0;
  gm = (g_snes && g_snes->ram) ? g_snes->ram[RR_YI_GAME_MODE] : 0u;
  if (gm > 0x0Au && gm != 0x37u && gm != 0x38u) return 0;
  return ((s_rr_yi.field - 120ull) % 45ull < 8ull)
             ? (RR_YI_PAD_START | RR_YI_PAD_A | RR_YI_PAD_B)
             : 0u;
}

static void rr_yi_step(void) {
  uint8 gm;
  rr_yi_load();
  if (!s_rr_yi.enabled || !g_snes || !g_snes->ram) return;
  s_rr_yi.field++;
  gm = g_snes->ram[RR_YI_GAME_MODE];
  if (!s_rr_yi.stage_entered && (gm == 0x39u || gm == 0x0Bu)) {
    rr_yi_enter_target(gm);
    return;
  }
  if (s_rr_yi.stage_entered && !s_rr_yi.completed &&
      gm == 0x20u && g_snes->ram[RR_YI_CLEARED] == 0u) {
    rr_yi_enter_target(gm);
    return;
  }
  if (s_rr_yi.stage_entered && gm == 0x0Fu &&
      g_snes->ram[RR_YI_STAGE] == (uint8)s_rr_yi.target) {
    if (s_rr_yi.gameplay_fields < 30u) s_rr_yi.gameplay_fields++;
    if (s_rr_yi.gameplay_fields >= 30u) s_rr_yi.gameplay_seen = true;
  }
  if (s_rr_yi.auto_advance && !s_rr_yi.completed && s_rr_yi.gameplay_seen &&
      g_snes->ram[RR_YI_STAGE] == (uint8)s_rr_yi.target &&
      (gm == 0x10u || g_snes->ram[RR_YI_CLEARED] != 0u ||
       gm == 0x2Cu || gm == 0x2Eu)) {
    s_rr_yi.completed = true;
    printf("[rr_yi] level_complete\n");
    fflush(stdout);
  }
}

'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_tmnt4_step();
""",
        """  rr_tmnt4_step();
  rr_yi_step();
""",
    )


def patch_framework_background_controller_input(framework: pathlib.Path) -> None:
    """Honor RR_ALLOW_BACKGROUND_INPUT=0 when the user disables background controller input."""
    path = framework / "runner/src/desktop/host_main.c"
    source = path.read_text(encoding="utf-8")
    original = '  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");'
    replacement = (
        '  {\n'
        '    const char *rr_bg = getenv("RR_ALLOW_BACKGROUND_INPUT");\n'
        '    const char *rr_bg_val = (rr_bg && rr_bg[0] == \'0\' && rr_bg[1] == \'\\0\') ? "0" : "1";\n'
        '    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, rr_bg_val, SDL_HINT_OVERRIDE);\n'
        '  }'
    )
    count = source.count(original)
    if count != 1:
        raise RuntimeError(
            f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
        )
    path.write_text(source.replace(original, replacement), encoding="utf-8")


def patch_framework_audio_controller(framework: pathlib.Path) -> None:
    """Add live audio controller (master volume, loudness normalization, per-game boost, soft limiter)."""
    path = framework / "runner/src/desktop/host_main.c"
    source = path.read_text(encoding="utf-8")

    def replace_once_host(old: str, new: str) -> None:
        nonlocal source
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        source = source.replace(old, new, 1)

    replace_once_host(
        "#include <signal.h>",
        """#include <signal.h>
#include <math.h>""",
    )

    replace_once_host(
        "static uint32 g_win_flags = SDL_WINDOW_RESIZABLE;",
        """typedef struct {
  int inited;
  int controlled;
  int master_pct;
  int game_pct;
  int normalize;
  int muted;
  long long last_seq;
  unsigned poll_div;
  float norm_rms;
  float cur_gain;
} RrSnesAudioCtrl;
static RrSnesAudioCtrl s_rr_audio = { 0, 0, 70, 100, 1, 0, -1, 0, 0.145f, 1.0f };

static int rr_audio_clamp(int v, int lo, int hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

static void rr_audio_init(void) {
  if (s_rr_audio.inited) return;
  s_rr_audio.inited = 1;
  s_rr_audio.master_pct = 100;
  s_rr_audio.game_pct = 100;
  s_rr_audio.normalize = 0;
  s_rr_audio.muted = 0;
  s_rr_audio.norm_rms = 0.145f;
  s_rr_audio.cur_gain = 1.0f;
  const char *m = getenv("RR_AUDIO_MASTER");
  const char *g = getenv("RR_AUDIO_GAME");
  const char *nz = getenv("RR_AUDIO_NORMALIZE");
  const char *mu = getenv("RR_AUDIO_MUTE");
  const char *cf = getenv("RR_AUDIO_CONTROL_FILE");
  if (m || g || nz || mu || cf) {
    s_rr_audio.controlled = 1;
    s_rr_audio.normalize = 1;
    if (m && m[0]) s_rr_audio.master_pct = rr_audio_clamp(atoi(m), 0, 100);
    if (g && g[0]) s_rr_audio.game_pct = rr_audio_clamp(atoi(g), 0, 300);
    if (nz && nz[0]) s_rr_audio.normalize = atoi(nz) != 0 ? 1 : 0;
    if (mu && mu[0]) s_rr_audio.muted = atoi(mu) != 0 ? 1 : 0;
  }
}

static int rr_audio_is_active(void) {
  rr_audio_init();
  return s_rr_audio.controlled;
}

static float rr_audio_master_gain(int pct) {
  if (pct <= 0) return 0.0f;
  if (pct >= 100) return 1.0f;
  return powf((float)pct / 100.0f, 1.8f);
}

static float rr_audio_game_gain(int pct) {
  if (pct <= 0) return 0.0f;
  if (pct <= 100) return powf((float)pct / 100.0f, 1.6f);
  if (pct > 300) pct = 300;
  return 1.0f + ((float)(pct - 100) / 100.0f);
}

static void rr_audio_process_s16(int16 *pcm, size_t frames, int channels, int sample_rate) {
  rr_audio_init();
  if (!s_rr_audio.controlled || !pcm || frames == 0 || channels <= 0) return;
  size_t total = frames * (size_t)channels;
  double sum_sq = 0.0;
  for (size_t i = 0; i < total; ++i) {
    float x = (float)pcm[i] * (1.0f / 32768.0f);
    sum_sq += (double)(x * x);
  }
  float block_rms = sqrtf((float)(sum_sq / (double)total));
  float dt = (float)frames / (float)(sample_rate > 0 ? sample_rate : 32040);
  if (dt < 0.001f) dt = 0.001f;
  if (dt > 0.1f) dt = 0.1f;
  if (s_rr_audio.normalize && block_rms >= 0.008f) {
    float tau = (block_rms > s_rr_audio.norm_rms) ? 0.18f : 1.50f;
    float alpha = 1.0f - expf(-dt / tau);
    s_rr_audio.norm_rms += alpha * (block_rms - s_rr_audio.norm_rms);
  }
  float target_norm = 1.0f;
  if (s_rr_audio.normalize) {
    float denom = (s_rr_audio.norm_rms > 0.025f) ? s_rr_audio.norm_rms : 0.025f;
    target_norm = 0.145f / denom;
    if (target_norm < 0.25f) target_norm = 0.25f;
    if (target_norm > 5.00f) target_norm = 5.00f;
  }
  float target_gain = s_rr_audio.muted ? 0.0f
      : (target_norm * rr_audio_master_gain(s_rr_audio.master_pct) * rr_audio_game_gain(s_rr_audio.game_pct));
  float g0 = s_rr_audio.cur_gain;
  float slew = 1.0f - expf(-dt / 0.040f);
  float g1 = g0 + slew * (target_gain - g0);
  float g_step = (g1 - g0) / (float)frames;
  for (size_t f = 0; f < frames; ++f) {
    float gf = g0 + g_step * (float)f;
    for (int c = 0; c < channels; ++c) {
      size_t idx = f * (size_t)channels + (size_t)c;
      float y = ((float)pcm[idx] * (1.0f / 32768.0f)) * gf;
      float ay = fabsf(y);
      if (ay > 0.82f) {
        float ex = ay - 0.82f;
        float lim = 0.82f + 0.175f * (ex / (ex + 0.175f));
        y = (y < 0.0f) ? -lim : lim;
      }
      float sc = y * 32767.0f;
      long iv = (long)(sc >= 0.0f ? sc + 0.5f : sc - 0.5f);
      if (iv > 32767) iv = 32767;
      if (iv < -32768) iv = -32768;
      pcm[idx] = (int16)iv;
    }
  }
  s_rr_audio.cur_gain = g1;
}

static uint32 g_win_flags = SDL_WINDOW_RESIZABLE;""",
    )

    replace_once_host(
        "static SDL_mutex *g_audio_mutex;",
        """static SDL_mutex *g_audio_mutex;

static void rr_audio_poll_file(void) {
  rr_audio_init();
  if ((s_rr_audio.poll_div++ & 3u) != 0u) return;
  const char *cf = getenv("RR_AUDIO_CONTROL_FILE");
  if (!cf || !cf[0]) return;
  FILE *fp = fopen(cf, "rb");
  if (!fp) return;
  char buf[512];
  size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  buf[rd] = '\\0';
  long long seq = -1;
  int master = s_rr_audio.master_pct;
  int game = s_rr_audio.game_pct;
  int norm = s_rr_audio.normalize;
  int muted = s_rr_audio.muted;
  char file_gid[128] = "";
  const char *env_gid = getenv("RR_AUDIO_GAME_ID");
  char *p = buf;
  while (p && *p) {
    char *nl = strchr(p, '\\n');
    if (nl) *nl = '\\0';
    char *cr = strchr(p, '\\r');
    if (cr) *cr = '\\0';
    if (strncmp(p, "seq=", 4) == 0) seq = strtoll(p + 4, NULL, 10);
    else if (strncmp(p, "master=", 7) == 0) master = rr_audio_clamp(atoi(p + 7), 0, 100);
    else if (strncmp(p, "game=", 5) == 0) game = rr_audio_clamp(atoi(p + 5), 0, 300);
    else if (strncmp(p, "normalize=", 10) == 0) norm = atoi(p + 10) != 0 ? 1 : 0;
    else if (strncmp(p, "muted=", 6) == 0) muted = atoi(p + 6) != 0 ? 1 : 0;
    else if (strncmp(p, "game_id=", 8) == 0) snprintf(file_gid, sizeof(file_gid), "%s", p + 8);
    p = nl ? (nl + 1) : NULL;
  }
  if (seq >= 0 && seq != s_rr_audio.last_seq) {
    int locked = g_audio_mutex && snesrecomp_sdl_lock_mutex(g_audio_mutex);
    s_rr_audio.last_seq = seq;
    s_rr_audio.controlled = 1;
    s_rr_audio.master_pct = master;
    s_rr_audio.normalize = norm;
    s_rr_audio.muted = muted;
    if (!file_gid[0] || (env_gid && env_gid[0] && strcmp(file_gid, env_gid) == 0))
      s_rr_audio.game_pct = game;
    if (locked) SDL_UnlockMutex(g_audio_mutex);
  }
}""",
    )

    replace_once_host(
        """        RtlRenderAudio((int16 *)g_audiobuffer, g_frames_per_block, g_audio_channels);
        if (dsp_available(g_snes->apu->dsp) < 4)""",
        """        RtlRenderAudio((int16 *)g_audiobuffer, g_frames_per_block, g_audio_channels);
        rr_audio_process_s16((int16 *)g_audiobuffer, (size_t)g_frames_per_block,
                             (int)g_audio_channels, (int)g_config.audio_freq);
        if (dsp_available(g_snes->apu->dsp) < 4)""",
    )

    replace_once_host(
        "    if (g_sdl_audio_mixer_volume == SNESRECOMP_SDL_MIX_MAXVOLUME) {",
        "    if (rr_audio_is_active() || g_sdl_audio_mixer_volume == SNESRECOMP_SDL_MIX_MAXVOLUME) {",
    )

    replace_once_host(
        "    OverlaySelftestPadMainTick(frameCtr);",
        "    OverlaySelftestPadMainTick(frameCtr);\n    rr_audio_poll_file();",
    )

    replace_once_host(
        """static void HandleVolumeAdjustment(int volume_adjustment) {
  g_config.volume = IntMin(IntMax(0, g_config.volume + volume_adjustment * 5), 100);
  ApplyVolume();
  g_config_dirty = true;
  /* The bar at the right edge of the frame, for a moment. */
  snes_osd_note_volume(g_config.volume);
}""",
        """static void HandleVolumeAdjustment(int volume_adjustment) {
  if (rr_audio_is_active()) {
    int locked = g_audio_mutex && snesrecomp_sdl_lock_mutex(g_audio_mutex);
    s_rr_audio.master_pct = rr_audio_clamp(s_rr_audio.master_pct + volume_adjustment * 5, 0, 100);
    s_rr_audio.muted = 0;
    int shown = s_rr_audio.master_pct;
    if (locked) SDL_UnlockMutex(g_audio_mutex);
    snes_osd_note_volume(shown);
    return;
  }
  g_config.volume = IntMin(IntMax(0, g_config.volume + volume_adjustment * 5), 100);
  ApplyVolume();
  g_config_dirty = true;
  /* The bar at the right edge of the frame, for a moment. */
  snes_osd_note_volume(g_config.volume);
}""",
    )

    path.write_text(source, encoding="utf-8")


def patch_framework_invincibility(framework: pathlib.Path) -> None:
    """Apply live WRAM invincibility holds from RR_INVINCIBILITY_CONTROL_FILE / RR_INVINCIBILITY_HOLDS."""
    path = framework / "runner" / "src" / "desktop" / "host_main.c"
    source = path.read_text(encoding="utf-8")
    if "/* retro-roulette-snes-invincibility */" in source:
        return

    def replace_once_host(old: str, new: str) -> None:
        nonlocal source
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one invincibility patch site in {path}, found {count}"
            )
        source = source.replace(old, new, 1)

    replace_once_host(
        "static int rr_audio_is_active(void) {",
        r"""/* retro-roulette-snes-invincibility */
typedef struct {
  uint32 addr;
  uint8 val;
} RrSnesInvincHold;

static struct {
  int inited;
  long long last_seq;
  unsigned poll_div;
  int count;
  RrSnesInvincHold holds[16];
} s_rr_invinc = { 0, -1, 0, 0, {{0, 0}} };

static void rr_invinc_parse(const char *spec) {
  s_rr_invinc.count = 0;
  if (!spec || !*spec) return;
  const char *p = spec;
  while (*p && s_rr_invinc.count < 16) {
    while (*p == ',' || *p == ' ' || *p == '\t') p++;
    if (!*p) break;
    char *colon = NULL;
    unsigned long addr = strtoul(p, &colon, 16);
    if (!colon || *colon != ':') break;
    char *end = NULL;
    unsigned long val = strtoul(colon + 1, &end, 16);
    if (end == colon + 1) break;
    s_rr_invinc.holds[s_rr_invinc.count].addr = (uint32)(addr & 0x1FFFFu);
    s_rr_invinc.holds[s_rr_invinc.count].val = (uint8)(val & 0xFFu);
    s_rr_invinc.count++;
    p = end;
  }
}

static void rr_invinc_tick(void) {
  if (!s_rr_invinc.inited) {
    s_rr_invinc.inited = 1;
    rr_invinc_parse(getenv("RR_INVINCIBILITY_HOLDS"));
  }
  if ((s_rr_invinc.poll_div++ & 7u) == 0u) {
    const char *cf = getenv("RR_INVINCIBILITY_CONTROL_FILE");
    if (cf && cf[0]) {
      FILE *fp = fopen(cf, "rb");
      if (fp) {
        char buf[512];
        size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
        fclose(fp);
        buf[rd] = '\0';
        long long seq = -1;
        const char *holds = NULL;
        char *p = buf;
        while (p && *p) {
          char *nl = strchr(p, '\n');
          if (nl) *nl = '\0';
          char *cr = strchr(p, '\r');
          if (cr) *cr = '\0';
          if (strncmp(p, "seq=", 4) == 0) seq = strtoll(p + 4, NULL, 10);
          else if (strncmp(p, "holds=", 6) == 0) holds = p + 6;
          p = nl ? (nl + 1) : NULL;
        }
        if (seq >= 0 && seq != s_rr_invinc.last_seq) {
          s_rr_invinc.last_seq = seq;
          rr_invinc_parse(holds ? holds : "");
        }
      }
    }
  }
  if (g_snes && g_snes->ram) {
    for (int i = 0; i < s_rr_invinc.count; ++i) {
      g_snes->ram[s_rr_invinc.holds[i].addr] = s_rr_invinc.holds[i].val;
    }
  }
}

static int rr_audio_is_active(void) {""",
    )

    replace_once_host(
        "    rr_audio_poll_file();",
        "    rr_audio_poll_file();\n    rr_invinc_tick();",
    )

    path.write_text(source, encoding="utf-8")


def patch_framework_super_bomberman_host(framework: pathlib.Path) -> None:
    """Hosted Super Bomberman 1-5: stage select and clear signals.

    Each title is strictly gated on its own RR_SB*_TARGET_STAGE environment
    variable and registers g_rr_host_store_filter only when active:
      - SB1: 48 stages (0x00..0x2F = 1-1..6-8) via $7E:00A4 after $0D10==0x31
      - SB2: 40 stages (0x10..0x57 = 1-1..5-8) via $7E:001A ($CC:142C 0->0x10)
      - SB3: 60 stages (0x0B..0x46) via $7E:0361 after $0361==0x02
      - SB4: 38 stages (0x00..0x25) via $7E:0092 after $01A4==0x30
      - SB5: 100 stages (0x0D..0x70) via $7E:1046 and $7E:1036 zone index
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    module = r'''/* ── Retro Roulette: hosted Super Bomberman 1–5 ───────────────────────── */

#define RR_SB_PAD_START 0x0008u
#define RR_SB_PAD_A     0x0100u

static int rr_sb_env_flag(const char *name) {
  const char *v = getenv(name);
  if (!v || !*v) return 0;
  return strcmp(v, "0") != 0 && strcmp(v, "false") != 0 &&
         strcmp(v, "no") != 0 && strcmp(v, "off") != 0;
}

/* ── Super Bomberman (USA) ──────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool saw_title;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_sb1 = { 0, false, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_sb1_store_filter(int off, uint8 value) {
  if (!s_rr_sb1.warped && s_rr_sb1.saw_title && off == 0x00A4 && value == 0x00u) {
    s_rr_sb1.warped = true;
    s_rr_sb1.stage_entered = true;
    fprintf(stderr, "[rr_sb1] warped to 0x%02X at field=%llu\n",
            s_rr_sb1.target, (unsigned long long)s_rr_sb1.field);
    fflush(stderr);
    return (uint8)s_rr_sb1.target;
  }
  return value;
}

static void rr_sb1_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_sb1.loaded) return;
  s_rr_sb1.loaded = 1;
  env = getenv("RR_SB1_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0 || parsed > 0x2FL) return;
  s_rr_sb1.target = (int)parsed;
  s_rr_sb1.enabled = true;
  s_rr_sb1.auto_advance = rr_sb_env_flag("RR_SB1_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_sb1_store_filter;
  fprintf(stderr, "[rr_sb1] target=0x%02X auto_advance=%d\n",
          s_rr_sb1.target, s_rr_sb1.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_sb1_boot_press(void) {
  rr_sb1_load();
  if (!s_rr_sb1.enabled || s_rr_sb1.warped || s_rr_sb1.stage_entered) return 0u;
  if (s_rr_sb1.field < 120ull || s_rr_sb1.field >= 2400ull) return 0u;
  return ((s_rr_sb1.field - 120ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sb1_step(void) {
  rr_sb1_load();
  if (!s_rr_sb1.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sb1.field++;
  if (!s_rr_sb1.warped &&
      g_snes->ram[0x00A4] == 0x31u && g_snes->ram[0x0D10] == 0x31u) {
    s_rr_sb1.saw_title = true;
  }
  if (!s_rr_sb1.warped && s_rr_sb1.saw_title &&
      g_snes->ram[0x00A4] <= 0x2Fu && g_snes->ram[0x0D10] <= 0x2Fu) {
    s_rr_sb1.stage_entered = true;
  }
  if (s_rr_sb1.warped && !s_rr_sb1.completed) {
    uint8 stg = g_snes->ram[0x00A4];
    uint8 mode = g_snes->ram[0x0D10];
    if (stg == (uint8)s_rr_sb1.target && mode != 0x31u) {
      if (s_rr_sb1.gameplay_fields < 1000u) s_rr_sb1.gameplay_fields++;
    }
    if (s_rr_sb1.gameplay_fields >= 30u && s_rr_sb1.auto_advance &&
        (stg == (uint8)(s_rr_sb1.target + 1) ||
         (s_rr_sb1.target == 0x2F && g_snes->ram[0x0D10] == 0x34u))) {
      s_rr_sb1.completed = true;
      printf("[rr_sb1] level_complete\n");
      fflush(stdout);
    }
  }
}

/* ── Super Bomberman 2 (USA) ────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_sb2 = { 0, false, false, false, false, false, -1, 0, 0 };

static bool rr_sb2_valid_target(long v) {
  long w = v >> 4, a = v & 0x0FL;
  return w >= 1 && w <= 5 && a >= 0 && a <= 7;
}

static uint8 rr_sb2_store_filter(int off, uint8 value) {
  if (!s_rr_sb2.warped && off == 0x001A && value == 0x10u) {
    s_rr_sb2.warped = true;
    s_rr_sb2.stage_entered = true;
    fprintf(stderr, "[rr_sb2] warped to 0x%02X at field=%llu\n",
            s_rr_sb2.target, (unsigned long long)s_rr_sb2.field);
    fflush(stderr);
    return (uint8)s_rr_sb2.target;
  }
  return value;
}

static void rr_sb2_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_sb2.loaded) return;
  s_rr_sb2.loaded = 1;
  env = getenv("RR_SB2_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || !rr_sb2_valid_target(parsed)) return;
  s_rr_sb2.target = (int)parsed;
  s_rr_sb2.enabled = true;
  s_rr_sb2.auto_advance = rr_sb_env_flag("RR_SB2_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_sb2_store_filter;
  fprintf(stderr, "[rr_sb2] target=0x%02X auto_advance=%d\n",
          s_rr_sb2.target, s_rr_sb2.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_sb2_boot_press(void) {
  rr_sb2_load();
  if (!s_rr_sb2.enabled || s_rr_sb2.warped || s_rr_sb2.stage_entered) return 0u;
  if (s_rr_sb2.field < 120ull || s_rr_sb2.field >= 2400ull) return 0u;
  return ((s_rr_sb2.field - 120ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sb2_step(void) {
  rr_sb2_load();
  if (!s_rr_sb2.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sb2.field++;
  if (s_rr_sb2.warped && !s_rr_sb2.completed) {
    uint8 stg = g_snes->ram[0x001A];
    uint8 flg_lo = g_snes->ram[0x00B9];
    uint8 flg_hi = g_snes->ram[0x00BA];
    /* $7E:8002 bit $4000 ($8003 & 0x40) is set on stage/boss clear and stays
     * zero on player death or game over (both paths set $00BA |= 0x08). */
    bool stage_won = (g_snes->ram[0x8003] & 0x40u) != 0u;
    if (stg == (uint8)s_rr_sb2.target && (flg_lo & 0x01u) != 0u) {
      if (s_rr_sb2.gameplay_fields < 1000u) s_rr_sb2.gameplay_fields++;
    }
    if (s_rr_sb2.gameplay_fields >= 30u && s_rr_sb2.auto_advance &&
        stage_won && (flg_hi & 0x10u) == 0u &&
        ((flg_hi & 0x08u) != 0u ||
         (stg != (uint8)s_rr_sb2.target && stg != 0u))) {
      s_rr_sb2.completed = true;
      printf("[rr_sb2] level_complete\n");
      fflush(stdout);
    }
  }
}

/* ── Super Bomberman 3 (Japan) ──────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool all_substages;
  bool saw_title;
  bool warped;
  bool stage_entered;
  bool saw_enemies;
  bool completed;
  int target;
  int goal_stage;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_sb3 = { 0, false, false, false, false, false, false, false, false, -1, -1, 0, 0 };

static int rr_sb3_world_end(int stg) {
  if (stg <= 0x11) return 0x11;
  if (stg <= 0x1A) return 0x1A;
  if (stg <= 0x24) return 0x24;
  if (stg <= 0x30) return 0x30;
  if (stg <= 0x3E) return 0x3E;
  return 0x46;
}

/* The stage cell ($7E:0361) carries a world number, not a stage number, and the
 * same byte is written from several places: the attract demo advancing, the
 * player leaving a level, the boot code setting up. Rewriting the *first* 0x0B
 * after the title screen therefore did not reliably arrive at "start of world 1"
 * -- it arrived at whatever the program was doing at that instant. When it
 * landed between two writes of the same transition the game resumed with a
 * half-set-up world, which presents exactly as the reported corruption: parts of
 * the map drawn from the wrong tile bank, black where a plane was never rebuilt.
 *
 * The filter now also requires the title to have been left (so the write is a
 * real transition out of the menu), the warp to still be pending, and the
 * incoming value to be the one the progression actually writes. Nothing else in
 * the machine's memory is touched. */
#define RR_SB3_WORLD1_ENTRY 0x0Bu

static uint8 rr_sb3_store_filter(int off, uint8 value) {
  if (!s_rr_sb3.warped && s_rr_sb3.saw_title && off == 0x0361 &&
      value == RR_SB3_WORLD1_ENTRY) {
    s_rr_sb3.warped = true;
    s_rr_sb3.stage_entered = true;
    fprintf(stderr, "[rr_sb3] warped to 0x%02X at field=%llu\n",
            s_rr_sb3.target, (unsigned long long)s_rr_sb3.field);
    fflush(stderr);
    return (uint8)s_rr_sb3.target;
  }
  return value;
}

static void rr_sb3_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_sb3.loaded) return;
  s_rr_sb3.loaded = 1;
  env = getenv("RR_SB3_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0x0BL || parsed > 0x46L) return;
  s_rr_sb3.target = (int)parsed;
  s_rr_sb3.all_substages = rr_sb_env_flag("RR_SB3_ALL_SUBSTAGES") != 0;
  s_rr_sb3.goal_stage = s_rr_sb3.all_substages
      ? rr_sb3_world_end(s_rr_sb3.target) : s_rr_sb3.target;
  s_rr_sb3.enabled = true;
  s_rr_sb3.auto_advance = rr_sb_env_flag("RR_SB3_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_sb3_store_filter;
  fprintf(stderr, "[rr_sb3] target=0x%02X goal=0x%02X all_substages=%d auto_advance=%d\n",
          s_rr_sb3.target, s_rr_sb3.goal_stage,
          s_rr_sb3.all_substages ? 1 : 0, s_rr_sb3.auto_advance ? 1 : 0);
  fflush(stderr);
}

/* How long the intro may be pressed before the module gives up and lets the
 * game sit on its title screen.
 *
 * The other Bomberman titles stop at 2400 fields because that is longer than
 * their intros take. Super Bomberman 3 never reached it: its title screen does
 * not always accept Start, and the module pressed blindly on -- up to forty
 * seconds of synthetic Start, including any pause screen that came later. A
 * press that lands on the in-game pause menu opens the player's inventory,
 * which keeps its own cursor and its own copy of the world; resuming from there
 * with the stage cell having been rewritten is how a level comes back with
 * black regions and sprite blocks in the wrong place. "Sometimes" is this: the
 * corruption appears when the intro dragged past field 120 and Start found a
 * menu instead of the logo. */
#define RR_SB3_PRESS_LAST_FIELD 600ull

uint32 rr_sb3_boot_press(void) {
  rr_sb3_load();
  if (!s_rr_sb3.enabled || s_rr_sb3.warped || s_rr_sb3.stage_entered) return 0u;
  if (s_rr_sb3.field < 120ull || s_rr_sb3.field >= RR_SB3_PRESS_LAST_FIELD) return 0u;
  /* A stage is actually running: whoever is being waited for has arrived, and
   * another synthetic press would land in gameplay. $035F is the level the
   * machine is playing; outside a level it is not yet the target. */
  if (g_snes && g_snes->ram && s_rr_sb3.target >= 0 &&
      g_snes->ram[0x035F] == (uint8)s_rr_sb3.target) {
    s_rr_sb3.stage_entered = true;
    return 0u;
  }
  return ((s_rr_sb3.field - 120ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sb3_step(void) {
  rr_sb3_load();
  if (!s_rr_sb3.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sb3.field++;
  if (!s_rr_sb3.warped && g_snes->ram[0x0361] == 0x02u) {
    s_rr_sb3.saw_title = true;
  }
  if (s_rr_sb3.warped && !s_rr_sb3.completed) {
    uint8 stg = g_snes->ram[0x0361];
    uint8 cur = g_snes->ram[0x035F];
    if (stg >= (uint8)s_rr_sb3.target && stg <= (uint8)s_rr_sb3.goal_stage && cur == stg) {
      if (s_rr_sb3.gameplay_fields < 1000u) s_rr_sb3.gameplay_fields++;
      if (stg == (uint8)s_rr_sb3.goal_stage && g_snes->ram[0x034D] > 0u) {
        s_rr_sb3.saw_enemies = true;
      }
    }
    if (s_rr_sb3.gameplay_fields >= 30u && s_rr_sb3.auto_advance &&
        ((s_rr_sb3.goal_stage < 0x46 && stg == (uint8)(s_rr_sb3.goal_stage + 1)) ||
         (s_rr_sb3.goal_stage == 0x46 && s_rr_sb3.saw_enemies &&
          g_snes->ram[0x034D] == 0u && stg != 0x46u && stg != 0x02u))) {
      s_rr_sb3.completed = true;
      printf("[rr_sb3] level_complete\n");
      fflush(stdout);
    }
  }
}

/* ── Super Bomberman 4 (Japan) ──────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool saw_title;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_sb4 = { 0, false, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_sb4_store_filter(int off, uint8 value) {
  if (!s_rr_sb4.warped && s_rr_sb4.saw_title && off == 0x0092 && value == 0x00u) {
    s_rr_sb4.warped = true;
    s_rr_sb4.stage_entered = true;
    fprintf(stderr, "[rr_sb4] warped to 0x%02X at field=%llu\n",
            s_rr_sb4.target, (unsigned long long)s_rr_sb4.field);
    fflush(stderr);
    return (uint8)s_rr_sb4.target;
  }
  return value;
}

static void rr_sb4_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_sb4.loaded) return;
  s_rr_sb4.loaded = 1;
  env = getenv("RR_SB4_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0 || parsed > 0x25L) return;
  s_rr_sb4.target = (int)parsed;
  s_rr_sb4.enabled = true;
  s_rr_sb4.auto_advance = rr_sb_env_flag("RR_SB4_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_sb4_store_filter;
  fprintf(stderr, "[rr_sb4] target=0x%02X auto_advance=%d\n",
          s_rr_sb4.target, s_rr_sb4.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_sb4_boot_press(void) {
  rr_sb4_load();
  if (!s_rr_sb4.enabled || s_rr_sb4.warped || s_rr_sb4.stage_entered) return 0u;
  if (s_rr_sb4.field < 120ull || s_rr_sb4.field >= 2400ull) return 0u;
  return ((s_rr_sb4.field - 120ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sb4_step(void) {
  rr_sb4_load();
  if (!s_rr_sb4.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sb4.field++;
  if (!s_rr_sb4.warped && g_snes->ram[0x01A4] == 0x30u) {
    s_rr_sb4.saw_title = true;
  }
  if (s_rr_sb4.warped && !s_rr_sb4.completed) {
    uint8 stg = g_snes->ram[0x0092];
    uint8 sub = g_snes->ram[0x021A];
    if (stg == (uint8)s_rr_sb4.target && sub != 0x05u) {
      if (s_rr_sb4.gameplay_fields < 1000u) s_rr_sb4.gameplay_fields++;
    }
    if (s_rr_sb4.gameplay_fields >= 30u && s_rr_sb4.auto_advance &&
        (stg == (uint8)(s_rr_sb4.target + 1) ||
         (s_rr_sb4.target == 0x25 && sub == 0x05u))) {
      s_rr_sb4.completed = true;
      printf("[rr_sb4] level_complete\n");
      fflush(stdout);
    }
  }
}

/* ── Super Bomberman 5 (Japan) ──────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool saw_title;
  bool warped;
  bool zone_set;
  bool stage_entered;
  bool completed;
  int target;
  int target_zone;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_sb5 = { 0, false, false, false, false, false, false, false, -1, 0, 0, 0 };

static int rr_sb5_zone_for_stage(int stg) {
  if ((stg >= 0x0D && stg <= 0x1B) || stg == 0x67) return 0;
  if ((stg >= 0x1C && stg <= 0x2A) || stg == 0x68 || stg == 0x69) return 1;
  if ((stg >= 0x2B && stg <= 0x39) || stg == 0x6A || stg == 0x6B) return 2;
  if ((stg >= 0x3A && stg <= 0x48) || (stg >= 0x6C && stg <= 0x6E)) return 3;
  if ((stg >= 0x4C && stg <= 0x50) || (stg >= 0x54 && stg <= 0x57) ||
      (stg >= 0x5B && stg <= 0x5F) || (stg >= 0x63 && stg <= 0x66) ||
      stg == 0x70) {
    return 5;
  }
  return 4;
}

static uint8 rr_sb5_store_filter(int off, uint8 value) {
  if (!s_rr_sb5.warped && (s_rr_sb5.saw_title || s_rr_sb5.field >= 900ull) &&
      off == 0x1046 && value == 0x0Du) {
    s_rr_sb5.warped = true;
    fprintf(stderr, "[rr_sb5] warped to 0x%02X (zone %d) at field=%llu\n",
            s_rr_sb5.target, s_rr_sb5.target_zone,
            (unsigned long long)s_rr_sb5.field);
    fflush(stderr);
    return (uint8)s_rr_sb5.target;
  }
  if (s_rr_sb5.warped && !s_rr_sb5.zone_set && off == 0x1036 && value == 0x00u) {
    s_rr_sb5.zone_set = true;
    return (uint8)s_rr_sb5.target_zone;
  }
  return value;
}

static void rr_sb5_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_sb5.loaded) return;
  s_rr_sb5.loaded = 1;
  env = getenv("RR_SB5_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0x0DL || parsed > 0x70L) return;
  s_rr_sb5.target = (int)parsed;
  s_rr_sb5.target_zone = rr_sb5_zone_for_stage(s_rr_sb5.target);
  s_rr_sb5.enabled = true;
  s_rr_sb5.auto_advance = rr_sb_env_flag("RR_SB5_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_sb5_store_filter;
  fprintf(stderr, "[rr_sb5] target=0x%02X zone=%d auto_advance=%d\n",
          s_rr_sb5.target, s_rr_sb5.target_zone, s_rr_sb5.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_sb5_boot_press(void) {
  rr_sb5_load();
  if (!s_rr_sb5.enabled || s_rr_sb5.stage_entered) return 0u;
  if (s_rr_sb5.warped && g_snes && g_snes->ram &&
      g_snes->ram[0x1031] == (uint8)s_rr_sb5.target) {
    s_rr_sb5.stage_entered = true;
    return 0u;
  }
  if (s_rr_sb5.field < 120ull) return 0u;
  if ((s_rr_sb5.field - 120ull) % 45ull >= 6ull) return 0u;
  return ((s_rr_sb5.field - 120ull) % 90ull < 45ull) ? RR_SB_PAD_START : RR_SB_PAD_A;
}

static void rr_sb5_step(void) {
  rr_sb5_load();
  if (!s_rr_sb5.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sb5.field++;
  if (!s_rr_sb5.saw_title && g_snes->ram[0x1031] == 0x02u) {
    s_rr_sb5.saw_title = true;
  }
  if (s_rr_sb5.warped && !s_rr_sb5.stage_entered &&
      g_snes->ram[0x1031] == (uint8)s_rr_sb5.target) {
    s_rr_sb5.stage_entered = true;
  }
  if (s_rr_sb5.stage_entered && !s_rr_sb5.completed) {
    uint8 stg = g_snes->ram[0x1046];
    uint8 r102f = g_snes->ram[0x102F];
    uint8 r1031 = g_snes->ram[0x1031];
    uint8 d1a = g_snes->ram[0x1D1A];
    /* $C5:3B33 sets $1031 = $08 on Game Over ($1D23 < 0). Reset gameplay_fields
     * so choosing NO to return to map/title cannot count as a stage clear. */
    if (r1031 == 0x08u) {
      s_rr_sb5.gameplay_fields = 0u;
      return;
    }
    if (stg == (uint8)s_rr_sb5.target && r1031 == (uint8)s_rr_sb5.target &&
        (d1a & 0x40u) != 0u) {
      if (s_rr_sb5.gameplay_fields < 1000u) s_rr_sb5.gameplay_fields++;
    }
    if (s_rr_sb5.gameplay_fields >= 30u && s_rr_sb5.auto_advance) {
      /* Clear signals from Super Bomberman 5 ROM:
       * - $7E:6253 == 0x01: stage/boss clear fanfare ($C1:1683, $C3:438A, $C5:6DED)
       * - $1031 / $102F / $1046 != target in 0x0D..0x73: exited via door to next
       *   room ($C2:0C29 writes $1031 and $C5:3C02 copies $1031->$102F while $1046
       *   stays at the entry stage!)
       * - $1031 == 0x02 / 0xAA / 0x74..0xFE (excluding 0xA9 title): map/ending/cutscene */
      bool clear_fanfare = (g_snes->ram[0x6253] == 0x01u);
      bool door_next_stage =
          ((r1031 != (uint8)s_rr_sb5.target && r1031 >= 0x0Du && r1031 <= 0x73u) ||
           (r102f != (uint8)s_rr_sb5.target && r102f >= 0x0Du && r102f <= 0x73u) ||
           (stg != (uint8)s_rr_sb5.target && stg >= 0x0Du && stg <= 0x73u));
      bool exited_won = (r1031 == 0x02u || r1031 == 0xAAu ||
                         (r1031 >= 0x74u && r1031 != 0xA9u));
      if (clear_fanfare || door_next_stage || exited_won) {
        s_rr_sb5.completed = true;
        printf("[rr_sb5] level_complete\n");
        fflush(stdout);
      }
    }
  }
}

'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_yi_step();
""",
        """  rr_yi_step();
  rr_sb1_step();
  rr_sb2_step();
  rr_sb3_step();
  rr_sb4_step();
  rr_sb5_step();
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """uint32 rr_yi_boot_press(void);
uint32 rr_boot_press(void) {
  unsigned tap;
  const uint32 tmnt = rr_tmnt4_boot_press();
  if (tmnt) return tmnt;
  const uint32 yi = rr_yi_boot_press();
  if (yi) return yi;""",
        """uint32 rr_yi_boot_press(void);
uint32 rr_sb1_boot_press(void);
uint32 rr_sb2_boot_press(void);
uint32 rr_sb3_boot_press(void);
uint32 rr_sb4_boot_press(void);
uint32 rr_sb5_boot_press(void);
uint32 rr_boot_press(void) {
  unsigned tap;
  const uint32 tmnt = rr_tmnt4_boot_press();
  if (tmnt) return tmnt;
  const uint32 yi = rr_yi_boot_press();
  if (yi) return yi;
  const uint32 sb1 = rr_sb1_boot_press();
  if (sb1) return sb1;
  const uint32 sb2 = rr_sb2_boot_press();
  if (sb2) return sb2;
  const uint32 sb3 = rr_sb3_boot_press();
  if (sb3) return sb3;
  const uint32 sb4 = rr_sb4_boot_press();
  if (sb4) return sb4;
  const uint32 sb5 = rr_sb5_boot_press();
  if (sb5) return sb5;""",
    )


def _console_effects_source() -> str:
    """The portable effect runtime every C console runner embeds.

    It lives in the repo rather than in this file so the launcher can hash it
    into the build flavour and so the Genesis helper can embed the very same
    text. One runtime, two consoles, one thing to keep correct.
    """
    return (pathlib.Path(__file__).resolve().parent / "runner_effects_console.c").read_text(
        encoding="utf-8")


def patch_framework_viewer_effects(framework: pathlib.Path) -> None:
    """Drive viewer effects inside the SNES runner: pixels, pace and the pad.

    The launcher could already write the effect it wanted (effects-live.cfg); no
    runner was ever told where that file was, and the SNES runner had no code to
    read it. Three hooks, each an exact single-occurrence anchor so a moved
    pinned upstream fails closed instead of patching the wrong loop:

      rr_fx_pass_here()  in DrawPpuFrameWithPerf, on the buffer about to be
                         uploaded -- zoom, shake, pixelate and ink
      WaitUntil          the presenter's own deadline wait -- slow motion
      rr_fx_shift()      on the pad word the guest is about to receive

    Pixels are transformed in the presenter's staging buffer, never in the PPU's
    renderBuffer and never in the guest's state, so a screenshot, a hash
    comparison and the framework's frame-blend reference all still see the
    machine's real picture.
    """
    effects_c = framework / "runner/src/desktop/rr_viewer_effects.c"
    effects_c.parent.mkdir(parents=True, exist_ok=True)
    header = ("/* Generated from scripts/runner_effects_console.c by "
              "scripts/build_snes.py. Edit the repo copy, not this. */\n")
    effects_c.write_text(header + _console_effects_source(), encoding="utf-8")

    path = framework / "runner/src/desktop/host_main.c"
    text = path.read_text(encoding="utf-8")

    def replace_once(old: str, new: str) -> None:
        nonlocal text
        count = text.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site "
                f"in {path}, found {count}")
        text = text.replace(old, new, 1)

    replace_once(
        '#include "snes_runahead.h"',
        '#include "snes_runahead.h"\n'
        '\n'
        '/* Retro Roulette viewer effects. Textually included so the runtime keeps\n'
        ' * its own state and scratch buffers static, and needs no build-system\n'
        ' * change: the framework CMake lists this host, not a new translation unit. */\n'
        'static long rr_fx_frame_counter;\n'
        '/* Retro Roulette: hold the capture name here as well as in the runtime.\n'
        ' * The helper below is defined by the runtime, but the includes that bring\n'
        ' * <stdlib.h> for getenv() are the host\'s business -- see rr_capture_title. */\n'
        '/* The runtime cannot pick its own clock: it is included after <time.h>\n'
        ' * has been, so a POSIX feature request inside it is too late. SDL_GetTicks()\n'
        ' * is a plain millisecond count from library init, which is what an effect\n'
        ' * deadline needs; it is also already used throughout this host.\n'
        ' *\n'
        ' * MonotonicSeconds() is deliberately NOT used here. It is a static function\n'
        ' * defined much further down (line ~288), so a macro that calls it from this\n'
        ' * include point expands where the declaration does not yet exist: the call\n'
        ' * is then implicitly `int()` and collides with the real `double(void)`. That\n'
        ' * is a hard error under GCC 14+ and C23, and it broke every SNES build whose\n'
        ' * framework cache was rebuilt. */\n'
        '#define RR_FX_NOW_MS() ((long long)SDL_GetTicks())\n'
        '#include "rr_viewer_effects.c"\n',
    )

    # Nail the name onto the window once it exists.
    #
    # Setting g_window_title is not the same as setting the window's title: the
    # window is created from that string, but the SDL backend and the in-game
    # launcher both own the caption afterwards, and the launcher puts its own
    # back when it closes. A capture source matches the live caption, so the
    # constant name has to be re-applied to the real window rather than trusted
    # to survive in a buffer. `window` is assigned by the create call just above
    # and is the only SDL_Window this host makes.
    replace_once(
        "  g_window = window;\n  SDL_SetWindowHitTest(window, HitTestCallback, NULL);",
        "  g_window = window;\n"
        "  /* Retro Roulette: hold the capture name on the real window, not just in\n"
        "   * the buffer it was created from -- the launcher restores its own\n"
        "   * caption when it closes. No-op unless the launcher set a name. */\n"
        "  {\n"
        "    const char *rr_cap = rr_capture_title(g_window_title);\n"
        "    if (rr_cap && rr_cap != g_window_title)\n"
        "      SDL_SetWindowTitle(window, rr_cap);\n"
        "  }\n"
        "  SDL_SetWindowHitTest(window, HitTestCallback, NULL);",
    )

    replace_once(
        "  ProfileEnd(kProfileCompose, profile_start);\n"
        "  profile_start = ProfileStart();\n"
        "  g_renderer_funcs.EndDraw();",
        "  /* Retro Roulette viewer effects. Presentation-only, and deliberately\n"
        "   * NOT immediately after the draw: this tree optionally blends the\n"
        "   * frame (recomp_frame_blend_apply), keeps a frozen copy for overlays,\n"
        "   * composites its OSD and writes a frame dump, and the blend and the\n"
        "   * frozen copy both read pixel_buffer. Filtering before them would feed\n"
        "   * a pixelated frame into the blend reference and into the backdrop an\n"
        "   * overlay shows, so a filter could outlive its own deadline. Here is\n"
        "   * after all of that and immediately before the texture upload. */\n"
        "  rr_fx_frame((uint32 *)pixel_buffer, (size_t)(pitch / 4),\n"
        "              g_snes_width * render_scale, g_snes_height * render_scale,\n"
        "              rr_fx_frame_counter++);\n"
        "  ProfileEnd(kProfileCompose, profile_start);\n"
        "  profile_start = ProfileStart();\n"
        "  g_renderer_funcs.EndDraw();",
    )

    replace_once(
        "static void WaitUntil(double deadline) {\n"
        "  double profile_start = ProfileStart();",
        "static void WaitUntil(double deadline) {\n"
        "  double profile_start = ProfileStart();\n"
        "  /* Retro Roulette slow motion: stretch the wait, not the machine. The\n"
        "   * factor is applied to the interval actually being waited out, so a\n"
        "   * decoupled presentation clock is slowed by the same percentage. */\n"
        "  {\n"
        "    const double rr_fx_now = MonotonicSeconds();\n"
        "    const double rr_fx_factor = rr_fx_pace_factor(rr_fx_frame_counter);\n"
        "    if (rr_fx_factor > 1.0 && deadline > rr_fx_now)\n"
        "      deadline = rr_fx_now + (deadline - rr_fx_now) * rr_fx_factor;\n"
        "  }",
    )

    # The window title. OBS matches a capture source by title, and each runner
    # names its window differently; RR_WINDOW_TITLE gives every console the same
    # window name to capture on.
    #
    # Two settings, because the host has two titles and for a long time only one
    # of them was renamed. `g_window_title` is what the gameplay window is
    # created with; `g_launcher_title` is the in-game launcher, which is a
    # separate window created by recomp_launcher_run_window(). Renaming only the
    # first left the second still reading "<game> — Launcher", so a capture
    # source locked to the constant name lost the picture whenever the in-game
    # launcher was open -- which is exactly when a streamer opens it.
    replace_once(
        """  if (game->window_title && game->window_title[0])
    snprintf(g_window_title, sizeof(g_window_title), \"%s\", game->window_title);
  else
    snprintf(g_window_title, sizeof(g_window_title), \"%s (Recompiled)\", game->display_name);""",
        """  if (game->window_title && game->window_title[0])
    snprintf(g_window_title, sizeof(g_window_title), \"%s\", game->window_title);
  else
    snprintf(g_window_title, sizeof(g_window_title), \"%s (Recompiled)\", game->display_name);
  /* Retro Roulette: one window name for OBS to capture. Set only when the
   * launcher asks for it; unset leaves the upstream titles untouched.
   *
   * Resolved once and cached, so nothing later in the run can rename the
   * window away from the name a capture source was configured for. */
  {
    const char *rr_title = rr_capture_title(g_window_title);
    if (rr_title && rr_title != g_window_title)
      snprintf(g_window_title, sizeof(g_window_title), \"%s\", rr_title);
  }""",
    )

    # The in-game launcher is a second, separately titled window. Same rule, same
    # helper, so both windows answer to the one capture name.
    replace_once(
        """  if (game->launcher_title && game->launcher_title[0])
    snprintf(g_launcher_title, sizeof(g_launcher_title), \"%s\", game->launcher_title);
  else
    snprintf(g_launcher_title, sizeof(g_launcher_title), \"%s \\xE2\\x80\\x94 Launcher\", game->display_name);""",
        """  if (game->launcher_title && game->launcher_title[0])
    snprintf(g_launcher_title, sizeof(g_launcher_title), \"%s\", game->launcher_title);
  else
    snprintf(g_launcher_title, sizeof(g_launcher_title), \"%s \\xE2\\x80\\x94 Launcher\", game->display_name);
  /* Retro Roulette: the in-game launcher is its own window and needs the same
   * name, or a capture source loses the picture while it is open. */
  {
    /* Seen through a separate pointer on purpose: passing g_launcher_title as
     * its own fallback and then snprintf()ing it from the result would overlap
     * source and destination, which is undefined and shifts the text. */
    char rr_launcher_keep[160];
    snprintf(rr_launcher_keep, sizeof(rr_launcher_keep), \"%s\", g_launcher_title);
    {
      const char *rr_title = rr_capture_title(rr_launcher_keep);
      if (rr_title != rr_launcher_keep)
        snprintf(g_launcher_title, sizeof(g_launcher_title), \"%s\", rr_title);
    }
  }""",
    )

    replace_once(
        "    inputs |= debug_server_get_controller_inputs();",
        "    inputs |= debug_server_get_controller_inputs();\n"
        "    /* Retro Roulette controller chaos. Masks are the SNES pad word:\n"
        "     * B Y Select Start Up Down Left Right A X L R (bits 0..11). */\n"
        "    inputs = rr_fx_shift(inputs, rr_fx_frame_counter,\n"
        "                         SNES_PAD_UP, SNES_PAD_DOWN, SNES_PAD_LEFT, SNES_PAD_RIGHT,\n"
        "                         SNES_PAD_B, SNES_PAD_Y, SNES_PAD_SELECT, SNES_PAD_START);",
    )

    path.write_text(text, encoding="utf-8")


def patch_framework_new_snes_host(framework: pathlib.Path) -> None:
    """Hosted Arkanoid: Doh It Again, Bust-A-Move, and Contra III: The Alien Wars.

    Each title is strictly gated on its own RR_*_TARGET_STAGE environment
    variable and registers g_rr_host_store_filter only when active:
      - Arkanoid: 99 rounds (0x00..0x62 = Round 1..99) via $7E:0154 after $0A83==0
      - Bust-A-Move: 100 rounds (0x01..0x64 = Round 1..100) via $7E:0992 ($0A6E==0 && $0A46==4)
      - Contra III: 6 stages (1..6) via $7E:0086 ($0032==0x06) and clear on $0032 transition
    """
    def replace_once(relative: str, old: str, new: str) -> None:
        path = framework / relative
        source = path.read_text(encoding="utf-8")
        count = source.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_FRAMEWORK_PATCH_REVISION}: expected one patch site in {path}, found {count}"
            )
        path.write_text(source.replace(old, new), encoding="utf-8")

    module = r'''/* ── Retro Roulette: hosted Arkanoid / Bust-A-Move / Contra III ─────────── */

/* rr-scope: Arkanoid: Doh It Again */
/* ── Arkanoid: Doh It Again (USA) ───────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool saw_title;
  bool warped;
  bool stage_entered;
  bool saw_bricks;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_ark = { 0, false, false, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_ark_store_filter(int off, uint8 value) {
  if (!s_rr_ark.warped && (s_rr_ark.saw_title || g_snes->ram[0x0A83] != 0u) &&
      off == 0x0154 && value == 0x00u &&
      g_snes->ram[0x0116] == 0u && g_snes->ram[0x0158] == 0u) {
    s_rr_ark.warped = true;
    s_rr_ark.stage_entered = true;
    fprintf(stderr, "[rr_ark] warped to 0x%02X at field=%llu\n",
            s_rr_ark.target, (unsigned long long)s_rr_ark.field);
    fflush(stderr);
    return (uint8)s_rr_ark.target;
  }
  return value;
}

static void rr_ark_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_ark.loaded) return;
  s_rr_ark.loaded = 1;
  env = getenv("RR_ARKANOID_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0 || parsed > 0x62L) return;
  s_rr_ark.target = (int)parsed;
  s_rr_ark.enabled = true;
  s_rr_ark.auto_advance = rr_sb_env_flag("RR_ARKANOID_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_ark_store_filter;
  fprintf(stderr, "[rr_ark] target=0x%02X auto_advance=%d\n",
          s_rr_ark.target, s_rr_ark.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_ark_boot_press(void) {
  rr_ark_load();
  if (!s_rr_ark.enabled || s_rr_ark.warped || s_rr_ark.stage_entered) return 0u;
  if (s_rr_ark.field < 90ull || s_rr_ark.field >= 3600ull) return 0u;
  return ((s_rr_ark.field - 90ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_ark_step(void) {
  rr_ark_load();
  if (!s_rr_ark.enabled || !g_snes || !g_snes->ram) return;
  s_rr_ark.field++;
  if (!s_rr_ark.warped &&
      g_snes->ram[0x0116] == 0u &&
      (g_snes->ram[0x0A83] != 0u || g_snes->ram[0x1808] == 1u)) {
    s_rr_ark.saw_title = true;
  }
  if (s_rr_ark.warped && !s_rr_ark.completed) {
    uint8 stg = g_snes->ram[0x0154];
    uint8 demo = g_snes->ram[0x0116];
    uint8 bricks = g_snes->ram[0x0160];
    uint16_t exit_reason = (uint16_t)g_snes->ram[0x0164] |
                           ((uint16_t)g_snes->ram[0x0165] << 8);
    if (demo == 0u && stg == (uint8)s_rr_ark.target &&
        (bricks > 0u || g_snes->ram[0x010C] == 1u) && exit_reason == 0u) {
      s_rr_ark.saw_bricks = true;
      if (s_rr_ark.gameplay_fields < 1000u) s_rr_ark.gameplay_fields++;
    }
    if (s_rr_ark.gameplay_fields >= 30u && s_rr_ark.saw_bricks &&
        s_rr_ark.auto_advance && demo == 0u && exit_reason == 0u &&
        stg == (uint8)(s_rr_ark.target + 1)) {
      s_rr_ark.completed = true;
      printf("[rr_ark] level_complete\n");
      fflush(stdout);
    }
  }
}

/* rr-scope: Bust-A-Move */
/* ── Bust-A-Move (USA) ──────────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool saw_active;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_bam = { 0, false, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_bam_store_filter(int off, uint8 value) {
  if (!s_rr_bam.warped && off == 0x0992 && value == 0x01u &&
      g_snes->ram[0x0A6E] == 0u && g_snes->ram[0x0A46] == 4u &&
      g_snes->ram[0x0824] == 0u) {
    s_rr_bam.warped = true;
    s_rr_bam.stage_entered = true;
    g_snes->ram[0x08CE] = (uint8)s_rr_bam.target;
    g_snes->ram[0x08D0] = (uint8)s_rr_bam.target;
    fprintf(stderr, "[rr_bam] warped to 0x%02X at field=%llu\n",
            s_rr_bam.target, (unsigned long long)s_rr_bam.field);
    fflush(stderr);
    return (uint8)s_rr_bam.target;
  }
  return value;
}

static void rr_bam_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_bam.loaded) return;
  s_rr_bam.loaded = 1;
  env = getenv("RR_BAM_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 1L || parsed > 0x64L) return;
  s_rr_bam.target = (int)parsed;
  s_rr_bam.enabled = true;
  s_rr_bam.auto_advance = rr_sb_env_flag("RR_BAM_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_bam_store_filter;
  fprintf(stderr, "[rr_bam] target=0x%02X auto_advance=%d\n",
          s_rr_bam.target, s_rr_bam.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_bam_boot_press(void) {
  rr_bam_load();
  if (!s_rr_bam.enabled || s_rr_bam.warped || s_rr_bam.stage_entered) return 0u;
  if (s_rr_bam.field < 90ull || s_rr_bam.field >= 2400ull) return 0u;
  return ((s_rr_bam.field - 90ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_bam_step(void) {
  rr_bam_load();
  if (!s_rr_bam.enabled || !g_snes || !g_snes->ram) return;
  s_rr_bam.field++;
  if (s_rr_bam.warped && !s_rr_bam.completed) {
    uint8 demo = g_snes->ram[0x0A6E];
    uint8 mode = g_snes->ram[0x0824];
    uint8 stg = g_snes->ram[0x0992];
    uint8 res_hi = g_snes->ram[0x0839];
    if (demo == 0u && mode == 0u && stg == (uint8)s_rr_bam.target &&
        (res_hi & 0xE0u) == 0u) {
      s_rr_bam.saw_active = true;
      if (s_rr_bam.gameplay_fields < 1000u) s_rr_bam.gameplay_fields++;
    }
    if (s_rr_bam.gameplay_fields >= 30u && s_rr_bam.saw_active &&
        s_rr_bam.auto_advance && demo == 0u && mode == 0u &&
        ((res_hi & 0x80u) != 0u || stg == (uint8)(s_rr_bam.target + 1))) {
      s_rr_bam.completed = true;
      printf("[rr_bam] level_complete\n");
      fflush(stdout);
    }
  }
}

/* rr-scope: Contra III: The Alien Wars */
/* ── Contra III: The Alien Wars (USA) ───────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  uint8 prev_state;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_c3 = { 0, false, false, false, false, false, -1, 0, 0, 0 };

static uint8 rr_c3_store_filter(int off, uint8 value) {
  if (!s_rr_c3.warped && off == 0x0086 && value == 0x01u &&
      g_snes->ram[0x0032] == 0x06u) {
    s_rr_c3.warped = true;
    s_rr_c3.stage_entered = true;
    fprintf(stderr, "[rr_c3] warped to stage %d at field=%llu\n",
            s_rr_c3.target, (unsigned long long)s_rr_c3.field);
    fflush(stderr);
    return (uint8)s_rr_c3.target;
  }
  return value;
}

static void rr_c3_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_c3.loaded) return;
  s_rr_c3.loaded = 1;
  env = getenv("RR_C3_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 10);
  if (end == env || *end != '\0' || parsed < 1L || parsed > 6L) return;
  s_rr_c3.target = (int)parsed;
  s_rr_c3.enabled = true;
  s_rr_c3.auto_advance = rr_sb_env_flag("RR_C3_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_c3_store_filter;
  fprintf(stderr, "[rr_c3] target=%d auto_advance=%d\n",
          s_rr_c3.target, s_rr_c3.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_c3_boot_press(void) {
  rr_c3_load();
  if (!s_rr_c3.enabled || s_rr_c3.warped || s_rr_c3.stage_entered) return 0u;
  if (s_rr_c3.field < 60ull || s_rr_c3.field >= 2400ull) return 0u;
  return ((s_rr_c3.field - 60ull) % 35ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_c3_step(void) {
  rr_c3_load();
  if (!s_rr_c3.enabled || !g_snes || !g_snes->ram) return;
  s_rr_c3.field++;
  uint8 st = g_snes->ram[0x0032];
  uint8 stg = g_snes->ram[0x0086];
  if (s_rr_c3.warped && !s_rr_c3.completed) {
    if (st == 0x09u && stg == (uint8)s_rr_c3.target) {
      if (s_rr_c3.gameplay_fields < 1000u) s_rr_c3.gameplay_fields++;
    }
    if (s_rr_c3.gameplay_fields >= 30u && s_rr_c3.auto_advance &&
        s_rr_c3.prev_state == 0x09u &&
        (st == 0x0Au || st == 0x0Eu ||
         (st == 0x08u && s_rr_c3.target == 6 && stg == 1u))) {
      s_rr_c3.completed = true;
      printf("[rr_c3] level_complete\n");
      fflush(stdout);
    }
  }
  s_rr_c3.prev_state = st;
}

#ifndef RR_SB_PAD_B
#define RR_SB_PAD_B 0x0001u
#endif
#ifndef RR_SB_PAD_RIGHT
#define RR_SB_PAD_RIGHT 0x0080u
#endif

/* rr-scope: Donkey Kong Country 2: Diddy’s Kong Quest */
/* ── Donkey Kong Country 2: Diddy's Kong Quest (USA Rev 1) ──────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_dkc2 = { 0, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_dkc2_store_filter(int off, uint8 value) {
  if (!s_rr_dkc2.warped && off == 0x08A8 &&
      (g_snes->ram[0x06A4] & 0x40u) != 0u &&
      (g_snes->ram[0x06A6] & 0x40u) != 0u &&
      g_snes->ram[0x0024] == 0xD9u && g_snes->ram[0x0025] == 0x87u) {
    s_rr_dkc2.warped = true;
    s_rr_dkc2.stage_entered = true;
    g_snes->ram[0x00D3] = (uint8)s_rr_dkc2.target;
    g_snes->ram[0x00D4] = 0u;
    fprintf(stderr, "[rr_dkc2] warped to 0x%02X at field=%llu\n",
            s_rr_dkc2.target, (unsigned long long)s_rr_dkc2.field);
    fflush(stderr);
    return (uint8)s_rr_dkc2.target;
  }
  if (s_rr_dkc2.warped && !s_rr_dkc2.completed && s_rr_dkc2.auto_advance &&
      s_rr_dkc2.gameplay_fields >= 30u &&
      off == 0x06D7 && value == (uint8)(g_snes->ram[0x06D7] + 1u) &&
      g_snes->ram[0x00D3] == (uint8)s_rr_dkc2.target &&
      g_snes->ram[0x059D] != 0xFFu) {
    s_rr_dkc2.completed = true;
    printf("[rr_dkc2] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_dkc2_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_dkc2.loaded) return;
  s_rr_dkc2.loaded = 1;
  env = getenv("RR_DKC2_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0xFFL) return;
  s_rr_dkc2.target = (int)parsed;
  s_rr_dkc2.enabled = true;
  s_rr_dkc2.auto_advance = rr_sb_env_flag("RR_DKC2_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_dkc2_store_filter;
  fprintf(stderr, "[rr_dkc2] target=0x%02X auto_advance=%d\n",
          s_rr_dkc2.target, s_rr_dkc2.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_dkc2_boot_press(void) {
  rr_dkc2_load();
  if (!s_rr_dkc2.enabled || s_rr_dkc2.warped || s_rr_dkc2.stage_entered) return 0u;
  if (s_rr_dkc2.field < 120ull || s_rr_dkc2.field >= 3600ull) return 0u;
  unsigned ph = (unsigned)((s_rr_dkc2.field - 120ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_dkc2_step(void) {
  rr_dkc2_load();
  if (!s_rr_dkc2.enabled || !g_snes || !g_snes->ram) return;
  s_rr_dkc2.field++;
  if (s_rr_dkc2.warped && !s_rr_dkc2.completed) {
    if (g_snes->ram[0x00D3] == (uint8)s_rr_dkc2.target &&
        g_snes->ram[0x08A8] == (uint8)s_rr_dkc2.target &&
        g_snes->ram[0x0591] != 0u) {
      if (s_rr_dkc2.gameplay_fields < 1000u) s_rr_dkc2.gameplay_fields++;
    }
  }
}

/* rr-scope: Donkey Kong Country 3: Dixie Kong’s Double Trouble! */
/* ── Donkey Kong Country 3: Dixie Kong's Double Trouble! (USA) ──────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_dkc3 = { 0, false, false, false, false, false, -1, 0, 0 };

static uint8 rr_dkc3_store_filter(int off, uint8 value) {
  if (!s_rr_dkc3.warped && (off == 0x004A || off == 0x004C) &&
      (value == 0x62u || value == 0x70u || value == 0x44u)) {
    const bool overworld_or_save_cb =
        (g_snes->ram[0x0050] == 0xB4u && g_snes->ram[0x004F] == 0x80u &&
         (g_snes->ram[0x004E] == 0x09u || g_snes->ram[0x004E] == 0x00u)) ||
        (g_snes->ram[0x0050] == 0x80u && g_snes->ram[0x004F] == 0xB3u &&
         g_snes->ram[0x004E] == 0x78u) ||
        (g_snes->ram[0x0050] == 0x80u && g_snes->ram[0x004F] == 0xB6u &&
         g_snes->ram[0x004E] == 0x05u);
    const bool matching_pair =
        (off == 0x004C && g_snes->ram[0x004A] == value && g_snes->ram[0x004B] == 0x83u) ||
        (off == 0x004A && g_snes->ram[0x004C] == value && g_snes->ram[0x004D] == 0x83u);
    if (overworld_or_save_cb && matching_pair) {
      s_rr_dkc3.warped = true;
      s_rr_dkc3.stage_entered = true;
      g_snes->ram[0x00C0] = (uint8)s_rr_dkc3.target;
      g_snes->ram[0x00C1] = 0u;
      g_snes->ram[0x004E] = 0x93u;
      g_snes->ram[0x004F] = 0x84u;
      g_snes->ram[0x0050] = 0x80u;
      g_snes->ram[0x004A] = 0x48u;
      g_snes->ram[0x004B] = 0x83u;
      g_snes->ram[0x004C] = 0x48u;
      g_snes->ram[0x004D] = 0x83u;
      fprintf(stderr, "[rr_dkc3] warped to 0x%02X at field=%llu\n",
              s_rr_dkc3.target, (unsigned long long)s_rr_dkc3.field);
      fflush(stderr);
      return 0x48u;
    }
  }
  if (s_rr_dkc3.warped && !s_rr_dkc3.completed && s_rr_dkc3.auto_advance &&
      s_rr_dkc3.gameplay_fields >= 30u &&
      g_snes->ram[0x00C0] == (uint8)s_rr_dkc3.target &&
      ((off == 0x05E8 && (g_snes->ram[0x05E8] & 0x80u) == 0u && (value & 0x80u) != 0u) ||
       (off == 0x0655 && (g_snes->ram[0x0655] & 0x02u) == 0u && (value & 0x02u) != 0u))) {
    s_rr_dkc3.completed = true;
    printf("[rr_dkc3] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_dkc3_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_dkc3.loaded) return;
  s_rr_dkc3.loaded = 1;
  env = getenv("RR_DKC3_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0xFFL) return;
  s_rr_dkc3.target = (int)parsed;
  s_rr_dkc3.enabled = true;
  s_rr_dkc3.auto_advance = rr_sb_env_flag("RR_DKC3_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_dkc3_store_filter;
  fprintf(stderr, "[rr_dkc3] target=0x%02X auto_advance=%d\n",
          s_rr_dkc3.target, s_rr_dkc3.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_dkc3_boot_press(void) {
  rr_dkc3_load();
  if (!s_rr_dkc3.enabled || s_rr_dkc3.warped || s_rr_dkc3.stage_entered) return 0u;
  if (s_rr_dkc3.field < 120ull || s_rr_dkc3.field >= 3600ull) return 0u;
  if (s_rr_dkc3.field >= 300ull && s_rr_dkc3.field < 310ull) return RR_SB_PAD_B;
  unsigned ph = (unsigned)((s_rr_dkc3.field - 120ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_dkc3_step(void) {
  rr_dkc3_load();
  if (!s_rr_dkc3.enabled || !g_snes || !g_snes->ram) return;
  s_rr_dkc3.field++;
  if (s_rr_dkc3.warped && !s_rr_dkc3.completed) {
    uint8 mode_lo = g_snes->ram[0x004A];
    if (g_snes->ram[0x00C0] == (uint8)s_rr_dkc3.target &&
        (mode_lo == 0x2Bu || mode_lo == 0x48u) &&
        g_snes->ram[0x195B] == 0u && g_snes->ram[0x195C] == 0u) {
      if (s_rr_dkc3.gameplay_fields < 1000u) s_rr_dkc3.gameplay_fields++;
    }
  }
}

/* rr-scope: Mega Man 7 */
/* ── Mega Man 7 (USA) ───────────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool items_granted;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_mm7 = { 0, false, false, false, false, false, false, -1, 0, 0 };

static void rr_mm7_grant_items(void) {
  int i;
  if (!g_snes || !g_snes->ram || s_rr_mm7.items_granted) return;
  s_rr_mm7.items_granted = true;
  /* Always grant Rush utilities + Super Adaptor + Beat + R-U-S-H plates so
   * traversal gaps and Wily/Museum mechanics never softlock. */
  for (i = 9; i <= 14; ++i) {
    g_snes->ram[0x0B82 + i * 2] = 0xFFu;
    g_snes->ram[0x0B83 + i * 2] = 0x9Cu;
  }
  g_snes->ram[0x0BA3] = 0x8Fu;
  g_snes->ram[0x0BA4] |= 0xE0u;
  /* Robot Museum (0x09) and Wily Fortress 1..4 (0x0A..0x0D): unlock all 8
   * Robot Master weapons with full 28 energy (leave 0x01..0x08 clear bits
   * untouched on Robot Master stages so clear detection stays exact). */
  if (s_rr_mm7.target >= 0x09) {
    for (i = 1; i <= 8; ++i) {
      g_snes->ram[0x0B82 + i * 2] = 0xFFu;
      g_snes->ram[0x0B83 + i * 2] = 0x9Cu;
    }
  }
}

static uint8 rr_mm7_store_filter(int off, uint8 value) {
  if (!s_rr_mm7.warped && off == 0x0B73 && value == 0u &&
      g_snes->ram[0x00DF] == 0x04u) {
    s_rr_mm7.warped = true;
    s_rr_mm7.stage_entered = true;
    fprintf(stderr, "[rr_mm7] warped to 0x%02X at field=%llu\n",
            s_rr_mm7.target, (unsigned long long)s_rr_mm7.field);
    fflush(stderr);
    return (uint8)s_rr_mm7.target;
  }
  if (s_rr_mm7.warped && s_rr_mm7.target == 0 && off == 0x0B75 && value == 0x01u &&
      g_snes->ram[0x00DF] == 0x06u && g_snes->ram[0x0B73] == 0x00u) {
    /* $C1:2539 plays the Intro Stage Roll/Auto/Wily cutscene iff $0B75 == 1.
     * Substituting 2 keeps $C0:0EBA retry initialization intact while skipping it. */
    return 0x02u;
  }
  if (s_rr_mm7.warped && !s_rr_mm7.completed && s_rr_mm7.auto_advance &&
      s_rr_mm7.gameplay_fields >= 30u &&
      g_snes->ram[0x00DF] == 0x06u &&
      g_snes->ram[0x0B73] == (uint8)s_rr_mm7.target &&
      ((off == 0x0BCB && (g_snes->ram[0x0BCB] & 0x80u) == 0u && (value & 0x80u) != 0u) ||
       (off == 0x00E0 && value == 0x06u && g_snes->ram[0x00E0] == 0x02u) ||
       (g_snes->ram[0x00E0] == 0x06u &&
        (off == 0x0B79 || off == (0x0B83 + s_rr_mm7.target * 2) ||
         off == 0x0B7A || off == 0x0B7C)))) {
    s_rr_mm7.completed = true;
    printf("[rr_mm7] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_mm7_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_mm7.loaded) return;
  s_rr_mm7.loaded = 1;
  env = getenv("RR_MM7_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0x0DL) return;
  s_rr_mm7.target = (int)parsed;
  s_rr_mm7.enabled = true;
  s_rr_mm7.auto_advance = rr_sb_env_flag("RR_MM7_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_mm7_store_filter;
  fprintf(stderr, "[rr_mm7] target=0x%02X auto_advance=%d\n",
          s_rr_mm7.target, s_rr_mm7.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_mm7_boot_press(void) {
  rr_mm7_load();
  if (!s_rr_mm7.enabled || s_rr_mm7.warped || s_rr_mm7.stage_entered) return 0u;
  if (s_rr_mm7.field < 12ull || s_rr_mm7.field >= 2400ull) return 0u;
  unsigned ph = (unsigned)((s_rr_mm7.field - 12ull) % 30ull);
  if (ph < 4u) return RR_SB_PAD_START;
  if (ph >= 15u && ph < 19u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_mm7_step(void) {
  rr_mm7_load();
  if (!s_rr_mm7.enabled || !g_snes || !g_snes->ram) return;
  s_rr_mm7.field++;
  if (s_rr_mm7.warped && !s_rr_mm7.completed) {
    if (g_snes->ram[0x00DF] == 0x06u && g_snes->ram[0x00E0] == 0x02u &&
        g_snes->ram[0x0B73] == (uint8)s_rr_mm7.target &&
        g_snes->ram[0x0C2E] > 0u) {
      if (s_rr_mm7.gameplay_fields < 1000u) s_rr_mm7.gameplay_fields++;
      if (!s_rr_mm7.items_granted) rr_mm7_grant_items();
    }
  }
}

/* rr-scope: Mega Man X */
/* ── Mega Man X (USA Rev 1) ─────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool items_granted;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_mmx = { 0, false, false, false, false, false, false, -1, 0, 0 };

static void rr_mmx_grant_items(void) {
  int i;
  if (!g_snes || !g_snes->ram || s_rr_mmx.items_granted) return;
  s_rr_mmx.items_granted = true;
  /* Foot Parts (0x01 = Dash) are required across stages/gaps in MMX. */
  g_snes->ram[0x1F99] |= 0x01u;
  /* Sigma Fortress 1..4 (0x09..0x0C): grant all 4 Armor Parts + all 8 Maverick weapons. */
  if (s_rr_mmx.target >= 0x09) {
    g_snes->ram[0x1F99] |= 0x0Fu;
    for (i = 0; i < 8; ++i) {
      g_snes->ram[0x1F88 + i * 2] = 0x5Cu;
    }
  }
}

static uint8 rr_mmx_store_filter(int off, uint8 value) {
  if (!s_rr_mmx.warped && off == 0x1F7A && value == 0u &&
      g_snes->ram[0x00D1] == 0x02u && g_snes->ram[0x00D2] == 0x00u &&
      g_snes->ram[0x00D3] == 0x01u && g_snes->ram[0x1F9B] == 0x00u) {
    s_rr_mmx.warped = true;
    s_rr_mmx.stage_entered = true;
    fprintf(stderr, "[rr_mmx] warped to 0x%02X at field=%llu\n",
            s_rr_mmx.target, (unsigned long long)s_rr_mmx.field);
    fflush(stderr);
    return (uint8)s_rr_mmx.target;
  }
  if (s_rr_mmx.warped && !s_rr_mmx.completed && s_rr_mmx.auto_advance &&
      s_rr_mmx.gameplay_fields >= 30u &&
      g_snes->ram[0x00D1] == 0x02u &&
      g_snes->ram[0x1F7A] == (uint8)s_rr_mmx.target &&
      ((off == 0x00D3 && value == 0x0Au && g_snes->ram[0x00D2] == 0x04u) ||
       (off == 0x1F82 && value == 0x00u && g_snes->ram[0x00D2] == 0x0Au))) {
    s_rr_mmx.completed = true;
    printf("[rr_mmx] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_mmx_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_mmx.loaded) return;
  s_rr_mmx.loaded = 1;
  env = getenv("RR_MMX_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0x0CL) return;
  s_rr_mmx.target = (int)parsed;
  s_rr_mmx.enabled = true;
  s_rr_mmx.auto_advance = rr_sb_env_flag("RR_MMX_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_mmx_store_filter;
  fprintf(stderr, "[rr_mmx] target=0x%02X auto_advance=%d\n",
          s_rr_mmx.target, s_rr_mmx.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_mmx_boot_press(void) {
  rr_mmx_load();
  if (!s_rr_mmx.enabled || s_rr_mmx.warped || s_rr_mmx.stage_entered) return 0u;
  if (s_rr_mmx.field < 120ull || s_rr_mmx.field >= 2400ull) return 0u;
  unsigned ph = (unsigned)((s_rr_mmx.field - 120ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_mmx_step(void) {
  rr_mmx_load();
  if (!s_rr_mmx.enabled || !g_snes || !g_snes->ram) return;
  s_rr_mmx.field++;
  if (s_rr_mmx.warped && !s_rr_mmx.completed) {
    if (g_snes->ram[0x00D1] == 0x02u && g_snes->ram[0x00D2] == 0x04u &&
        g_snes->ram[0x00D3] == 0x04u &&
        g_snes->ram[0x1F7A] == (uint8)s_rr_mmx.target) {
      if (s_rr_mmx.gameplay_fields < 1000u) s_rr_mmx.gameplay_fields++;
      if (!s_rr_mmx.items_granted) rr_mmx_grant_items();
    }
  }
}

/* rr-scope: Mega Man X2 */
/* ── Mega Man X2 (USA) ──────────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool items_granted;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_mmx2 = { 0, false, false, false, false, false, false, -1, 0, 0 };

static void rr_mmx2_grant_items(void) {
  int i;
  if (!g_snes || !g_snes->ram || s_rr_mmx2.items_granted) return;
  s_rr_mmx2.items_granted = true;
  /* Foot Parts (0x01 = Air Dash) for traversal gaps across all stages. */
  g_snes->ram[0x1FD0] |= 0x01u;
  /* X-Hunter Base 1..4 (0x09..0x0C): grant all 4 Armor Parts + all 8 Maverick weapons. */
  if (s_rr_mmx2.target >= 0x09) {
    g_snes->ram[0x1FD0] |= 0x0Fu;
    for (i = 0; i < 8; ++i) {
      g_snes->ram[0x1FBB + i * 2] = 0x5Cu;
    }
  }
}

static uint8 rr_mmx2_store_filter(int off, uint8 value) {
  if (!s_rr_mmx2.warped && off == 0x1FAD && value == 0u &&
      g_snes->ram[0x00D0] == 0x02u && g_snes->ram[0x00D1] == 0x00u &&
      g_snes->ram[0x00D2] == 0x01u && g_snes->ram[0x1FD2] == 0x00u) {
    s_rr_mmx2.warped = true;
    s_rr_mmx2.stage_entered = true;
    fprintf(stderr, "[rr_mmx2] warped to 0x%02X at field=%llu\n",
            s_rr_mmx2.target, (unsigned long long)s_rr_mmx2.field);
    fflush(stderr);
    return (uint8)s_rr_mmx2.target;
  }
  if (s_rr_mmx2.warped && !s_rr_mmx2.completed && s_rr_mmx2.auto_advance &&
      s_rr_mmx2.gameplay_fields >= 30u &&
      g_snes->ram[0x00D1] == 0x04u &&
      g_snes->ram[0x1FAD] == (uint8)s_rr_mmx2.target &&
      (g_snes->ram[0x1F36] & 0x80u) != 0u &&
      ((off == 0x00D2 && value == 0x0Au) ||
       (off == 0x1FB5 && value == 0x00u && g_snes->ram[0x00D2] == 0x0Au))) {
    s_rr_mmx2.completed = true;
    printf("[rr_mmx2] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_mmx2_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_mmx2.loaded) return;
  s_rr_mmx2.loaded = 1;
  env = getenv("RR_MMX2_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0x0CL) return;
  s_rr_mmx2.target = (int)parsed;
  s_rr_mmx2.enabled = true;
  s_rr_mmx2.auto_advance = rr_sb_env_flag("RR_MMX2_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_mmx2_store_filter;
  fprintf(stderr, "[rr_mmx2] target=0x%02X auto_advance=%d\n",
          s_rr_mmx2.target, s_rr_mmx2.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_mmx2_boot_press(void) {
  rr_mmx2_load();
  if (!s_rr_mmx2.enabled || s_rr_mmx2.warped || s_rr_mmx2.stage_entered) return 0u;
  if (s_rr_mmx2.field < 120ull || s_rr_mmx2.field >= 2400ull) return 0u;
  unsigned ph = (unsigned)((s_rr_mmx2.field - 120ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_mmx2_step(void) {
  rr_mmx2_load();
  if (!s_rr_mmx2.enabled || !g_snes || !g_snes->ram) return;
  s_rr_mmx2.field++;
  if (s_rr_mmx2.warped && !s_rr_mmx2.completed) {
    if (!s_rr_mmx2.items_granted && g_snes->ram[0x00D1] >= 0x02u &&
        g_snes->ram[0x1FAD] == (uint8)s_rr_mmx2.target) {
      rr_mmx2_grant_items();
    }
    if (g_snes->ram[0x00D1] == 0x04u && g_snes->ram[0x00D2] == 0x04u &&
        g_snes->ram[0x1FAD] == (uint8)s_rr_mmx2.target) {
      if (s_rr_mmx2.gameplay_fields < 1000u) s_rr_mmx2.gameplay_fields++;
    }
  }
}

/* rr-scope: Mega Man X3 */
/* ── Mega Man X3 (USA) ──────────────────────────────────────────────────── */
static struct {
  int loaded;
  bool enabled;
  bool auto_advance;
  bool warped;
  bool stage_entered;
  bool items_granted;
  bool completed;
  int target;
  unsigned long long field;
  unsigned gameplay_fields;
} s_rr_mmx3 = { 0, false, false, false, false, false, false, -1, 0, 0 };

static void rr_mmx3_grant_items(void) {
  int i;
  if (!g_snes || !g_snes->ram || s_rr_mmx3.items_granted) return;
  s_rr_mmx3.items_granted = true;
  /* Foot Parts (0x01 = Air Dash + Upward Dash) + all 4 Ride Armors (0x0F in $1FD8)
   * so wide/high traversal gaps and Ride Armor pads work on every stage. */
  g_snes->ram[0x1FD7] |= 0x01u;
  g_snes->ram[0x1FD8] |= 0x0Fu;
  /* Doppler Lab 1..4, Vile's Stage, Final Stage (0x09..0x0E): grant all 4 Armor Parts,
   * all 8 Maverick weapons, and Z-Saber. */
  if (s_rr_mmx3.target >= 0x09) {
    g_snes->ram[0x1FD7] |= 0x0Fu;
    g_snes->ram[0x1FD3] |= 0x40u;
    for (i = 0; i < 8; ++i) {
      g_snes->ram[0x1FBC + i * 2] = 0x5Cu;
    }
  }
}

static uint8 rr_mmx3_store_filter(int off, uint8 value) {
  if (!s_rr_mmx3.warped && off == 0x1FAE && value == 0u &&
      g_snes->ram[0x00D0] == 0x02u && g_snes->ram[0x00D1] == 0x00u &&
      g_snes->ram[0x00D2] == 0x01u && g_snes->ram[0x1FD3] == 0x00u) {
    s_rr_mmx3.warped = true;
    s_rr_mmx3.stage_entered = true;
    /* Grant armor/weapons before $00:D15E stage-init reads $1FD7. */
    rr_mmx3_grant_items();
    fprintf(stderr, "[rr_mmx3] warped to 0x%02X at field=%llu\n",
            s_rr_mmx3.target, (unsigned long long)s_rr_mmx3.field);
    fflush(stderr);
    return (uint8)s_rr_mmx3.target;
  }
  if (s_rr_mmx3.warped && !s_rr_mmx3.completed && s_rr_mmx3.auto_advance &&
      s_rr_mmx3.gameplay_fields >= 30u &&
      g_snes->ram[0x00D1] == 0x04u &&
      g_snes->ram[0x1FAE] == (uint8)s_rr_mmx3.target &&
      (g_snes->ram[0x1F36] & 0x80u) != 0u &&
      ((off == 0x00D2 && value == 0x0Au) ||
       (off == 0x1FB6 && value == 0x00u && g_snes->ram[0x00D2] == 0x0Au))) {
    s_rr_mmx3.completed = true;
    printf("[rr_mmx3] level_complete\n");
    fflush(stdout);
  }
  return value;
}

static void rr_mmx3_load(void) {
  const char *env;
  char *end = NULL;
  long parsed;
  if (s_rr_mmx3.loaded) return;
  s_rr_mmx3.loaded = 1;
  env = getenv("RR_MMX3_TARGET_STAGE");
  if (!env || !*env) return;
  parsed = strtol(env, &end, 16);
  if (end == env || *end != '\0' || parsed < 0L || parsed > 0x0EL) return;
  s_rr_mmx3.target = (int)parsed;
  s_rr_mmx3.enabled = true;
  s_rr_mmx3.auto_advance = rr_sb_env_flag("RR_MMX3_AUTO_ADVANCE") != 0;
  g_rr_host_store_filter = rr_mmx3_store_filter;
  fprintf(stderr, "[rr_mmx3] target=0x%02X auto_advance=%d\n",
          s_rr_mmx3.target, s_rr_mmx3.auto_advance ? 1 : 0);
  fflush(stderr);
}

uint32 rr_mmx3_boot_press(void) {
  rr_mmx3_load();
  if (!s_rr_mmx3.enabled || s_rr_mmx3.warped || s_rr_mmx3.stage_entered) return 0u;
  if (s_rr_mmx3.field < 120ull || s_rr_mmx3.field >= 2400ull) return 0u;
  unsigned ph = (unsigned)((s_rr_mmx3.field - 120ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_mmx3_step(void) {
  rr_mmx3_load();
  if (!s_rr_mmx3.enabled || !g_snes || !g_snes->ram) return;
  s_rr_mmx3.field++;
  if (s_rr_mmx3.warped && !s_rr_mmx3.completed) {
    if (g_snes->ram[0x00D1] == 0x04u && g_snes->ram[0x00D2] == 0x04u &&
        g_snes->ram[0x1FAE] == (uint8)s_rr_mmx3.target) {
      if (s_rr_mmx3.gameplay_fields < 1000u) s_rr_mmx3.gameplay_fields++;
      if (!s_rr_mmx3.items_granted) rr_mmx3_grant_items();
    }
  }
}

/* rr-scope: Kirby’s Dream Course */
/* ── Retro Roulette: hosted Kirby's Dream Course (RR_KDC_TARGET_STAGE) ───────
 * Encodes 128 holes in 0x00..0x7F:
 *   bit 6   = Extra course flag (0 = main 1..8, 1 = Extra 1..8)
 *   bits5..3= Course 0..7
 *   bits2..0= Hole 0..7
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int completed;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_kdc = { 0, 0, -1, 0, 0, 0, 0, 0 };

static void rr_kdc_complete(void) {
  if (s_rr_kdc.completed) return;
  s_rr_kdc.completed = 1;
  printf("[rr_kdc] level_complete target=0x%02X\n", s_rr_kdc.target);
  fflush(stdout);
}

static uint8 rr_kdc_store_filter(int off, uint8 value) {
  if (!s_rr_kdc.enabled || s_rr_kdc.completed) return value;
  uint32 pc23 = g_interp816_cur_pc & 0x7FFFFFu;
  if (off == 0x6A5F && pc23 == 0x00F4F0u &&
      s_rr_kdc.warped && s_rr_kdc.gameplay_fields >= 30u && g_snes && g_snes->ram) {
    uint16_t d956 = (uint16_t)g_snes->ram[0xD956] | ((uint16_t)g_snes->ram[0xD957] << 8);
    uint16_t c2 = (uint16_t)g_snes->ram[0x00C2] | ((uint16_t)g_snes->ram[0x00C3] << 8);
    if (d956 != 0u && c2 == 0u) rr_kdc_complete();
  }
  return value;
}

static void rr_kdc_on_pc(CpuState *cpu, uint32_t pc) {
  if (!s_rr_kdc.enabled) return;
  uint32_t pc24 = pc & 0xFFFFFFu;
  uint8 *ram = (cpu && cpu->ram) ? cpu->ram : (g_snes ? g_snes->ram : NULL);
  if (!ram) return;
  int course = (s_rr_kdc.target >> 3) & 7;
  int hole = s_rr_kdc.target & 7;
  int extra = (s_rr_kdc.target >> 6) & 1;
  if (pc24 == 0x80F0FFu && !s_rr_kdc.warped) {
    ram[0x17FF] = 0; ram[0x1800] = 0;
    ram[0xEAB9] = (uint8)extra; ram[0xEABA] = 0;
    interp_bridge_pre_opcode_redirect(0x80F1DBu);
  } else if (pc24 == 0x80F1DFu && !s_rr_kdc.warped) {
    ram[0x17FF] = 0; ram[0x1800] = 0;
    ram[0xEAB9] = (uint8)extra; ram[0xEABA] = 0;
    ram[0x6A5A] = (uint8)course; ram[0x6A5B] = 0;
    ram[0x6A5E] = (uint8)hole; ram[0x6A5F] = 0;
    ram[0xABB2] = 0x39; ram[0xABB3] = 0x00;
    ram[0xD956] = 1; ram[0xD957] = 0;
    ram[0xD7AE] = 1; ram[0xD7AF] = 0;
  } else if (pc24 == 0x80C168u && !s_rr_kdc.warped) {
    ram[0x6A5C] = (uint8)(extra * 8 + course); ram[0x6A5D] = 0;
    ram[0x6A5E] = (uint8)hole; ram[0x6A5F] = 0;
    ram[0x6A58] = 0; ram[0x6A59] = 0;
    s_rr_kdc.warped = 1;
    fprintf(stderr, "[rr_kdc] warped course=%d hole=%d extra=%d\n", course, hole, extra);
    fflush(stderr);
  } else if (pc24 == 0x80F4C4u && s_rr_kdc.warped && !s_rr_kdc.completed &&
             s_rr_kdc.gameplay_fields >= 30u) {
    uint16_t d956 = (uint16_t)ram[0xD956] | ((uint16_t)ram[0xD957] << 8);
    uint16_t c2 = (uint16_t)ram[0x00C2] | ((uint16_t)ram[0x00C3] << 8);
    if (d956 != 0u && c2 == 0u) rr_kdc_complete();
  }
}

static void rr_kdc_load(void) {
  if (s_rr_kdc.loaded) return;
  s_rr_kdc.loaded = 1;
  const char *env = getenv("RR_KDC_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || v < 0 || v > 0x7F) return;
  s_rr_kdc.enabled = 1;
  s_rr_kdc.target = (int)v;
  s_rr_kdc.auto_advance = rr_sb_env_flag("RR_KDC_AUTO_ADVANCE");
  g_rr_host_store_filter = rr_kdc_store_filter;
  interp_bridge_add_pre_opcode_hook(0x80F0FFu, rr_kdc_on_pc);
  interp_bridge_add_pre_opcode_hook(0x80F1DFu, rr_kdc_on_pc);
  interp_bridge_add_pre_opcode_hook(0x80C168u, rr_kdc_on_pc);
  interp_bridge_add_pre_opcode_hook(0x80F4C4u, rr_kdc_on_pc);
  fprintf(stderr, "[rr_kdc] armed target=0x%02X auto_advance=%d\n",
          s_rr_kdc.target, s_rr_kdc.auto_advance);
  fflush(stderr);
}

uint32 rr_kdc_boot_press(void) {
  rr_kdc_load();
  return 0u;
}

static void rr_kdc_step(void) {
  rr_kdc_load();
  if (!s_rr_kdc.enabled || !g_snes || !g_snes->ram) return;
  s_rr_kdc.field++;
  if (s_rr_kdc.warped && !s_rr_kdc.completed && g_snes->ram[0x00C2] != 0u) {
    if (s_rr_kdc.gameplay_fields < 1000u) s_rr_kdc.gameplay_fields++;
  }
}

/* rr-scope: Super Ghouls ’N Ghosts */
/* ── Retro Roulette: hosted Super Ghouls 'N Ghosts (RR_SGNG_TARGET_STAGE) ────
 * Stage ids $028D: 0..3 (Stages 1..4), 6..9 (Stages 5..8); target==9 sets $0291=1
 * and equips the Goddess's Bracelet ($02AD/$14D3 = 0x0E) required for Emperor Sardius.
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int items_granted;
  int completed;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_sgng = { 0, 0, -1, 0, 0, 0, 0, 0, 0 };

static uint8 rr_sgng_store_filter(int off, uint8 value) {
  if (!s_rr_sgng.enabled) return value;
  if (off == 0x0278 && value == 0x01u && !s_rr_sgng.warped && g_snes && g_snes->ram &&
      g_snes->ram[0x0278] == 0x00u && g_snes->ram[0x1FC6] == 0x00u) {
    s_rr_sgng.warped = 1;
    g_snes->ram[0x028D] = (uint8)s_rr_sgng.target;
    if (s_rr_sgng.target == 9) g_snes->ram[0x0291] = 1u;
    fprintf(stderr, "[rr_sgng] warped stage=0x%02X\n", s_rr_sgng.target);
    fflush(stderr);
    return value;
  }
  if (off == 0x0278 && s_rr_sgng.warped && !s_rr_sgng.completed &&
      s_rr_sgng.auto_advance && s_rr_sgng.gameplay_fields >= 30u &&
      g_snes && g_snes->ram && g_snes->ram[0x0278] == 0x04u &&
      (value == 0x07u || (value == 0x0Bu && g_snes->ram[0x1FD4] > 0u))) {
    s_rr_sgng.completed = 1;
    printf("[rr_sgng] level_complete stage=0x%02X\n", s_rr_sgng.target);
    fflush(stdout);
  }
  return value;
}

static void rr_sgng_load(void) {
  if (s_rr_sgng.loaded) return;
  s_rr_sgng.loaded = 1;
  const char *env = getenv("RR_SGNG_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || v < 0 || v > 0x09) return;
  s_rr_sgng.enabled = 1;
  s_rr_sgng.target = (int)v;
  s_rr_sgng.auto_advance = rr_sb_env_flag("RR_SGNG_AUTO_ADVANCE");
  g_rr_host_store_filter = rr_sgng_store_filter;
  fprintf(stderr, "[rr_sgng] armed target=0x%02X auto_advance=%d\n",
          s_rr_sgng.target, s_rr_sgng.auto_advance);
  fflush(stderr);
}

uint32 rr_sgng_boot_press(void) {
  rr_sgng_load();
  if (!s_rr_sgng.enabled || s_rr_sgng.warped) return 0u;
  if (s_rr_sgng.field < 90ull || s_rr_sgng.field >= 2400ull) return 0u;
  return ((s_rr_sgng.field - 90ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sgng_step(void) {
  rr_sgng_load();
  if (!s_rr_sgng.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sgng.field++;
  if (s_rr_sgng.warped && !s_rr_sgng.completed && g_snes->ram[0x0278] == 0x04u) {
    if (s_rr_sgng.target == 9 && !s_rr_sgng.items_granted) {
      s_rr_sgng.items_granted = 1;
      g_snes->ram[0x02AD] = 0x0Eu;
      g_snes->ram[0x14D3] = 0x0Eu;
    }
    if (s_rr_sgng.gameplay_fields < 1000u) s_rr_sgng.gameplay_fields++;
  }
}

/* rr-scope: Super Castlevania IV */
/* ── Retro Roulette: hosted Super Castlevania IV (RR_SCIV_TARGET_STAGE) ───────
 * Block ids $0086: 0x00..0x43. Warps at $00:94D5 STZ $86; clears on STA $70=#$0B.
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int completed;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_sciv = { 0, 0, -1, 0, 0, 0, 0, 0 };

static uint8 rr_sciv_store_filter(int off, uint8 value) {
  if (!s_rr_sciv.enabled) return value;
  if (off == 0x0086 && value == 0u && !s_rr_sciv.warped && g_snes && g_snes->ram &&
      s_rr_sciv.field >= 30ull &&
      g_snes->ram[0x007E] == 0x00u && g_snes->ram[0x007F] == 0x20u &&
      g_snes->ram[0x13C2] == 0x00u && g_snes->ram[0x13C4] == 0x00u &&
      g_snes->ram[0x1E02] == 0x00u) {
    s_rr_sciv.warped = 1;
    g_snes->ram[0x0087] = 0u;
    fprintf(stderr, "[rr_sciv] warped block=0x%02X\n", s_rr_sciv.target);
    fflush(stderr);
    return (uint8)s_rr_sciv.target;
  }
  if (off == 0x0070 && value == 0x0Bu && s_rr_sciv.warped && !s_rr_sciv.completed &&
      s_rr_sciv.auto_advance && s_rr_sciv.gameplay_fields >= 30u &&
      g_snes && g_snes->ram && g_snes->ram[0x0070] == 0x06u) {
    s_rr_sciv.completed = 1;
    printf("[rr_sciv] level_complete block=0x%02X\n", s_rr_sciv.target);
    fflush(stdout);
  }
  return value;
}

static void rr_sciv_load(void) {
  if (s_rr_sciv.loaded) return;
  s_rr_sciv.loaded = 1;
  const char *env = getenv("RR_SCIV_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || v < 0 || v > 0x43) return;
  s_rr_sciv.enabled = 1;
  s_rr_sciv.target = (int)v;
  s_rr_sciv.auto_advance = rr_sb_env_flag("RR_SCIV_AUTO_ADVANCE");
  g_rr_host_store_filter = rr_sciv_store_filter;
  fprintf(stderr, "[rr_sciv] armed target=0x%02X auto_advance=%d\n",
          s_rr_sciv.target, s_rr_sciv.auto_advance);
  fflush(stderr);
}

uint32 rr_sciv_boot_press(void) {
  rr_sciv_load();
  if (!s_rr_sciv.enabled || s_rr_sciv.warped) return 0u;
  if (s_rr_sciv.field < 90ull || s_rr_sciv.field >= 2400ull) return 0u;
  return ((s_rr_sciv.field - 90ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_sciv_step(void) {
  rr_sciv_load();
  if (!s_rr_sciv.enabled || !g_snes || !g_snes->ram) return;
  s_rr_sciv.field++;
  if (s_rr_sciv.warped && !s_rr_sciv.completed && g_snes->ram[0x0070] == 0x06u) {
    if (s_rr_sciv.gameplay_fields < 1000u) s_rr_sciv.gameplay_fields++;
  }
}

/* rr-scope: The Jungle Book */
/* ── Retro Roulette: hosted The Jungle Book (RR_JB_TARGET_STAGE) ──────────────
 * Levels 0x00..0x0A ($014F). Dual warp (store filter + $00:80B0 hook); clears at $00:F185/$00:F34F.
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int completed;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_jb = { 0, 0, -1, 0, 0, 0, 0, 0 };

static uint8 rr_jb_store_filter(int off, uint8 value) {
  if (!s_rr_jb.enabled) return value;
  /* AOT-safe replacement for 0x00E2BDu / 0x00E5F2u / 0x00E5FFu PC checks:
   * cold-boot reset clears $014F while field < 10 and $010F == 0x03. */
  if (!s_rr_jb.warped && off == 0x014F && value == 0u && g_snes && g_snes->ram &&
      s_rr_jb.field >= 30ull && g_snes->ram[0x010F] != 0x03u) {
    s_rr_jb.warped = 1;
    g_snes->ram[0x014F] = (uint8)s_rr_jb.target;
    g_snes->ram[0x0150] = 0u;
    fprintf(stderr, "[rr_jb] warped level=0x%02X\n", s_rr_jb.target);
    fflush(stderr);
    return (uint8)s_rr_jb.target;
  }
  if (off == 0x015E && value == 0u && s_rr_jb.warped && !s_rr_jb.completed &&
      s_rr_jb.auto_advance && s_rr_jb.gameplay_fields >= 30u &&
      g_snes && g_snes->ram && g_snes->ram[0x010F] == 0x00u) {
    s_rr_jb.completed = 1;
    printf("[rr_jb] level_complete level=0x%02X\n", s_rr_jb.target);
    fflush(stdout);
  }
  return value;
}

static void rr_jb_on_pc(CpuState *cpu, uint32_t pc) {
  (void)pc;
  if (!s_rr_jb.enabled || s_rr_jb.warped) return;
  uint8 *ram = (cpu && cpu->ram) ? cpu->ram : (g_snes ? g_snes->ram : NULL);
  if (!ram) return;
  ram[0x014F] = (uint8)s_rr_jb.target;
  ram[0x0150] = 0u;
  s_rr_jb.warped = 1;
  fprintf(stderr, "[rr_jb] warped level=0x%02X\n", s_rr_jb.target);
  fflush(stderr);
}

static void rr_jb_load(void) {
  if (s_rr_jb.loaded) return;
  s_rr_jb.loaded = 1;
  const char *env = getenv("RR_JB_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || v < 0 || v > 0x0A) return;
  s_rr_jb.enabled = 1;
  s_rr_jb.target = (int)v;
  s_rr_jb.auto_advance = rr_sb_env_flag("RR_JB_AUTO_ADVANCE");
  g_rr_host_store_filter = rr_jb_store_filter;
  interp_bridge_add_pre_opcode_hook(0x0080B0u, rr_jb_on_pc);
  fprintf(stderr, "[rr_jb] armed target=0x%02X auto_advance=%d\n",
          s_rr_jb.target, s_rr_jb.auto_advance);
  fflush(stderr);
}

uint32 rr_jb_boot_press(void) {
  rr_jb_load();
  if (!s_rr_jb.enabled || s_rr_jb.warped) return 0u;
  if (s_rr_jb.field < 90ull || s_rr_jb.field >= 2400ull) return 0u;
  unsigned ph = (unsigned)((s_rr_jb.field - 90ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_A;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_START;
  return 0u;
}

static void rr_jb_step(void) {
  rr_jb_load();
  if (!s_rr_jb.enabled || !g_snes || !g_snes->ram) return;
  s_rr_jb.field++;
  if (s_rr_jb.warped && !s_rr_jb.completed && g_snes->ram[0x010F] == 0x00u) {
    if (s_rr_jb.gameplay_fields < 1000u) s_rr_jb.gameplay_fields++;
  }
}

/* rr-scope: Kirby Super Star */
/* ── Retro Roulette: hosted Kirby Super Star (RR_KSS_TARGET_STAGE) ────────────
 * SA-1 title: enables RtlApuUseMasterClock(true, 10000) so SPC handshake passes.
 * Stage id packs subgames 0..5 across the 31 entries in kKirbySuperStarStages.
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int completed;
  int observer_installed;
  int apu_clock_set;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_kss = { 0, 0, -1, 0, 0, 0, 0, 0, 0, 0 };

static void rr_kss_decode(int target, int *out_sub, int *out_lvl, int *out_room) {
  static const int k_gco_rooms[4] = { 0, 17, 51, 52 };
  static const int k_mww_lvls[8]  = { 0, 4, 2, 1, 3, 5, 6, 8 };
  int sub = (target >> 4) & 0x0F;
  int idx = (target >> 1) & 0x07;
  int lvl = idx;
  int room = 0;
  if (sub == 0) {
    room = (lvl == 3) ? 2 : 1;
  } else if (sub == 1) {
    room = (lvl <= 3) ? 1 : 0;
  } else if (sub == 3) {
    lvl = 0;
    room = k_gco_rooms[idx & 3];
  } else if (sub == 5) {
    lvl = k_mww_lvls[idx];
    room = (idx == 7) ? 1 : 0;
  }
  *out_sub = sub;
  *out_lvl = lvl;
  *out_room = room;
}

static void rr_kss_write_stage(uint8_t *iram, uint8_t *bw, int sub, int lvl, int room, int set_saved) {
  if (set_saved) {
    bw[0x13B0] = (uint8_t)sub;  bw[0x13B1] = 0u;
    bw[0x13B2] = (uint8_t)lvl;  bw[0x13B3] = 0u;
    bw[0x13B4] = (uint8_t)room; bw[0x13B5] = 0u;
  }
  if (sub == 5) {
    bw[0x1A6D] = (uint8_t)lvl;
    bw[0x1A6E] = 0u;
  }
  iram[0x2EA] = (uint8_t)sub;              iram[0x2EB] = 0u;
  iram[0x2EC] = (uint8_t)(sub * 2);        iram[0x2ED] = 0u;
  iram[0x2EE] = (uint8_t)lvl;              iram[0x2EF] = 0u;
  iram[0x2F0] = (uint8_t)(lvl * 2);        iram[0x2F1] = 0u;
  iram[0x2F2] = (uint8_t)room;             iram[0x2F3] = 0u;
  iram[0x2F4] = (uint8_t)((room * 4) & 0xFF);
  iram[0x2F5] = (uint8_t)((room * 4) >> 8);
}

static void rr_kss_sa1_observer(void *context, const Sa1Observation *obs) {
  (void)context;
  if (!s_rr_kss.enabled || !obs || !g_snes || !g_snes->cart || !g_snes->cart->sa1) return;
  uint32_t pc24 = obs->pc & 0xFFFFFFu;
  Sa1 *sa1 = g_snes->cart->sa1;
  uint8_t *iram = sa1_cpu_memory_ptr(sa1, 0x00u, 0x3000u);
  uint8_t *bw = sa1_cpu_memory_ptr(sa1, 0x00u, 0x6000u);
  if (!iram || !bw) return;
  int sub = 0, lvl = 0, room = 0;
  rr_kss_decode(s_rr_kss.target, &sub, &lvl, &room);
  if (pc24 == 0x00C653u && !s_rr_kss.warped) {
    bw[0x1B25] = 1u;
    bw[0x1B26] = 0u;
    rr_kss_write_stage(iram, bw, sub, lvl, room, 1);
  } else if ((pc24 == 0x07E040u || pc24 == 0x018000u || pc24 == 0x018088u) && !s_rr_kss.warped) {
    rr_kss_write_stage(iram, bw, sub, lvl, room, 0);
    if (pc24 == 0x018000u || pc24 == 0x018088u) {
      s_rr_kss.warped = 1;
      fprintf(stderr, "[rr_kss] warped sub=%d lvl=%d room=%d at 0x%06X\n",
              sub, lvl, room, pc24);
      fflush(stderr);
    }
  } else if ((pc24 == 0x00C3A8u || pc24 == 0x00C49Au) &&
             s_rr_kss.warped && !s_rr_kss.completed && s_rr_kss.auto_advance &&
             s_rr_kss.gameplay_fields >= 30u && bw[0x1390] == 3u) {
    s_rr_kss.completed = 1;
    printf("[rr_kss] level_complete target=0x%02X\n", s_rr_kss.target);
    fflush(stdout);
  }
}

static const uint32_t k_rr_kss_warp_pcs[4] = {
  0x00C653u, 0x07E040u, 0x018000u, 0x018088u
};
static const uint32_t k_rr_kss_clear_pcs[2] = {
  0x00C3A8u, 0x00C49Au
};

static void rr_kss_ensure_hooks(void) {
  if (!s_rr_kss.apu_clock_set &&
      (s_rr_kss.enabled || (g_snes && g_snes->cart && g_snes->cart->sa1))) {
    s_rr_kss.apu_clock_set = 1;
    RtlApuUseMasterClock(true, 10000u);
  }
  if (s_rr_kss.enabled && g_snes && g_snes->cart && g_snes->cart->sa1) {
    if (s_rr_kss.observer_installed == 0) {
      s_rr_kss.observer_installed = 1;
      sa1_set_observer(g_snes->cart->sa1, k_rr_kss_warp_pcs, 4u, rr_kss_sa1_observer, NULL);
    } else if (s_rr_kss.warped && s_rr_kss.observer_installed == 1) {
      s_rr_kss.observer_installed = 2;
      sa1_set_observer(g_snes->cart->sa1, k_rr_kss_clear_pcs, 2u, rr_kss_sa1_observer, NULL);
    }
  }
}

static void rr_kss_load(void) {
  if (!s_rr_kss.loaded) {
    s_rr_kss.loaded = 1;
    const char *env = getenv("RR_KSS_TARGET_STAGE");
    if (env && *env) {
      char *end = NULL;
      long v = strtol(env, &end, 16);
      if (end != env && v >= 0 && v <= 0x5E) {
        s_rr_kss.enabled = 1;
        s_rr_kss.target = (int)v;
        s_rr_kss.auto_advance = rr_sb_env_flag("RR_KSS_AUTO_ADVANCE");
        fprintf(stderr, "[rr_kss] armed target=0x%02X auto_advance=%d\n",
                s_rr_kss.target, s_rr_kss.auto_advance);
        fflush(stderr);
      }
    }
  }
  rr_kss_ensure_hooks();
}

uint32 rr_kss_boot_press(void) {
  rr_kss_load();
  if (!s_rr_kss.enabled || s_rr_kss.warped) return 0u;
  if (s_rr_kss.field < 90ull || s_rr_kss.field >= 3600ull) return 0u;
  unsigned ph = (unsigned)((s_rr_kss.field - 90ull) % 60ull);
  if (ph < 6u) return RR_SB_PAD_START;
  if (ph >= 30u && ph < 36u) return RR_SB_PAD_A;
  return 0u;
}

static void rr_kss_step(void) {
  rr_kss_load();
  if (!s_rr_kss.enabled || !g_snes || !g_snes->cart || !g_snes->cart->sa1) return;
  s_rr_kss.field++;
  if (s_rr_kss.warped && !s_rr_kss.completed) {
    uint8_t *bw = sa1_cpu_memory_ptr(g_snes->cart->sa1, 0x00u, 0x6000u);
    if (bw && bw[0x1390] == 3u) {
      if (s_rr_kss.gameplay_fields < 1000u) s_rr_kss.gameplay_fields++;
    }
  }
}

/* rr-scope: The Lion King */
/* ── Retro Roulette: hosted The Lion King (RR_TLK_TARGET_STAGE) ───────────────
 * Levels 0x00..0x09 ($7F:FF9E = WRAM 0x1FF9E). Warps on $C0:80FD write 0x0E;
 * clears when $7E:A692 transitions to 0x0001 (death/exit writes 0xFFFF).
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int warped;
  int completed;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_tlk = { 0, 0, -1, 0, 0, 0, 0, 0 };

static uint8 rr_tlk_store_filter(int off, uint8 value) {
  if (!s_rr_tlk.enabled) return value;
  if (!s_rr_tlk.warped && off == 0x1FF9E && value == 0x0Eu) {
    s_rr_tlk.warped = 1;
    fprintf(stderr, "[rr_tlk] warped level=0x%02X at field=%llu\n",
            s_rr_tlk.target, (unsigned long long)s_rr_tlk.field);
    fflush(stderr);
    return (uint8)s_rr_tlk.target;
  }
  if (s_rr_tlk.warped && !s_rr_tlk.completed && s_rr_tlk.auto_advance &&
      s_rr_tlk.gameplay_fields >= 30u && g_snes && g_snes->ram &&
      g_snes->ram[0x1FF9E] == (uint8)s_rr_tlk.target &&
      off == 0xA693 && value == 0x00u && g_snes->ram[0xA692] == 0x01u) {
    s_rr_tlk.completed = 1;
    printf("[rr_tlk] level_complete level=0x%02X\n", s_rr_tlk.target);
    fflush(stdout);
  }
  return value;
}

static void rr_tlk_load(void) {
  if (s_rr_tlk.loaded) return;
  s_rr_tlk.loaded = 1;
  const char *env = getenv("RR_TLK_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || *end != '\0' || v < 0L || v > 0x09L) return;
  s_rr_tlk.enabled = 1;
  s_rr_tlk.target = (int)v;
  s_rr_tlk.auto_advance = rr_sb_env_flag("RR_TLK_AUTO_ADVANCE");
  g_rr_host_store_filter = rr_tlk_store_filter;
  fprintf(stderr, "[rr_tlk] armed target=0x%02X auto_advance=%d\n",
          s_rr_tlk.target, s_rr_tlk.auto_advance);
  fflush(stderr);
}

uint32 rr_tlk_boot_press(void) {
  rr_tlk_load();
  if (!s_rr_tlk.enabled || s_rr_tlk.warped) return 0u;
  if (s_rr_tlk.field < 120ull || s_rr_tlk.field >= 2400ull) return 0u;
  return ((s_rr_tlk.field - 120ull) % 45ull < 6ull) ? RR_SB_PAD_START : 0u;
}

static void rr_tlk_step(void) {
  rr_tlk_load();
  if (!s_rr_tlk.enabled || !g_snes || !g_snes->ram) return;
  s_rr_tlk.field++;
  if (s_rr_tlk.warped && !s_rr_tlk.completed &&
      g_snes->ram[0x1FF9E] == (uint8)s_rr_tlk.target &&
      g_snes->ram[0xA692] == 0x00u && g_snes->ram[0xA693] == 0x00u) {
    if (s_rr_tlk.gameplay_fields < 1000u) s_rr_tlk.gameplay_fields++;
  }
}

/* rr-scope: Super Mario All-Stars */
/* ── Retro Roulette: hosted Super Mario All-Stars (RR_SMAS_TARGET_STAGE) ─────
 * Flat index 0x00..0xAC (173 stages):
 *   0..31   : SMB1 (World 1-1 .. 8-4)
 *   32..83  : Lost Levels (World 1-1 .. D-4)
 *   84..103 : SMB2 (World 1-1 .. 7-2)
 *   104..172: SMB3 (World 1..8 ground map levels + fortresses)
 */
static struct {
  int loaded;
  int enabled;
  int target;
  int auto_advance;
  int sub;     /* 0=SMB1, 1=SMBLL, 2=SMB2, 3=SMB3 */
  int world;
  int lvl;
  int nth;     /* SMB3 fortress index or tile */
  int warped;
  int completed;
  int seen_char_sel;
  int smb2_init_clears;
  int smb3_panel_off;
  uint8 smb3_panel_tile;
  int smb3_in_level;
  uint64_t field;
  unsigned gameplay_fields;
} s_rr_smas = { 0, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0 };

static const uint8 rr_smas_smb1_w[8] = { 0, 5, 10, 14, 19, 23, 27, 32 };
static const uint8 rr_smas_smb1_a[36] = {
  0x25,0x29,0xC0,0x26,0x60, 0x28,0x29,0x01,0x27,0x62, 0x24,0x35,0x20,0x63,
  0x22,0x29,0x41,0x2C,0x61, 0x2A,0x31,0x26,0x62, 0x2E,0x23,0x2D,0x60,
  0x33,0x29,0x01,0x27,0x64, 0x30,0x32,0x21,0x65
};
static const uint8 rr_smas_smbll_w[13] = { 0, 5, 9, 14, 18, 23, 28, 32, 36, 40, 45, 50, 54 };
static const uint8 rr_smas_smbll_a[58] = {
  0x20,0x29,0x40,0x21,0x60, 0x22,0x23,0x24,0x61, 0x25,0x29,0x00,0x26,0x62,
  0x27,0x28,0x2A,0x63, 0x2B,0x29,0x43,0x2C,0x64, 0x2D,0x29,0x01,0x2E,0x65,
  0x2F,0x30,0x31,0x66, 0x32,0x35,0x36,0x67, 0x38,0x06,0x68,0x07,
  0x20,0x3F,0x45,0x21,0x6A, 0x22,0x3F,0x08,0x23,0x6B, 0x24,0x25,0x26,0x6C,
  0x27,0x28,0x29,0x6D
};
static const uint8 rr_smas_smb2_first[7] = { 0, 3, 6, 9, 12, 15, 18 };
static const uint8 rr_smas_smb2_cnt[7]   = { 3, 3, 3, 3, 3, 3, 2 };
static const uint8 rr_smas_smb3_lvls[8]  = { 6, 5, 9, 6, 9, 10, 9, 2 };
static const uint8 rr_smas_smb3_forts[8] = { 1, 1, 2, 2, 1, 3, 2, 1 };

static int rr_smas_area_count(const uint8 *w, const uint8 *a, int world) {
  int base = w[world];
  for (int n = 0; n < 6; ++n) {
    if ((a[base + n] & 0x60u) == 0x60u) return n + 1;
  }
  return 4;
}

static void rr_smas_decode(int idx) {
  if (idx < 32) {
    s_rr_smas.sub = 0;
    s_rr_smas.world = idx / 4;
    s_rr_smas.lvl = idx % 4;
  } else if (idx < 84) {
    int k = idx - 32;
    s_rr_smas.sub = 1;
    s_rr_smas.world = k / 4;
    s_rr_smas.lvl = k % 4;
  } else if (idx < 104) {
    int k = idx - 84;
    s_rr_smas.sub = 2;
    for (int w = 0; w < 7; ++w) {
      if (k < rr_smas_smb2_cnt[w]) {
        s_rr_smas.world = w;
        s_rr_smas.lvl = k;
        return;
      }
      k -= rr_smas_smb2_cnt[w];
    }
  } else {
    int k = idx - 104;
    s_rr_smas.sub = 3;
    for (int w = 0; w < 8; ++w) {
      int n_l = rr_smas_smb3_lvls[w];
      int n_f = rr_smas_smb3_forts[w];
      if (k < n_l) {
        s_rr_smas.world = w;
        s_rr_smas.lvl = 0x03 + k;
        s_rr_smas.nth = 0;
        return;
      }
      k -= n_l;
      if (k < n_f) {
        s_rr_smas.world = w;
        s_rr_smas.lvl = 0x67;
        s_rr_smas.nth = k;
        return;
      }
      k -= n_f;
    }
  }
}

static void rr_smas_load(void) {
  if (s_rr_smas.loaded) return;
  s_rr_smas.loaded = 1;
  const char *env = getenv("RR_SMAS_TARGET_STAGE");
  if (!env || !*env) return;
  char *end = NULL;
  long v = strtol(env, &end, 16);
  if (end == env || v < 0 || v > 0xAC) return;
  s_rr_smas.enabled = 1;
  s_rr_smas.target = (int)v;
  s_rr_smas.auto_advance = rr_sb_env_flag("RR_SMAS_AUTO_ADVANCE");
  rr_smas_decode(s_rr_smas.target);
  fprintf(stderr, "[rr_smas] armed target=0x%02X sub=%d world=%d lvl=0x%02X nth=%d auto_advance=%d\n",
          s_rr_smas.target, s_rr_smas.sub, s_rr_smas.world, s_rr_smas.lvl,
          s_rr_smas.nth, s_rr_smas.auto_advance);
  fflush(stderr);
}

static uint32 rr_smas_drive_and_press(int advance_warps) {
  if (!s_rr_smas.enabled || !g_snes || !g_snes->ram) return 0u;
  uint8 *w = g_snes->ram;
  uint8 g = w[0x1FF00];
  int lit = g_ppu && !(g_ppu->inidisp & 0x80u) && (g_ppu->inidisp & 0x0Fu) == 15u;
  if (g == 0u) {
    if (lit && g_ppu->screenEnabled[0] == 0x01u && g_ppu->bgXsc[0] == 0x73u) {
      int cur = w[0x0218] & 3;
      if (cur != s_rr_smas.sub) {
        if ((s_rr_smas.field % 24ull) < 3ull) return RR_SB_PAD_RIGHT;
      } else {
        if ((s_rr_smas.field % 40ull) < 3ull) return RR_SB_PAD_START;
      }
    } else if (lit && g_ppu->screenEnabled[0] == 0x02u) {
      if ((s_rr_smas.field % 24ull) < 3ull) return RR_SB_PAD_START;
    }
    return 0u;
  }
  if (s_rr_smas.warped) return 0u;
  if (s_rr_smas.sub <= 1 && (g == 0x02u || g == 0x04u)) {
    if (w[0x0770] == 0u) {
      if ((s_rr_smas.field % 24ull) < 3ull) return RR_SB_PAD_START;
    } else if (advance_warps && w[0x0770] == 1u && w[0x0772] == 3u) {
      const uint8 *wt = (g == 0x02u) ? rr_smas_smb1_w : rr_smas_smbll_w;
      const uint8 *at = (g == 0x02u) ? rr_smas_smb1_a : rr_smas_smbll_a;
      int area = s_rr_smas.lvl;
      if (rr_smas_area_count(wt, at, s_rr_smas.world) >= 5 && s_rr_smas.lvl >= 1) {
        area = s_rr_smas.lvl + 1;
      }
      uint8 ptr = at[wt[s_rr_smas.world] + area];
      w[0x075F] = (uint8)s_rr_smas.world;
      w[0x075C] = (uint8)s_rr_smas.lvl;
      w[0x0760] = (uint8)area;
      w[0x0750] = ptr;
      w[0x0751] = 0u; w[0x0752] = 0u; w[0x075B] = 0u;
      w[0x0757] = 1u;
      w[0x0774] = 1u;
      w[0x0772] = 0u;
      s_rr_smas.warped = 1;
      fprintf(stderr, "[rr_smas] warped smb1/ll g=0x%02X %d-%d ptr=0x%02X\n",
              g, s_rr_smas.world + 1, s_rr_smas.lvl + 1, ptr);
      fflush(stderr);
    }
  } else if (s_rr_smas.sub == 2 && g == 0x06u) {
    uint8 level = (uint8)(rr_smas_smb2_first[s_rr_smas.world] + s_rr_smas.lvl);
    int at_title = w[0x0100] == 0x40u && w[0x0775] == 2u && w[0x0217] == 0u && w[0x0789] == 0u;
    int char_sel = w[0x0217] == 1u && w[0x0775] == 2u;
    int playing = w[0x0100] == 0xC0u && w[0x0217] == 0x80u && (w[0x0775] & 7u) == 1u;
    if (at_title) {
      if (advance_warps) {
        w[0x0533] = level;
        w[0x0635] = (uint8)s_rr_smas.world;
      }
      if ((s_rr_smas.field % 24ull) < 3ull) return RR_SB_PAD_START;
    } else if (char_sel) {
      if (advance_warps) s_rr_smas.seen_char_sel = 1;
      if ((s_rr_smas.field % 30ull) < 3ull) return RR_SB_PAD_A;
    } else if (advance_warps && s_rr_smas.seen_char_sel && playing) {
      for (int k = 0; k < 4; ++k) w[0x04E8 + k] = w[0x0533 + k];
      s_rr_smas.smb2_init_clears = (int)w[0x062D] + (int)w[0x062E] + (int)w[0x062F] + (int)w[0x0630];
      s_rr_smas.warped = 1;
      fprintf(stderr, "[rr_smas] warped smb2 %d-%d level=0x%02X\n",
              s_rr_smas.world + 1, s_rr_smas.lvl + 1, level);
      fflush(stderr);
    }
  } else if (s_rr_smas.sub == 3 && g == 0x08u) {
    uint8 nmi = w[0x0100], ts = w[0x070A];
    if (nmi == 0x20u) {
      if (advance_warps) {
        w[0x072B] = 0u;
        w[0x0727] = (uint8)s_rr_smas.world;
      }
      if ((s_rr_smas.field % 24ull) < 3ull) return RR_SB_PAD_START;
    } else if (ts == 0u && nmi == 0xC0u && w[0x0729] == 0x0Du) {
      int seen = 0, found = 0;
      for (int s = 0; s < 4 && !found; ++s) {
        for (int r = 16; r <= 26 && !found; ++r) {
          for (int c = 0; c < 16 && !found; ++c) {
            int off = 0x2000 + s * 0x1B0 + r * 16 + c;
            if (w[off] == (uint8)s_rr_smas.lvl) {
              if (seen == s_rr_smas.nth) {
                if (advance_warps) {
                  w[0x0043] = (uint8)((r - 15) * 16);
                  w[0x0045] = (uint8)s;
                  w[0x0047] = (uint8)(c * 16);
                  w[0x0052] = (uint8)s;
                  w[0x0210] = 0u;
                  w[0x0211] = (uint8)s;
                  s_rr_smas.smb3_panel_off = off;
                  s_rr_smas.smb3_panel_tile = (uint8)s_rr_smas.lvl;
                }
                found = 1;
              }
              seen++;
            }
          }
        }
      }
      if (found && (s_rr_smas.field % 30ull) < 3ull) return RR_SB_PAD_A;
    } else if (advance_warps && ts >= 1u && ts <= 0x0Eu &&
               (nmi == 0xC0u || nmi == 0x80u || nmi == 0x95u || nmi == 0xA0u)) {
      s_rr_smas.warped = 1;
      s_rr_smas.smb3_in_level = 1;
      fprintf(stderr, "[rr_smas] warped smb3 W%d tile=0x%02X nth=%d\n",
              s_rr_smas.world + 1, s_rr_smas.lvl, s_rr_smas.nth);
      fflush(stderr);
    }
  }
  return 0u;
}

uint32 rr_smas_boot_press(void) {
  rr_smas_load();
  return rr_smas_drive_and_press(0);
}

static void rr_smas_step(void) {
  rr_smas_load();
  if (!s_rr_smas.enabled || !g_snes || !g_snes->ram) return;
  s_rr_smas.field++;
  (void)rr_smas_drive_and_press(1);
  if (!s_rr_smas.warped || s_rr_smas.completed) return;
  uint8 *w = g_snes->ram;
  uint8 g = w[0x1FF00];
  if (s_rr_smas.sub <= 1 && (g == 0x02u || g == 0x04u)) {
    if (w[0x0770] == 1u && w[0x0772] == 3u) {
      if (s_rr_smas.gameplay_fields < 1000u) s_rr_smas.gameplay_fields++;
    }
    if (s_rr_smas.gameplay_fields >= 30u) {
      int cleared = (w[0x0770] == 2u) ||
                    (w[0x0770] == 1u && (w[0x075F] != (uint8)s_rr_smas.world || w[0x075C] != (uint8)s_rr_smas.lvl)) ||
                    (w[0x0770] == 1u && w[0x0772] == 3u && w[0x000F] == 4u);
      if (cleared) {
        s_rr_smas.completed = 1;
        printf("[rr_smas] level_complete target=0x%02X\n", s_rr_smas.target);
        fflush(stdout);
      }
    }
  } else if (s_rr_smas.sub == 2 && g == 0x06u) {
    uint8 level = (uint8)(rr_smas_smb2_first[s_rr_smas.world] + s_rr_smas.lvl);
    if (w[0x0100] == 0xC0u && w[0x0217] == 0x80u && (w[0x0775] & 7u) == 1u) {
      if (s_rr_smas.gameplay_fields < 1000u) s_rr_smas.gameplay_fields++;
    }
    if (s_rr_smas.gameplay_fields >= 30u) {
      int cur_clears = (int)w[0x062D] + (int)w[0x062E] + (int)w[0x062F] + (int)w[0x0630];
      int bonus = (w[0x0100] == 0x40u && w[0x0217] == 0u && w[0x0775] == 2u && w[0x0789] == 1u);
      if (cur_clears > s_rr_smas.smb2_init_clears || bonus ||
          (w[0x0533] != level && w[0x0217] == 0x80u)) {
        s_rr_smas.completed = 1;
        printf("[rr_smas] level_complete target=0x%02X\n", s_rr_smas.target);
        fflush(stdout);
      }
    }
  } else if (s_rr_smas.sub == 3 && g == 0x08u) {
    uint8 nmi = w[0x0100], ts = w[0x070A];
    if (ts >= 1u && ts <= 0x0Eu && (nmi == 0xC0u || nmi == 0x80u || nmi == 0x95u || nmi == 0xA0u)) {
      if (s_rr_smas.gameplay_fields < 1000u) s_rr_smas.gameplay_fields++;
    }
    if (s_rr_smas.gameplay_fields >= 30u) {
      int panel_cleared = (ts == 0u && nmi == 0xC0u && s_rr_smas.smb3_panel_off >= 0x2000 &&
                           w[s_rr_smas.smb3_panel_off] != s_rr_smas.smb3_panel_tile);
      int world_adv = (w[0x0727] != (uint8)s_rr_smas.world && w[0x0727] < 8u);
      if (panel_cleared || world_adv) {
        s_rr_smas.completed = 1;
        printf("[rr_smas] level_complete target=0x%02X\n", s_rr_smas.target);
        fflush(stdout);
      }
    }
  }
}

'''
    replace_once(
        "runner/src/beam_frame_driver.c",
        """static void rr_beat_frame(void) {
""",
        module + """static void rr_beat_frame(void) {
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  rr_sb5_step();
""",
        """  rr_sb5_step();
  rr_ark_step();
  rr_bam_step();
  rr_c3_step();
  rr_dkc2_step();
  rr_dkc3_step();
  rr_mm7_step();
  rr_mmx_step();
  rr_mmx2_step();
  rr_mmx3_step();
  rr_kdc_step();
  rr_sgng_step();
  rr_sciv_step();
  rr_jb_step();
  rr_tlk_step();
  rr_kss_step();
  rr_smas_step();
""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """uint32 rr_sb5_boot_press(void);
uint32 rr_boot_press(void) {""",
        """uint32 rr_sb5_boot_press(void);
uint32 rr_ark_boot_press(void);
uint32 rr_bam_boot_press(void);
uint32 rr_c3_boot_press(void);
uint32 rr_dkc2_boot_press(void);
uint32 rr_dkc3_boot_press(void);
uint32 rr_mm7_boot_press(void);
uint32 rr_mmx_boot_press(void);
uint32 rr_mmx2_boot_press(void);
uint32 rr_mmx3_boot_press(void);
uint32 rr_kdc_boot_press(void);
uint32 rr_sgng_boot_press(void);
uint32 rr_sciv_boot_press(void);
uint32 rr_jb_boot_press(void);
uint32 rr_tlk_boot_press(void);
uint32 rr_kss_boot_press(void);
uint32 rr_smas_boot_press(void);
uint32 rr_boot_press(void) {""",
    )
    replace_once(
        "runner/src/beam_frame_driver.c",
        """  const uint32 sb5 = rr_sb5_boot_press();
  if (sb5) return sb5;""",
        """  const uint32 sb5 = rr_sb5_boot_press();
  if (sb5) return sb5;
  const uint32 ark = rr_ark_boot_press();
  if (ark) return ark;
  const uint32 bam = rr_bam_boot_press();
  if (bam) return bam;
  const uint32 c3 = rr_c3_boot_press();
  if (c3) return c3;
  const uint32 dkc2 = rr_dkc2_boot_press();
  if (dkc2) return dkc2;
  const uint32 dkc3 = rr_dkc3_boot_press();
  if (dkc3) return dkc3;
  const uint32 mm7 = rr_mm7_boot_press();
  if (mm7) return mm7;
  const uint32 mmx = rr_mmx_boot_press();
  if (mmx) return mmx;
  const uint32 mmx2 = rr_mmx2_boot_press();
  if (mmx2) return mmx2;
  const uint32 mmx3 = rr_mmx3_boot_press();
  if (mmx3) return mmx3;
  const uint32 kdc = rr_kdc_boot_press();
  if (kdc) return kdc;
  const uint32 sgng = rr_sgng_boot_press();
  if (sgng) return sgng;
  const uint32 sciv = rr_sciv_boot_press();
  if (sciv) return sciv;
  const uint32 jb = rr_jb_boot_press();
  if (jb) return jb;
  const uint32 tlk = rr_tlk_boot_press();
  if (tlk) return tlk;
  const uint32 kss = rr_kss_boot_press();
  if (kss) return kss;
  const uint32 smas = rr_smas_boot_press();
  if (smas) return smas;""",
    )


def rr_tmnt4_area_patch_bytes(data: bytearray) -> bool:
    # Selection is hosted: normal controller startup, then scalar scene reads.
    # Keep codegen and runtime cartridge bytes identical.
    return True


def expected_project_hash(identity: pathlib.Path) -> str:
    for line in identity.read_text(encoding="utf-8").splitlines():
        match = re.match(r"\s*expected_sha256\s*=\s*[\"']?([0-9a-fA-F]{64})", line)
        if match:
            return match.group(1).lower()
    raise RuntimeError("The generated project has no pinned ROM SHA-256 in rom_identity.txt.")


def main() -> int:
    configure_console_encoding()
    parser = argparse.ArgumentParser()
    # --describe answers "which patches does each game get, and are they the
    # ones this launcher expects?" without touching a ROM, so the launcher can
    # name the patches behind an UPDATE and a developer can see a scope typo in
    # one command. Everything else is only required for a real build.
    parser.add_argument("--describe", action="store_true",
                        help="print per-title patch scopes and fingerprints as JSON")
    required = "--describe" not in sys.argv
    parser.add_argument("--rom", required=required, type=pathlib.Path)
    parser.add_argument("--projects-root", required=required, type=pathlib.Path)
    parser.add_argument("--framework-root", required=required, type=pathlib.Path)
    parser.add_argument("--framework-cache", required=required, type=pathlib.Path)
    parser.add_argument("--framework-ref", required=required)
    parser.add_argument("--display-name", required=required)
    parser.add_argument("--result", required=required, type=pathlib.Path)
    parser.add_argument("--generate-only", action="store_true")
    args = parser.parse_args()
    if sys.version_info < (3, 11):
        raise RuntimeError("SNESRecomp generation needs Python 3.11 or newer.")
    if args.describe:
        print(json.dumps(_snes_registry(args.framework_ref or "unpinned")
                         .describe(SNES_TITLES), indent=2))
        return 0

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
    _tmnt4_patched_rom = None
    if args.display_name == "Teenage Mutant Ninja Turtles IV: Turtles in Time":
        # Patch the startup path at $00:A603 so the initial area is derived from
        # $7E:1786 (the drawn scene) instead of always incrementing area from
        # 0. The launcher ships the same deterministically-patched image as the
        # runtime ROM so the host's identity check passes. The original
        # cartridge image is never touched.
        import tempfile

        data = bytearray(rom.read_bytes())
        if rr_tmnt4_area_patch_bytes(data):
            patched = tempfile.NamedTemporaryFile(delete=False, suffix=".sfc")
            patched.write(data)
            patched.close()
            _tmnt4_patched_rom = pathlib.Path(patched.name)
            rom = _tmnt4_patched_rom
    rom_digest = sha256(rom)
    # What this title's build is made of: the patches that apply to it, by name
    # and identity. The launcher keys the build directory and flavour to the
    # fingerprint, so editing a patch scoped to another title no longer retires
    # this one, and reports these identities so an UPDATE can say *why*.
    registry = _snes_registry(args.framework_ref)
    patch_fingerprint = registry.fingerprint(args.display_name)
    patch_identities = {
        patch.name: patch.identity_for(args.display_name)
        for patch in registry.applicable(args.display_name)
    }
    emit(f"SNES patch fingerprint for {args.display_name}: {patch_fingerprint}"
         f" ({len(patch_identities)} of {len(registry.patches)} patches apply)")
    marker = project / ".retro-roulette-rom-sha256"

    def scaffold_project() -> None:
        if project.exists():
            raise RuntimeError(f"Refusing to overwrite an incomplete project directory: {project}")
        # Tell the wizard which interpreter to use instead of letting it
        # re-detect. Its own loop is
        #     for p in python3 python; do "$p" -c ... >/dev/null 2>&1; ...
        # which tests exit status only. On Windows, Git Bash resolves `python3`
        # to the Microsoft Store App Execution Alias at
        # %LOCALAPPDATA%\Microsoft\WindowsApps\python3 -- a file that exists and
        # cannot execute. The loop moves past it and leaves PYTHON pointing at
        # the stub, so the failure surfaces hundreds of lines later and in the
        # wrong place:
        #     setup_project.sh: line 678: .../WindowsApps/python3:
        #     Permission denied
        # at the first fill() call, long after the ROM probe (which ran fine)
        # made it look like Python worked. Hand it the interpreter we already
        # verified, so there is nothing left to guess about.
        wizard_env = dict(os.environ)
        # tool_path for the same reason CMake gets it: Git Bash is an MSYS
        # program, and a backslash path handed to it as a command is parsed as
        # escapes rather than as a path.
        wizard_env["PYTHON"] = tool_path(sys.executable)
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
        ], projects_root, wizard_env)
        marker.write_text(rom_digest + "\n", encoding="ascii")

    if not marker.is_file() or marker.read_text(encoding="ascii").strip().lower() != rom_digest:
        # The ROM image this project was generated from changed (for TMNT IV the
        # compiler now codegens from the area-patched image). Retire the stale
        # project and regenerate from the current ROM so rom_identity.txt and
        # the compiled binary agree.
        if project.exists():
            rmtree_safe(project)
        scaffold_project()
    elif not (project / "CMakeLists.txt").is_file():
        scaffold_project()

    if not (project / "CMakeLists.txt").is_file():
        raise RuntimeError(f"The SNES project scaffold did not create {project}")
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
        payload = {
            "project": str(project),
            "generated": str(generated_dir),
            "rom_sha256": rom_digest,
            "framework_patch": _FRAMEWORK_PATCH_REVISION,
            "patch_fingerprint": patch_fingerprint,
            "patch_identities": patch_identities,
        }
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
        run([cmake, "--build", tool_path(build), "--config", "Release",
             "--parallel", build_jobs()], project, env)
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
            "framework_patch": _FRAMEWORK_PATCH_REVISION,
            "patch_fingerprint": patch_fingerprint,
            "patch_identities": patch_identities,
        }

    result_path.parent.mkdir(parents=True, exist_ok=True)
    result_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    emit("Retro Roulette SNES result: " + json.dumps(payload, sort_keys=True))
    if _tmnt4_patched_rom is not None:
        try:
            _tmnt4_patched_rom.unlink()
        except OSError:
            pass
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"SNES build failed: {exc}", file=sys.stderr, flush=True)
        raise SystemExit(1)
