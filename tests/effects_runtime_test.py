#!/usr/bin/env python3
"""Behavioural tests for the injected rr-fx runtime.

`tests/core_test.cpp` verifies that the patcher puts the right text into
`cyc_sdl.c`. It cannot verify what that text *does* -- the runtime is C, and the
hooks are one-liners whose meaning lives in the functions they call.

So this test goes one level deeper: it lifts the runtime out of
`src/runner_effects_patch.cpp`, compiles it as C against a stub host, and drives
it. The parts that matter and would otherwise be untested are the ones with real
consequences:

  * the chaos transform must be a pure, self-inverse relabelling, so releasing
    the effect restores the player exactly and nothing has to be unwound;
  * a stale `seq=` must not disturb a running effect, and must not half-apply;
  * a `ttl_ms` deadline must clear the screen on the runner's own clock, so a
    launcher that dies mid-effect cannot leave the picture broken;
  * hostile values in the control file must be clamped, not trusted.

Skipped when no C compiler is available, which keeps Windows builds that carry
only the Qt toolchain green.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATCHER = os.path.join(ROOT, "src", "runner_effects_patch.cpp")

STUB = r"""
#include <stdint.h>
#include <stdio.h>
typedef uint64_t Uint64;
static Uint64 g_ticks = 1000;
static inline Uint64 SDL_GetPerformanceCounter(void) { return g_ticks; }
static inline Uint64 SDL_GetPerformanceFrequency(void) { return 1000; }
long frames_done(void);
"""

HARNESS = r"""
#include <assert.h>
#include <string.h>

static const char *CF = "fx.cfg";

