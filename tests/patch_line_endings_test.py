#!/usr/bin/env python3
"""Contract tests for keeping patch files byte-identical across platforms.

A `.patch` file is not text to be read, it is a byte-for-byte description of
another file. Git for Windows installs with core.autocrlf=true, which rewrites
text files to CRLF on checkout, and then every hunk fails to match because each
context line carries a trailing CR.

That is a real build break, not a hypothetical one. The pinned Sonic 2 tree
applies `cmake/gme-ym2612-dac.patch` with `git apply` while it configures:

    error: patch failed: gme/Vgm_Emu_Impl.h:54
    error: gme/Vgm_Emu_Impl.h: patch does not apply
    error: patch failed: gme/Vgm_Emu_Impl.cpp:106
    error: gme/Vgm_Emu_Impl.cpp: patch does not apply
    error: patch failed: gme/Vgm_Emu.cpp:263
    error: gme/Vgm_Emu.cpp: patch does not apply
    CMake Error at cmake/Sonic2CustomMusic.cmake:47 (message):
      Unable to apply the YM2612 DAC patch to the pinned Game_Music_Emu source

Two independent defences, because the two install paths differ:

  * a real git clone gets `.gitattributes` with "*.patch -text", which is the
    only thing that can stop the conversion happening at all;
  * a source ZIP carries no `.gitattributes` and no `.git`, so
    `scripts/build.py` normalizes patch line endings in the submodule trees it
    manages.

This test checks both, and checks the normalizer does not rewrite a patch that
is genuinely CRLF in its own right.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import pathlib
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def load_build_module():
    spec = importlib.util.spec_from_file_location("rr_build", ROOT / "scripts" / "build.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_gitattributes_keeps_patches_binary() -> None:
    attributes = ROOT / ".gitattributes"
    if not attributes.is_file():
        check(False,
              "no .gitattributes; a Windows checkout with core.autocrlf=true "
              "converts .patch files to CRLF and every patch application fails")
        return

    rules: list[tuple[str, set[str]]] = []
    for line in attributes.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        rules.append((parts[0], set(parts[1:])))

    patch_rules = [attrs for pattern, attrs in rules if pattern in {"*.patch", "*.diff"}]
    check(bool(patch_rules),
          ".gitattributes has no rule for '*.patch' or '*.diff', so git will "
          "convert patch files on a Windows checkout")
    for attrs in patch_rules:
        check("-text" in attrs or "binary" in attrs,
              f".gitattributes marks a patch pattern {sorted(attrs)}, which does "
              f"not disable end-of-line conversion; expected '-text'")


def test_normalizer_rewrites_autocrlf_patches() -> None:
    build = load_build_module()

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        lf = b"--- a/x\n+++ b/x\n@@ -1 +1 @@\n-a\n+b\n"

        # What git autocrlf produces: uniformly converted.
        (root / "converted.patch").write_bytes(lf.replace(b"\n", b"\r\n"))
        # Already correct.
        (root / "clean.patch").write_bytes(lf)
        # Genuinely CRLF content: CRLF and LF lines mixed, so git did not make it.
        (root / "mixed.patch").write_bytes(b"line1\r\nline2\nline3\n")
        # Nested, as the submodule trees are.
        (root / "cmake").mkdir()
        (root / "cmake" / "nested.patch").write_bytes(lf.replace(b"\n", b"\r\n"))
        # Not a patch: must be left alone.
        (root / "notes.txt").write_bytes(lf.replace(b"\n", b"\r\n"))

        # The helper reports what it rewrote; keep ctest output clean.
        original_root = build.ROOT
        build.ROOT = root
        captured = io.StringIO()
        try:
            with contextlib.redirect_stdout(captured):
                build._normalize_patch_line_endings(root)
        finally:
            build.ROOT = original_root

        check((root / "converted.patch").read_bytes() == lf,
              "the normalizer did not convert a CRLF patch back to LF, so the "
              "Sonic 2 build would still fail with 'patch does not apply'")
        check((root / "clean.patch").read_bytes() == lf,
              "the normalizer modified a patch that was already LF")
        check((root / "cmake" / "nested.patch").read_bytes() == lf,
              "the normalizer did not recurse into subdirectories, so a patch "
              "nested in the game tree would stay broken")
        check((root / "mixed.patch").read_bytes() == b"line1\r\nline2\nline3\n",
              "the normalizer rewrote a patch that is deliberately CRLF on some "
              "lines; only a uniform conversion is safe to undo")
        check((root / "notes.txt").read_bytes() == lf.replace(b"\n", b"\r\n"),
              "the normalizer touched a file that is not a patch")


def test_submodules_are_normalized_on_every_run() -> None:
    """The tree is already initialized when this matters, so it must not be
    inside the "only if a submodule is missing" branch."""
    source = (ROOT / "scripts" / "build.py").read_text(encoding="utf-8")
    call = source.find("_normalize_patch_line_endings(subdir)")
    check(call >= 0,
          "scripts/build.py never normalizes the submodule patch files, so a "
          "source ZIP on Windows keeps applying CRLF patches and failing")

    # It must run after the missing-submodule work and outside that guard: the
    # guard's body is what an already-initialized tree skips.
    guard = source.find("if missing_subdirs and auto_init:")
    check(guard >= 0 and call > guard,
          "the normalization runs before the submodule setup, so it would see "
          "an empty tree")


def main() -> int:
    test_gitattributes_keeps_patches_binary()
    test_normalizer_rewrites_autocrlf_patches()
    test_submodules_are_normalized_on_every_run()

    if FAILURES:
        for failure in FAILURES:
            print(f"FAIL {failure}")
        print(f"patch_line_endings_test: {len(FAILURES)} failure(s)")
        return 1
    print("patch line endings ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
