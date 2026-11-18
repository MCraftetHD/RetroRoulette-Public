#!/usr/bin/env python3
"""Exercise the hosted Donkey Kong Country module's state machine.

The module is C that ``scripts/build_snes.py`` writes into the pinned
SNESRecomp host, so there is nothing to link against at build time. This reads
the module straight out of the patch (one source, no copy to drift), wraps it in
a fake WRAM, and drives the transitions a real run produces:

* boot -- ``$0508`` empty (the intro runs its own NMI handler), so nothing is
  written until the grace has passed, and then the level start and the frame
  routine's NMI pointer both go in, which is what skips the intro;
* a pending start -- ``$0508`` holds the level start and nobody has called it
  yet, which is the intro rewriting ``$1C`` and ``$3E`` every frame; the module
  has to keep both, or the twenty-four second intro plays first;
* the init and the loader -- the loader reads ``$3E`` and ``$40`` in its own
  field, and copies ``$40`` into ``$3E`` first, so the aim is written right up
  to it; a zero there is what became Jungle Hijinxs;
* the level -- ``$9723``, the running frame of the level tables, where the
  game's own ``$3E`` is the entrance the level dispatches on and survives;
* the exit door -- ``$057D`` bit 4, which is the clear, reported once;
* the map after the clear -- no second jump, because the launcher is advancing;
* a game over -- the handler leaves the level set with no clear, which is what
  makes the module aim and start the level again;
* a start nobody calls -- it gives up after fifteen seconds instead of
  rewriting ``$0508`` thirty times.

Run it directly (``python3 tests/dkc_host_state_test.py``) or through CTest.
"""

from __future__ import annotations

import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATCH = ROOT / "scripts" / "build_snes.py"

MODULE_START = "    module = r'''/* ── Retro Roulette: hosted Donkey Kong Country"
MODULE_END = "\n'''\n    replace_once("

HARNESS_HEADER = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t ram[0x20000]; } FakeSnes;
static FakeSnes s_fake;
static FakeSnes *g_snes = &s_fake;

/* The level entries of this ROM's handler tables ($81E1, $81E4, $81E8), the
 * map's ($81F0), and a handler the intro/title screen uses. */
#define LEVEL_INIT   0x822C
#define LEVEL_LOADER 0x8279
#define LEVEL_RUN    0x9723
#define LEVEL_ALT    0x9ADA
#define MAP_HANDLER  0x82D2
#define TITLE_ISH    0x0A2F
"""

HARNESS_MAIN = r"""
static int s_failures;

static void expect(const char *what, bool ok) {
  printf("%-58s %s\n", what, ok ? "ok" : "FAIL");
  if (!ok) ++s_failures;
}

static void field(void) { rr_dkc_step(); }

static unsigned word(unsigned address) {
  return (unsigned)g_snes->ram[address] | ((unsigned)g_snes->ram[address + 1] << 8);
}

static void set_handler(unsigned handler) {
  g_snes->ram[0x0508] = (uint8_t)(handler & 0xFF);
  g_snes->ram[0x0509] = (uint8_t)(handler >> 8);
}

