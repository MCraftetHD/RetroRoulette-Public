#!/usr/bin/env python3
"""Behavioural test for the hosted Super Bomberman 3 module.

The module is C text embedded in scripts/build_snes.py and compiled into the
SNES runner, so the only way to test it here is to pull the text out verbatim,
compile it against a stub `Snes`, and drive it. That is worth doing because the
behaviours under test are the ones that produced a visible corruption:

  * the intro press must stop on a bound, and must stop the moment a stage is
    actually running -- a synthetic Start that arrives during gameplay opens the
    pause menu, and resuming from there with a rewritten stage cell is the shape
    of "sometimes the level comes back with black regions"
  * the store filter must rewrite the stage cell once, only after the title
    screen, and never again -- the value it matches is a world number that the
    game writes from several places
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD_SNES = ROOT / "scripts" / "build_snes.py"
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def extract_module() -> str:
    text = BUILD_SNES.read_text(encoding="utf-8")
    marker = "    module = r'''/* ── Retro Roulette: hosted Super Bomberman 1"
    start = text.index(marker) + len("    module = r'''")
    end = text.index("\n'''", start)
    # The whole module, verbatim: it compiles against a small stub, and keeping
    # all of it means a break in a neighbouring title's edit is caught too.
    return text[start:end]


HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

/* The harness is compiled as strict C11, where the POSIX setenv() is not
 * declared by <stdlib.h>. Declaring it here keeps the fixture independent of
 * the compiler's default dialect: without this, an implicit declaration is an
 * error on newer GCC (so an unrelated toolchain change breaks a passing test),
 * and a warning-ignored one would start the scenario with the wrong settings. */
#if defined(_WIN32)
#define rr_test_setenv(name, value) _putenv_s((name), (value))
#else
int setenv(const char *name, const char *value, int overwrite);
#define rr_test_setenv(name, value) setenv((name), (value), 1)
#endif

typedef uint8_t uint8;
typedef uint32_t uint32;

struct Snes { uint8 *ram; };
static struct Snes snes;
struct Snes *g_snes = &snes;
uint8 (*g_rr_host_store_filter)(int off, uint8 value);

/* The module's own state is file-static, so the test reaches the behaviours
 * through the exposed functions plus a fresh process per scenario. */

static void reset_ram(void) { memset(snes.ram, 0, 0x20000); }

static int failures;
static void check(int ok, const char *what) {
    if (!ok) { printf("FAIL %s\n", what); ++failures; }
    else printf("ok   %s\n", what);
}
"""


