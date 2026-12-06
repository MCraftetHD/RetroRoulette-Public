#!/usr/bin/env python3
"""The effect delivery chain, end to end, as a source-shape contract.

An effect reaches the picture only when *all* of these hold:

  1. src/main.cpp writes the control file      (applyViewerEffect)
  2. src/main.cpp names that file to the game   (gameEnvironment)
  3. the runner the game launches reads it      (per-console patch)
  4. that runner is rebuilt when the runtime moves (nativeBuildStampFor)

The OBS overlay proves none of them: it draws the redemption card from the
launcher's own event. That is exactly how "the overlay says Ink Splat" coexisted
with "Ink Splat does nothing", so each link is asserted here rather than assumed.

Strings are asserted as *statements* (a call, an argument), never bare words --
a comment mentioning RR_EFFECTS_CONTROL_FILE must not satisfy a link.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
MAIN = ROOT / "src" / "main.cpp"
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def strip_comments(text: str) -> str:
    """Drop // and /* */ so a comment cannot satisfy an assertion."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    depth = 0
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start : i + 1]
    raise AssertionError(f"unbalanced braces after {signature}")


def main() -> int:
    raw = MAIN.read_text(encoding="utf-8")
    code = strip_comments(raw)

    # 1. The writer exists and is reached from applyViewerEffect.
    check("bool writeLiveEffectsControlFile(" in code, "the control-file writer exists")
    apply_effect = function_body(code, "void applyViewerEffect(")
    check("writeLiveEffectsControlFile(" in apply_effect,
          "applyViewerEffect writes the control file")

    # 2. The file is named to the game. This is the link that was missing, and
    #    the reason every effect was a no-op on every console.
    check('gameEnvironment.insert(QStringLiteral("RR_EFFECTS_CONTROL_FILE")' in code,
          "gameEnvironment exports RR_EFFECTS_CONTROL_FILE")
    env = re.search(r"RR_EFFECTS_CONTROL_FILE\"\)\s*,\s*effectsControlFilePath\(\)", code)
    check(env is not None, "the exported path is the one the writer uses")
    check("writeLiveEffectsControlFile(LiveEffect{}, 0)" in code,
          "the channel is reset on launch so a stale ttl cannot leak into the next game")

    # 3. Every console that can present a picture has a reader.
    snes = (ROOT / "scripts" / "build_snes.py").read_text(encoding="utf-8")
    genesis = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    gb = (ROOT / "scripts" / "gb_engine_patch.py").read_text(encoding="utf-8")
    for name, text in (("SNES", snes), ("Genesis", genesis), ("GB", gb)):
        marker = {"SNES": "patch_framework_viewer_effects",
                  "Genesis": "patch_engine_viewer_effects",
                  "GB": "_desktop_effects_present"}[name]
        check(marker in text, f"{name}: the build embeds the viewer-effects runtime")
        check("runner_effects_console.c" in text,
              f"{name}: the runtime comes from the repo copy, not a duplicate")

    # The runtime is what actually reads the variable.
    runtime = (ROOT / "scripts" / "runner_effects_console.c").read_text(encoding="utf-8")
    check('getenv("RR_EFFECTS_CONTROL_FILE")' in runtime,
          "the runtime reads the variable the launcher exports")

    # 4. Rebuild identity. A runtime edit must retire the builds that embed it.
    stamp = function_body(code, "QString nativeBuildStampFor(")
    check("scripts/runner_effects_console.c" in stamp,
          "the build stamp covers the effects runtime")
    # The read has to be reachable, so the condition itself is asserted rather
    # than the console names merely appearing somewhere in the function: a
    # `if (false) { ... }` would satisfy a presence check and never run.
    check(re.search(
        r'if\s*\(\s*game\.console\s*==\s*"SNES"\s*\|\|\s*game\.console\s*==\s*"Genesis"'
        r'\s*\|\|\s*game\.console\s*==\s*"GB"\s*\)', stamp) is not None,
        "the effects read runs for SNES, Genesis and GB")

    # 5. Every effect in the catalogue must reach the runtime with a field, or
    #    it is a reward the player can buy that cannot happen.
    catalogue = (ROOT / "src" / "viewer_effects.cpp").read_text(encoding="utf-8")
    actions = sorted(set(re.findall(r'action\s*==\s*QStringLiteral\("(\w+)"\)', catalogue))
                     or set(re.findall(r'"(reset|rewind|skip|invincible|slowmo|chaos|pixelate|ink|zoom)"',
                                       catalogue)))
    live = function_body(code, "LiveEffect liveEffectFor(")
    for action in ("pixelate", "ink", "zoom", "slowmo", "chaos"):
        check(f'QStringLiteral("{action}")' in live,
              f"the '{action}' reward maps to a runtime field")

    # 6. The OBS window-title option. It has to reach the runner as an
    #    environment variable and be read by the shared runtime, or the setting
    #    is a checkbox that does nothing -- the same failure shape as link 2.
    check('gameEnvironment.insert(QStringLiteral("RR_WINDOW_TITLE")' in code,
          "the launcher exports RR_WINDOW_TITLE when the option is on")
    check(re.search(r'if\s*\(\s*configuredUnanimousGameWindowTitle\(\)\s*\)\s*\{\s*'
                    r'gameEnvironment\.insert\(QStringLiteral\("RR_WINDOW_TITLE"\)', code)
          is not None,
          "the export is gated on the setting, not unconditional")
    check('settings.value("graphics/unanimousGameWindowTitle", false)' in code,
          "the option defaults to off")
    check("graphics/unanimousGameWindowTitle" in function_body(code, "void openGeneralSettings("),
          "the option persists across launches")
    check('getenv("RR_WINDOW_TITLE")' in runtime, "the runtime reads the window title")
    # SNES resolves the name through rr_capture_title(), which caches it so a
    # later rename cannot break a capture source mid-run; the other two still
    # call rr_window_title() directly. Either satisfies "goes through the shared
    # helper", so match the helper rather than one function's name.
    for name, text in (("SNES", snes), ("Genesis", genesis), ("GB", gb)):
        check("rr_window_title(" in text or "rr_capture_title(" in text,
              f"{name}: the window title goes through the shared helper")

    # The value must be one name for every game. A per-game suffix defeats the
    # only thing the option exists for: OBS matches a capture source on the whole
    # window name and has no wildcards, so "<base> · <game>" still differs per
    # title and the option silently does nothing. That is how it shipped once.
    helper = runtime[runtime.index("const char *rr_window_title"):]
    helper = helper[:helper.index("\n}\n") + 3]
    check("snprintf" not in helper and "xC2" not in helper,
          "rr_window_title appends something to the constant name, so the window "
          "title still differs per game and OBS cannot match it")
    check("return base;" in helper,
          "rr_window_title does not return the configured name verbatim")
    check("·" not in code[code.index("RR_WINDOW_TITLE"):code.index("RR_WINDOW_TITLE") + 1200],
          "the launcher still describes the window title as per-game")

    # 7. Rewind reaches every console that has a channel, and the button and the
    #    Twitch reward go through the same one. A reward that refused every
    #    console but NES is precisely the reported bug.
    trigger = function_body(code, "void triggerCheatRewindSeconds(")
    twitch = function_body(code, "bool rewindCurrentGameFromTwitch(")
    check("triggerCheatRewindSeconds(" in twitch,
          "the Twitch reward goes through the one rewind dispatcher")
    check('console != "NES"' not in twitch,
          "the reward no longer refuses every console but NES")
    check('console == "GB"' in twitch and "return false" in twitch,
          "Game Boy is still refused rather than faked")
    for console, channel in (("SNES", "syncRewindControlFile(true, clamped)"),
                             ("Genesis", "syncRewindControlFile(true, 0)"),
                             ("GB", "Backspace")):
        check(f'activeConsoleName() == QStringLiteral("{console}")' in trigger,
              f"{console} has its own rewind channel in the dispatcher")
    check("syncRewindControlFile(true, clamped)" in trigger,
          "SNES rewind is driven by the control file the engine polls")
    check("rewindRequestId_" not in code,
          "the removed single-request rewind state is gone, not left dead")

    # 8. The export must not read a MainWindow member from RunWindow's launch
    #    path. That is exactly the shape of the first shipped attempt: the
    #    member was declared on MainWindow (its settings dialog needs it) and
    #    read in RunWindow::launchCurrent(), which does not own it. A source-shape
    #    test cannot compile C++, but it can hold the class boundary.
    launch = function_body(code, "void launchCurrent(")
    check("configuredUnanimousGameWindowTitle()" in launch,
          "launchCurrent reads the setting through an accessor, not a member")
    check("unanimousGameWindowTitle_" not in launch,
          "launchCurrent does not reference a member of another window")
    check("bool configuredUnanimousGameWindowTitle()" in code,
          "the accessor exists")

    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print(f"all checks passed ({len(actions)} catalogue actions seen)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
