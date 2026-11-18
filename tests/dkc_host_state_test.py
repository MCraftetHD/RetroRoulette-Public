#!/usr/bin/env python3
"""Exercise the hosted Donkey Kong Country module's state machine.

The module is C that ``scripts/build_snes.py`` writes into the pinned
SNESRecomp host, so there is nothing to link against at build time. This reads
the module straight out of the patch (one source, no copy to drift), wraps it in
a fake WRAM, and drives the transitions a real run produces:

* boot -- ``$0508`` empty (the intro runs its own NMI handler), so nothing is
  written until the grace has passed, and then both the level start and the
  frame routine's NMI pointer go in, which is what skips the intro;
* the title screen -- a handler outside the level set, so the aim is written and
  ``$0508`` is handed the level start;
* the load -- the aim outlives the jump, because the loader reads ``$3E`` two
  or three fields later and the game's own value there is a zero that would
  fall through to Jungle Hijinxs;
* the level -- a handler from the level tables, and the level's own ``$3E``
  then survives because the module stops writing it;
* the exit door -- ``$057D`` bit 4, which is the clear, reported once;
* the map after the clear -- no second jump, because the launcher is advancing;
* a game over -- the handler leaves the level set with no clear, which is what
  makes the module aim and start the level again.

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

/* The four level entries of this ROM's handler tables, the map's, and a
 * handler the intro/title screen uses. */
#define LEVEL_INIT       0x822C
#define LEVEL_TRANSITION 0x9723
#define LEVEL_LOADER     0x8279
#define LEVEL_ALT        0x9ADA
#define MAP_HANDLER      0x82D2
#define TITLE_ISH        0x0A2F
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

  /* 2. Past the grace the aim goes in, and the level start is handed to both
   *    the frame loop and -- because `$0508` is empty -- the NMI handler. */
  for (int i = 0; i < 20; ++i) field();
  expect("the aim is written", g_snes->ram[0x003E] == 0x27);
  expect("the exit id is written", g_snes->ram[0x0040] == 0x27);
  expect("the map's ask flag is cleared", g_snes->ram[0x0527] == 0x00);
  expect("the high half is cleared", g_snes->ram[0x003F] == 0x00);
  expect("the lives are left once", g_snes->ram[0x0575] == 5);
  expect("the frame loop is handed $8070", word(0x0508) == 0x8070);
  expect("the NMI handler is handed $80A9", word(0x001C) == 0x80A9);
  expect("...one jump", s_rr_dkc.jumps == 1);

  /* 3. The game runs the level start, and then the level init. The game's own
   *    $3E is a zero by now -- that is the value that fell through to Jungle
   *    Hijinxs -- and the aim has to still be standing. */
  set_handler(LEVEL_INIT);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x0527] = 0x01;         /* the map already asked */
  field();
  expect("the aim outlives the jump", g_snes->ram[0x003E] == 0x27);
  expect("...and re-clears $0527", g_snes->ram[0x0527] == 0x00);
  set_handler(LEVEL_TRANSITION);
  field();
  expect("the transition handler is still the same start", s_rr_dkc.jumps == 1);

  /* 4. The loader. Once the window closes the game owns $3E again. */
  set_handler(LEVEL_LOADER);
  for (int i = 0; i < 40; ++i) field();
  expect("the level is described", s_rr_dkc.level_logged);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x057D] = 0x0000;
  field();
  expect("the running level keeps its own $3E", g_snes->ram[0x003E] == 0x00);
  expect("nothing is reported before a clear", !s_rr_dkc.completed);
  expect("no second jump inside a level", s_rr_dkc.jumps == 1);

  /* 5. The exit door: $BCB912 is `LDA #$0010 / TSB $057D`. */
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("$057D bit 4 reports the clear", s_rr_dkc.completed);

  /* 6. The map after the clear: the launcher is advancing, so no re-jump. */
  set_handler(MAP_HANDLER);
  for (int i = 0; i < 120; ++i) field();
  expect("a clear is not followed by another start", s_rr_dkc.jumps == 1);

  /* 7. A game over, on a fresh process: the same aim, then a second start. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(TITLE_ISH);
  for (int i = 0; i < 70; ++i) field();
  expect("the first start happens", s_rr_dkc.jumps == 1);
  set_handler(LEVEL_LOADER);
  for (int i = 0; i < 10; ++i) field();
  set_handler(TITLE_ISH);             /* the Kong ran out of lives */
  for (int i = 0; i < 70; ++i) field();
  expect("a game over is started again", s_rr_dkc.jumps == 2);
  expect("...and a clear was never reported", !s_rr_dkc.completed);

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
                   "RR_DKC_LEVEL_START", "RR_DKC_NMI"):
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
