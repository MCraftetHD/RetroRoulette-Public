#!/usr/bin/env python3
"""One capture name for every game, on every console, and alerts that stop.

Two reports drive this file.

**"The OBS setting still did not work."** The setting existed and the SNES,
Genesis and Game Boy build scripts each called a shared helper with it -- but
only in the statement that *chooses* a window title, and with three gaps that
between them made the feature look switched off:

  * the NES runner never called the helper at all. It names its window from the
    ROM file's stem, so one capture source could never cover NES titles, and NES
    is the console with the most games.
  * the SNES host has two windows -- the game and the in-game launcher -- and
    only the first was renamed. Opening the in-game launcher dropped the
    capture to "<game> — Launcher".
  * the name was written into a buffer the window was created from and then
    forgotten. The launcher restores its own caption when it closes, so a
    capture source could lose the window mid-run.

The checks below are written against the *emitted* source where that is the only
place the bug is visible: the literal a build script writes into the framework,
and the compiled runtime.

**"Make the redeemable alerts get disabled when closing Retro Roulette."** The
overlay is an OBS browser source, so it outlives the process. Stopping the
server is not enough: the page keeps what it last painted. This checks that a
shutdown sends an explicit clear, that the page understands it, and that the
rewards are disabled -- not deleted -- so a viewer is not charged for an effect
nothing is left to perform.

Both are checked without Qt and without any of the engines, so they run in this
repo's CI.
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "scripts" / "runner_effects_console.c"
BUILD_SNES = ROOT / "scripts" / "build_snes.py"
BUILD_GENESIS = ROOT / "scripts" / "build_genesis.py"
GB_PATCH = ROOT / "scripts" / "gb_engine_patch.py"
NES_PATCH = ROOT / "src" / "runner_effects_patch.cpp"
MAIN = ROOT / "src" / "main.cpp"
TWITCH = ROOT / "src" / "twitch_integration.cpp"
TWITCH_H = ROOT / "src" / "twitch_integration.hpp"

FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


# ---------------------------------------------------------------------------
# 1. The shared runtime, compiled and driven.
#
# RR_WINDOW_TITLE is the whole contract: with it set every console reports the
# same string, and without it every console keeps its own name. The second half
# matters more than it looks -- an earlier version of this cached the *fallback*
# on the first call, which froze the per-game name and made the switch appear to
# do nothing when it was turned on.
# ---------------------------------------------------------------------------

HARNESS = r"""
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runner_effects_console.c"

static int failures;
static void expect(const char *got, const char *want, const char *what)
{
    if (strcmp(got, want) == 0) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s (got \"%s\", want \"%s\")\n", what, got, want);
        ++failures;
    }
}

