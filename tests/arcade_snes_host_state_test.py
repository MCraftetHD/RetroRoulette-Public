#!/usr/bin/env python3
"""Exercise the hosted Arkanoid, Bust-A-Move, and Contra III module state machines."""
from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATCH = ROOT / "scripts" / "build_snes.py"

MODULE_START = "    module = r'''/* ── Retro Roulette: hosted Arkanoid / Bust-A-Move / Contra III"
MODULE_END = "\n'''\n    replace_once("

source = PATCH.read_text(encoding="utf-8")
start = source.index(MODULE_START)
start = source.index("r'''", start) + 4
end = source.index(MODULE_END, start)
module = source[start:end]

header = r"""
#include <assert.h>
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

typedef uint8_t uint8;
typedef uint32_t uint32;
typedef uint8 (*rr_store_filter_fn)(int, uint8);
static rr_store_filter_fn g_rr_host_store_filter = NULL;
typedef struct { uint8_t *ram; } FakeSnes;
static uint8_t s_fake_ram[0x20000];
static FakeSnes s_fake = { s_fake_ram };
static FakeSnes *g_snes = &s_fake;

#define RR_SB_PAD_START 0x0008u
static int rr_sb_env_flag(const char *name) {
  const char *env = getenv(name);
  return (env && *env && strcmp(env, "0") != 0) ? 1 : 0;
}
"""

