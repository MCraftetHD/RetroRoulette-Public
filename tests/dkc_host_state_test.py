#!/usr/bin/env python3
"""Exercise the hosted Donkey Kong Country module's state machine.

The module is C that ``scripts/build_snes.py`` writes into the pinned
SNESRecomp host, so there is nothing to link against at build time. This reads
the module straight out of the patch (one source, no copy to drift), wraps it in
a fake WRAM, and drives the transitions a real run produces:

* boot -- the intro is still playing: ``$0508`` is empty, ``$1C`` holds the
  intro's own handler and nothing at all is written, not even ``$1C``. 0.14.70
  started the level from here and left the run on a blank screen with the CPU
  parked, which is the case this pins down;
* the wait -- it reports itself every five seconds and gives up after a minute
  rather than starting a level the boot sequence cannot survive;
* the handover -- ``$1C == $80A9`` means the game's own frame routine is armed,
  so ``$0508`` is handed the level start and the next frame runs it;
* a pending start -- ``$0508`` holds the level start and nobody has called it
  yet; the aim stays and ``$1C`` is left alone;
* the init and the loader -- the loader reads ``$3E`` and ``$40`` in its own
  field and copies ``$40`` into ``$3E`` first, so the aim is written right up to
  it; a zero there is what became Jungle Hijinxs;
* the level -- ``$9723``, the running frame of the level tables, where the
  game's own ``$3E`` is the entrance the level dispatches on and survives;
* the exit door -- ``$057D`` bit 4, which is the clear, reported once;
* the map after the clear -- no second jump, because the launcher is advancing;
* a game over -- the handler leaves the level set with no clear, which is what
  makes the module aim and start the level again;
* the game's own level start -- ``$822C`` then ``$8279``, one field each, where
  ``LDA $40 / STA $3E`` decides the entrance and ``$16`` (Jungle Hijinxs) is the
  zero default: a stage that is owed is asked for *there*, so the boot's own 1-1
  is never played first -- "it shouldent need to complete 1-1";
* the map's own load -- ``$82D2`` is the same ``LDA $40 / STA $3E`` with ``$40``
  the square the Kong stands on, so nothing is written on it: a stage asked for
  there is "a level square which was not a level";
* the world map's frames -- the same ``$9723`` a level runs -- where the stage
  is started from the map once it is up, which is its own A press;
* the map's own init throws that start away instead of calling it (it installs
  its frame routine over ``$0508``), so it is asked for again -- the flag that
  keeps a start alive used to be spent on the first field that saw something
  else running, which left the run on the map: "auto advance still dowant work";
* the intro: `rr_boot_press()` answers with Start and A taps while the game is
  still waiting for a human, and host_main.c ORs them into the pad word the
  guest reads -- the title screen and the file select are taken by presses, not
  by writes to the game;
* one stage per process (the launcher's mode): the clear is reported and nothing
  follows it, so the next stage is never started over the exit sequence of the
  stage just cleared;
* every start re-arms the clear flag (`$057D` bit 4), which the game does on
  the way into a level and a stage taken over the exit sequence never passes --
  without it the level the run was moved into could never be completed;
* a cleared stage is left twelve fields later: the game's own way back to the
  map does not finish in this host (it drops into its sound-engine handshake on
  ``$2140`` and then an IRQ storm), so the next stage is started while the exit
  sequence is still playing instead of waiting for a map that never arrives;
* a run of consecutive stages (``RR_DKC_SEQUENCE``) -- a clear arms the next
  entrance and the next level starts in the same process, exactly once per
  ``$057D`` bit 4, and the last one hands the run back to the launcher.

Run it directly (``python3 tests/dkc_host_state_test.py``) or through CTest.
"""

from __future__ import annotations

import os
import pathlib
import shutil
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

#ifdef _WIN32
static int rr_test_setenv(const char *name, const char *value, int overwrite) {
  (void)overwrite;
  return _putenv_s(name, value ? value : "");
}
static int rr_test_unsetenv(const char *name) {
  return _putenv_s(name, "");
}
#define setenv rr_test_setenv
#define unsetenv rr_test_unsetenv
#endif

/* The framework's own word name for a pad, from common_rtl.h. */
typedef uint32_t uint32;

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

