#!/usr/bin/env python3
"""Apply patch_framework_viewer_effects to a real host_main.c and check the result.

The anchors are exact single-occurrence strings in a pinned upstream subtree
that this repo does not vendor (third_party/snesrecomp is a submodule), so the
failure mode worth guarding is silent drift: an anchor that stops matching
turns "ink does nothing" into a build error nobody sees until a player buys an
effect.

This test builds a synthetic host_main.c that carries every anchor verbatim, plus
the real snes_overlay_draw.h pad masks, runs the patch function from
scripts/build_snes.py, and then checks:

  * every anchor is still present exactly once after patching
  * the hooks landed in the right function bodies, not merely somewhere
  * the embedded runtime is the repo's own scripts/runner_effects_console.c
  * a missing anchor raises instead of silently skipping (fail closed)

When `SNESRECOMP_HOST_MAIN` names a real checkout of the pinned runner, the same
patch runs against it and the anchors are checked there too.
"""

from __future__ import annotations

import importlib.util
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def load_build_snes():
    sys.path.insert(0, str(ROOT / "scripts"))
    spec = importlib.util.spec_from_file_location("build_snes", ROOT / "scripts" / "build_snes.py")
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


def synthetic_host_main() -> str:
    """The smallest host_main.c that still carries every anchor verbatim.

    Deliberately real text, copied from the pinned tree: if the patch function's
    requirement changes, this file has to change with it, which is the point.

    Two properties are load-bearing and are the reason this grew past a toy:

      * the ORDER of the real file. The viewer-effects block is injected at the
        runahead include near the top, while MonotonicSeconds is a static
        function defined ~200 lines later, so a clock macro there cannot call
        it. Declaring MonotonicSeconds above the include point hid exactly that
        defect, which broke every SNES build.
      * it is a whole translation unit, so the patched result can be compiled
        rather than only read.
    """
    return r"""#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef uint8_t uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;

/* SDL is not on hand either. SDL_GetTicks is the clock the patch wires in, so
 * its declaration must come from a header BEFORE the include point -- exactly
 * as <SDL.h> does in the real host. A clock that names a symbol declared later
 * is the same class of defect as the stale MonotonicSeconds macro. */
unsigned int SDL_GetTicks(void);

/* The framework headers are not vendored here; the stub files the test writes
 * beside this one are empty. */
#include "host_main.h"
#include "snes/ppu.h"
#include "snes/snes.h"
#include "snes_savestate_menu.h"
#include "snes_rewind.h"
#include "snes_overlay_draw.h"
#include "snes_osd.h"
#include "snes_runahead.h"

/* What the real snes_overlay_draw.h provides, verbatim in meaning. */
#define SNES_PAD_B      (1u << 0)
#define SNES_PAD_Y      (1u << 1)
#define SNES_PAD_SELECT (1u << 2)
#define SNES_PAD_START  (1u << 3)
#define SNES_PAD_UP     (1u << 4)
#define SNES_PAD_DOWN   (1u << 5)
#define SNES_PAD_LEFT   (1u << 6)
#define SNES_PAD_RIGHT  (1u << 7)
#define SNES_PAD_A      (1u << 8)

static unsigned g_snes_width = 256, g_snes_height = 224;
static char g_window_title[128];
struct GameSpec { const char *window_title; const char *display_name; const char *launcher_title; };
static char g_window_title[128];
static char g_launcher_title[160];
static void *g_window;
static int HitTestCallback(void *w, void *d, int *x, int *y) {
  (void)w; (void)d; (void)x; (void)y; return 0;
}
static void SDL_SetWindowHitTest(void *w, int (*cb)(void *, void *, int *, int *), void *d) {
  (void)w; (void)cb; (void)d;
}
static void SDL_SetWindowTitle(void *w, const char *t) { (void)w; (void)t; }

static void SetTitles(const struct GameSpec *game) {
  if (game->window_title && game->window_title[0])
    snprintf(g_window_title, sizeof(g_window_title), "%s", game->window_title);
  else
    snprintf(g_window_title, sizeof(g_window_title), "%s (Recompiled)", game->display_name);
}
static uint32 g_ppu_render_flags;

enum { kProfileCompose = 0, kProfilePresent = 1, kProfileWait = 2 };
struct RendererFuncs {
  void (*BeginDraw)(int, int, uint8 **, int *);
  void (*EndDraw)(void);
};
static struct RendererFuncs g_renderer_funcs;
static int blending;
static void *g_blend;

static double ProfileStart(void) { return 0; }
static void ProfileEnd(int slot, double start) { (void)slot; (void)start; }

/* Defined here, i.e. AFTER the include point above: the ordering of the real
 * file, and the whole point of this fixture. Declaring it earlier would let a
 * clock macro that calls it look correct. */
static double MonotonicSeconds(void) { return 0; }

static void PreparePpuFrame(void) {}
static void RtlDrawPpuFrame(uint8 *dst, int pitch, uint32 flags) {
  (void)dst; (void)pitch; (void)flags;
}
static void recomp_frame_blend_apply(void *blend, uint8 *dst, int w, int h, size_t pitch) {
  (void)blend; (void)dst; (void)w; (void)h; (void)pitch;
}
static void ComposeOsd(uint8 *dst, int pitch, int w, int h, int scale) {
  (void)dst; (void)pitch; (void)w; (void)h; (void)scale;
}
static void FrameDump_Present(int slot, uint8 *dst, int pitch) {
  (void)slot; (void)dst; (void)pitch;
}
static uint32 debug_server_get_controller_inputs(void) { return 0; }
static void RtlRunFrame(uint32 inputs) { (void)inputs; }

static void WaitUntil(double deadline) {
  double profile_start = ProfileStart();
  while (MonotonicSeconds() < deadline) {
    /* waiting */
  }
  ProfileEnd(kProfileWait, profile_start);
}

static void DrawPpuFrameWithPerf(void) {
  double profile_start = ProfileStart();
  PreparePpuFrame();
  const int render_scale = 1;
  uint8 *present_buffer = 0;
  int present_pitch = 0;
  g_renderer_funcs.BeginDraw(g_snes_width * render_scale,
                             g_snes_height * render_scale,
                             &present_buffer, &present_pitch);
  uint8 *pixel_buffer = present_buffer;
  int pitch = present_pitch;
  profile_start = ProfileStart();
  RtlDrawPpuFrame(pixel_buffer, pitch, g_ppu_render_flags);
  /* The real tail of this presenter: blend, frozen copy, OSD, dump, upload. */
  if (blending) recomp_frame_blend_apply(g_blend, pixel_buffer, 256, 224, (size_t)pitch);
  ComposeOsd(pixel_buffer, pitch, 256, 224, 2);
  FrameDump_Present(0, pixel_buffer, pitch);
  ProfileEnd(kProfileCompose, profile_start);
  profile_start = ProfileStart();
  g_renderer_funcs.EndDraw();
  ProfileEnd(kProfilePresent, profile_start);
}

static void Frame(void) {
    uint32 human = 0;
    uint32 inputs = human;
    inputs |= debug_server_get_controller_inputs();
    RtlRunFrame(inputs);
}

/* The desktop entry point. Three patch sites live in these lines and each one
 * is a distinct window-name statement, so the fixture has to carry all three or
 * the patch cannot be applied at all:
 *
 *   g_window_title    the gameplay window's create-time name
 *   g_launcher_title  the in-game launcher, a second separately titled window
 *   SDL_SetWindowTitle  the caption on the window that actually exists
 */
static void snesrecomp_desktop_main(void) {
  int game_window_named = 0, launcher_title_named = 0;
  const struct GameSpec fixture_game = {0, "Fixture", 0};
  const struct GameSpec *game = &fixture_game;
  const char *display_name = game->display_name;
  const char *game_window_title = 0;
  const char *game_launcher_title = 0;
  if (game_window_title && game_window_title[0])
    snprintf(g_window_title, sizeof(g_window_title), "%s", game_window_title);
  else
    snprintf(g_window_title, sizeof(g_window_title), "%s (Recompiled)", display_name);
  if (game->launcher_title && game->launcher_title[0])
    snprintf(g_launcher_title, sizeof(g_launcher_title), "%s", game->launcher_title);
  else
    snprintf(g_launcher_title, sizeof(g_launcher_title), "%s \xE2\x80\x94 Launcher", game->display_name);
  void *window = 0;
  g_window = window;
  SDL_SetWindowHitTest(window, HitTestCallback, NULL);
  (void)game_window_named; (void)launcher_title_named;
}

/* Never called: this fixture is only ever compiled, never linked or run. It
 * exists so the file is a complete translation unit and so the hooks above are
 * genuinely reachable code rather than dead declarations. */
void rr_test_host_main_reference(void) {
  Frame();
  DrawPpuFrameWithPerf();
  WaitUntil(1.0);
}
"""