harness = r"""
static void reset_all(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_ark, 0, sizeof(s_rr_ark));
  s_rr_ark.target = -1;
  memset(&s_rr_bam, 0, sizeof(s_rr_bam));
  s_rr_bam.target = -1;
  memset(&s_rr_c3, 0, sizeof(s_rr_c3));
  s_rr_c3.target = -1;
}

static void test_arkanoid(void) {
  reset_all();
  unsetenv("RR_ARKANOID_TARGET_STAGE");
  unsetenv("RR_ARKANOID_AUTO_ADVANCE");
  setenv("RR_ARKANOID_TARGET_STAGE", "1E", 1);
  setenv("RR_ARKANOID_AUTO_ADVANCE", "1", 1);

  rr_ark_load();
  assert(s_rr_ark.enabled && s_rr_ark.target == 0x1E && s_rr_ark.auto_advance);
  assert(g_rr_host_store_filter == rr_ark_store_filter);

  /* Boot press starts after field 120. */
  s_rr_ark.field = 121;
  assert(rr_ark_boot_press() == RR_SB_PAD_START);

  /* 2P or demo write before saw_title must NOT warp. */
  s_fake_ram[0x0116] = 0;
  s_fake_ram[0x0158] = 0;
  s_fake_ram[0x015A] = 1;
  assert(g_rr_host_store_filter(0x0154, 0x00) == 0x00);
  assert(!s_rr_ark.warped);

  /* Seeing title/menu sets saw_title; 1P start write warps $0154 to 0x1E. */
  s_fake_ram[0x0A83] = 0;
  s_fake_ram[0x1808] = 1;
  rr_ark_step();
  assert(s_rr_ark.saw_title);

  /* 2P write ($0158 != 0) must not warp even after saw_title. */
  s_fake_ram[0x0158] = 1;
  assert(g_rr_host_store_filter(0x0154, 0x00) == 0x00);
  assert(!s_rr_ark.warped);

  s_fake_ram[0x0158] = 0;
  assert(g_rr_host_store_filter(0x0154, 0x00) == 0x1E);
  assert(s_rr_ark.warped);
  assert(rr_ark_boot_press() == 0u);

  /* Must not complete without active bricks + >=30 fields. */
  s_fake_ram[0x0154] = 0x1F;
  rr_ark_step();
  assert(!s_rr_ark.completed);

  /* Populate bricks on target round for 30+ fields, then advance to 0x1F. */
  s_fake_ram[0x0154] = 0x1E;
  s_fake_ram[0x0164] = 40;
  for (int i = 0; i < 35; ++i) rr_ark_step();
  assert(s_rr_ark.saw_bricks && !s_rr_ark.completed);

  s_fake_ram[0x0154] = 0x1F;
  rr_ark_step();
  assert(s_rr_ark.completed);
}

static void test_bust_a_move(void) {
  reset_all();
  unsetenv("RR_BAM_TARGET_STAGE");
  unsetenv("RR_BAM_AUTO_ADVANCE");
  setenv("RR_BAM_TARGET_STAGE", "32", 1); /* Round 50 (0x32) */
  setenv("RR_BAM_AUTO_ADVANCE", "1", 1);

  rr_bam_load();
  assert(s_rr_bam.enabled && s_rr_bam.target == 0x32 && s_rr_bam.auto_advance);
  assert(g_rr_host_store_filter == rr_bam_store_filter);

  /* Demo mode or non-1P Puzzle ($0A46 != 4) must not warp. */
  s_fake_ram[0x0A6E] = 0;
  s_fake_ram[0x0A46] = 0;
  s_fake_ram[0x0824] = 0;
  assert(g_rr_host_store_filter(0x0992, 0x01) == 0x01);
  assert(!s_rr_bam.warped);

  /* Valid 1P Puzzle round init warps $0992, $08CE, $08D0 to 0x32. */
  s_fake_ram[0x0A46] = 4;
  assert(g_rr_host_store_filter(0x0992, 0x01) == 0x32);
  assert(s_rr_bam.warped);
  assert(s_fake_ram[0x08CE] == 0x32 && s_fake_ram[0x08D0] == 0x32);

  /* Play 30+ active fields on round 0x32. */
  s_fake_ram[0x0992] = 0x32;
  s_fake_ram[0x0839] = 0x00;
  for (int i = 0; i < 35; ++i) rr_bam_step();
  assert(s_rr_bam.saw_active && !s_rr_bam.completed);

  /* Win flag ($0839 bit 7) triggers completion. */
  s_fake_ram[0x0839] = 0x80;
  rr_bam_step();
  assert(s_rr_bam.completed);
}

static void test_contra3(void) {
  reset_all();
  unsetenv("RR_C3_TARGET_STAGE");
  unsetenv("RR_C3_AUTO_ADVANCE");
  setenv("RR_C3_TARGET_STAGE", "4", 1);
  setenv("RR_C3_AUTO_ADVANCE", "1", 1);

  rr_c3_load();
  assert(s_rr_c3.enabled && s_rr_c3.target == 4 && s_rr_c3.auto_advance);
  assert(g_rr_host_store_filter == rr_c3_store_filter);

  /* Non-$06 game state must not warp. */
  s_fake_ram[0x0032] = 0x02;
  assert(g_rr_host_store_filter(0x0086, 0x01) == 0x01);
  assert(!s_rr_c3.warped);

  /* State $06 warps stage write 1 -> 4. */
  s_fake_ram[0x0032] = 0x06;
  assert(g_rr_host_store_filter(0x0086, 0x01) == 0x04);
  assert(s_rr_c3.warped);

  /* Stage 4 active gameplay ($0032 = $09) for 30+ fields. */
  s_fake_ram[0x0086] = 4;
  s_fake_ram[0x0032] = 0x09;
  for (int i = 0; i < 35; ++i) rr_c3_step();
  assert(!s_rr_c3.completed);

  /* Transition $09 -> $0A (stage clear / next stage intro) emits clear. */
  s_fake_ram[0x0032] = 0x0A;
  rr_c3_step();
  assert(s_rr_c3.completed);

  /* Final stage 6: $09 -> $08 with $0086 == 1 also emits clear. */
  reset_all();
  setenv("RR_C3_TARGET_STAGE", "6", 1);
  setenv("RR_C3_AUTO_ADVANCE", "1", 1);
  rr_c3_load();
  s_fake_ram[0x0032] = 0x06;
  assert(g_rr_host_store_filter(0x0086, 0x01) == 0x06);
  s_fake_ram[0x0086] = 6;
  s_fake_ram[0x0032] = 0x09;
  for (int i = 0; i < 35; ++i) rr_c3_step();
  s_fake_ram[0x0032] = 0x08;
  s_fake_ram[0x0086] = 1;
  rr_c3_step();
  assert(s_rr_c3.completed);
}

int main(void) {
  test_arkanoid();
  test_bust_a_move();
  test_contra3();
  puts("arcade_snes_host_state_test: ok");
  return 0;
}
"""

def main() -> int:
    compiler = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if compiler is None:
        print("skipping arcade_snes_host_state_test: no C compiler found")
        return 0

    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp) / "test.c"
        exe = pathlib.Path(tmp) / ("test.exe" if os.name == "nt" else "test")
        src.write_text(header + "\n" + module + "\n" + harness, encoding="utf-8")
        subprocess.run([compiler, "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        out = subprocess.check_output([str(exe)], text=True)
        assert "[rr_ark] level_complete" in out
        assert "[rr_bam] level_complete" in out
        assert "[rr_c3] level_complete" in out
        print(out.strip())
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
