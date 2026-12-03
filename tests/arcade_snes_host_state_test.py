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
typedef struct { uint8_t *ram; } CpuState;
typedef struct { uint8_t inidisp; uint8_t screenEnabled[2]; uint8_t bgXsc[4]; } FakePpu;
typedef struct { uint32_t pc; } Sa1Observation;
typedef void (*Sa1Observer)(void *context, const Sa1Observation *obs);
typedef struct {
  uint8_t iram[0x800];
  uint8_t bwram[0x40000];
  Sa1Observer observer;
  void *observer_ctx;
} Sa1;
typedef struct { Sa1 *sa1; } FakeCart;
typedef struct { uint8_t *ram; FakeCart *cart; } FakeSnes;
static uint8_t s_fake_ram[0x20000];
static FakePpu s_fake_ppu;
static FakePpu *g_ppu = &s_fake_ppu;
static Sa1 s_fake_sa1;
static FakeCart s_fake_cart = { NULL };
static FakeSnes s_fake = { s_fake_ram, &s_fake_cart };
static FakeSnes *g_snes = &s_fake;
typedef void (*InterpPreOpcodeHook)(CpuState *cpu, uint32_t pc24);
static struct { uint32_t pc; InterpPreOpcodeHook hook; } s_pre_hooks[16];
static int s_pre_hook_count = 0;
static uint32_t s_redirect_pc = 0;
static int s_apu_master_clock_on = 0;
static uint32_t s_apu_master_clock_lead = 0;

static void RtlApuUseMasterClock(bool on, uint32_t lead) {
  s_apu_master_clock_on = on ? 1 : 0;
  s_apu_master_clock_lead = lead;
}
static bool interp_bridge_add_pre_opcode_hook(uint32_t pc24, InterpPreOpcodeHook hook) {
  if (s_pre_hook_count < 16) {
    s_pre_hooks[s_pre_hook_count].pc = pc24;
    s_pre_hooks[s_pre_hook_count].hook = hook;
    s_pre_hook_count++;
  }
  return true;
}
static void interp_bridge_pre_opcode_redirect(uint32_t pc24) {
  s_redirect_pc = pc24;
}
static bool sa1_set_observer(Sa1 *sa1, const uint32_t *addresses, size_t count,
                             Sa1Observer observer, void *context) {
  (void)addresses;
  (void)count;
  if (sa1) {
    sa1->observer = observer;
    sa1->observer_ctx = context;
    return true;
  }
  return false;
}
static uint8_t *sa1_cpu_memory_ptr(Sa1 *sa1, uint8_t bank, uint16_t addr) {
  (void)bank;
  if (!sa1) return NULL;
  if (addr >= 0x3000 && addr < 0x3800) return sa1->iram + (addr - 0x3000);
  if (addr >= 0x6000 && addr < 0x8000) return sa1->bwram + (addr - 0x6000);
  return NULL;
}