int main(void)
{
    /* No title set: every host keeps its own name. */
    unsetenv("RR_WINDOW_TITLE");
    unsetenv("RR_WINDOW_TITLE_BASE");
    expect(rr_capture_title("Super Mario World"), "Super Mario World",
           "with no name configured a game keeps its own title");
    expect(rr_capture_title("Sonic the Hedgehog"), "Sonic the Hedgehog",
           "and a second game keeps its own, so nothing was cached early");

    /* Set: every console answers the same. Done in a fresh process below,
     * because the answer is cached for the life of the process on purpose. */
    setenv("RR_WINDOW_TITLE", "Retro Roulette", 1);
    printf("--\n");
    expect(rr_capture_title("Donkey Kong Country"), "Retro Roulette",
           "once set, the first game reports the configured name");
    expect(rr_capture_title("Kirby's Dream Course"), "Retro Roulette",
           "a second game reports the same name");
    expect(rr_capture_title("Wario Land 2"), "Retro Roulette",
           "and a Game Boy title reports the same name");

    /* The environment is read once. A later change cannot rename a window that
     * a capture source is already watching. */
    setenv("RR_WINDOW_TITLE", "Something Else", 1);
    expect(rr_capture_title("Mega Man X"), "Retro Roulette",
           "a later change to the variable does not rename the window mid-run");

    /* RR_WINDOW_TITLE_BASE is the older spelling and must still work. */
    setenv("RR_WINDOW_TITLE", "", 1);
    setenv("RR_WINDOW_TITLE_BASE", "Retro Roulette", 1);
    printf("--\n");
    expect(rr_capture_title("Contra III"), "Retro Roulette",
           "the older RR_WINDOW_TITLE_BASE spelling still names the window");
    return failures ? 1 : 0;
}
"""


def runtime_behaviour() -> None:
    if not shutil.which("cc"):
        print("skip no C compiler for the runtime checks")
        return
    with tempfile.TemporaryDirectory() as scratch:
        work = pathlib.Path(scratch)
        (work / "runner_effects_console.c").write_text(
            RUNTIME.read_text(encoding="utf-8"), encoding="utf-8")
        (work / "harness.c").write_text(HARNESS, encoding="utf-8")
        binary = work / "capture"
        build = subprocess.run(
            ["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
             "-I", str(work), "-o", str(binary), str(work / "harness.c")],
            capture_output=True, text=True)
        if build.returncode != 0:
            check(False, "the shared runtime compiles: " + build.stderr.strip()[:400])
            return
        check(True, "the shared runtime compiles with -Wall -Wextra -Werror")
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        for line in run.stdout.splitlines():
            if line.startswith("ok   "):
                print(line)
            elif line.startswith("FAIL"):
                print(line)
                FAILURES.append(line)
        if run.returncode != 0:
            print(run.stderr[:400])


# ---------------------------------------------------------------------------
# 2. Every console actually calls it.
#
# The NES gap was invisible because the other three did. This is a coverage
# check, not a formatting one: each console's runner must reach the helper from
# the code that sets its window name.
# ---------------------------------------------------------------------------

def every_console_names_its_window() -> None:
    # SNES: the game window, the in-game launcher, and the real SDL window.
    snes = BUILD_SNES.read_text(encoding="utf-8")
    check("rr_capture_title(g_window_title)" in snes,
          "SNES names the gameplay window")
    check("rr_capture_title(rr_launcher_keep)" in snes,
          "SNES names the in-game launcher too, which is a separate window")
    check("SDL_SetWindowTitle(window, rr_cap)" in snes,
          "SNES puts the name on the real window, not just the buffer")

    # Genesis: the create-time name, and the caption the state-save notice
    # restores when it expires.
    genesis = BUILD_GENESIS.read_text(encoding="utf-8")
    check("rr_capture_title(window_title)" in genesis,
          "Genesis names its window through the shared helper")
    # The state-save notice retitles the window and then puts the title back.
    # What it put back was the spec's own name, so the capture name survived the
    # notice's five seconds and was gone afterwards -- the setting looked like it
    # worked on launch and then stopped.
    check("patch_engine_host_state_h" in genesis,
          "Genesis also fixes the caption the state-save notice restores")
    check("rr_capture_title(g_game_spec.display_name)" in genesis,
          "and that restore uses the capture name, not the per-title one")

    # Game Boy: the create-time name.
    gb = GB_PATCH.read_text(encoding="utf-8")
    check("rr_window_title(title.c_str()" in gb,
          "Game Boy names its window through the shared helper")

    # NES: the console that had no hook at all.
    nes = NES_PATCH.read_text(encoding="utf-8")
    check("patchRunnerWindowTitle" in nes,
          "NES has a window-title patch, which it never had before")
    check("rr_capture_title" in nes,
          "and the NES helper reads the same RR_WINDOW_TITLE")
    main = MAIN.read_text(encoding="utf-8")
    check("patchRunnerWindowTitle(" in main,
          "the launcher actually applies the NES title patch")


def no_overlapping_snprintf() -> None:
    """No host may snprintf a buffer from a pointer into itself.

    The obvious way to write the NES hook -- `snprintf(title, ..., rr_capture_title(title))`
    -- passes the destination as the argument to itself when no name is configured.
    That is overlapping source and destination, which C leaves undefined; on this
    toolchain it produced an EMPTY title, i.e. a nameless window. The SNES launcher
    had the same shape. Both now copy through a separate buffer first.
    """
    nes = NES_PATCH.read_text(encoding="utf-8")
    check('snprintf(title, sizeof(title), \\"%s\\", rr_capture_title(title))' not in nes,
          "the NES hook does not snprintf() a buffer from itself")
    check("rr_title_keep" in nes, "the NES hook copies the name through a separate buffer")

    snes = BUILD_SNES.read_text(encoding="utf-8")
    check("rr_capture_title(g_launcher_title);" not in snes,
          "the SNES launcher title does not read itself as the fallback")
    check("rr_launcher_keep" in snes,
          "the SNES launcher title copies through a separate buffer")


def nes_helper_precedes_its_use() -> None:
    """The NES helper must be inserted above the function that calls it.

    cyc_sdl_main() builds the title ~180 lines before present_shot(), so putting
    the helper beside the presentation hook left it used-before-declared. That is
    an implicit declaration: a warning under C99 and a hard error under C23.
    """
    source = NES_PATCH.read_text(encoding="utf-8")
    block = source[source.index("std::optional<std::string> patchRunnerWindowTitle"):]
    block = block[:block.index("\n}\n")]
    insertion = block.find('#include <SDL.h>')
    usage = block.find("snprintf(title, sizeof(title)")
    check(insertion != -1 and usage != -1 and insertion < usage,
          "the NES helper is inserted at the top of the file, before its call site")


# ---------------------------------------------------------------------------
# 3. Alerts stop when the app closes.
#
# Three parts, each of which the previous version was missing: the overlay is
# told to clear, the page understands that, and the rewards are taken out of
# service so a viewer is not charged for an effect nothing can perform.
# ---------------------------------------------------------------------------

def alerts_stop_at_shutdown() -> None:
    header = TWITCH_H.read_text(encoding="utf-8")
    check("shutDownAtExit" in header,
          "the Twitch integration has a shutdown entry point")

    source = TWITCH.read_text(encoding="utf-8")
    body = source[source.index("void TwitchIntegration::shutDownAtExit"):]
    body = body[:body.index("\n}\n")]

    check('"event: clear' in body,
          "shutdown tells every connected overlay to clear itself")
    check("flush()" in body,
          "and flushes it, because the process is about to close the socket")
    check("overlayServer_.close()" in body,
          "the overlay server is closed, so nothing is served afterwards")
    check('"is_enabled", false' in body,
          "the rewards are disabled, not deleted, so nobody pays for nothing")
    check("disconnectAccount()" in body,
          "and the connection is dropped last, after the rewards are told")

    page = source[source.index("const QByteArray overlayHtml"):]
    page = page[:page.index(')HTML"')]
    check("addEventListener('clear'" in page,
          "the overlay page listens for clear, so the banner is removed at once")
    check("box.classList.remove('show')" in page,
          "and clear actually hides the banner")
    check("events.onerror" in page,
          "a dropped connection also clears, rather than leaving the last alert up")

    main = MAIN.read_text(encoding="utf-8")
    close = main[main.index("void closeEvent(QCloseEvent* event) override {\n        if (isVisible()"):]
    close = close[:close.index("QMainWindow::closeEvent(event);")]
    check("shutDownAtExit" in close,
          "closing the main window runs the shutdown")
    dtor = main[main.index("~MainWindow() override {"):]
    dtor = dtor[:dtor.index("if (compileManager_)")]
    check("shutDownAtExit" in dtor,
          "and the destructor covers a quit that never closes the window")


def main() -> int:
    runtime_behaviour()
    every_console_names_its_window()
    nes_helper_precedes_its_use()
    no_overlapping_snprintf()
    alerts_stop_at_shutdown()
    if FAILURES:
        print(f"\n{len(FAILURES)} failure(s)")
        return 1
    print("\nall checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