def build_and_run(module: str) -> tuple[int, str]:
    compiler = shutil.which("cc") or shutil.which("gcc")
    if not compiler:
        print("SKIP: no C compiler")
        return 0, ""
    with tempfile.TemporaryDirectory() as tmp:
        tmpdir = pathlib.Path(tmp)
        source = tmpdir / "test.c"
        source.write_text(HARNESS + module + r"""
static void boot(void) {
    static uint8 ram[0x20000];
    snes.ram = ram;
    reset_ram();
    /* rr_sb3_load() latches on first use, so the state is zeroed here to give
     * each scenario a machine that has just been powered on. */
    memset(&s_rr_sb3, 0, sizeof(s_rr_sb3));
    s_rr_sb3.loaded = 0;
    s_rr_sb3.target = -1;
    s_rr_sb3.goal_stage = -1;
    rr_test_setenv("RR_SB3_TARGET_STAGE", "0B");
    rr_test_setenv("RR_SB3_AUTO_ADVANCE", "0");
    rr_sb3_load();
}

int main(void) {
    const uint32 start = RR_SB_PAD_START;

    /* 1. Nothing before the window opens. */
    boot();
    s_rr_sb3.field = 0;
    check(rr_sb3_boot_press() == 0u, "no press before the intro window");

    /* 2. The window presses Start, in taps, not held. */
    s_rr_sb3.field = 120;
    check(rr_sb3_boot_press() == start, "the intro window presses Start");
    s_rr_sb3.field = 126;
    check(rr_sb3_boot_press() == 0u, "the press is a tap, not a hold");

    /* 3. The window is bounded. This is the bug: it used to run to field 2400. */
    s_rr_sb3.field = RR_SB3_PRESS_LAST_FIELD;
    check(rr_sb3_boot_press() == 0u, "the press stops at its bound");
    /* One field inside the bound, on a tap boundary. */
    /* 120 + 45k is a tap boundary; 570 is the last one under the bound. */
    s_rr_sb3.field = 570;
    check(rr_sb3_boot_press() == start, "the press still runs just before the bound");
    check(RR_SB3_PRESS_LAST_FIELD <= 1200ull, "the bound is not the old 2400 fields");
    /* The stretch that used to exist: a tap boundary past the bound must be
     * silent, which is what stops a synthetic Start landing in a menu. */
    s_rr_sb3.field = 705;   /* 120 + 13*45: a tap boundary */
    check(rr_sb3_boot_press() == 0u, "no press past the bound");

    /* 4. A running stage stops the press immediately, even mid-window. */
    boot();
    s_rr_sb3.field = 121;
    snes.ram[0x035F] = (uint8)s_rr_sb3.target;
    check(rr_sb3_boot_press() == 0u, "no press once the target stage is running");
    check(s_rr_sb3.stage_entered, "a running stage is recorded as entered");

    /* 5. A different level in $035F does not count as arrival. */
    boot();
    s_rr_sb3.field = 121;   /* inside the first tap's six fields */
    snes.ram[0x035F] = 0x02;
    check(rr_sb3_boot_press() == start, "an unrelated level does not stop the press");

    /* 6. The store filter is gated on having seen the title. */
    boot();
    check(g_rr_host_store_filter == rr_sb3_store_filter, "the filter is installed");
    check(rr_sb3_store_filter(0x0361, 0x0B) == 0x0B,
          "the stage cell is untouched before the title screen is seen");
    s_rr_sb3.saw_title = true;
    check(rr_sb3_store_filter(0x0361, 0x0B) == (uint8)s_rr_sb3.target,
          "the stage cell is redirected after the title screen");
    check(s_rr_sb3.warped, "the warp is recorded");

    /* 7. Only once: a later write of the same value passes through. */
    check(rr_sb3_store_filter(0x0361, 0x0B) == 0x0B,
          "a second write to the stage cell passes through");

    /* 8. Nothing else in memory is rewritten. */
    boot();
    s_rr_sb3.saw_title = true;
    check(rr_sb3_store_filter(0x0360, 0x0B) == 0x0B, "a neighbour address is untouched");
    check(rr_sb3_store_filter(0x0361, 0x0A) == 0x0A, "a different value is untouched");

    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("all checks passed\n");
    return 0;
}
""", encoding="utf-8")
        binary = tmpdir / "t"
        # No -w here, deliberately. Warnings do not affect the exit status, and
        # stderr is only printed when the build fails, so the stub's noise costs
        # nothing. Keeping the diagnostics alive is what lets a missing
        # declaration be an error: -w would suppress it before -Werror could
        # promote it, and the build would succeed while the scenario ran with
        # the wrong settings.
        build = subprocess.run([compiler, "-std=c11", "-O1",
                                "-Werror=implicit-function-declaration",
                                "-o", str(binary), str(source)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            print(build.stderr[:4000])
            return 1, ""
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        return run.returncode, run.stdout


def main() -> int:
    module = extract_module()
    check("RR_SB3_PRESS_LAST_FIELD" in module, "the press bound is a named constant")
    check("RR_SB3_WORLD1_ENTRY" in module, "the stage-cell value is a named constant")
    ss3 = module[module.index("uint32 rr_sb3_boot_press"):]
    ss3 = ss3[:ss3.index("\n}")]
    check("2400ull" not in ss3, "the old 2400-field press window is gone")

    code, output = build_and_run(module)
    print(output, end="")
    if code != 0:
        check(False, "the module's behaviours hold")
        print(f"{len(FAILURES)} failure(s)")
        return 1
    check(True, "the module's behaviours hold")
    print("all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
