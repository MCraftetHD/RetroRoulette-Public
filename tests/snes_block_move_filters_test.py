#!/usr/bin/env python3
"""Apply real framework patches and check filtered and raw block-copy paths."""
import importlib.util
import pathlib
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('build_snes', ROOT / 'scripts/build_snes.py')
build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build)

with tempfile.TemporaryDirectory() as tmp:
    framework = pathlib.Path(tmp)
    files = ['runner/src/cpu_state.c', 'runner/src/cpu_state.h',
             'runner/src/snes/interp816.c', 'recompiler/v2/codegen.py']
    for name in files:
        dest = framework / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / 'third_party/snesrecomp' / name, dest)
    build.patch_framework_tmnt4_store_filter(framework)
    build.patch_framework_tmnt4_load_filter(framework)
    build.patch_framework_block_move_filters(framework)
    cpu = (framework / files[0]).read_text()
    assert cpu.count('if (!g_rr_host_block_move_depth && g_rr_host_load_filter)') == 3
    assert cpu.count('if (!g_rr_host_block_move_depth && g_rr_host_store_filter)') == 2
    interp = (framework / files[2]).read_text()
    transfer = 'interp816_write(cpu, (dest << 16) | cpu->y, interp816_read(cpu, (src << 16) | cpu->x));'
    wrapped = 'g_rr_host_block_move_depth++;\n      ' + transfer + '\n      g_rr_host_block_move_depth--;'
    assert interp.count(wrapped) == 2
    codegen = (framework / files[3]).read_text()
    assert ('"    g_rr_host_block_move_depth++;",\n'
            '        "    uint8 _b = cpu_read8(cpu, _src_b, cpu->X);",\n'
            '        "    cpu_write8(cpu, _dst_b, cpu->Y, _b);",\n'
            '        "    g_rr_host_block_move_depth--;",') in codegen
    # Execute the patched interpreter transfer, simulating an overlapping boot
    # clear across both filtered addresses. Scalar reads still see the draw.
    harness = r'''
#include <assert.h>
#include <stdint.h>
static unsigned g_rr_host_block_move_depth;
static uint8_t ram[0x20000];
typedef struct { unsigned x, y; } Cpu;
static uint8_t interp816_read(Cpu *cpu, unsigned addr) {
    (void)cpu;
    unsigned off = addr & 0x1ffff;
    if (!g_rr_host_block_move_depth && off == 0x70) return 4;
    if (!g_rr_host_block_move_depth && off == 0x1786) return 3;
    return ram[off];
}
static void interp816_write(Cpu *cpu, unsigned addr, uint8_t value) {
    (void)cpu;
    ram[addr & 0x1ffff] = value;
}
int main(void) {
    Cpu state = {0}, *cpu = &state;
    unsigned src = 0x7e, dest = 0x7e;
    for (unsigned off = 0; off < 0x1fff; ++off) {
        cpu->x = off;
        cpu->y = off + 1;
        TRANSFER
        assert(g_rr_host_block_move_depth == 0);
    }
    for (unsigned off = 0; off < 0x2000; ++off) assert(ram[off] == 0);
    assert(interp816_read(cpu, 0x7e0070) == 4);
    assert(interp816_read(cpu, 0x7e1786) == 3);
}
'''.replace('TRANSFER', wrapped)
    c = framework / 'test.c'
    exe = framework / 'test'
    c.write_text(harness)
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('SNES block-move filter regression tests passed')