#define RR_SB_PAD_START 0x0008u
#define RR_SB_PAD_A     0x0100u
#define RR_SB_PAD_B     0x0001u
uint32_t g_interp816_cur_pc = 0;
static int rr_sb_env_flag(const char *name) {
  const char *env = getenv(name);
  return (env && *env && strcmp(env, "0") != 0) ? 1 : 0;
}
"""

harness = r"""
static void reset_all(void) {
  memset(s_fake_ram, 0, sizeof(s_fake_ram));
  memset(&s_fake_ppu, 0, sizeof(s_fake_ppu));
  memset(&s_fake_sa1, 0, sizeof(s_fake_sa1));
  s_fake_cart.sa1 = NULL;
  s_fake.ram = s_fake_ram;
  s_fake.cart = &s_fake_cart;
  g_snes = &s_fake;
  g_ppu = &s_fake_ppu;
  g_rr_host_store_filter = NULL;
  g_interp816_cur_pc = 0;
  s_pre_hook_count = 0;
  s_redirect_pc = 0;
  s_apu_master_clock_on = 0;
  s_apu_master_clock_lead = 0;
  memset(&s_rr_ark, 0, sizeof(s_rr_ark));
  s_rr_ark.target = -1;
  memset(&s_rr_bam, 0, sizeof(s_rr_bam));
  s_rr_bam.target = -1;
  memset(&s_rr_c3, 0, sizeof(s_rr_c3));
  s_rr_c3.target = -1;
  memset(&s_rr_dkc2, 0, sizeof(s_rr_dkc2));
  s_rr_dkc2.target = -1;
  memset(&s_rr_dkc3, 0, sizeof(s_rr_dkc3));
  s_rr_dkc3.target = -1;
  memset(&s_rr_mm7, 0, sizeof(s_rr_mm7));
  s_rr_mm7.target = -1;
  memset(&s_rr_mmx, 0, sizeof(s_rr_mmx));
  s_rr_mmx.target = -1;
  memset(&s_rr_mmx2, 0, sizeof(s_rr_mmx2));
  s_rr_mmx2.target = -1;
  memset(&s_rr_mmx3, 0, sizeof(s_rr_mmx3));
  s_rr_mmx3.target = -1;
  memset(&s_rr_kdc, 0, sizeof(s_rr_kdc));
  s_rr_kdc.target = -1;
  memset(&s_rr_sgng, 0, sizeof(s_rr_sgng));
  s_rr_sgng.target = -1;
  memset(&s_rr_sciv, 0, sizeof(s_rr_sciv));
  s_rr_sciv.target = -1;
  memset(&s_rr_jb, 0, sizeof(s_rr_jb));
  s_rr_jb.target = -1;
  memset(&s_rr_kss, 0, sizeof(s_rr_kss));
  s_rr_kss.target = -1;
  memset(&s_rr_smas, 0, sizeof(s_rr_smas));
  s_rr_smas.target = -1;
  s_rr_smas.smb3_panel_off = -1;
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

  /* Boot press starts after field 90. */
  s_rr_ark.field = 91;
  assert(rr_ark_boot_press() == RR_SB_PAD_START);

  /* 2P or demo write before saw_title must NOT warp. */
  s_fake_ram[0x0116] = 0;
  s_fake_ram[0x0158] = 0;
  s_fake_ram[0x015A] = 1;
  assert(g_rr_host_store_filter(0x0154, 0x00) == 0x00);
  assert(!s_rr_ark.warped);

  /* Seeing title/menu ($0A83 != 0) sets saw_title; 1P start write warps $0154 to 0x1E. */
  s_fake_ram[0x0A83] = 1;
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

  /* 0xFFFF in $0164/$0165 (0 balls / game over) must NOT arm bricks. */
  s_fake_ram[0x0154] = 0x1E;
  s_fake_ram[0x0160] = 40;
  s_fake_ram[0x0164] = 0xFF;
  s_fake_ram[0x0165] = 0xFF;
  for (int i = 0; i < 35; ++i) rr_ark_step();
  assert(!s_rr_ark.saw_bricks && !s_rr_ark.completed);

  /* Must not complete without active gameplay + >=30 fields. */
  s_fake_ram[0x0164] = 0x00;
  s_fake_ram[0x0165] = 0x00;
  s_fake_ram[0x0160] = 0;
  s_fake_ram[0x010C] = 0;
  s_fake_ram[0x0154] = 0x1F;
  rr_ark_step();
  assert(!s_rr_ark.completed);

  /* Populate bricks ($0160 > 0) or active mode ($010C == 1) on target round for 30+ fields. */
  s_fake_ram[0x0154] = 0x1E;
  s_fake_ram[0x0160] = 40;
  s_fake_ram[0x010C] = 1;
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

static void test_dkc2(void) {
  reset_all();
  unsetenv("RR_DKC2_TARGET_STAGE");
  unsetenv("RR_DKC2_AUTO_ADVANCE");
  setenv("RR_DKC2_TARGET_STAGE", "9A", 1);
  setenv("RR_DKC2_AUTO_ADVANCE", "1", 1);
  rr_dkc2_load();
  assert(s_rr_dkc2.enabled && s_rr_dkc2.target == 0x9A && s_rr_dkc2.auto_advance);
  s_rr_dkc2.field = 121;
  assert(rr_dkc2_boot_press() == RR_SB_PAD_START);
  /* Stale AOT PC must not block warp when world-map RAM preconditions hold. */
  g_interp816_cur_pc = 0xDEADBEEFu;
  assert(g_rr_host_store_filter(0x08A8, 0x03) == 0x03);
  assert(!s_rr_dkc2.warped);
  s_fake_ram[0x06A4] = 0x40;
  s_fake_ram[0x06A6] = 0x40;
  s_fake_ram[0x0024] = 0xD9;
  s_fake_ram[0x0025] = 0x87;
  assert(g_rr_host_store_filter(0x08A8, 0x03) == 0x9A);
  assert(s_rr_dkc2.warped && s_fake_ram[0x00D3] == 0x9A);
  s_fake_ram[0x08A8] = 0x9A;
  s_fake_ram[0x0591] = 0xB2;
  for (int i = 0; i < 35; ++i) rr_dkc2_step();
  s_fake_ram[0x06D7] = 0x00;
  s_fake_ram[0x059D] = 0xFF;
  g_rr_host_store_filter(0x06D7, 0x01);
  assert(!s_rr_dkc2.completed);
  s_fake_ram[0x059D] = 0x00;
  /* Non-+1 write (e.g., reset) does not complete; INC (+1) does. */
  g_rr_host_store_filter(0x06D7, 0x00);
  assert(!s_rr_dkc2.completed);
  g_rr_host_store_filter(0x06D7, 0x01);
  assert(s_rr_dkc2.completed);
}

static void test_dkc3(void) {
  reset_all();
  unsetenv("RR_DKC3_TARGET_STAGE");
  unsetenv("RR_DKC3_AUTO_ADVANCE");
  setenv("RR_DKC3_TARGET_STAGE", "24", 1);
  setenv("RR_DKC3_AUTO_ADVANCE", "1", 1);
  rr_dkc3_load();
  assert(s_rr_dkc3.enabled && s_rr_dkc3.target == 0x24 && s_rr_dkc3.auto_advance);
  s_rr_dkc3.field = 301;
  assert(rr_dkc3_boot_press() == RR_SB_PAD_B);
  g_interp816_cur_pc = 0xDEADBEEFu;
  /* Overworld entry from B4:8009 with AOT $4A/$4C=0x8362. */
  s_fake_ram[0x004E] = 0x09;
  s_fake_ram[0x004F] = 0x80;
  s_fake_ram[0x0050] = 0xB4;
  s_fake_ram[0x004A] = 0x62;
  s_fake_ram[0x004B] = 0x83;
  s_fake_ram[0x004C] = 0x62;
  s_fake_ram[0x004D] = 0x83;
  s_fake_ram[0x00C0] = 0x1D; /* non-world-1 stage still warps */
  assert(g_rr_host_store_filter(0x004C, 0x62) == 0x48);
  assert(s_rr_dkc3.warped && s_fake_ram[0x00C0] == 0x24 && s_fake_ram[0x004A] == 0x48);
  for (int i = 0; i < 35; ++i) rr_dkc3_step();
  s_fake_ram[0x05E8] = 0x01;
  g_rr_host_store_filter(0x05E8, 0x81);
  assert(s_rr_dkc3.completed);

  /* Also verify SRAM reopen ($80:B378 with 0x8370) warps and $0655 bit 1 completes. */
  reset_all();
  setenv("RR_DKC3_TARGET_STAGE", "3A", 1);
  setenv("RR_DKC3_AUTO_ADVANCE", "1", 1);
  rr_dkc3_load();
  s_fake_ram[0x004E] = 0x78;
  s_fake_ram[0x004F] = 0xB3;
  s_fake_ram[0x0050] = 0x80;
  s_fake_ram[0x004A] = 0x70;
  s_fake_ram[0x004B] = 0x83;
  s_fake_ram[0x004C] = 0x70;
  s_fake_ram[0x004D] = 0x83;
  assert(g_rr_host_store_filter(0x004A, 0x70) == 0x48);
  assert(s_rr_dkc3.warped && s_fake_ram[0x00C0] == 0x3A);
  for (int i = 0; i < 35; ++i) rr_dkc3_step();
  s_fake_ram[0x0655] = 0x00;
  g_rr_host_store_filter(0x0655, 0x02);
  assert(s_rr_dkc3.completed);
}

static void test_mm7(void) {
  /* Intro stage (0x00): warps under stale AOT PC, skips $C1:2539 cutscene ($0B75 1->2),
   * and completes on boss defeat ($0BCB |= 0x80) before post-boss cutscenes. */
  reset_all();
  unsetenv("RR_MM7_TARGET_STAGE");
  unsetenv("RR_MM7_AUTO_ADVANCE");
  setenv("RR_MM7_TARGET_STAGE", "00", 1);
  setenv("RR_MM7_AUTO_ADVANCE", "1", 1);
  rr_mm7_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00DF] = 0x04;
  assert(g_rr_host_store_filter(0x0B73, 0x00) == 0x00);
  assert(s_rr_mm7.warped);
  s_fake_ram[0x00DF] = 0x06;
  s_fake_ram[0x0B73] = 0x00;
  assert(g_rr_host_store_filter(0x0B75, 0x01) == 0x02);
  s_fake_ram[0x00E0] = 0x02;
  s_fake_ram[0x0C2E] = 0x1C;
  for (int i = 0; i < 35; ++i) rr_mm7_step();
  s_fake_ram[0x0BCB] = 0x01;
  g_rr_host_store_filter(0x0BCB, 0x80);
  assert(s_rr_mm7.completed);

  reset_all();
  unsetenv("RR_MM7_TARGET_STAGE");
  unsetenv("RR_MM7_AUTO_ADVANCE");
  setenv("RR_MM7_TARGET_STAGE", "04", 1);
  setenv("RR_MM7_AUTO_ADVANCE", "1", 1);
  rr_mm7_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00DF] = 0x04;
  assert(g_rr_host_store_filter(0x0B73, 0x00) == 0x04);
  s_fake_ram[0x00DF] = 0x06;
  s_fake_ram[0x00E0] = 0x02;
  s_fake_ram[0x0B73] = 0x04;
  s_fake_ram[0x0C2E] = 0x1C;
  rr_mm7_step();
  assert(s_rr_mm7.items_granted);
  assert(s_fake_ram[0x0B97] == 0x9Cu && s_fake_ram[0x0B99] == 0x9Cu);
  assert(s_fake_ram[0x0B9B] == 0x9Cu && s_fake_ram[0x0B9F] == 0x9Cu);
  assert(s_fake_ram[0x0BA3] == 0x8Fu && (s_fake_ram[0x0BA4] & 0xE0u) == 0xE0u);
  assert(s_fake_ram[0x0B83 + 0x04 * 2] == 0x00u);

  reset_all();
  unsetenv("RR_MM7_TARGET_STAGE");
  unsetenv("RR_MM7_AUTO_ADVANCE");
  setenv("RR_MM7_TARGET_STAGE", "0A", 1);
  setenv("RR_MM7_AUTO_ADVANCE", "1", 1);
  rr_mm7_load();
  assert(s_rr_mm7.enabled && s_rr_mm7.target == 0x0A && s_rr_mm7.auto_advance);
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00DF] = 0x04;
  assert(g_rr_host_store_filter(0x0B73, 0x00) == 0x0A);
  assert(s_rr_mm7.warped);
  s_fake_ram[0x00DF] = 0x06;
  s_fake_ram[0x00E0] = 0x02;
  s_fake_ram[0x0B73] = 0x0A;
  s_fake_ram[0x0C2E] = 0x1C;
  for (int i = 0; i < 35; ++i) rr_mm7_step();
  assert(s_rr_mm7.items_granted);
  for (int i = 1; i <= 8; ++i) assert(s_fake_ram[0x0B83 + i * 2] == 0x9Cu);
  s_fake_ram[0x00E0] = 0x06;
  g_rr_host_store_filter(0x0B7C, 0x01);
  assert(s_rr_mm7.completed);
}

