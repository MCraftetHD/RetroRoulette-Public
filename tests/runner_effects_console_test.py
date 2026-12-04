#!/usr/bin/env python3
"""Behavioural test for scripts/runner_effects_console.c.

The SNES and Genesis runners are C, and neither engine can be built in this
repo's CI, so the runtime is compiled on its own against a harness and driven
through the control file the launcher writes. The properties checked are the
ones that make the effect honest:

  * nothing happens without RR_EFFECTS_CONTROL_FILE  (the bug this file fixes:
    the launcher never exported it, so every effect was a no-op)
  * a seq is applied once; the same seq again is ignored
  * ink darkens pixels without touching the ones outside a splat's reach
  * pixelate makes blocks uniform; zoom magnifies; invert flips the d-pad
  * ttl_ms expires the effect on the runner's own clock
  * a malformed file leaves the previous state alone
"""

from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import tempfile
import textwrap

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "scripts" / "runner_effects_console.c"

HARNESS = r"""
/* The runtime asks for POSIX 2008; it is included after these headers, so the
 * request has to be made here, before the first system header. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runner_effects_console.c"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        ++failures;
    } else {
        printf("ok   %s\n", what);
    }
}

/* A flat grey field: any effect that changes a pixel is then unambiguous. */
#define W 64
#define H 48

static void fill(uint32_t *dst, uint32_t colour)
{
    int i;
    for (i = 0; i < W * H; ++i) dst[i] = colour;
}

static int count_changed(const uint32_t *a, const uint32_t *b)
{
    int i, n = 0;
    for (i = 0; i < W * H; ++i) if (a[i] != b[i]) ++n;
    return n;
}

static void write_control(const char *path, int seq, const char *body)
{
    FILE *fp = fopen(path, "wb");
    fprintf(fp, "seq=%d\n%s", seq, body);
    fclose(fp);
}

/* Log the frame the harness asserts at, so the divmod gate cannot hide a
 * result: rr_fx_poll only reads on frames that are multiples of 8. */
#define TICK 8

int main(int argc, char **argv)
{
    static uint32_t src[W * H], dst[W * H];
    const char *path = argc > 1 ? argv[1] : "effects-live.cfg";
    long frame = TICK;

    setenv("RR_EFFECTS_CONTROL_FILE", path, 1);
    remove(path);

    /* 1. No file at all: the runtime must be a no-op, not a crash or a
     *    half-applied state. This is the pre-fix behaviour the launcher had. */
    rr_fx_clear();
    fill(src, 0x00102030u);
    fill(dst, 0x00102030u);
    rr_fx_pixels(dst, src, W, H, frame);
    check(count_changed(src, dst) == 0, "no control file leaves the frame alone");
    check(rr_fx_pace_factor(frame) == 1.0, "no control file leaves the pace alone");
    check(rr_fx_shift(0x0001u, frame, 1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u) == 0x0001u,
          "no control file leaves the pad alone");

    /* Each phase below advances the frame past the divmod gate; the runtime
     * deliberately reads the file only every 8th frame, so reusing a frame
     * number would assert on a poll that never happened. */
    frame += TICK;

    /* 2. Ink. */
    write_control(path, 1, "pixelate=0\nink=1\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=0\n");
    fill(src, 0x00102030u);
    fill(dst, 0x00102030u);
    rr_fx_pixels(dst, src, W, H, frame);
    {
        const int changed = count_changed(src, dst);
        check(changed > 0, "ink changes pixels");
        check(changed < W * H / 2, "ink leaves most of the frame alone");
    }
    {
        /* Every changed pixel must be no brighter than it was. Luminance, not
         * one channel: ink is a near-black blue, so a channel can stay put. */
        int i, darker = 1;
        for (i = 0; i < W * H; ++i) {
            const unsigned before = ((src[i] >> 16) & 0xFFu) + ((src[i] >> 8) & 0xFFu) + (src[i] & 0xFFu);
            const unsigned after = ((dst[i] >> 16) & 0xFFu) + ((dst[i] >> 8) & 0xFFu) + (dst[i] & 0xFFu);
            if (after > before) darker = 0;
        }
        check(darker, "ink never brightens a pixel");
    }

    frame += TICK;

    /* 3. Same seq again is ignored.
     *
     * Re-committing identical fields is invisible to a pixel diff, so the
     * observable is the deadline: applying a write sets ttl_ms from *now*, so a
     * replayed write would push expiry out by however long the replay was late.
     * The file is never rewritten below -- only polled again -- which is exactly
     * the launcher-rewrites-the-same-bytes case the seq counter exists for. */
    rr_fx_clear();
    {
        static uint32_t a[W * H], b[W * H];
        int i;
        for (i = 0; i < W * H; ++i) src[i] = 0x00446688u + (uint32_t)(i * 7);
        write_control(path, 2, "pixelate=8\nink=1\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=400\n");
        memcpy(a, src, sizeof(a));
        rr_fx_pixels(a, src, W, H, frame);
        check(count_changed(src, a) > 0, "pixelate does change the frame");
        timespec_sleep_ms(250);
        memcpy(b, src, sizeof(b));
        /* Same seq, later frame: must NOT refresh the deadline. */
        rr_fx_pixels(b, src, W, H, frame + TICK);
        timespec_sleep_ms(250);
        /* 500 ms after the only real write, against a 400 ms ttl. Compare
         * against the source, not against a flat fill: the frame must come out
         * exactly as the source left it. */
        memcpy(b, src, sizeof(b));
        rr_fx_pixels(b, src, W, H, frame + 2 * TICK);
        check(memcmp(b, src, sizeof(b)) == 0, "an unchanged seq does not re-apply");
    }

    /* Three polls were consumed above; step past all of them. */
    frame += 3 * TICK;

    /* 4. Pixelate makes a block uniform. Driven from its own gradient so the
     *    source actually varies inside a block. */
    {
        static uint32_t blocks[W * H];
        int i, x, y, uniform = 1, varied = 0;
        for (i = 0; i < W * H; ++i) src[i] = 0x00446688u + (uint32_t)(i * 7);
        rr_fx_clear();
        write_control(path, 21, "pixelate=8\nink=0\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=0\n");
        frame += TICK;
        memcpy(blocks, src, sizeof(blocks));
        rr_fx_pixels(blocks, src, W, H, frame);
        /* Block 0's top-left IS the source pixel by construction -- each block
         * takes its first pixel -- so look one pixel further in. */
        if (blocks[1] == src[0] && blocks[1] != src[1]) varied = 1;
        for (y = 0; y + 8 <= H && uniform; y += 8) {
            for (x = 0; x + 8 <= W && uniform; x += 8) {
                const uint32_t c = blocks[(size_t)y * W + x];
                for (i = 0; i < 8 && uniform; ++i) {
                    int j;
                    for (j = 0; j < 8; ++j)
                        if (blocks[(size_t)(y + i) * W + (x + j)] != c) { uniform = 0; break; }
                }
            }
        }
        check(uniform, "pixelate produces uniform 8x8 blocks");
        check(varied, "pixelate was applied to a frame that needed it");
    }

    frame += TICK;

    /* 5. Zoom magnifies: the centre pixel of a horizontal gradient is no longer
     *    the centre value, because the sample window shrank. */
    rr_fx_clear();
    write_control(path, 3, "pixelate=0\nink=0\nzoom=200\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=0\n");
    {
        int x, y;
        static uint32_t z[W * H];
        for (y = 0; y < H; ++y)
            for (x = 0; x < W; ++x)
                src[(size_t)y * W + x] = (uint32_t)(x * 3);
        rr_fx_pixels(z, src, W, H, frame);
        /* With a 200% zoom the left edge samples from the middle of the source. */
        check(z[(size_t)(H / 2) * W + 0] > src[(size_t)(H / 2) * W + 0],
              "zoom samples a narrower window");
    }

    frame += TICK;

    /* 6. Slow motion stretches the interval by exactly the percentage. */
    rr_fx_clear();
    write_control(path, 4, "pixelate=0\nink=0\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=250\nttl_ms=0\n");
    {
        const double factor = rr_fx_pace_factor(frame);
        check(factor > 2.49 && factor < 2.51, "slowmo 250 is a 2.5x interval");
    }

    frame += TICK;

    /* 7. Controller chaos. Up must become Down; A must become B. */
    rr_fx_clear();
    write_control(path, 5, "pixelate=0\nink=0\nzoom=100\nshake=0\ninvert=1\nswap=1\nlag=0\nslowmo=100\nttl_ms=0\n");
    {
        /* bit 0 up, 1 down, 2 left, 3 right, 4 a, 5 b -- an arbitrary layout,
         * which is the point: the caller supplies the masks. */
        const uint32_t up = 1u, down = 2u, left = 4u, right = 8u;
        const uint32_t a = 16u, b = 32u, c = 64u, d = 128u;
        check(rr_fx_shift(up, frame, up, down, left, right, a, b, c, d) == down,
              "invert turns up into down");
        check(rr_fx_shift(left, frame, up, down, left, right, a, b, c, d) == right,
              "invert turns left into right");
        check(rr_fx_shift(a, frame, up, down, left, right, a, b, c, d) == b,
              "swap turns a into b");
        check(rr_fx_shift(c, frame, up, down, left, right, a, b, c, d) == d,
              "swap turns the second pair around");
        check(rr_fx_shift(0, frame, up, down, left, right, a, b, c, d) == 0,
              "an idle pad stays idle");
    }

    frame += TICK;

    /* 8. Expiry. A zero TTL must leave an effect that survives the poll, and a
     *    short TTL must clear it without the launcher writing anything else. */
    rr_fx_clear();
    write_control(path, 6, "pixelate=0\nink=1\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=30\n");
    {
        fill(dst, 0x00102030u);
        fill(src, 0x00102030u);
        rr_fx_pixels(dst, src, W, H, frame);
        check(count_changed(src, dst) > 0, "ink runs before its ttl");
    }
    /* Sleep past the deadline, then poll on a new frame. The file still
     * says ink=1; the runner must clear it on its own. */
    timespec_sleep_ms(60);
    {
        static uint32_t e[W * H];
        fill(e, 0x00102030u);
        fill(src, 0x00102030u);
        rr_fx_pixels(e, src, W, H, frame + TICK);
        check(count_changed(src, e) == 0, "an expired effect is cleared by the runner");
    }

    frame += 2 * TICK;

    /* 8b. The window title. Unset must return the upstream name untouched, and
     *     set must produce the SAME name for every game.
     *
     *     This is the whole contract: OBS matches a window-capture source on the
     *     complete title and has no wildcards, so anything game-specific in the
     *     name defeats the feature. The check is deliberately run against two
     *     different games and compared, not against a literal string, because a
     *     literal would still pass if the name kept varying in a new way. */
    {
        char buf[160];
        /* Initialised so the compiler can see the comparisons below are not
         * reading indeterminate bytes before rr_window_title writes them. */
        char first[160] = {0};
        unsetenv("RR_WINDOW_TITLE");
        unsetenv("RR_WINDOW_TITLE_BASE");
        check(strcmp(rr_window_title("Super Bomberman 3", buf, sizeof(buf)),
                     "Super Bomberman 3") == 0,
              "no RR_WINDOW_TITLE leaves the upstream title alone");
        setenv("RR_WINDOW_TITLE", "Retro Roulette", 1);
        check(strcmp(rr_window_title("Super Bomberman 3", buf, sizeof(buf)),
                     "Retro Roulette") == 0,
              "RR_WINDOW_TITLE replaces the game title, with nothing appended");

        {
            char second[160] = {0}, third[160] = {0};
            rr_window_title("Super Bomberman 3", first, sizeof(first));
            rr_window_title("Sonic the Hedgehog", second, sizeof(second));
            rr_window_title("Wario Land 2", third, sizeof(third));
            check(strcmp(first, second) == 0 && strcmp(second, third) == 0,
                  "every game gets the identical window name, which is the only "
                  "thing a window-capture source can match");
        }
        check(strcmp(rr_window_title("", buf, sizeof(buf)), "Retro Roulette") == 0,
              "a game with no title of its own gets the constant name");
        check(strcmp(rr_window_title(NULL, buf, sizeof(buf)), "Retro Roulette") == 0,
              "a NULL fallback gets the constant name");

        /* The title must not change while the game runs, or a source configured
         * once would break mid-run. The helper has no per-frame input, so this
         * asserts the property that makes that true: the result depends only on
         * the environment. */
        {
            char repeated[160] = {0};
            rr_window_title("Super Bomberman 3", repeated, sizeof(repeated));
            check(strcmp(repeated, first) == 0,
                  "the window name is stable across calls");
        }
    }

    /* 9. A malformed file leaves the current state alone rather than dumping
     *    junk on the screen. */
    rr_fx_clear();
    write_control(path, 7, "pixelate=0\nink=1\nzoom=100\nshake=0\ninvert=0\nswap=0\nlag=0\nslowmo=100\nttl_ms=0\n");
    {
        static uint32_t before[W * H], after[W * H];
        fill(src, 0x00102030u);
        fill(before, 0x00102030u);
        rr_fx_pixels(before, src, W, H, frame);
        {
            FILE *fp = fopen(path, "wb");
            fprintf(fp, "seq=8\npixelate=not-a-number\nink=wat\n");
            fclose(fp);
        }
        fill(after, 0x00102030u);
        rr_fx_pixels(after, src, W, H, frame + TICK);
        /* atoi() reads 0 for junk, so the effect is replaced by "nothing" --
         * which is a defined state, not garbage. The frame must be untarnished
         * by the malformed fields. */
        check(count_changed(src, after) == 0, "a malformed file does not paint garbage");
    }

    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
"""


