#!/usr/bin/env python3
"""Stage and build one ROM-specific Sega Genesis Sonic recompilation in app data.

The ROM and generated C never leave the user's machine. Each build is tied by
SHA-256 to its verified cartridge image and uses the pinned segagenesisrecomp
engine plus the pinned game adapter repository.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import patch_scope  # noqa: E402  (needs the path above)

# Runtime compatibility patches applied on top of the pinned engine.
#
# The console-wide revision meant a fix for one Sonic title retired all six
# build flavours, so every Genesis game re-ran the recompiler for a change that
# only ever ran under one title's RR_*_TARGET_STAGE variable. Each patch now
# declares a scope and the launcher keys its build flavour to a fingerprint
# computed from the patches that actually apply to that title. See
# scripts/patch_scope.py; SNES uses the same registry, so the rules are one set.
#
# Bumping this string still retires every Genesis build, which stays available
# for an engine-wide change.
_GENESIS_PATCH_REVISION = "genesis-stage-hook-v15"

#: The Genesis titles in ``src/rom_catalog.cpp``, in catalog order.
GENESIS_TITLES = (
    "Sonic the Hedgehog",
    "Knuckles in Sonic 2",
    "Sonic 3 & Knuckles",
    "Sonic the Hedgehog 3",
)

#: Scope of every patch function. Anything not listed is CORE: forgetting to
#: annotate one rebuilds too much, never too little.
_PATCH_SCOPES = {
    # stage_game_source writes the ROM and spec for exactly one title, so it is
    # scoped to every Genesis title individually: a change to how Sonic 2 is
    # staged must not retire Sonic 3 & Knuckles.
    "stage_game_source": (
        "Sonic the Hedgehog",
        "Knuckles in Sonic 2",
        "Sonic 3 & Knuckles",
        "Sonic the Hedgehog 3",
    ),
    "patch_engine_main_c": patch_scope.CORE,
    "patch_engine_audio_c": patch_scope.CORE,
    "patch_engine_cmd_server_c": patch_scope.CORE,
    "patch_spec_file": patch_scope.CORE,
    "patch_kis2_resources": ["Knuckles in Sonic 2"],
    "patch_cmake_file": patch_scope.CORE,
    "patch_engine_viewer_effects": patch_scope.CORE,
}

_PATCH_LABELS = {
    "stage_game_source": "title source staging",
    "patch_engine_main_c": "engine main stage hook",
    "patch_engine_audio_c": "engine audio patches",
    "patch_engine_cmd_server_c": "engine command server",
    "patch_spec_file": "game spec patches",
    "patch_kis2_resources": "Knuckles in Sonic 2 resources",
    "patch_cmake_file": "engine CMake wiring",
    "patch_engine_viewer_effects": "viewer effects runtime",
}


def _genesis_registry(ref: str = "",
                      per_title_refs: dict[str, str] | None = None
                      ) -> "patch_scope.Registry":
    """One ``Registry`` for Genesis.

    ``ref`` is the engine commit every title would use. Genesis does not work
    that way: each title is staged from its own engine pin
    (``RR_SONIC1_ENGINE_REF``, ``RR_SONIC2_ENGINE_REF``, ``RR_SONIC3K_ENGINE_REF``),
    and that pin is part of the title's fingerprint. ``per_title_refs`` is how
    the launcher hands those over -- see ``--describe`` below. Without it every
    title fingerprints against one ref, which is what made the launcher and the
    helper disagree on every Sonic build.
    """
    registry = patch_scope.Registry("Genesis", ref, _GENESIS_PATCH_REVISION)
    if per_title_refs:
        registry.set_title_refs(per_title_refs)
    for name in ("stage_game_source", "patch_engine_main_c", "patch_engine_audio_c",
                 "patch_engine_cmd_server_c", "patch_spec_file",
                 "patch_kis2_resources", "patch_cmake_file",
                 "patch_engine_viewer_effects"):
        function = globals()[name]
        registry.add(name, _PATCH_SCOPES.get(name, patch_scope.CORE),
                     _GENESIS_PATCH_REVISION, function,
                     _PATCH_LABELS.get(name, name))
    return registry
_SONIC1_ROM_CRC32 = 0xF9394E97
_SKS1_ROM_CRC32 = 0xE01F6ED5
_SONIC2_ROM_CRC32 = 0x7B905383
_SK_2MB_SHA256 = "6e12e6b33c26ebfcd0be433251d21cf6284eafe9f71b027bda3767ae59affec1"
_KIS2_ROM_SHA256 = "3da827d319a60b6180e327c37e1fe5d448746c1644cce01ada1f2788d1e182f4"

_GAME_CONFIGS = {
    "Sonic the Hedgehog": {
        "target": "SonicTheHedgehogRecomp",
        "rom_rel": "game/sonic1.bin",
        "spec_rel": "game/sonic1_spec.c",
        "family": 1,
        "cmake_args": [
            "-DSONIC_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
        ],
        "pass_rom_path": True,
    },
    "Sonic the Hedgehog 2": {
        "target": "SonicTheHedgehog2Recomp",
        "rom_rel": "game/sonic2.bin",
        "spec_rel": "game/sonic2_spec.c",
        "family": 2,
        "cmake_args": [
            "-DSONIC_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
            "-DSONIC2_GAME_VERSION_OVERRIDE=1.2.5",
        ],
        "pass_rom_path": False,
    },
    "Knuckles in Sonic 2": {
        "target": "SonicTheHedgehog2Recomp",
        "rom_rel": "game/sonic2.bin",
        "spec_rel": "game/sonic2_spec.c",
        "family": 2,
        "kis2_mode": True,
        "cmake_args": [
            "-DSONIC_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
            "-DSONIC2_GAME_VERSION_OVERRIDE=1.2.5",
        ],
        "pass_rom_path": False,
    },
    "Sonic 3 & Knuckles": {
        "target": "Sonic3KRecomp",
        "rom_rel": "game/sonic3k/sonic3k.bin",
        "spec_rel": "game/sonic3k/sonic3k_spec.c",
        "family": 3,
        "cmake_args": [
            "-DS3_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
        ],
        "pass_rom_path": False,
    },
    "Sonic the Hedgehog 3": {
        "target": "Sonic3Recomp",
        "rom_rel": "game/sonic3/sonic3.bin",
        "spec_rel": "game/sonic3/sonic3_spec.c",
        "family": 3,
        "cmake_args": [
            "-DS3_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
        ],
        "pass_rom_path": False,
    },
    "Sonic & Knuckles": {
        "target": "SonicAndKnucklesRecomp",
        "rom_rel": "game/sandk/sandk.bin",
        "spec_rel": "game/sandk/sandk_spec.c",
        "family": 3,
        "cmake_args": [
            "-DS3_CLONE_DRIVER_SUPPORT=OFF",
            "-DSONIC_REVERSE_DEBUG=OFF",
        ],
        "pass_rom_path": False,
    },
}

_HOOK_HEADER = r"""/* Generated by Retro Roulette build_genesis.py — direct stage launch hook. */
#ifndef RR_GENESIS_STAGE_HOOK_INC
#define RR_GENESIS_STAGE_HOOK_INC

#include <stdlib.h>
#include <stdint.h>
#include <string.h>

extern void glue_restart_game_fiber(uint32_t resume_pc);
extern const GameSpec g_game_spec;

static int rr_genesis_stage_parsed = 0;
static int rr_genesis_stage_enabled = 0;
static uint16_t rr_genesis_target_stage = 0;
static int rr_genesis_stage_applied = 0;
#if RR_SONIC_GAME_FAMILY == 1
static uint16_t rr_genesis_prev_title_x = 0;
#elif RR_SONIC_GAME_FAMILY == 2 || RR_SONIC_GAME_FAMILY == 3
static uint16_t rr_genesis_prev_demo_timer = 0;
#endif

static void rr_genesis_parse_target_stage(void)
{
    const char *env;
    char *endptr = NULL;
    unsigned long val;
    if (rr_genesis_stage_parsed) {
        return;
    }
    rr_genesis_stage_parsed = 1;
    env = getenv("RR_SONIC_TARGET_STAGE");
    if (!env || !env[0]) {
        return;
    }
    val = strtoul(env, &endptr, 0);
    if (endptr == env || *endptr != '\0' || val > 0xFFFFul) {
        return;
    }
    rr_genesis_target_stage = (uint16_t)val;
    rr_genesis_stage_enabled = 1;
}

