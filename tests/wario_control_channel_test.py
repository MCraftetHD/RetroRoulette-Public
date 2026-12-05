#!/usr/bin/env python3
"""A refused control write must be a log line, not silence.

Wario's Woods randomised rounds reached the launcher as a sequence of `cheat`
commands: hold $6291, poke $6292 to walk the game's own scene table, release the
hold once the round loads. Every one of them went out through `sendCheat()`,
which writes the request and never reads the answer. The runner answers each
one with `{ok:true, holds:...}` or `{ok:false, err:...}`, so a rejected command
was indistinguishable from an accepted one -- the launcher logged that it had
sent the write, the game ignored it, and the stage sat on the title screen.

That is the shape the report describes ("it starts and is playable, but nothing
happens"), and it is the one failure mode a user cannot see, because the
evidence never left the game process.

So this test pins three things about the control path:

  1. a verified send exists and reads the reply;
  2. Wario's Woods uses it for every command whose failure strands the round;
  3. the poll says why it stopped instead of returning silently.

It also pins the launch liveness probe, because a socket that connects and never
answers makes every game-specific automation look broken at once.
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
    code = strip_comments(MAIN.read_text(encoding="utf-8"))

    # 1. The verified send exists and actually inspects the reply.
    check("void sendVerifiedCheat(" in code, "a verified control send exists")
    verified = function_body(code, "void sendVerifiedCheat(")
    check('response.value("ok").toBool()' in verified,
          "the verified send reads the runner's ok flag")
    check('value("err")' in verified,
          "a refusal reports the runner's own reason")
    check("cheatRequestCallbacks_.insert(" in verified,
          "the verified send registers for the reply on the response path")
    check("QTimer::singleShot(" in verified,
          "a reply that never arrives is reported too, not silently dropped")

    # 2. Wario's Woods must not send a startup-critical command fire-and-forget.
    # Anchor on the launch branch itself, not the first mention of the title:
    # the target-label helper names it too, and a slice from there would reach
    # into Pac-Man's and Yoshi's Cookie's branches and assert about their sends.
    # The launch branch is the one that is followed by Dr. Mario's branch.
    marker = 'game.title == "Wario’s Woods" && stage.gameLevel >= 0'
    launch_at = -1
    for at in [m.start() for m in re.finditer(re.escape(marker), code)]:
        if '} else if (game.title == "Dr. Mario"' in code[at:]:
            launch_at = at
    if launch_at < 0:
        check(False, "Wario's Woods launch branch was not found at all")
        print(f"\n{len(FAILURES)} failure(s)")
        return 1
    wario_launch = code[launch_at:code.index('} else if (game.title == "Dr. Mario"', launch_at)]
    for command in ('"HOLD 6291 %1"', '"POKE 7B50 00"'):
        check("sendVerifiedCheat(" in wario_launch and command in wario_launch,
              f"the round hold sends {command} through the verified path")
    # No fire-and-forget send may appear in the Wario launch branch. Written so
    # the check cannot be satisfied by sendVerifiedCheat itself.
    fire_and_forget = re.findall(r"(?<!Verified)sendCheat\(", wario_launch)
    check(not fire_and_forget,
          "no Wario's Woods startup command bypasses the reply check")

    for command, why in (('"POKE 6292 04"', "the file-select poke"),
                         ('"POKE 6292 07"', "the round-select poke"),
                         ('"POKE 6292 17"', "the scene-17 start poke")):
        check(f"sendVerifiedCheat({command}" in code.replace(" ", " ") or
              f"sendVerifiedCheat({command}" in code,
              f"{why} is verified")

    release = code[code.index("ReleaseHoldAndArm"):]
    check('sendVerifiedCheat("UNHOLD 6291"' in release,
          "releasing the $6291 hold is verified, so a stranded hold is visible")

    # 3. The poll explains a stop rather than returning silently.
    poll = function_body(code, "void pollWarioMode(")
    check("return;" in poll, "the poll still returns early when idle")
    check('"launcher", true' in poll or "writeDiagnosticMessage(" in poll,
          "the poll reports why it stopped instead of returning silently")
    check("runner connection unavailable" in poll,
          "an unreachable socket is named as the reason")

    # 4. The launch probe proves the channel both ways before a stage relies on it.
    check('{"cmd", "ping"}' in code, "the runner is pinged at launch")
    probe = code[code.index('{"cmd", "ping"}'):]
    check("never answered a ping" in probe,
          "a connected socket that never answers is called out as a build problem")
    guarded = code.rindex("if (stage_ < stages_.size()) {", 0, code.index('{"cmd", "ping"}'))
    check(guarded > 0, "the launch probe does not index the stage list unguarded")

    if FAILURES:
        print(f"\n{len(FAILURES)} failure(s)")
        return 1
    print("\nall checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