static void test_mmx_family(void) {
  /* MMX (stale AOT PC) */
  reset_all();
  unsetenv("RR_MMX_TARGET_STAGE");
  unsetenv("RR_MMX_AUTO_ADVANCE");
  setenv("RR_MMX_TARGET_STAGE", "04", 1);
  rr_mmx_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00D1] = 0x02;
  s_fake_ram[0x00D2] = 0x00;
  s_fake_ram[0x00D3] = 0x01;
  s_fake_ram[0x1F9B] = 0x00;
  assert(g_rr_host_store_filter(0x1F7A, 0x00) == 0x04);
  s_fake_ram[0x00D2] = 0x04;
  s_fake_ram[0x00D3] = 0x04;
  s_fake_ram[0x1F7A] = 0x04;
  rr_mmx_step();
  assert(s_rr_mmx.items_granted && (s_fake_ram[0x1F99] & 0x01u) == 0x01u);
  assert(s_fake_ram[0x1F88] == 0x00u);

  reset_all();
  unsetenv("RR_MMX_TARGET_STAGE");
  unsetenv("RR_MMX_AUTO_ADVANCE");
  setenv("RR_MMX_TARGET_STAGE", "0C", 1);
  setenv("RR_MMX_AUTO_ADVANCE", "1", 1);
  rr_mmx_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00D1] = 0x02;
  s_fake_ram[0x00D2] = 0x00;
  s_fake_ram[0x00D3] = 0x01;
  s_fake_ram[0x1F9B] = 0x00;
  assert(g_rr_host_store_filter(0x1F7A, 0x00) == 0x0C);
  s_fake_ram[0x00D2] = 0x04;
  s_fake_ram[0x00D3] = 0x04;
  s_fake_ram[0x1F7A] = 0x0C;
  for (int i = 0; i < 35; ++i) rr_mmx_step();
  assert((s_fake_ram[0x1F99] & 0x0Fu) == 0x0Fu);
  for (int i = 0; i < 8; ++i) assert(s_fake_ram[0x1F88 + i * 2] == 0x5Cu);
  g_rr_host_store_filter(0x00D3, 0x0A);
  assert(s_rr_mmx.completed);

  /* MMX2 (stale AOT PC) */
  reset_all();
  unsetenv("RR_MMX2_TARGET_STAGE");
  unsetenv("RR_MMX2_AUTO_ADVANCE");
  setenv("RR_MMX2_TARGET_STAGE", "09", 1);
  setenv("RR_MMX2_AUTO_ADVANCE", "1", 1);
  rr_mmx2_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00D0] = 0x02;
  s_fake_ram[0x00D1] = 0x00;
  s_fake_ram[0x00D2] = 0x01;
  s_fake_ram[0x1FD2] = 0x00;
  assert(g_rr_host_store_filter(0x1FAD, 0x00) == 0x09);
  s_fake_ram[0x1FAD] = 0x09;
  s_fake_ram[0x00D1] = 0x02;
  rr_mmx2_step();
  assert(s_rr_mmx2.items_granted && (s_fake_ram[0x1FD0] & 0x0Fu) == 0x0Fu);
  for (int i = 0; i < 8; ++i) assert(s_fake_ram[0x1FBB + i * 2] == 0x5Cu);
  s_fake_ram[0x00D1] = 0x04;
  s_fake_ram[0x00D2] = 0x04;
  for (int i = 0; i < 35; ++i) rr_mmx2_step();
  /* Death ($1F36 == 0) must NOT complete even when $00D2 == 0x0A. */
  s_fake_ram[0x1F36] = 0x00;
  g_rr_host_store_filter(0x00D2, 0x0A);
  assert(!s_rr_mmx2.completed);
  s_fake_ram[0x1F36] = 0x80;
  g_rr_host_store_filter(0x00D2, 0x0A);
  assert(s_rr_mmx2.completed);

  /* MMX3 (stale AOT PC) */
  reset_all();
  unsetenv("RR_MMX3_TARGET_STAGE");
  unsetenv("RR_MMX3_AUTO_ADVANCE");
  setenv("RR_MMX3_TARGET_STAGE", "04", 1);
  rr_mmx3_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00D0] = 0x02;
  s_fake_ram[0x00D1] = 0x00;
  s_fake_ram[0x00D2] = 0x01;
  s_fake_ram[0x1FD3] = 0x00;
  assert(g_rr_host_store_filter(0x1FAE, 0x00) == 0x04);
  assert(s_rr_mmx3.items_granted && (s_fake_ram[0x1FD7] & 0x01u) == 0x01u);
  assert((s_fake_ram[0x1FD8] & 0x0Fu) == 0x0Fu);
  assert(s_fake_ram[0x1FBC] == 0x00u);

  reset_all();
  unsetenv("RR_MMX3_TARGET_STAGE");
  unsetenv("RR_MMX3_AUTO_ADVANCE");
  setenv("RR_MMX3_TARGET_STAGE", "0E", 1);
  setenv("RR_MMX3_AUTO_ADVANCE", "1", 1);
  rr_mmx3_load();
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x00D0] = 0x02;
  s_fake_ram[0x00D1] = 0x00;
  s_fake_ram[0x00D2] = 0x01;
  s_fake_ram[0x1FD3] = 0x00;
  assert(g_rr_host_store_filter(0x1FAE, 0x00) == 0x0E);
  assert((s_fake_ram[0x1FD7] & 0x0Fu) == 0x0Fu);
  assert((s_fake_ram[0x1FD8] & 0x0Fu) == 0x0Fu);
  assert((s_fake_ram[0x1FD3] & 0x40u) == 0x40u);
  for (int i = 0; i < 8; ++i) assert(s_fake_ram[0x1FBC + i * 2] == 0x5Cu);
  s_fake_ram[0x00D1] = 0x04;
  s_fake_ram[0x00D2] = 0x04;
  s_fake_ram[0x1FAE] = 0x0E;
  for (int i = 0; i < 35; ++i) rr_mmx3_step();
  /* Death ($1F36 == 0) must NOT complete even when $00D2 == 0x0A. */
  s_fake_ram[0x1F36] = 0x00;
  g_rr_host_store_filter(0x00D2, 0x0A);
  assert(!s_rr_mmx3.completed);
  s_fake_ram[0x1F36] = 0x80;
  g_rr_host_store_filter(0x00D2, 0x0A);
  assert(s_rr_mmx3.completed);
}