static void set_nmi(unsigned frame) {
  g_snes->ram[0x001C] = (uint8_t)(frame & 0xFF);
  g_snes->ram[0x001D] = (uint8_t)(frame >> 8);
}

static void set_handler(unsigned handler) {
  g_snes->ram[0x0508] = (uint8_t)(handler & 0xFF);
  g_snes->ram[0x0509] = (uint8_t)(handler >> 8);
}

int main(void) {
  /* What src/main.cpp puts in the environment for a DKC stage. */
  setenv("RR_DKC_TARGET_LEVEL", "27", 1);
  setenv("RR_DKC_AUTO_ADVANCE", "1", 1);

  /* 1. The intro. `$0508` is empty and `$1C` is the intro's own handler, so
   *    there is no frame routine to hand anything to and nothing is written --
   *    in particular `$1C` is not touched, which is what broke 0.14.70. */
  set_handler(0);
  set_nmi(0xE677);
  for (int i = 0; i < 400; ++i) field();
  expect("nothing is written while the intro plays", g_snes->ram[0x003E] == 0x00);
  expect("the level start is not installed", word(0x0508) == 0x0000);
  expect("the NMI handler is left alone", word(0x001C) == 0xE677);
  expect("...and the wait is reported", s_rr_dkc.waited > 300);

  /* 2. The game arms its own frame routine: `$1C = $80A9` ($A97A jumps through
   *    it). That is the state the map's A press runs in, so now it is safe. */
  set_nmi(0x80A9);
  field();
  expect("the aim is written", g_snes->ram[0x003E] == 0x27);
  expect("the exit id is written", g_snes->ram[0x0040] == 0x27);
  expect("the map's ask flag is cleared", g_snes->ram[0x0527] == 0x00);
  expect("the high half is cleared", g_snes->ram[0x003F] == 0x00);
  expect("the lives are left once", g_snes->ram[0x0575] == 5);
  expect("the frame routine is handed $8070", word(0x0508) == 0x8070);
  expect("the NMI handler is still the game's", word(0x001C) == 0x80A9);
  expect("...one jump", s_rr_dkc.jumps == 1);

  /* 3. The start is in place and not called yet: mid-frame `$1C` becomes
   *    `$A98E` ($80B9), and the game rewrites `$3E`/`$0527`. The aim survives
   *    and `$1C` stays exactly what the game left there. */
  for (int i = 0; i < 120; ++i) {
    set_handler(0x8070);
    set_nmi(0xA98E);
    g_snes->ram[0x003E] = 0x00;
    g_snes->ram[0x0527] = 0x01;
    field();
  }
  expect("a pending start keeps the aim", g_snes->ram[0x003E] == 0x27);
  expect("...and re-clears $0527", g_snes->ram[0x0527] == 0x00);
  expect("...and never writes $1C", word(0x001C) == 0xA98E);
  expect("a pending start is not another jump", s_rr_dkc.jumps == 1);

  /* 4. The game runs the start: the init, then the loader -- which copies `$40`
   *    into `$3E` before it reads either, in its own field. */
  set_nmi(0x80A9);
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

  /* 6b. A bonus barrel. The subarea is a level of its own: the game runs the
   *     same loader with the subarea's entrance, and its own `$0527` ask. The
   *     stage's entrance must not be put back over it -- writing it there is
   *     what made a subarea "put me at the beginning of a stage" -- and the way
   *     back out of the barrel runs the loader again with the level's own
   *     from-bonus entrance, which must survive for the same reason. */
  set_handler(LEVEL_LOADER);
  g_snes->ram[0x003E] = 0x8A;
  g_snes->ram[0x0040] = 0x8A;
  g_snes->ram[0x0527] = 0x01;
  field();
  expect("a subarea load keeps the game's entrance", g_snes->ram[0x003E] == 0x8A);
  expect("...and the exit id it copies", g_snes->ram[0x0040] == 0x8A);
  expect("...and the game's own ask", g_snes->ram[0x0527] == 0x01);
  expect("...and is described", s_rr_dkc.own_load_logged);
  expect("...without a jump", s_rr_dkc.jumps == 1);
  field();
  expect("...once", s_rr_dkc.own_load_logged);

  set_handler(LEVEL_RUN);                     /* the way out, back in a level */
  g_snes->ram[0x003E] = 0x8A;
  g_snes->ram[0x0527] = 0x00;
  field();
  expect("the level keeps the entrance it came back with", g_snes->ram[0x003E] == 0x8A);
  expect("...and the game's own level is left alone", s_rr_dkc.own_load_logged);
  expect("...still the same stage", s_rr_dkc.level_logged);
  expect("...and no jump", s_rr_dkc.jumps == 1);

  /* 6c. A handler that is neither the level tables nor the map is a moment
   *     outside, not a stage that ended: no restart until one is owed. */
  set_handler(TITLE_ISH);
  for (int i = 0; i < 200; ++i) field();
  expect("a moment outside the level does not restart", s_rr_dkc.jumps == 1);
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x16;
  g_snes->ram[0x057D] = 0x0000;
  field();

  /* 7. The exit door: $BCB912 is `LDA #$0010 / TSB $057D`. */
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("$057D bit 4 reports the clear", s_rr_dkc.completed);

  /* 8. The map after the clear: the launcher is advancing, so no re-jump. */
  set_handler(MAP_HANDLER);
  for (int i = 0; i < 120; ++i) field();
  expect("a clear is not followed by another start", s_rr_dkc.jumps == 1);

  /* 9. A game over, on a fresh process. The map's load is never written (its
   *    `$40` is the square the Kong stands on), and the map coming up without a
   *    clear is the stage's end too: the stage is started from the map's own
   *    frames, exactly as its A press would start it. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(MAP_HANDLER);
  set_nmi(0x80A9);
  g_snes->ram[0x003E] = 0x16;         /* the square the Kong is standing on */
  g_snes->ram[0x0040] = 0x16;
  for (int i = 0; i < 70; ++i) field();
  expect("the map's load is left alone", g_snes->ram[0x003E] == 0x16 &&
                                        g_snes->ram[0x0040] == 0x16);
  expect("...and nothing is started on it", s_rr_dkc.jumps == 0);
  expect("...it is reported", s_rr_dkc.map_logged);
  set_handler(LEVEL_RUN);             /* the map's own frames */
  for (int i = 0; i < 120; ++i) field();
  expect("the first start happens", s_rr_dkc.jumps == 1);
  expect("...with the stage's entrance", g_snes->ram[0x003E] == 0x27);
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  for (int i = 0; i < 10; ++i) field();
  expect("the stage is the run's", s_rr_dkc.started);
  set_handler(MAP_HANDLER);           /* the Kong ran out of lives */
  for (int i = 0; i < 70; ++i) field();
  expect("a game over is not written into the map", s_rr_dkc.jumps == 1);
  set_handler(LEVEL_RUN);
  for (int i = 0; i < 120; ++i) field();
  expect("a game over is started again", s_rr_dkc.jumps == 2);
  expect("...and a clear was never reported", !s_rr_dkc.completed);

  /* 10. A start nobody ever calls: one jump, then a give-up. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  for (int i = 0; i < 950; ++i) {
    set_handler(0x8070);
    field();
  }
  expect("an uncalled start gives up", s_rr_dkc.gave_up);
  expect("...after one jump", s_rr_dkc.jumps == 1);

  /* 11. A run of consecutive stages: RR_DKC_SEQUENCE means this process owns
   *     more than one level, so a clear starts the next one instead of ending
   *     the stage -- which is what "it restarted the game" was. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  expect("a sequence is taken from the environment", s_rr_dkc.seq_len == 2);
  expect("...and the first entrance is armed", s_rr_dkc.target == 0x27);
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  field();
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("the first clear does not end the stage", !s_rr_dkc.completed);
  expect("...it arms the next entrance", s_rr_dkc.target == 0x16);
  expect("...once", s_rr_dkc.seq_index == 1);
  for (int i = 0; i < 10; ++i) field();
  expect("a set bit cannot fire twice", s_rr_dkc.seq_index == 1);

  /* The level ends, the map comes up, and the module starts the second stage
   * in the same process -- no reboot, no intro. The map's own load is left
   * alone; the start comes off the map's frames a second later. */
  set_handler(MAP_HANDLER);
  for (int i = 0; i < 10; ++i) field();
  expect("the map is not written", s_rr_dkc.jumps == 1);
  set_handler(LEVEL_RUN);
  for (int i = 0; i < 120; ++i) field();
  expect("the second stage starts by itself", s_rr_dkc.jumps == 2);
  expect("...with the second entrance", g_snes->ram[0x003E] == 0x16);
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x16;
  g_snes->ram[0x057D] = 0x0000;
  field();
  expect("the second level is described", s_rr_dkc.level_logged);
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("the last stage hands the run back to the launcher", s_rr_dkc.completed);

  /* 12b. The clear that arrives after the level has gone. DKC's exit door sets
   *      `$057D` bit 4 and the exit sequence takes `$0508` off the level set
   *      before the tally, so the flag is usually spent while the module is
   *      looking at something that is not `$9723`. Missing it is what left the
   *      run on the same level a second time: the map looked like "no clear" and
   *      the stage was started again from its own entrance. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  for (int i = 0; i < 5; ++i) field();
  expect("the clear is armed by a running level", s_rr_dkc.beat_armed);
  set_handler(TITLE_ISH);             /* the exit sequence, out of the set */
  g_snes->ram[0x057D] = 0x0010;       /* the door's own bit, spent out here */
  field();
  expect("a clear outside the level set is still a clear", s_rr_dkc.seq_index == 1);
  expect("...and the debt is paid on the spot", !s_rr_dkc.advance_pending);
  expect("...which is the next entrance", s_rr_dkc.target == 0x16);
  expect("...not one more go at this one", s_rr_dkc.jumps == 2);
  expect("...with the aim on it", g_snes->ram[0x003E] == 0x16);

  /* 13. A clear whose next stage the game never hands over. DKC's own way back
   *     to the map does not finish in this host: after the exit door the game
   *     drops into its sound-engine handshake and then an IRQ storm, and $82D2
   *     never comes (every log of a cleared stage shows it). The next stage is
   *     therefore started while the exit sequence is still playing -- a fifth of
   *     a second after the clear -- instead of waiting for a map that never
   *     arrives, which is what "it still does not auto advance" was. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  field();
  g_snes->ram[0x057D] = 0x0010;
  field();
  expect("a clear owes the next stage", s_rr_dkc.advance_pending);
  g_snes->ram[0x057D] = 0x0000;
  g_snes->ram[0x003E] = 0x31;                 /* the exit sequence's own */
  for (int i = 0; i < 8; ++i) field();
  expect("the exit sequence is given a moment", s_rr_dkc.jumps == 1);
  for (int i = 0; i < 8; ++i) field();
  expect("the next stage is started in it", s_rr_dkc.jumps == 2);
  expect("...with the next entrance", g_snes->ram[0x003E] == 0x16);
  expect("...through the level start", word(0x0508) == 0x8070);
  expect("...and the debt is paid", !s_rr_dkc.advance_pending);

  /* 14. When the level set does let go first, the map's own load is taken on the
   *     first field outside -- not after the boot grace, which is longer than
   *     that load lasts. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  field();
  g_snes->ram[0x057D] = 0x0010;
  field();
  g_snes->ram[0x057D] = 0x0000;
  set_handler(TITLE_ISH);                    /* anything outside the set */
  field();
  expect("a clear takes the first field outside", s_rr_dkc.jumps == 2);
  expect("...with the next entrance", g_snes->ram[0x003E] == 0x16);
  expect("...and no hold is logged", !s_rr_dkc.hold_logged);

  /* 15. The stage is decided at the load. DKC's own boot load of 1-1 arrives as
   *     `$822C` and `$8279`, and `$8279` is `LDA $40 / STA $3E` with `$16` when
   *     that is zero -- so the field to stand in is the loader's, not the running
   *     level's. Asking for the stage there is what keeps 1-1 from being played
   *     first: "it shouldent need to complete 1-1". */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(LEVEL_INIT);                    /* the game's own level start */
  set_nmi(0x80A9);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x0040] = 0x00;
  field();
  expect("the game's own load is described", s_rr_dkc.load_logged);
  set_handler(LEVEL_LOADER);
  field();
  expect("the game's own load is asked for our entrance",
         g_snes->ram[0x003E] == 0x27 && g_snes->ram[0x0040] == 0x27);
  expect("...without a level start of its own", s_rr_dkc.jumps == 0);
  set_handler(LEVEL_RUN);                     /* what it loads is the stage */
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  field();
  expect("...and that is the level that runs", s_rr_dkc.level_logged);
  expect("...on the first try", s_rr_dkc.jumps == 0);

  /* 16. The map's own load is never written into: `$82D2` is `LDA $40 / STA $3E`
   *     and its `$40` is the square the Kong stands on, so asking for a stage
   *     here is a square that is not a level -- "got on a level square which was
   *     not a level". The stage starts from the map's frames instead. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(MAP_HANDLER);
  set_nmi(0x80A9);
  g_snes->ram[0x003E] = 0x16;
  g_snes->ram[0x0040] = 0x16;
  g_snes->ram[0x0527] = 0x01;
  for (int i = 0; i < 70; ++i) field();
  expect("the map's load keeps its entrance", g_snes->ram[0x003E] == 0x16);
  expect("...its exit id", g_snes->ram[0x0040] == 0x16);
  expect("...and its own ask", g_snes->ram[0x0527] == 0x01);
  expect("...and it is not a start", s_rr_dkc.jumps == 0);
  set_handler(LEVEL_RUN);
  for (int i = 0; i < 30; ++i) field();
  expect("the stage waits for the map to come up", s_rr_dkc.jumps == 0);
  for (int i = 0; i < 60; ++i) field();
  expect("...and is started from it", s_rr_dkc.jumps == 1);
  expect("...with the stage's entrance", g_snes->ram[0x003E] == 0x27);

  /* 17. Auto advance, from the map's own side. `$82D2` ends by installing the
   *     map's frame routine, so a level start written into it is replaced
   *     before it is ever called -- the start is asked for again, and the
   *     settle that starts a stage from the map counts the map's own frames,
   *     not the exit sequence's. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16", 1);
  set_handler(LEVEL_INIT);
  set_nmi(0x80A9);
  g_snes->ram[0x003E] = 0x00;
  g_snes->ram[0x0040] = 0x00;
  field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  for (int i = 0; i < 5; ++i) field();
  g_snes->ram[0x057D] = 0x0010;               /* the exit door */
  field();
  g_snes->ram[0x057D] = 0x0000;
  expect("a clear owes the next stage", s_rr_dkc.advance_pending);
  set_handler(MAP_HANDLER);                   /* the map's own load */
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x0040] = 0x27;
  field();
  expect("the map's load is not written after a clear",
         g_snes->ram[0x003E] == 0x27 && g_snes->ram[0x0040] == 0x27);
  expect("...and it is not a start either", s_rr_dkc.jumps == 0);
  set_handler(LEVEL_RUN);                     /* the map's own frames */
  g_snes->ram[0x003E] = 0x27;
  for (int i = 0; i < 80; ++i) field();
  expect("the map is given its second", s_rr_dkc.jumps == 0);
  set_handler(MAP_HANDLER);                   /* its init runs one more field */
  field();
  set_handler(LEVEL_RUN);
  for (int i = 0; i < 80; ++i) field();
  expect("...which starts again after it", s_rr_dkc.jumps == 0);
  for (int i = 0; i < 40; ++i) field();
  expect("the next stage is started from the map", s_rr_dkc.jumps == 1);
  expect("...with the next entrance", g_snes->ram[0x003E] == 0x16);
  set_handler(LEVEL_RUN);                     /* the start is thrown away */
  g_snes->ram[0x003E] = 0x16;
  for (int i = 0; i < 60; ++i) field();
  expect("a start the game throws away is asked again", s_rr_dkc.jumps == 2);

  /* 18. The stage the clear moves the run into is not a dead end. The game
   *     re-arms its clear flag on the way into a level (`$80CF21` is
   *     `TRB #$0010` on `$057D`), and a stage started over the exit sequence
   *     never walks through that door: the bit the exit door set is still
   *     standing, `beat_armed` needs it clear, and so the next clear was never
   *     read -- the 142542 log starts `$01` with `$057D=$0010` and still has it
   *     six hundred fields later. "i got sent into another level": that level
   *     could not be completed. The start re-arms the flag, as the game does. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "27,16,07", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x27;
  g_snes->ram[0x057D] = 0x0000;
  for (int i = 0; i < 5; ++i) field();
  g_snes->ram[0x057D] = 0x0010;               /* the exit door */
  field();
  expect("the first clear owes the next stage", s_rr_dkc.advance_pending);
  for (int i = 0; i < 16; ++i) field();       /* the settle, then the start */
  expect("the first stage is taken", s_rr_dkc.jumps == 2);  /* boot + take */
  expect("...with the next entrance", g_snes->ram[0x003E] == 0x16);
  expect("the clear flag is re-armed by the start",
         (g_snes->ram[0x057D] & 0x10) == 0);
  set_handler(LEVEL_LOADER);                  /* the new stage comes up */
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x16;
  for (int i = 0; i < 30; ++i) field();
  expect("the new stage is not owed anything", !s_rr_dkc.advance_pending);
  g_snes->ram[0x057D] = 0x0010;               /* its own exit door */
  field();
  expect("its clear is read", s_rr_dkc.advance_pending);
  for (int i = 0; i < 16; ++i) field();
  expect("...and the run moves on again", s_rr_dkc.jumps == 3);
  expect("...to the third entrance", g_snes->ram[0x003E] == 0x07);
  expect("...re-arming the flag each time",
         (g_snes->ram[0x057D] & 0x10) == 0);

  /* 19. One stage per process, which is the launcher's mode. The module is given
   *     one entrance (`RR_DKC_TARGET_LEVEL`, no `RR_DKC_SEQUENCE`): the clear is
   *     reported and that is the end of the game's job -- nothing is started
   *     over the exit sequence of the stage just cleared, because the launcher
   *     ends the game and moves the run on to the next drawn stage. "i think at
   *     the end i got sent into another level. Dont do that." */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  unsetenv("RR_DKC_SEQUENCE");
  setenv("RR_DKC_TARGET_LEVEL", "1c", 1);
  set_handler(0);
  set_nmi(0x80A9);
  for (int i = 0; i < 60; ++i) field();
  set_handler(LEVEL_LOADER);
  field();
  set_handler(LEVEL_RUN);
  g_snes->ram[0x003E] = 0x1C;
  g_snes->ram[0x057D] = 0x0000;
  for (int i = 0; i < 5; ++i) field();
  const unsigned startsBefore = s_rr_dkc.jumps;
  expect("a single stage is the one the launcher drew",
         s_rr_dkc.target == 0x1C && startsBefore == 1);
  g_snes->ram[0x057D] = 0x0010;               /* its exit door */
  field();
  expect("its clear is reported", s_rr_dkc.completed);
  expect("...and nothing is owed", !s_rr_dkc.advance_pending);
  for (int i = 0; i < 200; ++i) field();
  expect("...no second stage is started", s_rr_dkc.jumps == startsBefore);
  expect("...the level start is never taken over", word(0x0508) == LEVEL_RUN);
  expect("...and the entrance is left as the game has it",
         g_snes->ram[0x003E] == 0x1C);

  /* 20. The intro is pressed through. Donkey Kong Country spends about thirty
   *     seconds between power-on and a field the level start survives, and the
   *     longest part of it is the game waiting for a human: the title screen
   *     sits on its own and the file select never picks a file. The module
   *     answers `rr_boot_press()` with the pad bits the intro asks for -- Start,
   *     then A, in taps -- and host_main.c ORs them into the word it already
   *     hands the guest. The game's memory is never written for it. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  unsetenv("RR_DKC_SEQUENCE");
  setenv("RR_DKC_TARGET_LEVEL", "27", 1);
  set_handler(0);
  set_nmi(0xE677);
  field();
  expect("the title screen gets a Start", rr_boot_press() == 0x0008u);
  for (int i = 0; i < 2; ++i) field();
  expect("...which is let go again", rr_boot_press() == 0x0000u);
  for (int i = 0; i < 27; ++i) field();
  expect("the file select gets an A", rr_boot_press() == 0x0100u);
  for (int i = 0; i < 3; ++i) field();
  expect("...and the taps keep coming", rr_boot_press() == 0x0000u);
  for (int i = 0; i < 27; ++i) field();
  expect("...Start again after that", rr_boot_press() == 0x0008u);
  expect("the game is not written to for it", word(0x0508) == 0x0000);
  set_nmi(0x80A9);                             /* the game's frame routine */
  for (int i = 0; i < 60; ++i) field();
  expect("the pad is the player's again once the game is up",
         rr_boot_press() == 0x0000u);
  expect("...and the stage start was taken", word(0x0508) == 0x8070);

  /* ...and a boot that never comes up is not pressed at forever. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  set_handler(0);
  set_nmi(0xE677);
  for (int i = 0; i < 3700; ++i) field();
  expect("an impossible boot stops the presses", rr_boot_press() == 0x0000u);
  expect("...when the module gives up", s_rr_dkc.gave_up);

  /* ...and nothing is pressed in a game the launcher did not target. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  unsetenv("RR_DKC_TARGET_LEVEL");
  set_handler(0);
  set_nmi(0xE677);
  for (int i = 0; i < 120; ++i) field();
  expect("an untargeted game is left to its own pad", rr_boot_press() == 0x0000u);
  setenv("RR_DKC_TARGET_LEVEL", "27", 1);

  /* 12. A game that never arms its frame routine: no level start at all. */
  memset(&s_rr_dkc, 0, sizeof s_rr_dkc);
  memset(g_snes->ram, 0, sizeof g_snes->ram);
  setenv("RR_DKC_SEQUENCE", "", 1);
  set_handler(0);
  set_nmi(0xE677);
  for (int i = 0; i < 4000; ++i) field();
  expect("a boot that never finishes is left alone", s_rr_dkc.jumps == 0);
  expect("...and reported", s_rr_dkc.gave_up);
  expect("...with the screen untouched", g_snes->ram[0x0508] == 0x00);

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


