#!/usr/bin/env python3
"""Exercise the hosted Super Bomberman 1-5 module state machines."""
from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATCH = ROOT / "scripts" / "build_snes.py"

MODULE_START = "    module = r'''/* ── Retro Roulette: hosted Super Bomberman 1–5"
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
"""

harness = r"""
static void reset_sb1(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_sb1, 0, sizeof(s_rr_sb1));
  s_rr_sb1.target = -1;
}

static void reset_sb2(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_sb2, 0, sizeof(s_rr_sb2));
  s_rr_sb2.target = -1;
}

static void reset_sb3(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_sb3, 0, sizeof(s_rr_sb3));
  s_rr_sb3.target = -1;
  s_rr_sb3.goal_stage = -1;
}

static void reset_sb4(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_sb4, 0, sizeof(s_rr_sb4));
  s_rr_sb4.target = -1;
}

static void reset_sb5(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  g_rr_host_store_filter = NULL;
  memset(&s_rr_sb5, 0, sizeof(s_rr_sb5));
  s_rr_sb5.target = -1;
}

int main(void) {
  /* ── SB1: Boot press, warp, and stage advance ── */
  setenv("RR_SB1_TARGET_STAGE", "03", 1);
  setenv("RR_SB1_AUTO_ADVANCE", "1", 1);
  reset_sb1();
  rr_sb1_load();
  s_rr_sb1.field = 120;
  assert(rr_sb1_boot_press() == RR_SB_PAD_START);
  s_fake.ram[0x00A4] = 0x31;
  s_fake.ram[0x0D10] = 0x31;
  rr_sb1_step();
  assert(g_rr_host_store_filter(0x00A4, 0x00) == 0x03);
  s_fake.ram[0x00A4] = 0x03;
  s_fake.ram[0x0D10] = 0x03;
  for (int i = 0; i < 35; ++i) rr_sb1_step();
  assert(!s_rr_sb1.completed);
  s_fake.ram[0x00A4] = 0x04;
  rr_sb1_step();
  assert(s_rr_sb1.completed);

  /* ── SB2: Death and Game Over must NOT trigger level_complete ── */
  setenv("RR_SB2_TARGET_STAGE", "10", 1);
  setenv("RR_SB2_AUTO_ADVANCE", "1", 1);
  reset_sb2();
  rr_sb2_load();
  s_rr_sb2.field = 120;
  assert(rr_sb2_boot_press() == RR_SB_PAD_START);
  s_fake.ram[0x001A] = 0x10;
  s_fake.ram[0x00B9] = 0x01;
  assert(g_rr_host_store_filter != NULL);
  assert(g_rr_host_store_filter(0x001A, 0x10) == 0x10);
  for (int i = 0; i < 40; ++i) rr_sb2_step();
  assert(s_rr_sb2.gameplay_fields >= 30);
  /* Player dies: $00BA gets 0x48, $7E:8002 bit $4000 ($8003 & 0x40) remains 0. */
  s_fake.ram[0x00BA] = 0x48;
  s_fake.ram[0x8003] = 0x00;
  rr_sb2_step();
  assert(!s_rr_sb2.completed);
  /* Game Over resets stage to 0: still must NOT complete. */
  s_fake.ram[0x001A] = 0x00;
  s_fake.ram[0x00BA] = 0x08;
  rr_sb2_step();
  assert(!s_rr_sb2.completed);
  /* Actual stage clear sets $7E:8002 |= $4000 ($8003 |= 0x40). */
  s_fake.ram[0x001A] = 0x10;
  s_fake.ram[0x00BA] = 0x08;
  s_fake.ram[0x8003] = 0x40;
  rr_sb2_step();
  assert(s_rr_sb2.completed);

  /* ── SB2 boss stage (0x17): death resets $001A to 0x16, win sets $8003 |= 0x40 ── */
  setenv("RR_SB2_TARGET_STAGE", "17", 1);
  reset_sb2();
  rr_sb2_load();
  s_fake.ram[0x001A] = 0x17;
  s_fake.ram[0x00B9] = 0x01;
  assert(g_rr_host_store_filter(0x001A, 0x10) == 0x17);
  for (int i = 0; i < 40; ++i) rr_sb2_step();
  /* Boss death resets $001A to 0x16 with $8003 == 0 -> must NOT complete. */
  s_fake.ram[0x001A] = 0x16;
  s_fake.ram[0x00BA] = 0x48;
  s_fake.ram[0x8003] = 0x00;
  rr_sb2_step();
  assert(!s_rr_sb2.completed);
  /* Boss win sets $8003 |= 0x40 -> completes. */
  s_fake.ram[0x001A] = 0x17;
  s_fake.ram[0x00BA] = 0x48;
  s_fake.ram[0x8003] = 0xC0;
  rr_sb2_step();
  assert(s_rr_sb2.completed);

  /* ── SB3 single substage vs all-substages ── */
  setenv("RR_SB3_TARGET_STAGE", "0B", 1);
  setenv("RR_SB3_AUTO_ADVANCE", "1", 1);
  unsetenv("RR_SB3_ALL_SUBSTAGES");
  reset_sb3();
  rr_sb3_load();
  assert(s_rr_sb3.goal_stage == 0x0B);
  s_rr_sb3.field = 120;
  assert(rr_sb3_boot_press() == RR_SB_PAD_START);
  s_fake.ram[0x0361] = 0x02;
  rr_sb3_step();
  assert(g_rr_host_store_filter(0x0361, 0x0B) == 0x0B);
  s_fake.ram[0x0361] = 0x0B;
  s_fake.ram[0x035F] = 0x0B;
  for (int i = 0; i < 40; ++i) rr_sb3_step();
  assert(!s_rr_sb3.completed);
  s_fake.ram[0x0361] = 0x0C;
  rr_sb3_step();
  assert(s_rr_sb3.completed);

  /* With RR_SB3_ALL_SUBSTAGES=1 on 1-1 (0x0B), must run through 1-7 Boss (0x11) -> 0x12. */
  setenv("RR_SB3_ALL_SUBSTAGES", "1", 1);
  reset_sb3();
  rr_sb3_load();
  assert(s_rr_sb3.goal_stage == 0x11);
  s_fake.ram[0x0361] = 0x02;
  rr_sb3_step();
  assert(g_rr_host_store_filter(0x0361, 0x0B) == 0x0B);
  for (uint8 stg = 0x0B; stg <= 0x11; ++stg) {
    s_fake.ram[0x0361] = stg;
    s_fake.ram[0x035F] = stg;
    for (int i = 0; i < 10; ++i) rr_sb3_step();
    assert(!s_rr_sb3.completed);
  }
  s_fake.ram[0x0361] = 0x12;
  rr_sb3_step();
  assert(s_rr_sb3.completed);

  /* With RR_SB3_ALL_SUBSTAGES=1 in World 6 (0x44), ends at 0x46 final boss clear. */
  setenv("RR_SB3_TARGET_STAGE", "44", 1);
  reset_sb3();
  rr_sb3_load();
  assert(s_rr_sb3.goal_stage == 0x46);
  s_fake.ram[0x0361] = 0x02;
  rr_sb3_step();
  assert(g_rr_host_store_filter(0x0361, 0x0B) == 0x44);
  s_fake.ram[0x0361] = 0x44;
  s_fake.ram[0x035F] = 0x44;
  for (int i = 0; i < 35; ++i) rr_sb3_step();
  s_fake.ram[0x0361] = 0x46;
  s_fake.ram[0x035F] = 0x46;
  s_fake.ram[0x034D] = 0x01;
  rr_sb3_step();
  assert(!s_rr_sb3.completed);
  s_fake.ram[0x034D] = 0x00;
  s_fake.ram[0x0361] = 0x47;
  rr_sb3_step();
  assert(s_rr_sb3.completed);

  /* ── SB4: Boot press, warp, and final stage clear ── */
  setenv("RR_SB4_TARGET_STAGE", "25", 1);
  setenv("RR_SB4_AUTO_ADVANCE", "1", 1);
  reset_sb4();
  rr_sb4_load();
  s_rr_sb4.field = 120;
  assert(rr_sb4_boot_press() == RR_SB_PAD_START);
  s_fake.ram[0x01A4] = 0x30;
  rr_sb4_step();
  assert(g_rr_host_store_filter(0x0092, 0x00) == 0x25);
  s_fake.ram[0x0092] = 0x25;
  s_fake.ram[0x021A] = 0x01;
  for (int i = 0; i < 35; ++i) rr_sb4_step();
  assert(!s_rr_sb4.completed);
  s_fake.ram[0x021A] = 0x05;
  rr_sb4_step();
  assert(s_rr_sb4.completed);

  /* ── SB5 normal stage (0x0D): intro/respawn/Game Over do NOT complete; 6253==1 DOES ── */
  setenv("RR_SB5_TARGET_STAGE", "0D", 1);
  setenv("RR_SB5_AUTO_ADVANCE", "1", 1);
  reset_sb5();
  rr_sb5_load();
  s_rr_sb5.field = 120;
  assert(rr_sb5_boot_press() == RR_SB_PAD_START);
  s_rr_sb5.field = 900;
  assert(g_rr_host_store_filter(0x1046, 0x0D) == 0x0D);
  s_fake.ram[0x1046] = 0x0D;
  s_fake.ram[0x1031] = 0x0D;
  s_fake.ram[0x1032] = 0x04;
  /* Intro: $1D1A bit 0x40 is 0 -> gameplay_fields stays 0 even with $1D50 == 0. */
  s_fake.ram[0x1D1A] = 0x02;
  s_fake.ram[0x1D50] = 0x00;
  for (int i = 0; i < 50; ++i) rr_sb5_step();
  assert(s_rr_sb5.gameplay_fields == 0);
  assert(!s_rr_sb5.completed);
  /* Active gameplay: $1D1A bit 0x40 is SET (0x42). */
  s_fake.ram[0x1D1A] = 0x42;
  s_fake.ram[0x1D50] = 0x03;
  for (int i = 0; i < 40; ++i) rr_sb5_step();
  assert(s_rr_sb5.gameplay_fields >= 30);
  assert(!s_rr_sb5.completed);
  /* Respawn/invulnerability with $1D50 == 0 must NOT false-complete. */
  s_fake.ram[0x1D50] = 0x00;
  rr_sb5_step();
  assert(!s_rr_sb5.completed);
  /* Game Over ($1031 == 0x08) resets gameplay_fields so exiting to map does NOT complete. */
  s_fake.ram[0x1031] = 0x08;
  rr_sb5_step();
  assert(s_rr_sb5.gameplay_fields == 0);
  s_fake.ram[0x1031] = 0x02;
  rr_sb5_step();
  assert(!s_rr_sb5.completed);
  /* Re-enter active gameplay and trigger clear fanfare ($7E:6253 == 0x01). */
  s_fake.ram[0x1031] = 0x0D;
  s_fake.ram[0x1D1A] = 0x42;
  for (int i = 0; i < 35; ++i) rr_sb5_step();
  s_fake.ram[0x6253] = 0x01;
  rr_sb5_step();
  assert(s_rr_sb5.completed);

  /* ── SB5 door exit (0x0D -> 0x0E): $1031/$102F advance while $1046 stays 0x0D and $6253 == 0 ── */
  setenv("RR_SB5_TARGET_STAGE", "0D", 1);
  setenv("RR_SB5_AUTO_ADVANCE", "1", 1);
  reset_sb5();
  rr_sb5_load();
  /* Early manual boot after seeing Zone map ($1031 == 0x02) warps even before field 900. */
  s_rr_sb5.field = 500;
  s_fake.ram[0x1031] = 0x02;
  rr_sb5_step();
  assert(s_rr_sb5.saw_title);
  assert(g_rr_host_store_filter(0x1046, 0x0D) == 0x0D);
  s_fake.ram[0x1046] = 0x0D;
  s_fake.ram[0x102F] = 0x0D;
  s_fake.ram[0x1031] = 0x0D;
  s_fake.ram[0x1D1A] = 0x42;
  for (int i = 0; i < 40; ++i) rr_sb5_step();
  assert(!s_rr_sb5.completed);
  /* $C2:0C29 writes next stage 0x0E to $1031 while $1046 remains 0x0D and $6253 == 0. */
  s_fake.ram[0x1031] = 0x0E;
  rr_sb5_step();
  assert(s_rr_sb5.completed);

  /* ── SB5 final boss (0x70): boss start ($1032==1,$1D50==0) & Game Over don't complete; ending 0xAA does ── */
  setenv("RR_SB5_TARGET_STAGE", "70", 1);
  reset_sb5();
  rr_sb5_load();
  s_rr_sb5.field = 900;
  assert(g_rr_host_store_filter(0x1046, 0x0D) == 0x70);
  s_fake.ram[0x1046] = 0x70;
  s_fake.ram[0x1031] = 0x70;
  s_fake.ram[0x1032] = 0x01;
  s_fake.ram[0x1D1A] = 0x40;
  s_fake.ram[0x1D50] = 0x00;
  for (int i = 0; i < 40; ++i) rr_sb5_step();
  assert(!s_rr_sb5.completed);
  s_fake.ram[0x1031] = 0xAA;
  rr_sb5_step();
  assert(s_rr_sb5.completed);

  return 0;
}
"""


def _find_c_compiler() -> tuple[str, bool] | None:
    if os.name == "nt":
        for name in ("cl.exe", "gcc", "clang"):
            found = shutil.which(name)
            if found:
                return found, name == "cl.exe"
    else:
        for name in ("cc", "gcc", "clang"):
            found = shutil.which(name)
            if found:
                return found, False
    return None


def main() -> int:
    compiler_info = _find_c_compiler()
    if compiler_info is None:
        print("Skipping super-bomberman-host-state: no C compiler found on PATH.")
        return 0
    compiler, is_msvc = compiler_info
    with tempfile.TemporaryDirectory() as tmp:
        c = pathlib.Path(tmp) / "sb_host_test.c"
        suffix = ".exe" if os.name == "nt" else ""
        exe = pathlib.Path(tmp) / f"sb_host_test{suffix}"
        c.write_text(header + module + harness, encoding="utf-8")
        if is_msvc:
            obj = pathlib.Path(tmp) / "sb_host_test.obj"
            cmd = [
                compiler, "/nologo", "/W3", "/D_CRT_SECURE_NO_WARNINGS",
                f"/Fo{obj}", f"/Fe{exe}", str(c),
            ]
        else:
            cmd = [
                compiler, "-std=c99", "-D_POSIX_C_SOURCE=200809L",
                "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe),
            ]
        subprocess.run(cmd, check=True)
        res = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
        lines = res.stdout.splitlines()
        expected = [
            "[rr_sb1] level_complete",
            "[rr_sb2] level_complete",
            "[rr_sb2] level_complete",
            "[rr_sb3] level_complete",
            "[rr_sb3] level_complete",
            "[rr_sb3] level_complete",
            "[rr_sb4] level_complete",
            "[rr_sb5] level_complete",
            "[rr_sb5] level_complete",
            "[rr_sb5] level_complete",
        ]
        assert lines == expected, f"unexpected stdout: {lines!r} != {expected!r}"

    print("Super Bomberman 1-5 host module state tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