static void test_kdc(void) {
  reset_all();
  unsetenv("RR_KDC_TARGET_STAGE");
  unsetenv("RR_KDC_AUTO_ADVANCE");
  setenv("RR_KDC_TARGET_STAGE", "5C", 1); /* Extra course 3, hole 4 */
  setenv("RR_KDC_AUTO_ADVANCE", "1", 1);
  rr_kdc_load();
  assert(s_rr_kdc.enabled && s_rr_kdc.target == 0x5C && s_rr_kdc.auto_advance);
  CpuState cpu = { s_fake_ram };
  rr_kdc_on_pc(&cpu, 0x80F0FFu);
  assert(s_redirect_pc == 0x80F1DBu && s_fake_ram[0xEAB9] == 1);
  rr_kdc_on_pc(&cpu, 0x80F1DFu);
  assert(s_fake_ram[0x6A5A] == 3 && s_fake_ram[0x6A5E] == 4);
  rr_kdc_on_pc(&cpu, 0x80C168u);
  assert(s_rr_kdc.warped && s_fake_ram[0x6A5C] == 11);
  s_fake_ram[0x00C2] = 1;
  for (int i = 0; i < 35; ++i) rr_kdc_step();
  s_fake_ram[0x00C2] = 0;
  s_fake_ram[0xD956] = 1;
  rr_kdc_on_pc(&cpu, 0x80F4C4u);
  assert(s_rr_kdc.completed);
}