def _find_c_compiler() -> tuple[str, bool] | None:
    env_cc = os.environ.get("CC")
    if env_cc:
        resolved = shutil.which(env_cc) or (env_cc if pathlib.Path(env_cc).is_file() else None)
        if resolved:
            is_msvc = pathlib.Path(resolved).name.lower() in ("cl", "cl.exe")
            return resolved, is_msvc
    candidates = ("cl", "cc", "gcc", "clang") if os.name == "nt" else ("cc", "gcc", "clang")
    for name in candidates:
        resolved = shutil.which(name)
        if resolved:
            return resolved, (name == "cl")
    return None


def main() -> int:
    module = module_source()
    for marker in ("rr_dkc_step(void) {", "RR_DKC_BEAT", "level_complete",
                   "RR_DKC_LEVEL_START", "RR_DKC_NMI", "RR_DKC_LEVEL_RUN",
                   "RR_DKC_PENDING_MAX", "RR_DKC_WAIT_MAX", "rr_dkc_ready",
                   "RR_DKC_SEQUENCE", "RR_DKC_SEQ_MAX"):
        if marker not in module:
            print(f"the DKC module is missing {marker!r}", file=sys.stderr)
            return 1
    compiler_info = _find_c_compiler()
    if compiler_info is None:
        print("Skipping dkc-host-state: no C compiler found on PATH.")
        return 0
    compiler, is_msvc = compiler_info
    with tempfile.TemporaryDirectory() as work:
        source = pathlib.Path(work) / "dkc_host_state_test.c"
        suffix = ".exe" if os.name == "nt" else ""
        binary = pathlib.Path(work) / f"dkc_host_state_test{suffix}"
        source.write_text(HARNESS_HEADER + module + HARNESS_MAIN, encoding="utf-8")
        if is_msvc:
            obj = pathlib.Path(work) / "dkc_host_state_test.obj"
            cmd = [
                compiler, "/nologo", "/W3", "/D_CRT_SECURE_NO_WARNINGS",
                f"/Fo{obj}", f"/Fe{binary}", str(source),
            ]
        else:
            cmd = [
                compiler, "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
                "-o", str(binary), str(source),
            ]
        subprocess.run(cmd, check=True)
        return subprocess.run([str(binary)], check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
