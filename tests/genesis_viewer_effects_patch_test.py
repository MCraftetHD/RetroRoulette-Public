#!/usr/bin/env python3
"""Apply patch_engine_viewer_effects to a real runner/main.c and check the result.

Same reasoning as tests/snes_viewer_effects_patch_test.py: the Genesis engine is
a submodule this repo does not vendor, so the risk is an anchor that silently
stops matching and ships a build where a purchased effect does nothing.

A synthetic main.c carries every anchor verbatim; the patch function from
scripts/build_genesis.py runs against it and the placements are checked by
function body rather than by string presence. Set GENESIS_RUNNER_MAIN_C to a
pinned runner/main.c to check the real anchors as well.
"""

from __future__ import annotations

import importlib.util
import os
import pathlib
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def load(module: str, path: pathlib.Path):
    sys.path.insert(0, str(ROOT / "scripts"))
    spec = importlib.util.spec_from_file_location(module, path)
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(mod)
    return mod


SYNTHETIC = """#include <stdio.h>
#include <stdint.h>

#include <SDL2/SDL.h>

#include "video/genesis_bus.h"

#define MAX_SCREEN_WIDTH 320
#define MAX_SCREEN_HEIGHT 240
#define RECOMP_LAUNCHER 1

static uint32_t s_framebuf[MAX_SCREEN_WIDTH * MAX_SCREEN_HEIGHT];
static uint32_t s_present_buf[MAX_SCREEN_WIDTH * MAX_SCREEN_HEIGHT];
static int s_screen_width = 320, s_screen_height = 224;
static int s_frame_stride = MAX_SCREEN_WIDTH;
static int s_color_lut_on;
static int widescreen;
static int recomp_runtime_ui_is_open(void *ui) { (void)ui; return 0; }

struct GameLayoutSpec { const char *display_name; };
struct GameSpec { struct GameLayoutSpec spec; const struct GameLayoutSpec *display; };
static struct GameSpec g_game_spec;
static int win_w = 320, win_h = 224, win_flags;
static SDL_Window *create_window(void)
{
    const char *window_title = g_game_spec.display_name && *g_game_spec.display_name
                                   ? g_game_spec.display_name : "Sega Genesis";
    return SDL_CreateWindow(
        window_title,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        win_w, win_h,
        win_flags);
}
static void color_lut_map_frame(const void *lut, const uint32_t *src, uint32_t *dst,
                                int w, int h, int stride)
{ (void)lut; (void)src; (void)dst; (void)w; (void)h; (void)stride; }

static uint16_t collect_pad_mask(int player)
{
    uint16_t mask = 0;
    int i;
    i = 0;
    mask |= (uint16_t)i;
    if (g_input_map.p[player].pad_type == PAD_6BUTTON)
        mask |= input_current_mask(player) & (GPAD_X | GPAD_Y | GPAD_Z | GPAD_MODE);
    return mask;
}

static void present_frame(SDL_Renderer *renderer, SDL_Texture *frame_texture,
                          SDL_Texture *texture)
{
    SDL_Rect src;
    const uint32_t *present_src;
    present_src = s_framebuf;
    {
        if (!benchmark_frames && s_runtime_ui.view_mode == 0
            ) {
            int ow, oh; (void)ow; (void)oh;
        }
        int ui_open = 0;
#if RECOMP_LAUNCHER
        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);
#endif
        {
            if (s_color_lut_on) {
                color_lut_map_frame(&s_color_lut, s_framebuf, s_present_buf,
                    s_screen_width, s_screen_height, MAX_SCREEN_WIDTH);
                present_src = s_present_buf;
            }
            if (ui_open && present_src != s_present_buf) {
                memcpy(s_present_buf, present_src,
                    (size_t)s_frame_stride * MAX_SCREEN_HEIGHT * sizeof(uint32_t));
                present_src = s_present_buf;
            }
        }
        src.x = 0; src.y = 0; src.w = s_screen_width; src.h = s_screen_height;
        SDL_RenderCopy(renderer, frame_texture, &src, NULL);
    }
}
"""