static void test_sgng(void) {
  reset_all();
  unsetenv("RR_SGNG_TARGET_STAGE");
  unsetenv("RR_SGNG_AUTO_ADVANCE");
  setenv("RR_SGNG_TARGET_STAGE", "09", 1);
  setenv("RR_SGNG_AUTO_ADVANCE", "1", 1);
  rr_sgng_load();
  assert(s_rr_sgng.enabled && s_rr_sgng.target == 9);
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_fake_ram[0x0278] = 0x00;
  s_fake_ram[0x1FC6] = 0x00;
  assert(g_rr_host_store_filter(0x0278, 0x01) == 0x01);
  assert(s_rr_sgng.warped && s_fake_ram[0x028D] == 0x09 && s_fake_ram[0x0291] == 1);
  s_fake_ram[0x0278] = 0x04;
  for (int i = 0; i < 35; ++i) rr_sgng_step();
  assert(s_rr_sgng.items_granted && s_fake_ram[0x02AD] == 0x0Eu && s_fake_ram[0x14D3] == 0x0Eu);
  /* Death ($0278=0x02 or 0x05) or game-over ($0278=0x0B with $1FD4==0) must NOT complete. */
  s_fake_ram[0x1FD4] = 0x03;
  g_rr_host_store_filter(0x0278, 0x02);
  g_rr_host_store_filter(0x0278, 0x05);
  assert(!s_rr_sgng.completed);
  s_fake_ram[0x1FD4] = 0x00;
  g_rr_host_store_filter(0x0278, 0x0B);
  assert(!s_rr_sgng.completed);
  /* Clear ($0278=0x07 or 0x0B with $1FD4 > 0) completes. */
  s_fake_ram[0x1FD4] = 0x03;
  g_rr_host_store_filter(0x0278, 0x0B);
  assert(s_rr_sgng.completed);
}

