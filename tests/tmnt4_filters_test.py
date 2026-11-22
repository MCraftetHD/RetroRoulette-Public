#!/usr/bin/env python3
"""Compile the actual generated TMNT filter bodies and test boot boundaries."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
source = (root / 'scripts/build_snes.py').read_text()
start = source.index('static uint8 rr_tmnt4_load_filter(int off, uint8 value) {')
end = source.index('\nstatic void rr_tmnt4_step(void) {', start)
filters = source[start:end]
header = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
typedef uint8_t uint8;
#define RR_TMNT4_SCENE 0x1786
#define RR_TMNT4_AREA 0x70
#define RR_TMNT4_TRACE_MAX 150
static struct {
  unsigned load_hits, trace_n, hook_writes;
  bool enabled, tracing, hook_reported;
  int target;
  unsigned long long field;
} s_rr_tmnt4;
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
        int expected = target > 0 && fields[f] < 200 ? target + 1 : value;
        assert(rr_tmnt4_load_filter(0x70, value) == expected);
        assert(rr_tmnt4_store_filter(0x70, value) == expected);
        assert(rr_tmnt4_store_filter(0x1786, value) == value);
        assert(rr_tmnt4_store_filter(0x1788, value) == value);
        assert(rr_tmnt4_load_filter(0x1786, value) == target);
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
static struct { uint8_t *ram; } *g_snes;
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