int main(void) {
  /* What src/main.cpp puts in the environment for a DKC stage. */
  setenv("RR_DKC_TARGET_LEVEL", "27", 1);
  setenv("RR_DKC_AUTO_ADVANCE", "1", 1);

  /* 1. Boot: `$0508` empty, so nothing is taken over inside the grace. */
  set_handler(0);
  for (int i = 0; i < 30; ++i) field();
  expect("nothing is written before the grace", g_snes->ram[0x003E] == 0x00);

  /* 2. Past the grace the aim goes in with the level start, and -- because
   *    `$0508` was empty -- the frame routine's NMI pointer as well. */
  for (int i = 0; i < 20; ++i) field();
  expect("the aim is written", g_snes->ram[0x003E] == 0x27);
  expect("the exit id is written", g_snes->ram[0x0040] == 0x27);
  expect("the map's ask flag is cleared", g_snes->ram[0x0527] == 0x00);
  expect("the high half is cleared", g_snes->ram[0x003F] == 0x00);
  expect("the lives are left once", g_snes->ram[0x0575] == 5);
  expect("the frame loop is handed $8070", word(0x0508) == 0x8070);
  expect("the NMI handler is handed $80A9", word(0x001C) == 0x80A9);
  expect("...one jump", s_rr_dkc.jumps == 1);

  /* 3. The start is in place and not called yet: the intro owns the machine and
   *    rewrites `$1C`, `$3E` and `$0527` every frame. 0.14.69 wrote `$1C` once
   *    and the intro took it back, so both have to survive a whole intro. */
  for (int i = 0; i < 120; ++i) {
    set_handler(0x8070);
    g_snes->ram[0x001C] = 0x77;      /* the intro's own handler, $E677 low */
    g_snes->ram[0x003E] = 0x00;
    g_snes->ram[0x0527] = 0x01;
    field();
  }
  expect("a pending start keeps the aim", g_snes->ram[0x003E] == 0x27);
  expect("...and re-clears $0527", g_snes->ram[0x0527] == 0x00);
  expect("...and takes $1C back every field", word(0x001C) == 0x80A9);
  expect("a pending start is not another jump", s_rr_dkc.jumps == 1);

  /* 4. The game runs the start: the init, then the loader -- which copies `$40`
   *    into `$3E` before it reads either, in its own field. */
  set_handler(LEVEL_INIT);
  g_snes->ram[0x003E] = 0x00;         /* `$80822E` zeroes `$1E15` and friends */
  field();
  expect("the init keeps the aim", g_snes->ram[0x003E] == 0x27);
  set_handler(LEVEL_LOADER);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x0040] = 0x00;         /* the zero that became 1-1 */
  field();
  expect("the loader sees the entrance", g_snes->ram[0x003E] == 0x27);
  expect("...and the exit id it copies", g_snes->ram[0x0040] == 0x27);

  /* 5. The level. `$9723` dispatches `$3E` through `DATA_80C5BD`, so from here
   *    the game owns `$3E` and the trace reports it. */
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  field();
  expect("the level is described", s_rr_dkc.level_logged);
  g_snes->ram[0x003E] = 0x16;
  g_snes->ram[0x057D] = 0x0000;
  for (int i = 0; i < 10; ++i) field();
  expect("the running level keeps its own $3E", g_snes->ram[0x003E] == 0x16);
  expect("nothing is reported before a clear", !s_rr_dkc.completed);
  expect("no second jump inside a level", s_rr_dkc.jumps == 1);
  expect("...and no start pending", s_rr_dkc.pending == 0);

  /* 6. Ten seconds of level is one state line. */
  for (int i = 0; i < 600; ++i) field();
  expect("the level is traced", s_rr_dkc.level_fields > 600);

  /* 7. The exit door: $BCB912 is `LDA #$0010 / TSB $057D`. */
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("$057D bit 4 reports the clear", s_rr_dkc.completed);

  /* 8. The map after the clear: the launcher is advancing, so no re-jump. */
  set_handler(MAP_HANDLER);
  for (int i = 0; i < 120; ++i) field();
  expect("a clear is not followed by another start", s_rr_dkc.jumps == 1);

  /* 9. A game over, on a fresh process: the same aim, then a second start. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(TITLE_ISH);
  for (int i = 0; i < 70; ++i) field();
  expect("the first start happens", s_rr_dkc.jumps == 1);
  set_handler(LEVEL_LOADER);
  for (int i = 0; i < 10; ++i) field();
  set_handler(LEVEL_RUN);
  for (int i = 0; i < 10; ++i) field();
  set_handler(TITLE_ISH);             /* the Kong ran out of lives */
  for (int i = 0; i < 70; ++i) field();
  expect("a game over is started again", s_rr_dkc.jumps == 2);
  expect("...and a clear was never reported", !s_rr_dkc.completed);

  /* 10. A start nobody ever calls: one jump, then a give-up. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(0);
  for (int i = 0; i < 60; ++i) field();
  for (int i = 0; i < 950; ++i) {
    set_handler(0x8070);
    field();
  }
  expect("an uncalled start gives up", s_rr_dkc.gave_up);
  expect("...after one jump", s_rr_dkc.jumps == 1);

  if (s_failures) {
    printf("\n%d dkc module check(s) failed\n", s_failures);
    return 1;
  }
  printf("\nall dkc module checks passed\n");
  return 0;
}
"""


def module_source() -> str:
    text = PATCH.read_text(encoding="utf-8")
    start = text.index(MODULE_START)
    end = text.index(MODULE_END, start)
    return text[start:end].split("r'''", 1)[1]


def main() -> int:
    module = module_source()
    for marker in ("rr_dkc_step(void) {", "RR_DKC_BEAT", "level_complete",
                   "RR_DKC_LEVEL_START", "RR_DKC_NMI", "RR_DKC_LEVEL_RUN",
                   "RR_DKC_PENDING_MAX"):
        if marker not in module:
            print(f"the DKC module is missing {marker!r}", file=sys.stderr)
            return 1
    with tempfile.TemporaryDirectory() as work:
        source = pathlib.Path(work) / "dkc_host_state_test.c"
        binary = pathlib.Path(work) / "dkc_host_state_test"
        source.write_text(HARNESS_HEADER + module + HARNESS_MAIN, encoding="utf-8")
        subprocess.run(
            ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
             "-o", str(binary), str(source)],
            check=True,
        )
        return subprocess.run([str(binary)], check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