static void test_sciv(void) {
  reset_all();
  unsetenv("RR_SCIV_TARGET_STAGE");
  unsetenv("RR_SCIV_AUTO_ADVANCE");
  setenv("RR_SCIV_TARGET_STAGE", "42", 1);
  setenv("RR_SCIV_AUTO_ADVANCE", "1", 1);
  rr_sciv_load();
  assert(s_rr_sciv.enabled && s_rr_sciv.target == 0x42);
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_rr_sciv.field = 40;
  s_fake_ram[0x007E] = 0x00;
  s_fake_ram[0x007F] = 0x20;
  s_fake_ram[0x13C2] = 0x00;
  s_fake_ram[0x13C4] = 0x00;
  s_fake_ram[0x1E02] = 0x00;
  assert(g_rr_host_store_filter(0x0086, 0x00) == 0x42);
  assert(s_rr_sciv.warped);
  s_fake_ram[0x0070] = 0x06;
  for (int i = 0; i < 35; ++i) rr_sciv_step();
  g_rr_host_store_filter(0x0070, 0x0B);
  assert(s_rr_sciv.completed);
}

static void test_jb(void) {
  reset_all();
  unsetenv("RR_JB_TARGET_STAGE");
  unsetenv("RR_JB_AUTO_ADVANCE");
  setenv("RR_JB_TARGET_STAGE", "0A", 1);
  setenv("RR_JB_AUTO_ADVANCE", "1", 1);
  rr_jb_load();
  assert(s_rr_jb.enabled && s_rr_jb.target == 0x0A);
  s_rr_jb.field = 91;
  assert(rr_jb_boot_press() == RR_SB_PAD_A);
  /* Cold-boot reset writes (field < 30 / $010F == 0x03) must NOT warp under stale AOT PC. */
  g_interp816_cur_pc = 0xDEADBEEFu;
  s_rr_jb.field = 5;
  s_fake_ram[0x010F] = 0x03;
  assert(g_rr_host_store_filter(0x014F, 0x00) == 0x00);
  assert(!s_rr_jb.warped);
  /* New Game $014F clear at field >= 30 with $010F != 0x03 warps to target stage. */
  s_rr_jb.field = 40;
  s_fake_ram[0x010F] = 0x00;
  assert(g_rr_host_store_filter(0x014F, 0x00) == 0x0A);
  assert(s_rr_jb.warped && s_fake_ram[0x014F] == 0x0A && s_fake_ram[0x0150] == 0x00);
  for (int i = 0; i < 35; ++i) rr_jb_step();
  g_rr_host_store_filter(0x015E, 0x00);
  assert(s_rr_jb.completed);
  /* Verify $00:80B0 pre-opcode hook fallback also warps when store filter didn't run. */
  reset_all();
  unsetenv("RR_JB_TARGET_STAGE");
  unsetenv("RR_JB_AUTO_ADVANCE");
  setenv("RR_JB_TARGET_STAGE", "05", 1);
  rr_jb_load();
  assert(s_pre_hook_count == 1 && s_pre_hooks[0].pc == 0x0080B0u);
  CpuState cpu = { s_fake_ram };
  s_pre_hooks[0].hook(&cpu, 0x0080B0u);
  assert(s_rr_jb.warped && s_fake_ram[0x014F] == 0x05 && s_fake_ram[0x0150] == 0x00);
}