static void wr(const char *text)
{
    FILE *f = fopen(CF, "wb");
    fputs(text, f);
    fclose(f);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setenv("RR_EFFECTS_CONTROL_FILE", CF, 1);
    rr_fx_clear();

    /* -- invert: Up<->Down, Left<->Right, and A/B/Select/Start untouched -- */
    s_rr_fx.invert = 1;
    for (int v = 0; v < 256; ++v) {
        const uint8_t o = rr_fx_chaos((uint8_t)v);
        assert((o & 0xF0) == (v & 0xF0));
        assert(((o & 0x08) != 0) == ((v & 0x04) != 0));  /* new Up from old Down */
        assert(((o & 0x04) != 0) == ((v & 0x08) != 0));
        assert(((o & 0x02) != 0) == ((v & 0x01) != 0));  /* new Left from old Right */
        assert(((o & 0x01) != 0) == ((v & 0x02) != 0));
    }

    /* -- swap: A<->B, Select<->Start, directions untouched -- */
    s_rr_fx.invert = 0;
    s_rr_fx.swap = 1;
    for (int v = 0; v < 256; ++v) {
        const uint8_t o = rr_fx_chaos((uint8_t)v);
        assert((o & 0x0F) == (v & 0x0F));
        assert(((o & 0x80) != 0) == ((v & 0x40) != 0));  /* new A from old B */
        assert(((o & 0x40) != 0) == ((v & 0x80) != 0));
        assert(((o & 0x20) != 0) == ((v & 0x10) != 0));  /* new Select from old Start */
        assert(((o & 0x10) != 0) == ((v & 0x20) != 0));
    }

    /* -- both together are still self-inverse: applying twice is identity -- */
    s_rr_fx.invert = 1;
    for (int v = 0; v < 256; ++v)
        assert(rr_fx_chaos(rr_fx_chaos((uint8_t)v)) == (uint8_t)v);

    /* -- released: the transform is the identity, nothing latched -- */
    s_rr_fx.invert = 0;
    s_rr_fx.swap = 0;
    for (int v = 0; v < 256; ++v)
        assert(rr_fx_chaos((uint8_t)v) == (uint8_t)v);

    /* -- pixelate: blocks are uniform, and pixelate=1 means off -- */
    {
        const int W = 32, H = 32;
        static uint32_t src[32 * 32], dst[32 * 32];
        for (int i = 0; i < W * H; ++i)
            src[i] = (uint32_t)(i * 2654435761u) | 0xFF000000u;

        s_rr_fx.zoom = 100;
        s_rr_fx.shake = 0;
        s_rr_fx.ink = 0;
        s_rr_fx.pixelate = 8;
        assert(rr_fx_active());
        rr_fx_pixels(src, dst, W, H, 0);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                assert(dst[y * W + x] == dst[0]);
        assert(dst[8 * W + 8] != dst[0]);

        s_rr_fx.pixelate = 1;
        assert(!rr_fx_active());
        memset(dst, 0xAB, sizeof(dst));
        rr_fx_pixels(src, dst, W, H, 0);
        for (int i = 0; i < W * H; ++i)
            assert(dst[i] == 0xABABABABu);

        /* -- zoom 200%: the crop is the middle half, centre maps to itself -- */
        s_rr_fx.pixelate = 0;
        s_rr_fx.zoom = 200;
        rr_fx_pixels(src, dst, W, H, 0);
        assert(dst[(H / 2) * W + (W / 2)] == src[(H / 2) * W + (W / 2)]);
        assert(dst[0] == src[8 * W + 8]);
        assert(dst[0] != src[0]);

        /* -- ink paints pixels -- */
        s_rr_fx.zoom = 100;
        s_rr_fx.ink = 1;
        rr_fx_pixels(src, dst, W, H, 0);
        {
            int painted = 0;
            for (int i = 0; i < W * H; ++i)
                if (dst[i] != src[i]) ++painted;
            assert(painted > 0);
        }
        s_rr_fx.ink = 0;
    }

    /* -- lag: output trails input by exactly N frames, then catches up -- */
    {
        const int N = 3;
        rr_fx_lag_reset();
        s_rr_fx.lag = N;
        s_rr_fx.invert = 0;
        s_rr_fx.swap = 0;
        assert(rr_fx_chaos_active());
        /* A different pad value each frame, so a mis-indexed ring is obvious. */
        uint8_t seen[8];
        for (int f = 0; f < 8; ++f) {
            const uint8_t in = (uint8_t)(0x80 >> (f % 8));
            seen[f] = rr_fx_lag(in, 0);
            ++s_rr_fx_lag_seen;
        }
        /* The first N frames of output are silence... */
        for (int f = 0; f < N; ++f) assert(seen[f] == 0);
        /* ...and frame f then replays frame f-N exactly. */
        for (int f = N; f < 8; ++f) assert(seen[f] == (uint8_t)(0x80 >> ((f - N) % 8)));

        /* Pads are independent: player 1's history is its own. */
        rr_fx_lag_reset();
        for (int f = 0; f < 4; ++f) { rr_fx_lag(0xFF, 0); rr_fx_lag(0x00, 1); ++s_rr_fx_lag_seen; }
        assert(rr_fx_lag(0xFF, 0) == 0xFF);
        assert(rr_fx_lag(0x00, 1) == 0x00);

        /* Releasing the effect resets rather than draining: the very next pad
         * goes straight through, with no queued press behind it. */
        s_rr_fx.lag = 0;
        assert(!rr_fx_chaos_active());
        assert(rr_fx_lag(0x42, 0) == 0x42);
    }

    /* -- slow motion maps 100% to exactly 1.0 -- */
    s_rr_fx.slowmo = 100;
    assert(rr_fx_pace_factor() == 1.0);
    s_rr_fx.slowmo = 250;
    assert(rr_fx_pace_factor() == 2.5);

    /* -- control file: applied, with the deadline on the runner's clock -- */
    rr_fx_clear();
    s_rr_fx_seq = -1;
    g_ticks = 1000;
    wr("seq=10\npixelate=6\nzoom=150\nttl_ms=500\n");
    rr_fx_poll(8);
    assert(s_rr_fx.pixelate == 6);
    assert(s_rr_fx.zoom == 150);
    assert(s_rr_fx.until_ms == 1500);

    /* -- the same seq again is ignored, and does not half-apply -- */
    wr("seq=10\npixelate=24\n");
    rr_fx_poll(16);
    assert(s_rr_fx.pixelate == 6);

    /* -- between polls nothing is read -- */
    wr("seq=11\npixelate=24\nttl_ms=300\n");
    rr_fx_poll(17);
    assert(s_rr_fx.pixelate == 6);

    /* -- a new seq is taken while still inside the deadline -- */
    g_ticks = 1200;
    rr_fx_poll(24);
    assert(s_rr_fx.pixelate == 24);

    /* -- past the deadline the runner clears itself, with no launcher write -- */
    g_ticks = 5000;
    rr_fx_poll(32);
    assert(s_rr_fx.pixelate == 0);
    assert(s_rr_fx.zoom == 100);
    assert(s_rr_fx.until_ms == 0);

    /* -- a malformed file leaves the state alone -- */
    wr("seq=30\ngarbage\n");
    rr_fx_poll(40);
    assert(s_rr_fx.pixelate == 0);
    assert(s_rr_fx.zoom == 100);

    /* -- hostile values are clamped -- */
    wr("seq=31\npixelate=999\nzoom=9999\nshake=999\nlag=999\nslowmo=99999\n");
    rr_fx_poll(48);
    assert(s_rr_fx.pixelate == 24);
    assert(s_rr_fx.zoom == 300);
    assert(s_rr_fx.shake == 24);
    assert(s_rr_fx.lag == 20);
    assert(s_rr_fx.slowmo == 400);

    printf("effects runtime ok\n");
    return 0;
}
"""


def compiler():
    for name in ("cc", "gcc", "clang"):
        found = shutil.which(name)
        if found:
            return found
    return None


def runtime_text():
    """Lift the R"RR_FX( ... )RR_FX" literal out of the patcher."""
    with open(PATCHER, encoding="utf-8") as handle:
        source = handle.read()
    match = re.search(r'R"RR_FX\((.*?)\)RR_FX"', source, re.S)
    if not match:
        raise AssertionError("kRuntime raw string not found in runner_effects_patch.cpp")
    return match.group(1)


def main():
    cc = compiler()
    if not cc:
        print("effects-runtime: skipped (no C compiler)")
        return 0
    body = runtime_text()
    # The runtime is inserted verbatim; if it is ever moved behind a raw-string
    # escape the lift above would silently return something uncompilable.
    assert "static void rr_fx_pixels(" in body
    assert "static uint8_t rr_fx_chaos(" in body
    assert "RR_EFFECTS_CONTROL_FILE" in body

    with tempfile.TemporaryDirectory() as work:
        with open(os.path.join(work, "stub.h"), "w", encoding="utf-8") as handle:
            handle.write(STUB)
        with open(os.path.join(work, "runtime.inc"), "w", encoding="utf-8") as handle:
            handle.write(body)
        harness = HARNESS.replace(
            "#include <assert.h>",
            '#include <assert.h>\n#include "runtime.inc"\nlong frames_done(void) { return 0; }',
            1,
        )
        with open(os.path.join(work, "harness.c"), "w", encoding="utf-8") as handle:
            handle.write(harness)
        exe = os.path.join(work, "harness.exe" if os.name == "nt" else "harness")
        build = subprocess.run(
            [cc, "-std=c11", "-D_DEFAULT_SOURCE", "-D_GNU_SOURCE", "-Wall", "-Wextra",
             "-include", "stub.h", "-o", exe, "harness.c"],
            cwd=work, capture_output=True, text=True,
        )
        if build.returncode != 0:
            sys.stderr.write(build.stdout + build.stderr)
            raise AssertionError("effects runtime does not compile")
        run = subprocess.run([exe], cwd=work, capture_output=True, text=True)
        if run.returncode != 0:
            sys.stderr.write(run.stdout + run.stderr)
            raise AssertionError("effects runtime behaviour assertions failed")
        print(textwrap.dedent(run.stdout).strip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