static void rr_genesis_apply_target_stage(void)
{
    uint8_t mode;
    uint8_t zone;
    uint8_t act;
    uint32_t initial_ssp;

    rr_genesis_parse_target_stage();
    if (!rr_genesis_stage_enabled || rr_genesis_stage_applied) {
        return;
    }
    mode = (uint8_t)(g_ram[0xF600] & 0x7Fu);

#if RR_SONIC_GAME_FAMILY == 1
    /* LevelDataLoad ($003068) initializes v_player+obX ($FFD008) to $0050
     * before $FFD040=$0E ($003122) and NewPLC(0) ($00315A). If a wall-frame
     * cycle-budget yield lands inside the ~23.6k-cycle window between $003122
     * and $00315A, $FFD008 is already non-zero while PLC_Main has not even
     * been queued yet. Require Tit_MainLoop ($00319A) to be actively
     * advancing $FFD008 past $0050 after both the PLC queue head ($FFF680)
     * and remaining-tile counter ($FFF6F8) are zero. */
    {
        uint16_t title_x;
        if (mode != 0x04u ||
            g_ram[0xD040] != 0x0Eu ||
            (g_ram[0xF680] | g_ram[0xF681] | g_ram[0xF682] | g_ram[0xF683]) != 0u ||
            (g_ram[0xF6F8] | g_ram[0xF6F9]) != 0u) {
            rr_genesis_prev_title_x = 0;
            return;
        }
        title_x = (uint16_t)(((uint16_t)g_ram[0xD008] << 8) | g_ram[0xD009]);
        if (title_x <= 0x0050u ||
            rr_genesis_prev_title_x == 0u ||
            title_x <= rr_genesis_prev_title_x) {
            rr_genesis_prev_title_x = title_x;
            return;
        }
    }
#elif RR_SONIC_GAME_FAMILY == 2
    {
        uint16_t demo_timer;
        if (mode != 0x04u ||
            g_ram[0xB040] != 0x0Eu ||
            (g_ram[0xF680] | g_ram[0xF681] | g_ram[0xF682] | g_ram[0xF683]) != 0u ||
            (g_ram[0xF6F8] | g_ram[0xF6F9]) != 0u) {
            rr_genesis_prev_demo_timer = 0;
            return;
        }
        demo_timer = (uint16_t)(((uint16_t)g_ram[0xF614] << 8) | g_ram[0xF615]);
        if (demo_timer == 0u || rr_genesis_prev_demo_timer <= demo_timer) {
            rr_genesis_prev_demo_timer = demo_timer;
            return;
        }
    }
#elif RR_SONIC_GAME_FAMILY == 3
    {
        uint16_t demo_timer;
        if (mode != 0x04u ||
            (g_ram[0xB000] | g_ram[0xB001] | g_ram[0xB002] | g_ram[0xB003]) == 0u) {
            rr_genesis_prev_demo_timer = 0;
            return;
        }
        demo_timer = (uint16_t)(((uint16_t)g_ram[0xF614] << 8) | g_ram[0xF615]);
        if (demo_timer == 0u || rr_genesis_prev_demo_timer <= demo_timer) {
            rr_genesis_prev_demo_timer = demo_timer;
            return;
        }
    }
#endif

    zone = (uint8_t)((rr_genesis_target_stage >> 8) & 0xFFu);
    act = (uint8_t)(rr_genesis_target_stage & 0xFFu);

    g_ram[0xFE10] = zone;
    g_ram[0xFE11] = act;
    g_ram[0xFE12] = 3;

#if RR_SONIC_GAME_FAMILY == 1
    g_ram[0xFE16] = 0;
    g_ram[0xFE18] = 0;
    memset(&g_ram[0xFE20], 0, 10); /* v_rings, v_time, v_score */
    g_ram[0xFE30] = 0;
    g_ram[0xFE31] = 0;
    memset(&g_ram[0xFE57], 0, 9);  /* v_emeralds, v_emldlist */
    g_ram[0xFE08] = 0;
    g_ram[0xFE09] = 0;
    g_ram[0xFFC0] = 0x00u;         /* v_scorelife = 5000 (50,000 pts) */
    g_ram[0xFFC1] = 0x00u;
    g_ram[0xFFC2] = 0x13u;
    g_ram[0xFFC3] = 0x88u;
    g_ram[0xFFF0] = 0;
    g_ram[0xFFF1] = 0;
    g_ram[0xFFFA] = 0;
    g_ram[0xFFFB] = 0;
#elif RR_SONIC_GAME_FAMILY == 2
    g_ram[0xFE16] = 0;
    g_ram[0xFE17] = 0;
    g_ram[0xFE18] = 0;
    g_ram[0xFEC6] = 3;             /* Lives_count_2P */
    memset(&g_ram[0xFE20], 0, 10); /* Ring_count, Timer, Score */
    memset(&g_ram[0xFED0], 0, 10); /* Ring_count_2P, Timer_2P, Score_2P */
    memset(&g_ram[0xFFB0], 0, 10); /* Got_Emerald, Got_Emeralds_array */
    g_ram[0xFFC0] = 0x00u;         /* Next_extra_life_score = 5000 */
    g_ram[0xFFC1] = 0x00u;
    g_ram[0xFFC2] = 0x13u;
    g_ram[0xFFC3] = 0x88u;
    g_ram[0xFFC4] = 0x00u;         /* Next_extra_life_score_2P = 5000 */
    g_ram[0xFFC5] = 0x00u;
    g_ram[0xFFC6] = 0x13u;
    g_ram[0xFFC7] = 0x88u;
    g_ram[0xFFD8] = 0;
    g_ram[0xFFD9] = 0;
    g_ram[0xFF8A] = 0;
    g_ram[0xFF8B] = 0;
    g_ram[0xFE02] = 0;
    g_ram[0xFE03] = 0;
    g_ram[0xFFF0] = 0;
    g_ram[0xFFF1] = 0;
    g_ram[0xFE30] = 0;
    g_ram[0xFE31] = 0;
    g_ram[0xFEE0] = 0;
    g_ram[0xFEE1] = 0;
    g_ram[0xFE08] = 0;
    g_ram[0xFE09] = 0;
#elif RR_SONIC_GAME_FAMILY == 3
    g_ram[0xEE4E] = zone;
    g_ram[0xEE4F] = act;
    g_ram[0xFE2A] = 0;
    g_ram[0xFE2B] = 0;
    g_ram[0xFE2C] = zone;
    g_ram[0xFE2D] = act;
    g_ram[0xFE48] = 0;
    g_ram[0xFF08] = 0;
    g_ram[0xFF09] = 0;
    g_ram[0xFFD0] = 0;
    g_ram[0xFFD1] = 0;
    g_ram[0xFFF0] = 0;
    g_ram[0xFFF1] = 0;
    g_ram[0xFFD8] = 0;
    g_ram[0xFFD9] = 0;
    g_ram[0xFFE8] = 0;
    g_ram[0xFFE9] = 0;
    g_ram[0xFE02] = 0;
    g_ram[0xFE03] = 0;
    g_ram[0xFE08] = 0;
    g_ram[0xFE09] = 0;
    if (rr_genesis_target_stage == 0x0C00u) {
        g_ram[0xFFB0] = 7;
        g_ram[0xFFB1] = 7;
    }
#endif

    g_ram[0xF600] = 0x0Cu;

    /* Exit the title-screen loop cleanly by restarting the game fiber at
     * MainGameLoop/GameLoop so title code cannot overwrite v_zone or loop
     * in the background. */
    initial_ssp = ((uint32_t)g_rom[0] << 24)
                | ((uint32_t)g_rom[1] << 16)
                | ((uint32_t)g_rom[2] << 8)
                |  (uint32_t)g_rom[3];
    if (initial_ssp != 0u) {
        g_cpu.A[7] = initial_ssp;
    }
    g_cpu.SR = 0x2300u;
    if (g_game_spec.dispatch_main_loop_pc != 0u) {
        glue_restart_game_fiber(g_game_spec.dispatch_main_loop_pc);
    }

    rr_genesis_stage_applied = 1;
}

#ifdef SONIC2_MUSIC_DRIVER
static void rr_genesis_on_frame_post_s2cd(uint64_t frame_count)
{
    s2_cd_theme_tick(frame_count);
    rr_genesis_apply_target_stage();
}
#else
static void rr_genesis_on_frame_post(uint64_t frame_count)
{
    (void)frame_count;
    rr_genesis_apply_target_stage();
}
#endif

#ifdef RR_KIS2_MODE
#include "sonic2_resources.h"
#include <stdio.h>
#include <string.h>

static void rr_kis2_load_settings(const char *settings_path)
{
    s2_options_load(settings_path);
    s2_party.s3k_enabled = 1;
    s2_party.knuckles_campaign_enabled = 1;
    s2_party.save_menu_enabled = 0;
    s2_party.roster.slots = 1;
    snprintf(s2_party.roster.character[0], sizeof s2_party.roster.character[0], "knuckles");
    for (unsigned i = 1; i < S2_MAX_PLAYERS; ++i) {
        snprintf(s2_party.roster.character[i], sizeof s2_party.roster.character[i], "none");
    }
    s2_resource_set(S2_RESOURCE_SK, RR_S2_SK_DONOR_PATH);
    s2_resource_set(S2_RESOURCE_KIS2, RR_S2_KIS2_DONOR_PATH);
    s2_roster_validate(&s2_party.roster);
}
#endif

#endif
"""


def rmtree_safe(path: pathlib.Path) -> None:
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
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure:
            try:
                reconfigure(errors="backslashreplace")
            except (OSError, ValueError):
                pass


def build_jobs() -> str:
    """How many compilation jobs a native build gets.

    Shared rule with build_snes.py: size to the machine, capped so a many-core
    box does not run out of memory. RR_BUILD_JOBS overrides. This used to cap at
    8 here and hardcode 2 in the SNES helper.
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


def tool_path(path: pathlib.Path) -> str:
    return str(path).replace("\\", "/")


def sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def c_string_literal(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def patch_spec_file(
    spec_path: pathlib.Path,
    family: int,
    kis2_donors: tuple[str, str] | None = None,
) -> None:
    hook_path = spec_path.parent / "retro_roulette_genesis_hook.inc"
    hook_path.write_text(_HOOK_HEADER, encoding="utf-8")

    text = spec_path.read_text(encoding="utf-8")
    if "rr_genesis_on_frame_post" in text:
        return

    anchor = "const GameSpec g_game_spec"
    idx = text.find(anchor)
    if idx < 0:
        raise RuntimeError(f"Could not locate '{anchor}' in {spec_path}")

    inject_lines = [f"#define RR_SONIC_GAME_FAMILY {family}"]
    if kis2_donors is not None:
        sk_donor_path, kis2_donor_path = kis2_donors
        inject_lines.extend([
            "#define RR_KIS2_MODE 1",
            f"#define RR_S2_SK_DONOR_PATH {c_string_literal(sk_donor_path)}",
            f"#define RR_S2_KIS2_DONOR_PATH {c_string_literal(kis2_donor_path)}",
        ])
    inject_lines.append('#include "retro_roulette_genesis_hook.inc"\n\n')
    inject = "\n".join(inject_lines)
    text = text[:idx] + inject + text[idx:]

    patched = re.sub(
        r"(\.on_frame_post\s*=\s*)NULL(\s*,)",
        r"\1rr_genesis_on_frame_post\2",
        text,
    )
    if family == 2:
        patched = re.sub(
            r"(\.on_frame_post\s*=\s*)s2_cd_theme_tick(\s*,)",
            r"\1rr_genesis_on_frame_post_s2cd\2",
            patched,
        )
    if "rr_genesis_on_frame_post" not in patched:
        raise RuntimeError(f"Could not wire .on_frame_post hook in {spec_path}")
    if kis2_donors is not None:
        patched = re.sub(
            r"(\.load_settings\s*=\s*)s2_options_load(\s*,)",
            r"\1rr_kis2_load_settings\2",
            patched,
        )
        if "rr_kis2_load_settings" not in patched:
            raise RuntimeError(f"Could not wire .load_settings hook in {spec_path}")
    spec_path.write_text(patched, encoding="utf-8")


def patch_kis2_resources(resources_path: pathlib.Path) -> None:
    text = resources_path.read_text(encoding="utf-8")
    size_old = (
        "size_t size = i==S2_RESOURCE_KIS2?0x340000:i==S2_RESOURCE_MEGAMIX?1283224:i==S2_RESOURCE_AMY?0x200000:0x400000;"
    )
    size_new = (
        "size_t size = i==S2_RESOURCE_KIS2?0x340000:i==S2_RESOURCE_MEGAMIX?1283224:0x200000;"
    )
    if size_old not in text:
        raise RuntimeError(f"Could not locate donor size table in {resources_path}")
    text = text.replace(size_old, size_new, 1)

    hash_old = 'if (strcmp(hex, hashes[i])) { free(rom); return fail(i, "Wrong donor revision (SHA-256 mismatch)"); }'
    hash_new = (
        f'int sk_standalone = (i == S2_RESOURCE_SK && size == 0x200000 && strcmp(hex, "{_SK_2MB_SHA256}") == 0);\n'
        '    if (!sk_standalone && strcmp(hex, hashes[i])) { free(rom); return fail(i, "Wrong donor revision (SHA-256 mismatch)"); }'
    )
    if hash_old not in text:
        raise RuntimeError(f"Could not locate donor SHA-256 check in {resources_path}")
    text = text.replace(hash_old, hash_new, 1)

    save_old = "if (ok && i==S2_RESOURCE_SK) ok=s2_save_assets_decode(rom,size,&menu,errors[i],sizeof errors[i]);"
    save_new = "if (ok && i==S2_RESOURCE_SK && !sk_standalone) ok=s2_save_assets_decode(rom,size,&menu,errors[i],sizeof errors[i]);"
    if save_old not in text:
        raise RuntimeError(f"Could not locate save-assets decode check in {resources_path}")
    text = text.replace(save_old, save_new, 1)

    resources_path.write_text(text, encoding="utf-8")


def patch_cmake_file(cmake_path: pathlib.Path, family: int) -> None:
    if family != 3:
        return
    original = cmake_path.read_text(encoding="utf-8")
    old_block = """    get_filename_component(_dir "${_dir}" REALPATH)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_dir}" rev-parse HEAD
        OUTPUT_VARIABLE S3_${_repo}_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _git_result)
    if(NOT _git_result EQUAL 0)
        message(FATAL_ERROR "Cannot identify ${_repo} source commit")
    endif()"""
    new_block = """    get_filename_component(_dir "${_dir}" REALPATH)
    if(EXISTS "${_dir}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_dir}" rev-parse HEAD
            OUTPUT_VARIABLE S3_${_repo}_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _git_result
            ERROR_QUIET)
        if(NOT _git_result EQUAL 0)
            set(S3_${_repo}_COMMIT "staged")
        endif()
    else()
        set(S3_${_repo}_COMMIT "staged")
    endif()"""
    if old_block in original:
        cmake_path.write_text(original.replace(old_block, new_block, 1), encoding="utf-8")
        return
    needle = 'message(FATAL_ERROR "Cannot identify ${_repo} source commit")'
    replacement = 'set(S3_${_repo}_COMMIT "staged")'
    if needle not in original:
        raise RuntimeError(f"Could not find expected commit-check block in {cmake_path}")
    cmake_path.write_text(original.replace(needle, replacement), encoding="utf-8")


def stage_game_source(
    game_source_root: pathlib.Path,
    staged_root: pathlib.Path,
    rom_path: pathlib.Path,
    rom_digest: str,
    engine_ref: str,
    config: dict,
) -> None:
    kis2_mode = bool(config.get("kis2_mode"))
    stamp_file = staged_root / ".retro-roulette-genesis-stamp"
    stamp_parts = [
        rom_digest,
        _GENESIS_PATCH_REVISION,
        engine_ref,
        config["target"],
        str(config["family"]),
    ]
    if int(config["family"]) == 3:
        stamp_parts.append("s3-cmake-commit-fallback-v2")
    if kis2_mode:
        stamp_parts.append("kis2-mode-v1")
    expected_stamp = "\n".join(stamp_parts) + "\n"
    if stamp_file.is_file() and stamp_file.read_text(encoding="utf-8") == expected_stamp:
        return

    if staged_root.exists():
        rmtree_safe(staged_root)

    skip_dirs = {
        ".git",
        "segagenesisrecomp",
        "s1disasm",
        "s2disasm",
        "skdisasm",
        "tests",
        "build",
    }
    skip_exts = {".bin", ".gen", ".smd"}

    def ignore_entries(cur_dir: str, entries: list[str]) -> set[str]:
        ignored: set[str] = set()
        cur_path = pathlib.Path(cur_dir)
        for entry in entries:
            lower = entry.lower()
            is_dir = (cur_path / entry).is_dir()
            if (is_dir and (entry in skip_dirs or lower.startswith("build-"))) or entry in {".git", "segagenesisrecomp"}:
                ignored.add(entry)
            elif not is_dir and any(lower.endswith(ext) for ext in skip_exts):
                ignored.add(entry)
        return ignored

    shutil.copytree(game_source_root, staged_root, ignore=ignore_entries, symlinks=False)

    rom_dest = staged_root / config["rom_rel"]
    rom_dest.parent.mkdir(parents=True, exist_ok=True)
    kis2_donors: tuple[str, str] | None = None
    if kis2_mode:
        rom_bytes = rom_path.read_bytes()
        if len(rom_bytes) != 0x340000 or hashlib.sha256(rom_bytes).hexdigest() != _KIS2_ROM_SHA256:
            raise RuntimeError(f"Expected the 3,407,872-byte Knuckles in Sonic 2 lock-on ROM: {rom_path}")
        sk_slice = rom_bytes[:0x200000]
        s2_slice = rom_bytes[0x200000:0x300000]
        if hashlib.sha256(sk_slice).hexdigest() != _SK_2MB_SHA256:
            raise RuntimeError("Knuckles in Sonic 2 ROM failed internal S&K donor verification.")
        if (zlib.crc32(s2_slice) & 0xFFFFFFFF) != _SONIC2_ROM_CRC32:
            raise RuntimeError("Knuckles in Sonic 2 ROM failed internal Sonic 2 Rev A verification.")
        rom_dest.write_bytes(s2_slice)
        sk_donor_dest = staged_root / "game" / "sk_donor.bin"
        kis2_donor_dest = staged_root / "game" / "kis2_donor.md"
        sk_donor_dest.write_bytes(sk_slice)
        kis2_donor_dest.write_bytes(rom_bytes)
        patch_kis2_resources(staged_root / "game" / "sonic2_resources.c")
        kis2_donors = (
            tool_path(sk_donor_dest.resolve()),
            tool_path(kis2_donor_dest.resolve()),
        )
    elif int(config["family"]) == 1:
        rom_bytes = rom_path.read_bytes()
        if len(rom_bytes) == 0x280000 and (zlib.crc32(rom_bytes) & 0xFFFFFFFF) == _SKS1_ROM_CRC32:
            s1_slice = rom_bytes[0x200000:]
            if (zlib.crc32(s1_slice) & 0xFFFFFFFF) != _SONIC1_ROM_CRC32:
                raise RuntimeError("Sonic & Knuckles + Sonic 1 ROM failed internal Sonic 1 REV00 verification.")
            rom_dest.write_bytes(s1_slice)
        else:
            shutil.copy2(rom_path, rom_dest)
    else:
        shutil.copy2(rom_path, rom_dest)

    patch_cmake_file(staged_root / "CMakeLists.txt", int(config["family"]))
    patch_spec_file(staged_root / config["spec_rel"], int(config["family"]), kis2_donors=kis2_donors)
    stamp_file.write_text(expected_stamp, encoding="utf-8")


def patch_engine_main_c(main_c_path: pathlib.Path) -> None:
    text = main_c_path.read_text(encoding="utf-8")
    patched = text

    if "/* retro-roulette-fill-window */" not in patched:
        # Stretch the Genesis frame across the entire game window instead of
        # letterboxing via SDL_RenderSetLogicalSize / integer scaling.
        min_size_re = re.compile(
            r"SDL_SetWindowMinimumSize\s*\(\s*window\s*,\s*integer\s*\?\s*w\s*:\s*1\s*,\s*integer\s*\?\s*h\s*:\s*1\s*\)"
        )
        int_scale_re = re.compile(
            r"SDL_RenderSetIntegerScale\s*\(\s*renderer\s*,\s*integer\s*\?\s*SDL_TRUE\s*:\s*SDL_FALSE\s*\)"
        )
        logical_re = re.compile(
            r"SDL_RenderSetLogicalSize\s*\(\s*renderer\s*,\s*w\s*,\s*h\s*\)"
        )

        if not logical_re.search(patched):
            raise RuntimeError(f"Could not locate SDL_RenderSetLogicalSize(renderer, w, h) in {main_c_path}")

        if min_size_re.search(patched):
            patched = min_size_re.sub("SDL_SetWindowMinimumSize(window, 1, 1)", patched, count=1)
        if int_scale_re.search(patched):
            patched = int_scale_re.sub("SDL_RenderSetIntegerScale(renderer, SDL_FALSE)", patched, count=1)
        patched = logical_re.sub(
            "/* retro-roulette-fill-window */ SDL_RenderSetLogicalSize(renderer, 0, 0)",
            patched,
            count=1,
        )

        overlay_re = re.compile(
            r"logical_w\s*=\s*display_logical_width\s*\(\s*\)\s*;\s*logical_h\s*=\s*display_logical_height\s*\(\s*\)\s*;"
        )
        if overlay_re.search(patched):
            patched = overlay_re.sub(
                "SDL_GetRendererOutputSize(renderer, &logical_w, &logical_h);",
                patched,
                count=1,
            )

    if "/* retro-roulette-port-debug */" not in patched:
        debug_server_anchor = (
            "    if (s_debug_enabled)\n"
            "        cmd_server_init(debug_port);"
        )
        if debug_server_anchor not in patched:
            raise RuntimeError(f"Could not locate cmd_server_init(debug_port) in {main_c_path}")
        patched = patched.replace(
            debug_server_anchor,
            "    /* retro-roulette-port-debug */\n"
            "    if (debug_port_cli > 0)\n"
            "        s_debug_enabled = 1;\n"
            "    if (s_debug_enabled)\n"
            "        cmd_server_init(debug_port);",
            1,
        )

    if "/* retro-roulette-savestate-rewind-gate */" not in patched:
        gate_helpers_anchor = "int runner_save_state_file(const char *path);"
        if gate_helpers_anchor not in patched:
            raise RuntimeError(f"Could not locate runner_save_state_file declaration in {main_c_path}")
        patched = patched.replace(
            gate_helpers_anchor,
            "/* retro-roulette-savestate-rewind-gate */\n"
            "static int rr_genesis_savestates_unlocked(void) {\n"
            "    const char *v = getenv(\"RR_SAVESTATES_UNLOCKED\");\n"
            "    return v && v[0] == '1';\n"
            "}\n"
            "static struct {\n"
            "    int live_enabled;\n"
            "    long long last_seq;\n"
            "    long long last_trigger;\n"
            "    unsigned poll_div;\n"
            "} s_rr_genesis_rewind = { -1, -1, 0, 0 };\n"
            "static int rr_genesis_rewind_unlocked(void) {\n"
            "    if (s_rr_genesis_rewind.live_enabled >= 0)\n"
            "        return s_rr_genesis_rewind.live_enabled != 0;\n"
            "    const char *v = getenv(\"RR_REWIND_UNLOCKED\");\n"
            "    return v && v[0] == '1';\n"
            "}\n"
            "static int rr_genesis_rewind_tick(int *overlay_req, int *cfg_enabled, int *cfg_depth, int *cfg_interval) {\n"
            "    if ((s_rr_genesis_rewind.poll_div++ & 7u) != 0u) return 0;\n"
            "    const char *cf = getenv(\"RR_REWIND_CONTROL_FILE\");\n"
            "    if (!cf || !cf[0]) return 0;\n"
            "    FILE *fp = fopen(cf, \"rb\");\n"
            "    if (!fp) return 0;\n"
            "    char buf[512];\n"
            "    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);\n"
            "    fclose(fp);\n"
            "    buf[rd] = '\\0';\n"
            "    long long seq = -1;\n"
            "    int enabled = rr_genesis_rewind_unlocked() ? 1 : 0;\n"
            "    int depth = cfg_depth ? *cfg_depth : 80;\n"
            "    int interval = cfg_interval ? *cfg_interval : 15;\n"
            "    long long trigger = -1;\n"
            "    char *p = buf;\n"
            "    while (p && *p) {\n"
            "        char *nl = strchr(p, '\\n');\n"
            "        if (nl) *nl = '\\0';\n"
            "        char *cr = strchr(p, '\\r');\n"
            "        if (cr) *cr = '\\0';\n"
            "        if (strncmp(p, \"seq=\", 4) == 0) seq = strtoll(p + 4, NULL, 10);\n"
            "        else if (strncmp(p, \"enabled=\", 8) == 0) enabled = atoi(p + 8) ? 1 : 0;\n"
            "        else if (strncmp(p, \"depth=\", 6) == 0) depth = atoi(p + 6);\n"
            "        else if (strncmp(p, \"interval=\", 9) == 0) interval = atoi(p + 9);\n"
            "        else if (strncmp(p, \"trigger=\", 8) == 0) trigger = strtoll(p + 8, NULL, 10);\n"
            "        p = nl ? (nl + 1) : NULL;\n"
            "    }\n"
            "    if (seq < 0 || seq == s_rr_genesis_rewind.last_seq) return 0;\n"
            "    s_rr_genesis_rewind.last_seq = seq;\n"
            "    int prev_enabled = rr_genesis_rewind_unlocked() ? 1 : 0;\n"
            "    int changed = (enabled != prev_enabled);\n"
            "    s_rr_genesis_rewind.live_enabled = enabled;\n"
            "    if (cfg_enabled && *cfg_enabled != enabled) { *cfg_enabled = enabled; changed = 1; }\n"
            "    if (cfg_depth && depth > 0 && *cfg_depth != depth) { *cfg_depth = depth; changed = 1; }\n"
            "    if (cfg_interval && interval > 0 && *cfg_interval != interval) { *cfg_interval = interval; changed = 1; }\n"
            "    if (trigger > s_rr_genesis_rewind.last_trigger) {\n"
            "        s_rr_genesis_rewind.last_trigger = trigger;\n"
            "        if (overlay_req && enabled) *overlay_req = 1;\n"
            "    }\n"
            "    return changed;\n"
            "}\n"
            "typedef struct { uint32_t addr; uint8_t val; } RrGenesisInvincHold;\n"
            "static struct {\n"
            "    int inited;\n"
            "    long long last_seq;\n"
            "    unsigned poll_div;\n"
            "    int count;\n"
            "    RrGenesisInvincHold holds[16];\n"
            "} s_rr_genesis_invinc = { 0, -1, 0, 0, {{0, 0}} };\n"
            "static void rr_genesis_invinc_parse(const char *spec) {\n"
            "    s_rr_genesis_invinc.count = 0;\n"
            "    if (!spec || !*spec) return;\n"
            "    const char *p = spec;\n"
            "    while (*p && s_rr_genesis_invinc.count < 16) {\n"
            "        while (*p == ',' || *p == ' ' || *p == '\\t') p++;\n"
            "        if (!*p) break;\n"
            "        char *colon = NULL;\n"
            "        unsigned long addr = strtoul(p, &colon, 16);\n"
            "        if (!colon || *colon != ':') break;\n"
            "        char *end = NULL;\n"
            "        unsigned long val = strtoul(colon + 1, &end, 16);\n"
            "        if (end == colon + 1) break;\n"
            "        s_rr_genesis_invinc.holds[s_rr_genesis_invinc.count].addr = (uint32_t)(addr & 0xFFFFu);\n"
            "        s_rr_genesis_invinc.holds[s_rr_genesis_invinc.count].val = (uint8_t)(val & 0xFFu);\n"
            "        s_rr_genesis_invinc.count++;\n"
            "        p = end;\n"
            "    }\n"
            "}\n"
            "static void rr_genesis_invinc_tick(void) {\n"
            "    extern uint8_t g_ram[];\n"
            "    if (!s_rr_genesis_invinc.inited) {\n"
            "        s_rr_genesis_invinc.inited = 1;\n"
            "        rr_genesis_invinc_parse(getenv(\"RR_INVINCIBILITY_HOLDS\"));\n"
            "    }\n"
            "    if ((s_rr_genesis_invinc.poll_div++ & 7u) == 0u) {\n"
            "        const char *cf = getenv(\"RR_INVINCIBILITY_CONTROL_FILE\");\n"
            "        if (cf && cf[0]) {\n"
            "            FILE *fp = fopen(cf, \"rb\");\n"
            "            if (fp) {\n"
            "                char buf[512];\n"
            "                size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);\n"
            "                fclose(fp);\n"
            "                buf[rd] = '\\0';\n"
            "                long long seq = -1;\n"
            "                const char *holds = NULL;\n"
            "                char *p = buf;\n"
            "                while (p && *p) {\n"
            "                    char *nl = strchr(p, '\\n');\n"
            "                    if (nl) *nl = '\\0';\n"
            "                    char *cr = strchr(p, '\\r');\n"
            "                    if (cr) *cr = '\\0';\n"
            "                    if (strncmp(p, \"seq=\", 4) == 0) seq = strtoll(p + 4, NULL, 10);\n"
            "                    else if (strncmp(p, \"holds=\", 6) == 0) holds = p + 6;\n"
            "                    p = nl ? (nl + 1) : NULL;\n"
            "                }\n"
            "                if (seq >= 0 && seq != s_rr_genesis_invinc.last_seq) {\n"
            "                    s_rr_genesis_invinc.last_seq = seq;\n"
            "                    rr_genesis_invinc_parse(holds ? holds : \"\");\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    for (int i = 0; i < s_rr_genesis_invinc.count; ++i) {\n"
            "        g_ram[s_rr_genesis_invinc.holds[i].addr] = s_rr_genesis_invinc.holds[i].val;\n"
            "    }\n"
            "}\n"
            "int runner_save_state_file(const char *path);",
            1,
        )

        runtime_ui_anchor = (
            '    if (g_game_spec.state_size && (!strcmp(i->key,"states.save") || !strcmp(i->key,"states.load"))) {'
        )
        if runtime_ui_anchor not in patched:
            raise RuntimeError(f"Could not locate runtime_ui_action state handler in {main_c_path}")
        patched = patched.replace(
            runtime_ui_anchor,
            '    if (g_game_spec.state_size && (!strcmp(i->key,"states.save") || !strcmp(i->key,"states.load"))) {\n'
            '        if (!rr_genesis_savestates_unlocked()) return 0;',
            1,
        )

        rewind_cfg_anchor = (
            "    genesis_local_states_configure(*s_data_dir?s_data_dir:s_exe_dir, g_app_config.rewind_enabled &&\n"
            "                                   (!g_game_spec.state_unavailable_reason ||\n"
            "                                    !g_game_spec.state_unavailable_reason()),"
        )
        if rewind_cfg_anchor not in patched:
            raise RuntimeError(f"Could not locate genesis_local_states_configure call in {main_c_path}")
        patched = patched.replace(
            rewind_cfg_anchor,
            "    genesis_local_states_configure(*s_data_dir?s_data_dir:s_exe_dir, rr_genesis_rewind_unlocked() && g_app_config.rewind_enabled &&\n"
            "                                   (!g_game_spec.state_unavailable_reason ||\n"
            "                                    !g_game_spec.state_unavailable_reason()),",
            1,
        )

        fkey_anchor = (
            "                if (!ev.key.repeat && !(ev.key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL)) &&\n"
            "                    ev.key.keysym.sym == SDLK_F7) {\n"
            "                    overlay_request = 2; continue;\n"
            "                }\n"
            "                if (!ev.key.repeat && !(ev.key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL)) &&\n"
            "                    ev.key.keysym.sym == SDLK_F8) {\n"
            "                    overlay_request = 1; continue;\n"
            "                }"
        )
        if fkey_anchor not in patched:
            raise RuntimeError(f"Could not locate F7/F8 overlay hotkeys in {main_c_path}")
        patched = patched.replace(
            fkey_anchor,
            "                if (!ev.key.repeat && !(ev.key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL)) &&\n"
            "                    ev.key.keysym.sym == SDLK_F7) {\n"
            "                    if (rr_genesis_savestates_unlocked()) overlay_request = 2;\n"
            "                    continue;\n"
            "                }\n"
            "                if (!ev.key.repeat && !(ev.key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL)) &&\n"
            "                    ev.key.keysym.sym == SDLK_F8) {\n"
            "                    if (rr_genesis_rewind_unlocked()) overlay_request = 1;\n"
            "                    continue;\n"
            "                }",
            1,
        )

        slot_anchor = "                    if (slot >= 1 && slot <= 9) {"
        if slot_anchor not in patched:
            raise RuntimeError(f"Could not locate F1..F9 savestate slot check in {main_c_path}")
        patched = patched.replace(
            slot_anchor,
            "                    if (slot >= 1 && slot <= 9 && rr_genesis_savestates_unlocked()) {",
            1,
        )

        pad_overlay_anchor = (
            "            if ((pad & rewind) == rewind && (prev_overlay_pad & rewind) != rewind)\n"
            "                overlay_request = 1;\n"
            "            else if ((pad & menu) == menu && (prev_overlay_pad & menu) != menu)\n"
            "                overlay_request = 2;"
        )
        pad_overlay_anchor_shortcuts = (
            "            if (shortcuts && g_input_map.shortcuts.rewind_button==INPUT_SHORTCUT_ORIGINAL &&\n"
            "                (pad & rewind) == rewind && (prev_overlay_pad & rewind) != rewind)\n"
            "                overlay_request = 1;\n"
            "            else if (shortcuts && g_input_map.shortcuts.load_button==INPUT_SHORTCUT_ORIGINAL &&\n"
            "                     (pad & menu) == menu && (prev_overlay_pad & menu) != menu)\n"
            "                overlay_request = 2;"
        )
        if pad_overlay_anchor in patched:
            patched = patched.replace(
                pad_overlay_anchor,
                "            if ((pad & rewind) == rewind && (prev_overlay_pad & rewind) != rewind) {\n"
                "                if (rr_genesis_rewind_unlocked()) overlay_request = 1;\n"
                "            } else if ((pad & menu) == menu && (prev_overlay_pad & menu) != menu) {\n"
                "                if (rr_genesis_savestates_unlocked()) overlay_request = 2;\n"
                "            }",
                1,
            )
        elif pad_overlay_anchor_shortcuts in patched:
            patched = patched.replace(
                pad_overlay_anchor_shortcuts,
                "            if (shortcuts && g_input_map.shortcuts.rewind_button==INPUT_SHORTCUT_ORIGINAL &&\n"
                "                (pad & rewind) == rewind && (prev_overlay_pad & rewind) != rewind) {\n"
                "                if (rr_genesis_rewind_unlocked()) overlay_request = 1;\n"
                "            } else if (shortcuts && g_input_map.shortcuts.load_button==INPUT_SHORTCUT_ORIGINAL &&\n"
                "                     (pad & menu) == menu && (prev_overlay_pad & menu) != menu) {\n"
                "                if (rr_genesis_savestates_unlocked()) overlay_request = 2;\n"
                "            }",
                1,
            )
        else:
            raise RuntimeError(f"Could not locate gamepad overlay checks in {main_c_path}")

        shortcut_press_anchor = (
            "                if(rewind_press)overlay_request=1;\n"
            "                else if(state_press)overlay_request=2;"
        )
        if shortcut_press_anchor in patched:
            patched = patched.replace(
                shortcut_press_anchor,
                "                if(rewind_press){if(rr_genesis_rewind_unlocked())overlay_request=1;}\n"
                "                else if(state_press){if(rr_genesis_savestates_unlocked())overlay_request=2;}",
                1,
            )

        overlay_dispatch_anchor = "        if (overlay_request) {\n#if GENESIS_HAS_RECOMP_NET"
        if overlay_dispatch_anchor not in patched:
            raise RuntimeError(f"Could not locate overlay_request dispatch in {main_c_path}")
        patched = patched.replace(
            overlay_dispatch_anchor,
            "        if (rr_genesis_rewind_tick(&overlay_request, &g_app_config.rewind_enabled,\n"
            "                                   &g_app_config.rewind_depth, &g_app_config.rewind_interval)) {\n"
            "            genesis_local_states_configure(*s_data_dir?s_data_dir:s_exe_dir,\n"
            "                rr_genesis_rewind_unlocked() && g_app_config.rewind_enabled &&\n"
            "                (!g_game_spec.state_unavailable_reason || !g_game_spec.state_unavailable_reason()),\n"
            "                g_app_config.rewind_depth, g_app_config.rewind_interval);\n"
            "        }\n"
            "        if (overlay_request == 1 && !rr_genesis_rewind_unlocked()) overlay_request = 0;\n"
            "        if (overlay_request == 2 && !rr_genesis_savestates_unlocked()) overlay_request = 0;\n"
            + overlay_dispatch_anchor,
            1,
        )

        quicksave_anchor = "            if ((save_slot || load_slot) && !input_gameplay_blocked()) {"
        if quicksave_anchor not in patched:
            raise RuntimeError(f"Could not locate controller quicksave/quickload check in {main_c_path}")
        patched = patched.replace(
            quicksave_anchor,
            "            if ((save_slot || load_slot) && !input_gameplay_blocked() && rr_genesis_savestates_unlocked()) {",
            1,
        )

    if "/* retro-roulette-audio-poll */" not in patched:
        poll_anchor = "        if (s_debug_enabled) cmd_cr = cmd_server_poll();"
        if poll_anchor not in patched:
            raise RuntimeError(f"Could not locate cmd_server_poll() in {main_c_path}")
        patched = patched.replace(
            poll_anchor,
            "        /* retro-roulette-audio-poll */\n"
            "        {\n"
            "            extern void audio_poll_rr_controls(void);\n"
            "            audio_poll_rr_controls();\n"
            "            rr_genesis_invinc_tick();\n"
            "        }\n"
            "        if (s_debug_enabled) cmd_cr = cmd_server_poll();",
            1,
        )

    main_c_path.write_text(patched, encoding="utf-8")


def patch_engine_viewer_effects(engine_root: pathlib.Path) -> None:
    """Drive viewer effects inside the Genesis runner: pixels, pace and the pad.

    The runtime is the same file the SNES helper embeds
    (scripts/runner_effects_console.c), so one implementation serves both
    consoles and the launcher hashes it into each title's build flavour.

    The three hooks are anchored on text this helper already patches, which
    keeps them honest: if the pinned engine moves, staging fails loudly rather
    than shipping a build where a purchased effect silently does nothing.
    """
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import build_snes  # noqa: E402  (same directory; one copy of the runtime)

    runtime = build_snes._console_effects_source()
    dest = engine_root / "runner" / "rr_viewer_effects.c"
    dest.write_text(
        "/* Generated from scripts/runner_effects_console.c by "
        "scripts/build_genesis.py. Edit the repo copy, not this. */\n" + runtime,
        encoding="utf-8",
    )

    main_c = engine_root / "runner" / "main.c"
    text = main_c.read_text(encoding="utf-8")

    def replace_once(old: str, new: str) -> None:
        nonlocal text
        count = text.count(old)
        if count != 1:
            raise RuntimeError(
                f"Cannot apply {_GENESIS_PATCH_REVISION}: expected one patch site "
                f"in {main_c}, found {count}")
        text = text.replace(old, new, 1)

    # 1. Include the runtime and hold the frame counter it needs.
    replace_once(
        "#include <SDL2/SDL.h>",
        """#include <SDL2/SDL.h>

/* Retro Roulette viewer effects. Textually included so the runtime keeps its
 * state and scratch buffers static and needs no CMake change. */
static long rr_fx_frame_counter;
/* The runtime cannot pick its own clock (it is included after this file's
 * headers), so the host supplies the one it already paces with. */
#define RR_FX_NOW_MS() ((long long)SDL_GetTicks64())
#include "rr_viewer_effects.c"
""",
    )

    # 2. The pixel pass.
    #
    #    Placement is the whole correctness argument here, and the obvious spot
    #    is wrong: `present_src` is `s_framebuf` unless the colour model ran,
    #    and s_framebuf is the *verified* raw VDP output -- [FBHASH], the PNG
    #    dump and every comparison read it, and the engine says so in as many
    #    words. Filtering it in place would corrupt the hash a build is
    #    validated by.
    #
    #    `s_present_buf` is the engine's own "this copy is only for the screen"
    #    buffer. So: when the colour model already built the presented frame
    #    there, filter it where it lies; otherwise copy the frame into
    #    s_present_buf and present that instead. Either way s_framebuf is never
    #    written. Skipped while the runtime UI is open, where s_present_buf
    #    carries composed host text at a different width.
    replace_once(
        """        int ui_open = 0;
#if RECOMP_LAUNCHER
        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);
#endif""",
        """        int ui_open = 0;
#if RECOMP_LAUNCHER
        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);
#endif
        /* Retro Roulette viewer effects decide, once per frame, whether the
         * presented copy has to be built even with no colour model. */
        const int rr_fx_active_now = !ui_open && rr_fx_wanted(rr_fx_frame_counter);""",
    )

    replace_once(
        """            if (ui_open && present_src != s_present_buf) {
                memcpy(s_present_buf, present_src,
                    (size_t)s_frame_stride * MAX_SCREEN_HEIGHT * sizeof(uint32_t));
                present_src = s_present_buf;
            }
        }""",
        """            if ((ui_open || rr_fx_active_now) && present_src != s_present_buf) {
                memcpy(s_present_buf, present_src,
                    (size_t)s_frame_stride * MAX_SCREEN_HEIGHT * sizeof(uint32_t));
                present_src = s_present_buf;
            }
        }
        /* Retro Roulette viewer effects. Presentation-only: s_present_buf is
         * the screen copy, never s_framebuf, so [FBHASH] and the raw dump still
         * see the machine's own picture. */
        if (rr_fx_active_now && present_src != s_framebuf) {
            rr_fx_frame((uint32_t *)present_src, MAX_SCREEN_WIDTH,
                        s_screen_width, s_screen_height, rr_fx_frame_counter++);
        }""",
    )

    # 3. The window title, so one OBS capture source covers every Genesis title.
    replace_once(
        """    const char *window_title = g_game_spec.display_name && *g_game_spec.display_name
                                   ? g_game_spec.display_name : \"Sega Genesis\";""",
        """    const char *window_title = g_game_spec.display_name && *g_game_spec.display_name
                                   ? g_game_spec.display_name : \"Sega Genesis\";
    /* Retro Roulette: one window name for OBS to capture. Set only when the
     * launcher asks for it; unset leaves the upstream titles untouched.
     *
     * Resolved once and cached by the runtime, so the caption cannot drift back
     * to the per-title name later in the run. */
    window_title = rr_capture_title(window_title);""",
    )


    # 4. The pad transform. collect_pad_mask is the single place a player's
    #    buttons become a GPAD_* word, so it is the one hook that covers both
    #    the realtime and the scripted input paths.
    replace_once(
        "    if (g_input_map.p[player].pad_type == PAD_6BUTTON)\n"
        "        mask |= input_current_mask(player) & (GPAD_X | GPAD_Y | GPAD_Z | GPAD_MODE);",
        "    if (g_input_map.p[player].pad_type == PAD_6BUTTON)\n"
        "        mask |= input_current_mask(player) & (GPAD_X | GPAD_Y | GPAD_Z | GPAD_MODE);\n"
        "    /* Retro Roulette controller chaos. Invert flips the d-pad and swap\n"
        "     * exchanges A/B and C/Start, which is the readable pair on a pad\n"
        "     * whose other two buttons are indistinguishable in play. */\n"
        "    mask = rr_fx_shift(mask, rr_fx_frame_counter,\n"
        "                       GPAD_UP, GPAD_DOWN, GPAD_LEFT, GPAD_RIGHT,\n"
        "                       GPAD_A, GPAD_B, GPAD_C, GPAD_START);",
    )

    main_c.write_text(text, encoding="utf-8")


def patch_engine_audio_c(audio_c_path: pathlib.Path) -> None:
    text = audio_c_path.read_text(encoding="utf-8")
    if "/* retro-roulette-audio-controller */" in text:
        return
    inc_anchor = "#include <string.h>"
    mix_anchor = (
        "    /* Master volume — speaker output only (applied after the WAV tap, so paired\n"
        "     * captures stay bit-deterministic regardless of this setting). */\n"
        "    if (s_master_vol != 256) {\n"
        "        for (size_t i = 0; i < psg_frames * 2; i++)\n"
        "            s_out[i] = (int16_t)((int32_t)s_out[i] * s_master_vol / 256);\n"
        "    }"
    )
    if inc_anchor not in text or mix_anchor not in text:
        raise RuntimeError(f"Could not locate audio controller anchors in {audio_c_path}")

    dsp_block = (
        "#include <string.h>\n"
        "#include <stdlib.h>\n"
        "#include <math.h>\n\n"
        "/* retro-roulette-audio-controller */\n"
        "typedef struct {\n"
        "    int inited;\n"
        "    int controlled;\n"
        "    int master_pct;\n"
        "    int game_pct;\n"
        "    int normalize;\n"
        "    int muted;\n"
        "    long long last_seq;\n"
        "    unsigned poll_div;\n"
        "    float norm_rms;\n"
        "    float cur_gain;\n"
        "} RrGenAudioCtrl;\n"
        "static RrGenAudioCtrl s_rr_audio = { 0, 0, 70, 100, 1, 0, -1, 0, 0.145f, 1.0f };\n\n"
        "static int rr_audio_clamp(int v, int lo, int hi) {\n"
        "    return v < lo ? lo : (v > hi ? hi : v);\n"
        "}\n"
        "static void rr_audio_init(void) {\n"
        "    if (s_rr_audio.inited) return;\n"
        "    s_rr_audio.inited = 1;\n"
        "    s_rr_audio.master_pct = 100;\n"
        "    s_rr_audio.game_pct = 100;\n"
        "    s_rr_audio.normalize = 0;\n"
        "    s_rr_audio.muted = 0;\n"
        "    s_rr_audio.norm_rms = 0.145f;\n"
        "    s_rr_audio.cur_gain = 1.0f;\n"
        "    const char *m = getenv(\"RR_AUDIO_MASTER\");\n"
        "    const char *g = getenv(\"RR_AUDIO_GAME\");\n"
        "    const char *nz = getenv(\"RR_AUDIO_NORMALIZE\");\n"
        "    const char *mu = getenv(\"RR_AUDIO_MUTE\");\n"
        "    const char *cf = getenv(\"RR_AUDIO_CONTROL_FILE\");\n"
        "    if (m || g || nz || mu || cf) {\n"
        "        s_rr_audio.controlled = 1;\n"
        "        s_rr_audio.normalize = 1;\n"
        "        if (m && m[0]) s_rr_audio.master_pct = rr_audio_clamp(atoi(m), 0, 100);\n"
        "        if (g && g[0]) s_rr_audio.game_pct = rr_audio_clamp(atoi(g), 0, 300);\n"
        "        if (nz && nz[0]) s_rr_audio.normalize = atoi(nz) != 0 ? 1 : 0;\n"
        "        if (mu && mu[0]) s_rr_audio.muted = atoi(mu) != 0 ? 1 : 0;\n"
        "    }\n"
        "}\n"
        "void audio_set_rr_controls(int master, int game, int normalize, int muted) {\n"
        "    rr_audio_init();\n"
        "    s_rr_audio.controlled = 1;\n"
        "    if (master >= 0) s_rr_audio.master_pct = rr_audio_clamp(master, 0, 100);\n"
        "    if (game >= 0) s_rr_audio.game_pct = rr_audio_clamp(game, 0, 300);\n"
        "    if (normalize >= 0) s_rr_audio.normalize = normalize != 0 ? 1 : 0;\n"
        "    if (muted >= 0) s_rr_audio.muted = muted != 0 ? 1 : 0;\n"
        "}\n"
        "void audio_poll_rr_controls(void) {\n"
        "    rr_audio_init();\n"
        "    if ((s_rr_audio.poll_div++ & 3u) != 0u) return;\n"
        "    const char *cf = getenv(\"RR_AUDIO_CONTROL_FILE\");\n"
        "    if (!cf || !cf[0]) return;\n"
        "    FILE *fp = fopen(cf, \"rb\");\n"
        "    if (!fp) return;\n"
        "    char buf[512];\n"
        "    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);\n"
        "    fclose(fp);\n"
        "    buf[rd] = '\\0';\n"
        "    long long seq = -1;\n"
        "    int master = s_rr_audio.master_pct;\n"
        "    int game = s_rr_audio.game_pct;\n"
        "    int norm = s_rr_audio.normalize;\n"
        "    int muted = s_rr_audio.muted;\n"
        "    char file_gid[128] = \"\";\n"
        "    const char *env_gid = getenv(\"RR_AUDIO_GAME_ID\");\n"
        "    char *p = buf;\n"
        "    while (p && *p) {\n"
        "        char *nl = strchr(p, '\\n');\n"
        "        if (nl) *nl = '\\0';\n"
        "        char *cr = strchr(p, '\\r');\n"
        "        if (cr) *cr = '\\0';\n"
        "        if (strncmp(p, \"seq=\", 4) == 0) seq = strtoll(p + 4, NULL, 10);\n"
        "        else if (strncmp(p, \"master=\", 7) == 0) master = rr_audio_clamp(atoi(p + 7), 0, 100);\n"
        "        else if (strncmp(p, \"game=\", 5) == 0) game = rr_audio_clamp(atoi(p + 5), 0, 300);\n"
        "        else if (strncmp(p, \"normalize=\", 10) == 0) norm = atoi(p + 10) != 0 ? 1 : 0;\n"
        "        else if (strncmp(p, \"muted=\", 6) == 0) muted = atoi(p + 6) != 0 ? 1 : 0;\n"
        "        else if (strncmp(p, \"game_id=\", 8) == 0) snprintf(file_gid, sizeof(file_gid), \"%s\", p + 8);\n"
        "        p = nl ? (nl + 1) : NULL;\n"
        "    }\n"
        "    if (seq >= 0 && seq != s_rr_audio.last_seq) {\n"
        "        s_rr_audio.last_seq = seq;\n"
        "        s_rr_audio.controlled = 1;\n"
        "        s_rr_audio.master_pct = master;\n"
        "        s_rr_audio.normalize = norm;\n"
        "        s_rr_audio.muted = muted;\n"
        "        if (!file_gid[0] || (env_gid && env_gid[0] && strcmp(file_gid, env_gid) == 0))\n"
        "            s_rr_audio.game_pct = game;\n"
        "    }\n"
        "}\n"
        "static float rr_audio_master_gain(int pct) {\n"
        "    if (pct <= 0) return 0.0f;\n"
        "    if (pct >= 100) return 1.0f;\n"
        "    return powf((float)pct / 100.0f, 1.8f);\n"
        "}\n"
        "static float rr_audio_game_gain(int pct) {\n"
        "    if (pct <= 0) return 0.0f;\n"
        "    if (pct <= 100) return powf((float)pct / 100.0f, 1.6f);\n"
        "    if (pct > 300) pct = 300;\n"
        "    return 1.0f + ((float)(pct - 100) / 100.0f);\n"
        "}\n"
        "static void rr_audio_process_s16(int16_t *pcm, size_t frames, int channels, int sample_rate) {\n"
        "    rr_audio_init();\n"
        "    if (!s_rr_audio.controlled || !pcm || frames == 0 || channels <= 0) return;\n"
        "    size_t total = frames * (size_t)channels;\n"
        "    double sum_sq = 0.0;\n"
        "    for (size_t i = 0; i < total; ++i) {\n"
        "        float x = (float)pcm[i] * (1.0f / 32768.0f);\n"
        "        sum_sq += (double)(x * x);\n"
        "    }\n"
        "    float block_rms = sqrtf((float)(sum_sq / (double)total));\n"
        "    float dt = (float)frames / (float)(sample_rate > 0 ? sample_rate : 53267);\n"
        "    if (dt < 0.001f) dt = 0.001f;\n"
        "    if (dt > 0.1f) dt = 0.1f;\n"
        "    if (s_rr_audio.normalize && block_rms >= 0.008f) {\n"
        "        float tau = (block_rms > s_rr_audio.norm_rms) ? 0.18f : 1.50f;\n"
        "        float alpha = 1.0f - expf(-dt / tau);\n"
        "        s_rr_audio.norm_rms += alpha * (block_rms - s_rr_audio.norm_rms);\n"
        "    }\n"
        "    float target_norm = 1.0f;\n"
        "    if (s_rr_audio.normalize) {\n"
        "        float denom = (s_rr_audio.norm_rms > 0.025f) ? s_rr_audio.norm_rms : 0.025f;\n"
        "        target_norm = 0.145f / denom;\n"
        "        if (target_norm < 0.25f) target_norm = 0.25f;\n"
        "        if (target_norm > 5.00f) target_norm = 5.00f;\n"
        "    }\n"
        "    float target_gain = s_rr_audio.muted ? 0.0f\n"
        "        : (target_norm * rr_audio_master_gain(s_rr_audio.master_pct) * rr_audio_game_gain(s_rr_audio.game_pct));\n"
        "    float g0 = s_rr_audio.cur_gain;\n"
        "    float slew = 1.0f - expf(-dt / 0.040f);\n"
        "    float g1 = g0 + slew * (target_gain - g0);\n"
        "    float g_step = (g1 - g0) / (float)frames;\n"
        "    for (size_t f = 0; f < frames; ++f) {\n"
        "        float gf = g0 + g_step * (float)f;\n"
        "        for (int c = 0; c < channels; ++c) {\n"
        "            size_t idx = f * (size_t)channels + (size_t)c;\n"
        "            float y = ((float)pcm[idx] * (1.0f / 32768.0f)) * gf;\n"
        "            float ay = fabsf(y);\n"
        "            if (ay > 0.82f) {\n"
        "                float ex = ay - 0.82f;\n"
        "                float lim = 0.82f + 0.175f * (ex / (ex + 0.175f));\n"
        "                y = (y < 0.0f) ? -lim : lim;\n"
        "            }\n"
        "            float sc = y * 32767.0f;\n"
        "            long iv = (long)(sc >= 0.0f ? sc + 0.5f : sc - 0.5f);\n"
        "            if (iv > 32767) iv = 32767;\n"
        "            if (iv < -32768) iv = -32768;\n"
        "            pcm[idx] = (int16_t)iv;\n"
        "        }\n"
        "    }\n"
        "    s_rr_audio.cur_gain = g1;\n"
        "}"
    )

    patched = text.replace(inc_anchor, dsp_block, 1)
    patched = patched.replace(
        mix_anchor,
        "    /* Master volume & Retro Roulette full audio controller — speaker output only\n"
        "     * (applied after the WAV tap, so paired captures stay bit-deterministic). */\n"
        "    rr_audio_init();\n"
        "    if (s_rr_audio.controlled) {\n"
        "        if (realtime && s_playback_enabled)\n"
        "            rr_audio_process_s16(s_out, psg_frames, 2, (int)s_mix_rate);\n"
        "    } else if (s_master_vol != 256) {\n"
        "        for (size_t i = 0; i < psg_frames * 2; i++)\n"
        "            s_out[i] = (int16_t)((int32_t)s_out[i] * s_master_vol / 256);\n"
        "    }",
        1,
    )
    audio_c_path.write_text(patched, encoding="utf-8")


def patch_engine_cmd_server_c(cmd_c_path: pathlib.Path) -> None:
    text = cmd_c_path.read_text(encoding="utf-8")
    if "/* retro-roulette-tcp-audio */" in text:
        return
    online_anchor = '"audio_stats", "frame_performance",'
    cmd_anchor = '    } else if (strcmp(cmd, "ping") == 0) {'
    if online_anchor not in text or cmd_anchor not in text:
        raise RuntimeError(f"Could not locate audio TCP anchors in {cmd_c_path}")
    patched = text.replace(online_anchor, '"audio", "audio_stats", "frame_performance",', 1)
    patched = patched.replace(
        cmd_anchor,
        '    } else if (strcmp(cmd, "audio") == 0) {\n'
        '        /* retro-roulette-tcp-audio */\n'
        '        extern void audio_set_rr_controls(int master, int game, int normalize, int muted);\n'
        '        int master = json_get_int(json, "master", -1);\n'
        '        int game = json_get_int(json, "game", -1);\n'
        '        int normalize = json_get_int(json, "normalize", -1);\n'
        '        int muted = json_get_int(json, "muted", -1);\n'
        '        audio_set_rr_controls(master, game, normalize, muted);\n'
        '        send_ok(id);\n'
        '    } else if (strcmp(cmd, "ping") == 0) {',
        1,
    )
    cmd_c_path.write_text(patched, encoding="utf-8")


# The pinned segagenesisrecomp links recomp-persistence-core, whose pinned
# revision does a hard `find_package(ZLIB 1.2.9 REQUIRED)`. Windows ships no
# zlib headers or import library, so the very first Genesis game build dies at
# configure with:
#
#   Could NOT find ZLIB (missing: ZLIB_LIBRARY ZLIB_INCLUDE_DIR)
#   (Required is at least version "1.2.9")
#   .../external/shared-cores/recomp-persistence-core/CMakeLists.txt:5
#
# Newer upstream revisions of that core bundle a static zlib and fall back to it
# automatically, but moving the pin would drag in the whole engine, and both the
# engine pin and the Sonic games' own engine pin still name the revision that
# hard-requires a system copy. So supply one instead.
#
# The archive is the official zlib release, pinned by SHA-256. It is built once
# into <projects root>/deps/zlib and the resulting prefix is handed to CMake via
# CMAKE_PREFIX_PATH, which is exactly how FindZLIB discovers a private install.
_ZLIB_VERSION = "1.3.1"
_ZLIB_URL = f"https://github.com/madler/zlib/archive/refs/tags/v{_ZLIB_VERSION}.tar.gz"
_ZLIB_SHA256 = "17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c"
_ZLIB_MIN_VERSION = (1, 2, 9)
def _zlib_prefix_usable(prefix: pathlib.Path) -> bool:
    header = prefix / "include" / "zlib.h"
    if not header.is_file():
        return False
    match = re.search(r'#define\s+ZLIB_VERSION\s+"(\d+)\.(\d+)\.(\d+)"',
                      header.read_text(encoding="utf-8", errors="replace"))
    if not match:
        return False
    if tuple(int(part) for part in match.groups()) < _ZLIB_MIN_VERSION:
        return False
    library = prefix / "lib"
    if not library.is_dir():
        return False
    # The prefix is pruned to a static library on purpose (see
    # _prune_zlib_to_static), so a .so or an import .lib alone is not enough:
    # FindZLIB must land on something the linker can embed.
    static_names = ("zlibstatic.lib", "libz.a", "libzstatic.a", "zlibstatic.a")
    return any((library / name).is_file() for name in static_names)


def _build_zlib(prefix: pathlib.Path, work: pathlib.Path, cmake: str) -> None:
    """Fetch and build a pinned zlib into `prefix`.

    zlib ships its own CMake project, and it is used rather than driving the
    compiler directly. Driving `cl`/`cc` by hand was how this first went wrong:
    the object-file flag differs (`-o` for GCC, `/Fo` for MSVC), so a `-o` build
    silently produced no objects on Windows and `cl /LD` then failed with
    LNK1181 on the first missing .o. Letting zlib's own build system pick the
    flags removes that whole class of mistake.
    """
    import hashlib
    import tarfile
    import urllib.request

    work.mkdir(parents=True, exist_ok=True)
    archive = work / f"zlib-{_ZLIB_VERSION}.tar.gz"
    if not archive.is_file():
        emit(f"+ zlib {_ZLIB_VERSION} is missing from this machine; downloading it")
        with urllib.request.urlopen(_ZLIB_URL, timeout=180) as response:
            archive.write_bytes(response.read())
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != _ZLIB_SHA256:
        archive.unlink(missing_ok=True)
        raise RuntimeError(
            f"zlib archive failed its pinned SHA-256 check (got {digest}). "
            "The download was corrupted or the pin moved; delete it and retry.")

    source = work / f"zlib-{_ZLIB_VERSION}"
    if source.exists():
        rmtree_safe(source)
    with tarfile.open(archive) as tar:
        tar.extractall(work)
    if not (source / "CMakeLists.txt").is_file():
        raise RuntimeError(f"zlib archive did not unpack to {source}")

    build = work / "cmake-build"
    if build.exists():
        rmtree_safe(build)
    # CMAKE_INSTALL_PREFIX must be set here, not passed to `cmake --install`:
    # zlib hardcodes the configured prefix into its install rules, so
    # `--install --prefix` is ignored and the files land in the default
    # location. Verified the hard way, by installing into /usr/local.
    run([cmake, "-S", str(source), "-B", str(build),
         "-DCMAKE_BUILD_TYPE=Release",
         f"-DCMAKE_INSTALL_PREFIX={prefix}",
         "-DZLIB_BUILD_EXAMPLES=OFF",
         # The man page and the .pc file are not needed and SKIP_INSTALL_FILES
         # keeps them out of the prefix.
         "-DSKIP_INSTALL_FILES=ON"], source)
    run([cmake, "--build", str(build), "--config", "Release"], source)
    run([cmake, "--install", str(build), "--config", "Release"], source)
    _prune_zlib_to_static(prefix)
    if not _zlib_prefix_usable(prefix):
        raise RuntimeError(
            f"zlib was built but {prefix} does not look like a usable zlib prefix")


def _prune_zlib_to_static(prefix: pathlib.Path) -> None:
    """Remove the shared zlib from the prefix, leaving only the static library.

    zlib's CMake always builds both a shared and a static target, and FindZLIB
    prefers the import library (ZLIB_NAMES lists zlib before zlibstatic on
    Windows), so the default prefix produces executables that link the DLL.

    That is a trap on Windows, where there is no RPATH and the loader looks only
    next to the executable and on PATH. It showed up as the verification program
    refusing to start:

        Die Ausfuehrung des Codes kann nicht fortgesetzt werden, da zlib.dll
        nicht gefunden wurde.

    Keeping only the static library removes the question entirely: the linker
    embeds zlib and there is no runtime dependency to place. It is also what the
    games want -- a recompiled game shipped to a player should not need a loose
    zlib DLL beside it.

    Runs on every platform, not just Windows. The prefix is a self-contained
    directory this module owns, so the same shape everywhere keeps it checkable
    from any host, and a prefix copied between machines cannot reintroduce a
    shared library.
    """
    library = prefix / "lib"
    if library.is_dir():
        for pattern in ("libz.so*", "libz.*dylib", "zlib1.dll", "zlib.dll", "zlib.lib"):
            for entry in library.glob(pattern):
                entry.unlink()
    binaries = prefix / "bin"
    if binaries.is_dir():
        for pattern in ("*.dll", "*.so*", "*.dylib"):
            for entry in binaries.glob(pattern):
                entry.unlink()


def ensure_zlib(projects_root: pathlib.Path, cmake: str) -> pathlib.Path | None:
    """Return a zlib prefix to hand to CMake, building one if needed.

    Returns None when the machine already has a zlib CMake can find on its own,
    so a POSIX box with zlib1g-dev keeps using the distro copy and pays nothing.
    """
    prefix = projects_root / "deps" / "zlib"
    work = projects_root / "deps" / "zlib-build"
    if _zlib_prefix_usable(prefix):
        # A prefix built before the static-only pruning is still "usable" by the
        # library check, but it holds a shared zlib that FindZLIB prefers, and
        # every game built against it needs the DLL beside it. Prune it in place
        # rather than requiring the user to delete anything by hand.
        _prune_zlib_to_static(prefix)
        return prefix
    if _system_zlib_available():
        return None
    emit("+ No system zlib found; building the pinned zlib the Genesis games need")
    _build_zlib(prefix, work, cmake)
    return prefix


def _system_zlib_available() -> bool:
    """True when FindZLIB would succeed without help."""
    try:
        import zlib  # noqa: F401  (the extension module links the system copy)
    except ImportError:
        pass
    for candidate in (
        pathlib.Path("/usr/include/zlib.h"),
        pathlib.Path("/usr/local/include/zlib.h"),
        pathlib.Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "zlib" / "include" / "zlib.h",
    ):
        if candidate.is_file():
            return True
    return False


def _console_effects_digest() -> str:
    """Digest of the embedded effect runtime's contents.

    The staged engine copies scripts/runner_effects_console.c into
    runner/rr_viewer_effects.c. A stamp built only from revision strings cannot
    see an edit to that file, so a warm staged tree kept serving the old runtime
    and a fix to the filters never reached a Genesis build. Folding the contents
    in makes the stamp honest.
    """
    import hashlib

    runtime = pathlib.Path(__file__).resolve().parent / "runner_effects_console.c"
    try:
        return hashlib.sha256(runtime.read_bytes()).hexdigest()[:16]
    except OSError:
        return "<no console effects runtime>"


def stage_engine_source(
    engine_root: pathlib.Path,
    staged_engine_root: pathlib.Path,
    engine_ref: str,
) -> None:
    stamp_file = staged_engine_root / ".retro-roulette-genesis-engine-stamp"
    expected_stamp = "\n".join([
        _GENESIS_PATCH_REVISION,
        engine_ref,
        "fill-window-v1",
        "savestate-rewind-gate-v1",
        "audio-ctrl-v1",
        _console_effects_digest(),
    ]) + "\n"
    if stamp_file.is_file() and stamp_file.read_text(encoding="utf-8") == expected_stamp:
        return

    if staged_engine_root.exists():
        rmtree_safe(staged_engine_root)

    skip_dirs = {".git", "tests", "build"}

    def ignore_entries(cur_dir: str, entries: list[str]) -> set[str]:
        ignored: set[str] = set()
        cur_path = pathlib.Path(cur_dir)
        for entry in entries:
            lower = entry.lower()
            is_dir = (cur_path / entry).is_dir()
            if is_dir and (entry in skip_dirs or lower.startswith("build-")):
                ignored.add(entry)
        return ignored

    shutil.copytree(engine_root, staged_engine_root, ignore=ignore_entries, symlinks=False)
    patch_engine_main_c(staged_engine_root / "runner" / "main.c")
    patch_engine_audio_c(staged_engine_root / "runner" / "audio.c")
    patch_engine_viewer_effects(staged_engine_root)
    patch_engine_cmd_server_c(staged_engine_root / "runner" / "cmd_server.c")
    host_state = staged_engine_root / "runner" / "host_state.h"
    if host_state.is_file():
        patch_engine_host_state_h(host_state)
    stamp_file.write_text(expected_stamp, encoding="utf-8")


def patch_engine_host_state_h(host_state_path: pathlib.Path) -> None:
    """Keep the capture name across a state-save notice.

    host_state.h retitles the window for a "State saved" toast and then puts the
    title back. What it puts back is ``g_game_spec.display_name`` -- the spec's
    own name -- not whatever the window was called before. With one capture name
    configured, that means the name survives the notice's five seconds and is
    gone afterwards, for the rest of the run. It is the same shape as the SNES
    in-game launcher restoring its own caption, and it is why the setting could
    look like it worked on launch and then quietly stop.
    """
    text = host_state_path.read_text(encoding="utf-8")
    anchor_line = ("        if (s_runtime_ui.window) "
                   "SDL_SetWindowTitle(s_runtime_ui.window,g_game_spec.display_name);")
    count = text.count(anchor_line)
    if count != 1:
        raise RuntimeError(
            f"Cannot apply {_GENESIS_PATCH_REVISION}: expected one state-save notice "
            f"restore in {host_state_path}, found {count}")
    text = text.replace(
        anchor_line,
        "        /* Retro Roulette: restore the capture name, not the per-title one. */\n"
        "        if (s_runtime_ui.window) "
        "SDL_SetWindowTitle(s_runtime_ui.window,rr_capture_title(g_game_spec.display_name));",
        1)
    host_state_path.write_text(text, encoding="utf-8")


def main() -> int:
    configure_console_encoding()
    parser = argparse.ArgumentParser()
    required = "--describe" not in sys.argv
    parser.add_argument("--rom", required=required, type=pathlib.Path)
    parser.add_argument("--title", required=required)
    parser.add_argument("--projects-root", required=required, type=pathlib.Path)
    parser.add_argument("--engine-root", required=required, type=pathlib.Path)
    parser.add_argument("--game-source-root", required=required, type=pathlib.Path)
    parser.add_argument("--engine-ref", required=required)
    parser.add_argument("--result", required=required, type=pathlib.Path)
    parser.add_argument("--generate-only", action="store_true")
    parser.add_argument("--describe", action="store_true",
                        help="print per-title patch scopes and fingerprints as JSON")
    parser.add_argument("--engine-refs", action="append", default=[], metavar="TITLE=REF",
                        help="per-title engine pin, repeatable; required for the "
                             "fingerprints to match what a build reports")
    args = parser.parse_args()

    if sys.version_info < (3, 10):
        raise RuntimeError("Genesis recompilation builds need Python 3.10 or newer.")
    if args.describe:
        per_title: dict[str, str] = {}
        for pair in args.engine_refs:
            title, _, ref = pair.partition("=")
            if not title or not ref:
                raise RuntimeError(
                    f"--engine-refs expects TITLE=REF, got {pair!r}")
            per_title[title.strip()] = ref.strip()
        unknown = sorted(set(per_title) - set(GENESIS_TITLES))
        if unknown:
            raise RuntimeError(
                "--engine-refs names titles this helper cannot build: "
                + ", ".join(unknown))
        print(json.dumps(
            _genesis_registry(args.engine_ref or "unpinned", per_title)
            .describe(GENESIS_TITLES), indent=2))
        return 0
    if args.title not in _GAME_CONFIGS:
        raise RuntimeError(f"Unsupported Genesis game title: {args.title}")
    config = _GAME_CONFIGS[args.title]

    rom = args.rom.resolve(strict=True)
    projects_root = args.projects_root.resolve()
    engine_root = args.engine_root.resolve(strict=True)
    game_source_root = args.game_source_root.resolve(strict=True)
    result_path = args.result.resolve()

    if not (engine_root / "cmake" / "GenesisRecompRunner.cmake").is_file():
        raise RuntimeError(f"Pinned segagenesisrecomp source is incomplete: {engine_root}")
    if not (game_source_root / "CMakeLists.txt").is_file():
        raise RuntimeError(f"Pinned Genesis game source is incomplete: {game_source_root}")
    if not (game_source_root / "recomp-ui" / "CMakeLists.txt").is_file():
        raise RuntimeError(f"Pinned recomp-ui submodule is missing under: {game_source_root}")

    cmake = shutil.which("cmake")
    if not cmake:
        raise RuntimeError("CMake was not found. Install CMake and a C/C++ toolchain, then retry.")

    projects_root.mkdir(parents=True, exist_ok=True)
    staged_root = projects_root / "src"
    staged_engine_root = projects_root / "engine"
    build_root = projects_root / "b"
    rom_digest = sha256(rom)
    # See scripts/patch_scope.py: the launcher keys this title's build flavour
    # to the patches that apply to it, so a Sonic 2 staging change no longer
    # retires Sonic 3 & Knuckles.
    registry = _genesis_registry(args.engine_ref)
    patch_fingerprint = registry.fingerprint(args.title)
    patch_identities = {
        patch.name: patch.identity_for(args.title)
        for patch in registry.applicable(args.title)
    }
    emit(f"Genesis patch fingerprint for {args.title}: {patch_fingerprint}"
         f" ({len(patch_identities)} of {len(registry.patches)} patches apply)")

    stage_game_source(game_source_root, staged_root, rom, rom_digest, args.engine_ref, config)
    stage_engine_source(engine_root, staged_engine_root, args.engine_ref)

    cmake_cmd = [
        cmake,
        "-S", tool_path(staged_root),
        "-B", tool_path(build_root),
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=OFF",
        f"-DGENESIS_RECOMP_ROOT={tool_path(staged_engine_root)}",
        *config["cmake_args"],
    ]
    # recomp-persistence-core requires a system zlib. On Windows there is none,
    # so point CMake at the pinned copy this helper provisions.
    zlib_prefix = ensure_zlib(projects_root, cmake)
    if zlib_prefix is not None:
        emit(f"+ Using zlib at {tool_path(zlib_prefix)}")
        cmake_cmd.append(f"-DCMAKE_PREFIX_PATH={tool_path(zlib_prefix)}")
    if config["pass_rom_path"]:
        cmake_cmd.append(f"-DSONIC_ROM_PATH={tool_path(staged_root / config['rom_rel'])}")

    run(cmake_cmd, staged_root)

    if args.generate_only:
        payload = {
            "project": str(staged_root),
            "generated": str(build_root),
            "rom_sha256": rom_digest,
            "genesis_patch": _GENESIS_PATCH_REVISION,
            "patch_fingerprint": patch_fingerprint,
            "patch_identities": patch_identities,
        }
    else:
        target = config["target"]
        jobs = build_jobs()
        run([cmake, "--build", tool_path(build_root), "--config", "Release", "--target", target, "--parallel", jobs], staged_root)
        exe_name = target + (".exe" if os.name == "nt" else "")
        candidates = [
            build_root / "Release" / exe_name,
            build_root / exe_name,
        ]
        executable = next((c for c in candidates if c.is_file()), None)
        if executable is None:
            raise RuntimeError(f"Build finished without producing {exe_name} under {build_root}")
        payload = {
            "project": str(staged_root),
            "generated": str(build_root),
            "executable": str(executable.resolve()),
            "rom_sha256": rom_digest,
            "genesis_patch": _GENESIS_PATCH_REVISION,
            "patch_fingerprint": patch_fingerprint,
            "patch_identities": patch_identities,
        }

    result_path.parent.mkdir(parents=True, exist_ok=True)
    result_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    emit("Retro Roulette Genesis result: " + json.dumps(payload, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"Genesis build failed: {exc}", file=sys.stderr, flush=True)
        raise SystemExit(1)