static void test_kss(void) {
  int sub = 0, lvl = 0, room = 0;
  rr_kss_decode(0x06, &sub, &lvl, &room);
  assert(sub == 0 && lvl == 3 && room == 2);
  rr_kss_decode(0x18, &sub, &lvl, &room);
  assert(sub == 1 && lvl == 4 && room == 0);
  rr_kss_decode(0x34, &sub, &lvl, &room);
  assert(sub == 3 && lvl == 0 && room == 51);
  rr_kss_decode(0x4C, &sub, &lvl, &room);
  assert(sub == 4 && lvl == 6 && room == 0);

  reset_all();
  unsetenv("RR_KSS_TARGET_STAGE");
  unsetenv("RR_KSS_AUTO_ADVANCE");
  setenv("RR_KSS_TARGET_STAGE", "5E", 1); /* MWW Galactic Nova (sub 5, lvl 8, room 1) */
  setenv("RR_KSS_AUTO_ADVANCE", "1", 1);
  s_fake_cart.sa1 = &s_fake_sa1;
  rr_kss_load();
  assert(s_rr_kss.enabled && s_apu_master_clock_on && s_apu_master_clock_lead == 10000u);
  assert(s_fake_sa1.observer == rr_kss_sa1_observer);
  Sa1Observation obs = { 0x00C653u };
  rr_kss_sa1_observer(NULL, &obs);
  assert(!s_rr_kss.warped && s_fake_sa1.bwram[0x1B25] == 1);
  obs.pc = 0x018000u;
  rr_kss_sa1_observer(NULL, &obs);
  assert(s_rr_kss.warped && s_fake_sa1.iram[0x2EA] == 5 && s_fake_sa1.iram[0x2EE] == 8 &&
         s_fake_sa1.iram[0x2F2] == 1 && s_fake_sa1.bwram[0x1A6D] == 8);
  s_fake_sa1.bwram[0x1390] = 3;
  for (int i = 0; i < 35; ++i) rr_kss_step();
  assert(s_rr_kss.observer_installed == 2);
  obs.pc = 0x00C3A8u;
  rr_kss_sa1_observer(NULL, &obs);
  assert(s_rr_kss.completed);
}

static void test_tlk(void) {
  reset_all();
  unsetenv("RR_TLK_TARGET_STAGE");
  unsetenv("RR_TLK_AUTO_ADVANCE");
  setenv("RR_TLK_TARGET_STAGE", "09", 1);
  setenv("RR_TLK_AUTO_ADVANCE", "1", 1);
  rr_tlk_load();
  assert(s_rr_tlk.enabled && s_rr_tlk.target == 9 && s_rr_tlk.auto_advance);
  assert(g_rr_host_store_filter(0x1FF9E, 0x0E) == 0x09);
  assert(s_rr_tlk.warped);
  s_fake_ram[0x1FF9E] = 0x09;
  for (int i = 0; i < 35; ++i) rr_tlk_step();
  /* Death ($7E:A692 = 0xFFFF) must NOT complete. */
  s_fake_ram[0xA692] = 0xFF;
  g_rr_host_store_filter(0xA693, 0xFF);
  assert(!s_rr_tlk.completed);
  /* Clear ($7E:A692 = 0x0001) completes. */
  s_fake_ram[0xA692] = 0x01;
  g_rr_host_store_filter(0xA693, 0x00);
  assert(s_rr_tlk.completed);
}

