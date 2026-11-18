#!/usr/bin/env python3
"""Exercise the hosted Donkey Kong Country module's state machine.

The module is C that ``scripts/build_snes.py`` writes into the pinned
SNESRecomp host, so there is nothing to link against at build time. This reads
the module straight out of the patch (one source, no copy to drift), wraps it in
a fake WRAM, and drives the transitions a real run produces:

* file select -- no Kong in sprite slot 0, so the aim is written;
* the level -- a Kong in slot 0, so the aim stops and the level's own ``$3E``
  survives;
* the exit door -- ``$057D`` bit 4, which is the clear;
* the map -- ``OWSpr10_MapDK`` in slot 0, which is not a second clear;
* a death -- other bits of ``$057D``, which must stay quiet.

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
"""

HARNESS_MAIN = r"""
static int s_failures;

static void expect(const char *what, bool ok) {
  printf("%-58s %s\n", what, ok ? "ok" : "FAIL");
  if (!ok) ++s_failures;
}

int main(void) {
  /* What src/main.cpp puts in the environment for a DKC stage. */
  setenv("RR_DKC_TARGET_LEVEL", "a5", 1);
  setenv("RR_DKC_AUTO_ADVANCE", "1", 1);

  /* 1. File select: no Kong in slot 0, and nothing has been aimed at yet. */
  g_snes->ram[0x0000] = 0x00;
  g_snes->ram[0x003E] = 0x16;         /* the game's own default entrance */
  g_snes->ram[0x0527] = 0x01;
  rr_dkc_step();
  expect("aim writes the target entrance", g_snes->ram[0x003E] == 0xA5);
  expect("aim writes the exit id too", g_snes->ram[0x0040] == 0xA5);
  expect("aim clears the map's ask flag", g_snes->ram[0x0527] == 0x00);
  expect("aim clears the high half of the index", g_snes->ram[0x003F] == 0x00);

  /* 2. The level: a Kong in slot 0. The aim must stop, and a later write by
   *    the game must survive -- writing $3E under a running level is exactly
   *    the corruption the stop exists to prevent. */
  g_snes->ram[0x0000] = 0x01;         /* NorSpr01_DonkeyKong */
  g_snes->ram[0x1E15] = 0x0004;
  g_snes->ram[0x0575] = 0x04;
  rr_dkc_step();
  expect("a Kong in slot 0 ends the aim", s_rr_dkc.level_started);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x057D] = 0x0000;
  rr_dkc_step();
  expect("the running level keeps its own $3E", g_snes->ram[0x003E] == 0x00);
  expect("nothing is reported before a clear", !s_rr_dkc.completed);

  /* 3. The exit door: $BCB912 is `LDA #$0010 / TSB $057D`. */
  g_snes->ram[0x057D] = 0x0010;
  rr_dkc_step();
  expect("$057D bit 4 reports the clear", s_rr_dkc.completed);

  /* 4. The map: OWSpr10_MapDK in slot 0. */
  g_snes->ram[0x0000] = 0x10;
  g_snes->ram[0x057D] = 0x0011;
  rr_dkc_step();
  expect("the return to the map is noticed", s_rr_dkc.ended_logged);
  expect("the map is not a second clear", s_rr_dkc.completed);

  /* 5. A level that was lost, not cleared: another bit of $057D, and no aim
   *    left over from the previous stage's process. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  g_snes->ram[0x0000] = 0x00;
  for (int i = 0; i < 4; ++i) rr_dkc_step();
  g_snes->ram[0x0000] = 0x02;         /* NorSpr02_DiddyKong */
  rr_dkc_step();
  g_snes->ram[0x057D] = 0x0040;
  for (int i = 0; i < 120; ++i) rr_dkc_step();
  expect("a death does not report a clear", !s_rr_dkc.completed);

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
    for marker in ("rr_dkc_step(void) {", "RR_DKC_BEAT", "level_complete"):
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