def main() -> int:
    genesis = load("build_genesis", ROOT / "scripts" / "build_genesis.py")
    runtime = ROOT / "scripts" / "runner_effects_console.c"
    check(runtime.is_file(), "the shared runtime exists in the repo")

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp) / "engine"
        runner = root / "runner"
        runner.mkdir(parents=True)
        (runner / "main.c").write_text(SYNTHETIC, encoding="utf-8")
        genesis.patch_engine_viewer_effects(root)

        text = (runner / "main.c").read_text(encoding="utf-8")
        embedded = (runner / "rr_viewer_effects.c").read_text(encoding="utf-8")

        check("rr_viewer_effects.c" in text, "the runtime is textually included")
        check(embedded.strip().endswith(runtime.read_text(encoding="utf-8").strip()),
              "the embedded runtime is the repo's own file, unmodified")

        def body(signature: str) -> str:
            start = text.index(signature)
            depth = 0
            for i in range(text.index("{", start), len(text)):
                if text[i] == "{":
                    depth += 1
                elif text[i] == "}":
                    depth -= 1
                    if depth == 0:
                        return text[start:i]
            raise AssertionError(f"unbalanced braces in {signature}")

        check("rr_fx_frame(" in body("static void present_frame("),
              "the pixel pass runs in the present path")
        check("present_src != s_framebuf" in body("static void present_frame("),
              "the pixel pass is gated off the verified framebuffer")
        check("rr_fx_wanted(" in body("static void present_frame("),
              "the presented copy is built only when an effect is live")
        check("rr_fx_frame((uint32_t *)present_src" in body("static void present_frame("),
              "the pixel pass only ever writes the presented copy")
        # rr_capture_title() caches the name so a later restore cannot undo it.
        check("rr_capture_title(" in body("static SDL_Window *create_window("),
              "the window title goes through the shared helper")
        check("rr_fx_shift(" in body("static uint16_t collect_pad_mask("),
              "the pad transform runs where the pad word is built")
        check("rr_fx_frame(" not in body("static uint16_t collect_pad_mask("),
              "the pixel pass is not in the input path")

        for anchor in ("#include <SDL2/SDL.h>",
                       "        int ui_open = 0;\n"
                       "#if RECOMP_LAUNCHER\n"
                       "        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);\n"
                       "#endif",
                       "        SDL_RenderCopy(renderer, frame_texture, &src, NULL);",
                       "        int ui_open = 0;\n"
                       "#if RECOMP_LAUNCHER\n"
                       "        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);\n"
                       "#endif"):
            check(text.count(anchor) == 1, f"anchor still unique after patching: {anchor!r}")

        (runner / "main.c").write_text("int main(void){return 0;}\n", encoding="utf-8")
        try:
            genesis.patch_engine_viewer_effects(root)
        except RuntimeError as error:
            check("Cannot apply" in str(error), "a missing anchor raises instead of skipping")
        else:
            check(False, "a missing anchor raises instead of skipping")

    real = os.environ.get("GENESIS_RUNNER_MAIN_C")
    if real and pathlib.Path(real).is_file():
        text = pathlib.Path(real).read_text(encoding="utf-8")
        for anchor in ("#include <SDL2/SDL.h>",
                       "        int ui_open = 0;\n"
                       "#if RECOMP_LAUNCHER\n"
                       "        ui_open = recomp_runtime_ui_is_open(s_runtime_ui.ui);\n"
                       "#endif",
                       "        SDL_RenderCopy(renderer, frame_texture, &src, NULL);",
                       "    if (g_input_map.p[player].pad_type == PAD_6BUTTON)\n"
                       "        mask |= input_current_mask(player) & "
                       "(GPAD_X | GPAD_Y | GPAD_Z | GPAD_MODE);",
                       "    const char *window_title = g_game_spec.display_name && "
                       "*g_game_spec.display_name\n"
                       "                                   ? g_game_spec.display_name "
                       ': "Sega Genesis";'):
            check(text.count(anchor) == 1,
                  f"real pinned main.c has one {anchor.splitlines()[0].strip()!r}")
    else:
        print("skip (set GENESIS_RUNNER_MAIN_C to a pinned main.c to check the real text)")

    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