static void test_smas(void) {
  /* SMB1 3-2 (idx 9) */
  reset_all();
  unsetenv("RR_SMAS_TARGET_STAGE");
  unsetenv("RR_SMAS_AUTO_ADVANCE");
  setenv("RR_SMAS_TARGET_STAGE", "09", 1);
  setenv("RR_SMAS_AUTO_ADVANCE", "1", 1);
  rr_smas_load();
  s_fake_ppu.inidisp = 0x0F;
  s_fake_ppu.screenEnabled[0] = 0x01;
  s_fake_ppu.bgXsc[0] = 0x73;
  s_fake_ram[0x0218] = 0x00;
  assert(rr_smas_boot_press() == RR_SB_PAD_START);
  s_fake_ram[0x1FF00] = 0x02;
  s_fake_ram[0x0770] = 0x01;
  s_fake_ram[0x0772] = 0x03;
  rr_smas_step();
  assert(s_rr_smas.warped && s_fake_ram[0x075F] == 2 && s_fake_ram[0x075C] == 1);
  s_fake_ram[0x0772] = 0x03;
  for (int i = 0; i < 35; ++i) rr_smas_step();
  s_fake_ram[0x075C] = 2;
  rr_smas_step();
  assert(s_rr_smas.completed);

  /* SMB2 5-2 (idx 84 + 12 + 1 = 97 = 0x61) */
  reset_all();
  setenv("RR_SMAS_TARGET_STAGE", "61", 1);
  rr_smas_load();
  s_fake_ram[0x1FF00] = 0x06;
  s_fake_ram[0x0100] = 0x40; s_fake_ram[0x0775] = 2; s_fake_ram[0x0217] = 0;
  rr_smas_step();
  assert(s_fake_ram[0x0533] == 13 && s_fake_ram[0x0635] == 4);
  s_fake_ram[0x0217] = 1;
  rr_smas_step();
  s_fake_ram[0x0100] = 0xC0; s_fake_ram[0x0217] = 0x80; s_fake_ram[0x0775] = 1;
  rr_smas_step();
  assert(s_rr_smas.warped);
  for (int i = 0; i < 35; ++i) rr_smas_step();
  s_fake_ram[0x062D] = 1;
  rr_smas_step();
  assert(s_rr_smas.completed);

  /* SMB3 W8 Fortress (idx 172 = 0xAC) */
  reset_all();
  setenv("RR_SMAS_TARGET_STAGE", "AC", 1);
  rr_smas_load();
  s_fake_ram[0x1FF00] = 0x08;
  s_fake_ram[0x070A] = 0; s_fake_ram[0x0100] = 0xC0; s_fake_ram[0x0729] = 0x0D;
  s_fake_ram[0x2000 + 2 * 0x1B0 + 22 * 16 + 8] = 0x67;
  rr_smas_step();
  assert(s_fake_ram[0x0043] == 0x70 && s_fake_ram[0x0045] == 2 && s_fake_ram[0x0047] == 0x80);
  s_fake_ram[0x070A] = 0x02;
  rr_smas_step();
  assert(s_rr_smas.warped);
  for (int i = 0; i < 35; ++i) rr_smas_step();
  s_fake_ram[0x070A] = 0x00;
  s_fake_ram[0x2000 + 2 * 0x1B0 + 22 * 16 + 8] = 0x81;
  rr_smas_step();
  assert(s_rr_smas.completed);
}

int main(void) {
  test_arkanoid();
  test_bust_a_move();
  test_contra3();
  test_dkc2();
  test_dkc3();
  test_mm7();
  test_mmx_family();
  test_kdc();
  test_sgng();
  test_sciv();
  test_jb();
  test_tlk();
  test_kss();
  test_smas();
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
        assert "[rr_dkc2] level_complete" in out
        assert "[rr_dkc3] level_complete" in out
        assert "[rr_mm7] level_complete" in out
        assert "[rr_mmx] level_complete" in out
        assert "[rr_mmx2] level_complete" in out
        assert "[rr_mmx3] level_complete" in out
        assert "[rr_kdc] level_complete" in out
        assert "[rr_sgng] level_complete" in out
        assert "[rr_sciv] level_complete" in out
        assert "[rr_jb] level_complete" in out
        assert "[rr_tlk] level_complete" in out
        assert "[rr_kss] level_complete" in out
        assert "[rr_smas] level_complete" in out
        print(out.strip())
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