def main() -> int:
    build_snes = load_build_snes()
    source = ROOT / "scripts" / "runner_effects_console.c"
    check(source.is_file(), "the embedded runtime exists in the repo")

    import tempfile

    with tempfile.TemporaryDirectory() as tmp:
        framework = pathlib.Path(tmp) / "framework"
        host = framework / "runner" / "src" / "desktop"
        host.mkdir(parents=True)
        (host / "host_main.c").write_text(synthetic_host_main(), encoding="utf-8")
        build_snes.patch_framework_viewer_effects(framework)

        patched = (host / "host_main.c").read_text(encoding="utf-8")
        embedded = (host / "rr_viewer_effects.c").read_text(encoding="utf-8")

        check("rr_viewer_effects.c" in patched, "the runtime is textually included")
        check(embedded.strip().endswith(source.read_text(encoding="utf-8").strip()),
              "the embedded runtime is the repo's own file, unmodified")

        # Hooks must be inside the right body, not merely present.
        def body(name: str) -> str:
            start = patched.index(f"static void {name}(")
            depth = 0
            for i in range(patched.index("{", start), len(patched)):
                if patched[i] == "{":
                    depth += 1
                elif patched[i] == "}":
                    depth -= 1
                    if depth == 0:
                        return patched[start:i]
            raise AssertionError(f"unbalanced braces in {name}")

        present = body("DrawPpuFrameWithPerf")
        check("rr_fx_frame(" in present,
              "the pixel pass is inside the present path")
        # Ordering is the whole correctness argument here: after the blend and
        # the frozen-frame copy, before the upload.
        check(present.index("recomp_frame_blend_apply") < present.index("rr_fx_frame(")
              < present.index("g_renderer_funcs.EndDraw()"),
              "the pixel pass runs after the blend and before the upload")
        check(present.index("ComposeOsd") < present.index("rr_fx_frame("),
              "the pixel pass runs after the OSD is composited")
        check("rr_fx_pace_factor(" in body("WaitUntil"),
              "the slow-motion factor is inside the presenter's wait")
        check("rr_fx_shift(inputs," in body("Frame"),
              "the pad transform sees the combined input word")
        # The gameplay window resolves its name through rr_capture_title(),
        # which caches it; the in-game launcher goes through the same helper.
        check("rr_capture_title(" in body("SetTitles"),
              "the window title goes through the shared helper")
        check("rr_fx_frame(" not in body("WaitUntil"),
              "the pixel pass was not placed in the wrong function")

        # The patched file must COMPILE. Asserting on the patch's text is what
        # let a broken clock macro ship: a macro that names a function defined
        # further down reads fine as text and fails as C. Compile the patched
        # fixture with the declaration-not-yet-visible ordering it really has.
        compiler = shutil.which("cc") or shutil.which("gcc")
        if compiler:
            # The fixture's upstream headers are not vendored, so give the
            # compiler empty stand-ins for them: what is under test is the
            # injected text, not the framework's own declarations.
            for header in ("host_main.h", "snes/ppu.h", "snes/snes.h",
                           "snes_savestate_menu.h", "snes_rewind.h",
                           "snes_overlay_draw.h", "snes_osd.h", "snes_runahead.h"):
                stub = host / header
                stub.parent.mkdir(parents=True, exist_ok=True)
                stub.write_text("", encoding="utf-8")
            build = subprocess.run(
                [compiler, "-fsyntax-only", "-std=gnu11",
                 "-Werror=implicit-function-declaration",
                 "-I", str(host), str(host / "host_main.c")],
                capture_output=True, text=True)
            check(build.returncode == 0,
                  "the patched host compiles with no implicit declarations")
            if build.returncode != 0:
                print(build.stderr[:2000])
        else:
            print("skip (no C compiler: patched host not compiled)")

        # Anchors survive patching: a second run must be able to fail closed
        # rather than double-apply.
        for anchor in ('#include "snes_runahead.h"',
                       "  ProfileEnd(kProfileCompose, profile_start);\n"
                       "  profile_start = ProfileStart();\n"
                       "  g_renderer_funcs.EndDraw();",
                       '  if (game->window_title && game->window_title[0])\n'
                       '    snprintf(g_window_title, sizeof(g_window_title), "%s", game->window_title);\n'
                       '  else\n'
                       '    snprintf(g_window_title, sizeof(g_window_title), "%s (Recompiled)", game->display_name);'):
            check(patched.count(anchor) == 1, f"anchor still unique after patching: {anchor!r}")

        # Fail closed: an upstream that moved the anchor is a hard error.
        (host / "host_main.c").write_text("#include <stdio.h>\nint main(void){return 0;}\n",
                                          encoding="utf-8")
        try:
            build_snes.patch_framework_viewer_effects(framework)
        except RuntimeError as error:
            check("Cannot apply" in str(error), "a missing anchor raises instead of skipping")
        else:
            check(False, "a missing anchor raises instead of skipping")

    # Compile the REAL pinned host when it is checked out. The synthetic fixture
    # proves the patch's own shape; only the real file proves the patch against
    # the framework's actual decl order, which is what broke the build.
    real_dir = ROOT / "third_party" / "snesrecomp"
    real_host = real_dir / "runner" / "src" / "desktop" / "host_main.c"
    if real_host.is_file():
        compiler = shutil.which("cc") or shutil.which("gcc")
        sdl_include = os.environ.get("SDL2_INCLUDE_DIR")
        with tempfile.TemporaryDirectory() as tmp:
            copy = pathlib.Path(tmp) / "snesrecomp"
            shutil.copytree(real_dir, copy)
            try:
                build_snes.patch_framework_viewer_effects(copy)
            except RuntimeError as error:
                check(False, f"the patch applies to the pinned host: {error}")
            else:
                check(True, "the patch applies to the pinned host")
                if compiler and sdl_include:
                    patched_real = copy / "runner" / "src" / "desktop" / "host_main.c"
                    build = subprocess.run(
                        [compiler, "-fsyntax-only", "-std=gnu11",
                         "-DSNESRECOMP_SDL3=0", f"-I{sdl_include}",
                         f"-I{copy / 'runner' / 'src'}",
                         f"-I{copy / 'runner' / 'src' / 'desktop'}",
                         "-Werror=implicit-function-declaration",
                         str(patched_real)],
                        capture_output=True, text=True)
                    check(build.returncode == 0,
                          "the patched pinned host compiles (needs SDL2 headers)")
                    if build.returncode != 0:
                        print(build.stderr[:2000])
                else:
                    print("skip (set SDL2_INCLUDE_DIR to a SDL2 include dir to "
                          "compile the pinned host)")
    else:
        print("skip (third_party/snesrecomp is not checked out)")

    real = os.environ.get("SNESRECOMP_HOST_MAIN")
    if real and pathlib.Path(real).is_file():
        text = pathlib.Path(real).read_text(encoding="utf-8")
        for anchor in ('#include "snes_runahead.h"',
                       "  ProfileEnd(kProfileCompose, profile_start);\n"
                       "  profile_start = ProfileStart();\n"
                       "  g_renderer_funcs.EndDraw();",
                       "static void WaitUntil(double deadline) {\n"
                       "  double profile_start = ProfileStart();",
                       "    inputs |= debug_server_get_controller_inputs();",
                       '  if (game->window_title && game->window_title[0])\n'
                       '    snprintf(g_window_title, sizeof(g_window_title), "%s", game->window_title);\n'
                       '  else\n'
                       '    snprintf(g_window_title, sizeof(g_window_title), "%s (Recompiled)", game->display_name);'):
            check(text.count(anchor) == 1,
                  f"real pinned host_main.c has one {anchor.splitlines()[0].strip()!r}")
    else:
        print("skip (set SNESRECOMP_HOST_MAIN to a pinned host_main.c to check the real text)")

    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
