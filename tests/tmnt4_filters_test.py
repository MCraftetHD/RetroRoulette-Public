#!/usr/bin/env python3
"""Compile the actual generated TMNT filter bodies and test boot boundaries."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
source = (root / 'scripts/build_snes.py').read_text()
start = source.index('static uint8 rr_tmnt4_load_filter(int off, uint8 value) {')
end = source.index('\n/* Navigate up to turtle selection', start)
filters = source[start:end]
header = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
typedef uint8_t uint8;
#define RR_TMNT4_SCENE 0x82
#define RR_TMNT4_AREA 0x70
#define RR_TMNT4_TRACE_MAX 150
#define RR_TMNT4_SCENE_LAST 9
static struct {
  unsigned load_hits, trace_n, hook_writes;
  bool enabled, tracing, hook_reported, scene_seen, scene_active;
  bool gameplay_seen, auto_advance, completion_reported;
  int target;
  unsigned long long field;
} s_rr_tmnt4;
uint32_t g_interp816_cur_pc;
static const char *g_last_recomp_func;
static int rr_tmnt4_traced(int off) { (void)off; return 0; }
'''
main = r'''
int main(void) {
  s_rr_tmnt4.enabled = true;
  for (int target = 0; target < 10; ++target) {
    s_rr_tmnt4.target = target;
    unsigned fields[] = {0, 1, 160, 199, 200, 201, 1000};
    for (unsigned f = 0; f < sizeof fields / sizeof *fields; ++f) {
      s_rr_tmnt4.field = fields[f];
      for (int value = 0; value < 256; ++value) {
        int expected = value;
        assert(rr_tmnt4_load_filter(0x70, value) == expected);
        assert(rr_tmnt4_store_filter(0x70, value) == value);
        assert(rr_tmnt4_store_filter(0x1786, value) == value);
        assert(rr_tmnt4_store_filter(0x1788, value) == value);
        assert(rr_tmnt4_load_filter(0x1786, value) == value);
        assert(rr_tmnt4_load_filter(0x82, value) == value);
        assert(rr_tmnt4_load_filter(0x71, value) == value);
      }
    }
  }
  s_rr_tmnt4.enabled = false;
  s_rr_tmnt4.field = 1;
  assert(rr_tmnt4_load_filter(0x70, 7) == 7);
  assert(rr_tmnt4_store_filter(0x70, 7) == 7);
  assert(rr_tmnt4_load_filter(0x1786, 7) == 7);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = pathlib.Path(tmp) / 'filters.c'
    exe = pathlib.Path(tmp) / 'filters'
    c.write_text(header + filters + main)
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, capture_output=True)
print('TMNT filter regression tests passed')

# Compile the entire injected module, not just isolated filter bodies. This
# catches declaration order errors and missing frame-function boundaries.
module_start = source.index("    module = r\'''/* ── Retro Roulette: Teenage Mutant Ninja Turtles IV:")
module_start = source.index("r\'''", module_start) + 4
module_end = source.index("\n\'''", module_start)
module = source[module_start:module_end]
stubs = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t uint8;
typedef uint32_t uint32;
typedef struct { uint8_t *ram; } FakeSnes;
static FakeSnes *g_snes;
static struct {
  unsigned A, X, Y, S, D, DB, PB, P, m_flag, x_flag;
} g_cpu;
'''
with tempfile.TemporaryDirectory() as tmp:
    c = pathlib.Path(tmp) / 'module.c'
    c.write_text(stubs + module)
    subprocess.run(['cc', '-std=c99', '-Werror=implicit-function-declaration',
                    '-Werror=implicit-int', '-fsyntax-only', str(c)], check=True)
print('Whole TMNT module compile check passed')

# Drive startup using the real module, with the same pad hook wrapper the
# framework installs. No ROM, RAM seeding, or wall-clock deadline is involved.
startup_main = r'''
uint8 (*g_rr_host_store_filter)(int, uint8);
uint8 (*g_rr_host_load_filter)(int, uint8);
const char *g_last_recomp_func;
uint32_t g_interp816_cur_pc;
int main(void) {
  for (int target = -1; target < 10; ++target) {
    unsigned pulses = 0;
    s_rr_tmnt4.target = target;
    s_rr_tmnt4.enabled = target >= 0;
    s_rr_tmnt4.load_hits = 0;
    s_rr_tmnt4.scene_seen = s_rr_tmnt4.scene_active = false;
    for (unsigned field = 0; field < 4000; ++field) {
      s_rr_tmnt4.field = field;
      uint32 pad = rr_tmnt4_boot_press();
      int active = target >= 0 && field >= 180 && field < 3600;
      uint32 expected = active && (field - 180) % 60 < 8 ? 8 : 0;
      assert(pad == expected);
      // Repeated UI polls with no guest-time advance cannot consume a tap.
      assert(rr_tmnt4_boot_press() == expected);
      assert(rr_tmnt4_boot_press() == expected);
      if (pad && field % 60 == 0) pulses++;
    }
    assert(pulses == (target >= 0 ? 57u : 0u));
    if (target <= 0) continue;
    s_rr_tmnt4.field = 180;
    assert(rr_tmnt4_boot_press() == 8);
    g_interp816_cur_pc = 0x04C501;
    assert(rr_tmnt4_load_filter(0x82, 0x0B) == 0x0B); // demo is not a draw
    assert(rr_tmnt4_boot_press() == 8);
    assert(rr_tmnt4_load_filter(0x82, 0) == target);
    assert(rr_tmnt4_boot_press() == 8);
    g_interp816_cur_pc = 0x029358;
    assert(rr_tmnt4_load_filter(0x82, 0) == target);
    assert(rr_tmnt4_store_filter(0x82, 0) == 0); // clear is never changed
    assert(rr_tmnt4_load_filter(0x82, 0) == target);
    assert(rr_tmnt4_load_filter(0x83, 0) == 0); // word high byte unchanged
    assert(rr_tmnt4_store_filter(0x82, target + 1) == target + 1);
    assert(rr_tmnt4_load_filter(0x82, 0) == 0); // released, no second override
    g_interp816_cur_pc = 0x84C501;
    assert(rr_tmnt4_load_filter(0x82, 0) == 0); // no second handoff
    s_rr_tmnt4.field = 240;
    assert(rr_tmnt4_boot_press() == 8);
    assert(rr_tmnt4_store_filter(0x70, 0) == 0);
    assert(rr_tmnt4_load_filter(0x70, 0) == 0);
  }
  s_rr_tmnt4.enabled = true;
  s_rr_tmnt4.target = 3;
  s_rr_tmnt4.load_hits = 0;
  s_rr_tmnt4.scene_seen = s_rr_tmnt4.scene_active = false;
  for (unsigned phase = 0; phase < 2; ++phase) {
    s_rr_tmnt4.field = phase ? 1000 : 180;
    for (unsigned site = 0; site < 300; ++site) {
      g_interp816_cur_pc = 0x800000 + site;
      for (unsigned repeat = 0; repeat < 3; ++repeat) {
        assert(rr_tmnt4_load_filter(0x1E82, 7) == 7);
        assert(rr_tmnt4_load_filter(0x11E82, 8) == 8);
      }
    }
  }
  assert(s_rr_tmnt4.load_hits == 0);
  s_rr_tmnt4.field = 180;
  assert(rr_tmnt4_boot_press() == 8);
  g_interp816_cur_pc = 0x84C501;
  assert(rr_tmnt4_load_filter(0x82, 0) == 3);
  assert(rr_tmnt4_load_filter(0x82, 4) == 4);
  assert(rr_tmnt4_load_filter(0x82, 0) == 0);
  assert(rr_tmnt4_boot_press() == 8);
  uint8_t ram[0x20000] = {0};
  FakeSnes snes = {ram};
  g_snes = &snes;
  for (int idx = 0; idx <= 3; idx += 3) {
    s_rr_tmnt4.target = idx;
    s_rr_tmnt4.enabled = true;
    s_rr_tmnt4.scene_seen = false;
    s_rr_tmnt4.scene_active = false;
    s_rr_tmnt4.gameplay_seen = false;
    s_rr_tmnt4.manual_menu = false;
    s_rr_tmnt4.startup_done = false;
    s_rr_tmnt4.press_origin = 0;
    s_rr_tmnt4.load_hits = 0;
    s_rr_tmnt4.field = 180;
    for (unsigned area = 0; area <= 1; ++area) {
      ram[0x70] = area;
      assert(rr_tmnt4_boot_press() == 8); // automate logos, title AND mode selection
    }
    ram[0x70] = 2; // character selection (entered even mid-pulse)
    for (unsigned field = 480; field < 10000; ++field) {
      s_rr_tmnt4.field = field;
      assert(rr_tmnt4_boot_press() == 0); // no launcher selection timeout
    }
    assert(s_rr_tmnt4.manual_menu);
    ram[0x70] = 1; // backing out to earlier menu is not confirming
    assert(rr_tmnt4_boot_press() == 0);
    ram[0x70] = 0;
    assert(rr_tmnt4_boot_press() == 0);
    ram[0x70] = 2;
    assert(rr_tmnt4_boot_press() == 0);
    ram[0x70] = 3; // forward post-confirm opening cutscene transition after a long wait
    assert(rr_tmnt4_boot_press() == 0);
    assert(!s_rr_tmnt4.manual_menu);
    s_rr_tmnt4.field = 10011; // 12-field release gap -> fresh clock at 10011
    assert(rr_tmnt4_boot_press() == 8);
    s_rr_tmnt4.field = 10019;
    assert(rr_tmnt4_boot_press() == 0);
    ram[0x70] = 25; // post-cutscene scene setup ($04:C501)
    g_interp816_cur_pc = 0x04C501;
    assert(rr_tmnt4_load_filter(0x82, 0) == idx);
    assert(s_rr_tmnt4.scene_seen);
    assert(ram[0x82] == 0);
    ram[0x70] = 4; // scene card
    s_rr_tmnt4.field = 10071;
    assert(rr_tmnt4_boot_press() == 8);
    ram[0x70] = 2; // post-scene area 2/3 does not re-enter turtle pause
    assert(rr_tmnt4_boot_press() == 8);
    ram[0x70] = 3;
    assert(rr_tmnt4_boot_press() == 8);
    ram[0x70] = 4;
    if (idx == 0) {
      g_interp816_cur_pc = 0x0480F3; // verified gameplay selector read
      assert(rr_tmnt4_load_filter(0x82, 0) == 0);
      assert(s_rr_tmnt4.gameplay_seen);
      assert(rr_tmnt4_boot_press() == 0);
      assert(s_rr_tmnt4.startup_done);
      assert(rr_tmnt4_store_filter(0x82, 0x0B) == 0x0B); // even if gameplay_seen clears
      assert(!s_rr_tmnt4.gameplay_seen);
    } else {
      ram[0x70] = 12; // post-scene area 12 gameplay stop
      assert(rr_tmnt4_boot_press() == 0);
      assert(s_rr_tmnt4.startup_done);
    }
    ram[0x70] = 2;
    s_rr_tmnt4.field += 60;
    assert(rr_tmnt4_boot_press() == 0); // no reactivation after gameplay
  }

}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = pathlib.Path(tmp) / 'startup.c'
    exe = pathlib.Path(tmp) / 'startup'
    c.write_text('#include <assert.h>\n' + stubs + module + startup_main)
    subprocess.run(['cc', '-std=c99', '-Werror=implicit-function-declaration',
                    '-Werror=implicit-int', str(c), '-o', str(exe)], check=True)
    import os
    env = os.environ.copy()
    env.pop('RR_TMNT4_TARGET_STAGE', None)
    result = subprocess.run([str(exe)], check=True, capture_output=True, env=env)
    import re
    traces = re.findall(r'\[tmnt4-scene-read\][^\n]*', result.stderr.decode())
    assert len(traces) == 256, len(traces)
    assert sum('phase=0 ' in line for line in traces) == 128
    assert sum('phase=1 ' in line for line in traces) == 128
print('TMNT controller-startup and bounded read-trace regression tests passed')

completion_main = r'''
int main(void) {
  for (int target = 0; target < 10; ++target) {
    s_rr_tmnt4.enabled = true;
    s_rr_tmnt4.auto_advance = true;
    s_rr_tmnt4.target = target;
    s_rr_tmnt4.scene_seen = s_rr_tmnt4.scene_active = false;
    s_rr_tmnt4.gameplay_seen = s_rr_tmnt4.completion_reported = false;
    // No completion from menu/demo writes or initialization.
    rr_tmnt4_store_filter(0x82, target + 1);
    assert(!s_rr_tmnt4.completion_reported);
    g_interp816_cur_pc = 0x04C501;
    assert(rr_tmnt4_load_filter(0x82, 0) == target);
    assert(s_rr_tmnt4.scene_seen);
    rr_tmnt4_store_filter(0x82, target + 1);
    assert(!s_rr_tmnt4.completion_reported);
    g_interp816_cur_pc = 0x0480F3;
    rr_tmnt4_load_filter(0x82, 0);
    assert(s_rr_tmnt4.gameplay_seen);
    rr_tmnt4_store_filter(0x82, 0); // death/reset/initial-zero preservation
    rr_tmnt4_store_filter(0x82, 0x0B); // demo
    rr_tmnt4_store_filter(0x83, target + 1); // high byte
    assert(!s_rr_tmnt4.completion_reported);
    assert(!s_rr_tmnt4.gameplay_seen); // unrelated scene jump disarms clear
    g_interp816_cur_pc = 0x0480F3;
    rr_tmnt4_load_filter(0x82, 0); // observed gameplay is needed to re-arm
    s_rr_tmnt4.auto_advance = false;
    rr_tmnt4_store_filter(0x82, target + 1);
    assert(!s_rr_tmnt4.completion_reported);
    s_rr_tmnt4.auto_advance = true;
    assert(rr_tmnt4_store_filter(0x82, target + 1) == target + 1);
    assert(s_rr_tmnt4.completion_reported);
    rr_tmnt4_store_filter(0x82, target + 1); // duplicate: one marker only
  }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = pathlib.Path(tmp) / 'completion.c'
    exe = pathlib.Path(tmp) / 'completion'
    c.write_text(header + filters + completion_main)
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    result = subprocess.run([str(exe)], check=True, capture_output=True)
    assert result.stdout.decode().splitlines() == ['[rr_tmnt4] level_complete'] * 10
print('TMNT experimental completion regression tests passed')
