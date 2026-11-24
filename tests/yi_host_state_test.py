#!/usr/bin/env python3
"""Exercise the hosted Yoshi's Island module state machine and SuperFX/PPU patches."""
from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATCH = ROOT / "scripts" / "build_snes.py"

MODULE_START = "    module = r'''/* ── Retro Roulette: hosted Super Mario World 2: Yoshi's Island"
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
typedef struct { uint8_t *ram; } FakeSnes;
static uint8_t s_fake_ram[0x20000];
static FakeSnes s_fake = { s_fake_ram };
static FakeSnes *g_snes = &s_fake;
"""

harness = r"""
static void reset_state(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  s_fake.ram = s_fake_ram;
  memset(&s_rr_yi, 0, sizeof(s_rr_yi));
  s_rr_yi.target = -1;
  s_rr_yi.lives = 3;
}

int main(void) {
  /* 1. Untargeted run leaves RAM and pad untouched. */
  unsetenv("RR_YI_TARGET_LEVEL");
  unsetenv("RR_YI_AUTO_ADVANCE");
  unsetenv("RR_YI_LIVES");
  reset_state();
  s_fake.ram[RR_YI_GAME_MODE] = 0x39;
  for (unsigned f = 0; f < 300; ++f) {
    assert(rr_yi_boot_press() == 0);
    rr_yi_step();
  }
  assert(s_fake.ram[RR_YI_STAGE] == 0);
  assert(s_fake.ram[RR_YI_GAME_MODE] == 0x39);

  /* 2. Targeted run: boot presses, warp at gm=$39, death, game-over re-entry,
   *    gameplay threshold, and single clear emission. */
  setenv("RR_YI_TARGET_LEVEL", "43", 1); /* 6-8 King Bowser's Castle (world 6) */
  setenv("RR_YI_AUTO_ADVANCE", "1", 1);
  setenv("RR_YI_LIVES", "4", 1);
  reset_state();

  for (unsigned f = 0; f < 160; ++f) {
    uint32 pad = rr_yi_boot_press();
    if (f < 120) {
      assert(pad == 0);
    } else {
      uint32 expected = ((f - 120) % 45 < 8) ? (RR_YI_PAD_START | RR_YI_PAD_A | RR_YI_PAD_B) : 0;
      assert(pad == expected);
    }
    rr_yi_step();
  }

  /* Game reaches file-select ($38) then opening story ($39). */
  s_fake.ram[RR_YI_GAME_MODE] = 0x38;
  assert(rr_yi_boot_press() != 0 || ((s_rr_yi.field - 120) % 45 >= 8));
  rr_yi_step();
  s_fake.ram[RR_YI_GAME_MODE] = 0x39;
  s_fake.ram[RR_YI_CLEARED] = 0x55;
  rr_yi_step();

  assert(s_fake.ram[RR_YI_STAGE] == 0x43);
  assert(s_fake.ram[RR_YI_STAGE_HI] == 0);
  assert(s_fake.ram[RR_YI_WORLD] == 10); /* (0x43 / 12) * 2 = 5 * 2 */
  assert(s_fake.ram[RR_YI_LOAD_TYPE] == 0);
  assert(s_fake.ram[RR_YI_CLEARED] == 0);
  assert(s_fake.ram[RR_YI_LIVES_RAM] == 4);
  assert(s_fake.ram[RR_YI_GAME_MODE] == 0x0B);
  assert(rr_yi_boot_press() == 0);

  /* Death transitions before or during gameplay cannot trigger completion. */
  s_fake.ram[RR_YI_GAME_MODE] = 0x0F;
  for (unsigned f = 0; f < 10; ++f) rr_yi_step();
  s_fake.ram[RR_YI_GAME_MODE] = 0x12;
  rr_yi_step();
  s_fake.ram[RR_YI_GAME_MODE] = 0x3A;
  rr_yi_step();
  assert(!s_rr_yi.completed);

  /* Game over onto map ($20) with $0220==0 re-enters target stage. */
  s_fake.ram[RR_YI_GAME_MODE] = 0x20;
  rr_yi_step();
  assert(s_fake.ram[RR_YI_GAME_MODE] == 0x0B);
  assert(s_fake.ram[RR_YI_STAGE] == 0x43);
  assert(!s_rr_yi.gameplay_seen);

  /* 30 gameplay frames arm clear detection; Goal Ring / boss ($10) fires once. */
  s_fake.ram[RR_YI_GAME_MODE] = 0x0F;
  for (unsigned f = 0; f < 29; ++f) rr_yi_step();
  assert(!s_rr_yi.gameplay_seen);
  rr_yi_step();
  assert(s_rr_yi.gameplay_seen);

  s_fake.ram[RR_YI_GAME_MODE] = 0x10;
  rr_yi_step();
  assert(s_rr_yi.completed);
  rr_yi_step();
  s_fake.ram[RR_YI_CLEARED] = 1;
  rr_yi_step();

  /* 3. Auto-advance off suppresses stdout clear marker even on $0220 != 0. */
  setenv("RR_YI_TARGET_LEVEL", "00", 1);
  setenv("RR_YI_AUTO_ADVANCE", "0", 1);
  reset_state();
  s_fake.ram[RR_YI_GAME_MODE] = 0x0B;
  rr_yi_step();
  assert(s_fake.ram[RR_YI_STAGE] == 0x00);
  assert(s_fake.ram[RR_YI_WORLD] == 0);
  s_fake.ram[RR_YI_GAME_MODE] = 0x0F;
  for (unsigned f = 0; f < 35; ++f) rr_yi_step();
  s_fake.ram[RR_YI_GAME_MODE] = 0x10;
  s_fake.ram[RR_YI_CLEARED] = 1;
  rr_yi_step();
  assert(!s_rr_yi.completed);

  return 0;
}
"""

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
    compiler_info = _find_c_compiler()
    if compiler_info is None:
        print("Skipping yi-host-state: no C compiler found on PATH.")
        return 0
    compiler, is_msvc = compiler_info
    with tempfile.TemporaryDirectory() as tmp:
        c = pathlib.Path(tmp) / "yi_host_test.c"
        suffix = ".exe" if os.name == "nt" else ""
        exe = pathlib.Path(tmp) / f"yi_host_test{suffix}"
        c.write_text(header + module + harness, encoding="utf-8")
        if is_msvc:
            obj = pathlib.Path(tmp) / "yi_host_test.obj"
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
        assert lines == ["[rr_yi] level_complete"], f"unexpected stdout: {lines!r}"

    print("Yoshi's Island host module state tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