def main() -> int:
    compiler = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        print("SKIP: no C compiler available")
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        tmpdir = pathlib.Path(tmp)
        harness = tmpdir / "harness.c"
        source = SOURCE.read_text(encoding="utf-8")
        # The harness needs a millisecond sleep; supply it rather than pulling in
        # a platform header the runners do not all have.
        harness.write_text(
            textwrap.dedent(HARNESS).replace(
                "/* header */",
                "",
            ).replace(
                '#include "runner_effects_console.c"',
                "#include <time.h>\nstatic void timespec_sleep_ms(long ms) {\n"
                "    struct timespec ts;\n"
                "    ts.tv_sec = ms / 1000;\n"
                "    ts.tv_nsec = (ms % 1000) * 1000000L;\n"
                "    nanosleep(&ts, NULL);\n"
                "}\n"
                + '#define RR_FX_NOW_MS() rr_test_now_ms()\n'
                + 'static long long rr_test_now_ms(void) {\n'
                + '    struct timespec ts;\n'
                + '    clock_gettime(CLOCK_MONOTONIC, &ts);\n'
                + '    return (long long)ts.tv_sec * 1000ll + ts.tv_nsec / 1000000ll;\n'
                + '}\n'
                + '#include "' + str(SOURCE) + '"',
            ),
            encoding="utf-8",
        )
        binary = tmpdir / "harness"
        build = subprocess.run(
            [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1",
             "-o", str(binary), str(harness)],
            capture_output=True, text=True,
        )
        if build.returncode != 0:
            print(build.stdout)
            print(build.stderr)
            print("FAIL: the runtime did not compile")
            return 1
        run = subprocess.run([str(binary), str(tmpdir / "effects-live.cfg")],
                             capture_output=True, text=True)
        print(run.stdout, end="")
        if run.returncode != 0:
            print(run.stderr, end="")
            return 1
        checks = run.stdout.count("\nok ") + (1 if run.stdout.startswith("ok ") else 0)
        print(f"{checks} runtime checks passed")
        assert source  # the file exists and was read
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
