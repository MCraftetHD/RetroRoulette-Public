#!/usr/bin/env python3
"""Contract tests for build identities that embed the effects runtime.

Every console build copies `scripts/runner_effects_console.c` into the engine
tree it patches, and every console caches that patched tree so a title does not
re-pay for it on each build. The identity of that cached tree has to include the
runtime's *contents*, because the runtime is a file the patch functions read --
its bytes are invisible to any check that only looks at the patch code or at a
hand-maintained revision string.

That gap was real. `_patch_source_digest()` digested every
`patch_framework_*` function's source, and `stage_engine_source()` built its
stamp from a list of revision strings. Editing the runtime therefore changed
nothing that either console compared, so a warm cache kept serving the old
runtime and a fix to the ink and pixelate filters never reached a single SNES or
Genesis build. The Game Boy helper had the same shape: one revision string.

So this test checks, for each console:

  * the cache identity changes when the runtime's contents change;
  * it returns to the original value when the contents are restored (so the
    check is about contents, not about the act of touching a file).

If a console's tree is absent the file-content checks are skipped rather than
failed, because a source ZIP without submodules cannot build one anyway.
"""

from __future__ import annotations

import importlib.util
import pathlib
import shutil
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
RUNTIME = ROOT / "scripts" / "runner_effects_console.c"
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def load(module_name: str, path: pathlib.Path):
    spec = importlib.util.spec_from_file_location(module_name, path)
    module = importlib.util.module_from_spec(spec)
    sys.path.insert(0, str(ROOT / "scripts"))
    try:
        spec.loader.exec_module(module)
    finally:
        sys.path.pop(0)
    return module


def with_modified_runtime(action):
    """Run `action` with the runtime file edited, then restore it exactly.

    Restoring in a finally block matters: this file is a build input for every
    console, and leaving a marker in it would retire every cached build on the
    machine that ran the test.
    """
    original = RUNTIME.read_bytes()
    try:
        RUNTIME.write_bytes(original + b"\n/* identity probe */\n")
        return action()
    finally:
        RUNTIME.write_bytes(original)


def test_snes_cache_key_covers_runtime() -> None:
    if not (ROOT / "third_party" / "snesrecomp" / "runner" / "runner.cmake").is_file():
        print("SKIP no snesrecomp checkout, so the SNES cache key cannot be computed")
        return
    module = load("rr_build_snes", ROOT / "scripts" / "build_snes.py")

    before = module._patch_source_digest()
    after = with_modified_runtime(module._patch_source_digest)
    restored = module._patch_source_digest()

    check(before != after,
          "editing scripts/runner_effects_console.c does not change the SNES "
          "framework cache key, so a cached framework keeps serving the old "
          "runtime and an effects fix never reaches a SNES build")
    check(before == restored,
          "the SNES cache key did not return to its original value after the "
          "runtime was restored, so it is not a function of the contents")


def test_genesis_stamp_covers_runtime() -> None:
    module = load("rr_build_genesis", ROOT / "scripts" / "build_genesis.py")
    if not hasattr(module, "_console_effects_digest"):
        check(False, "scripts/build_genesis.py has no _console_effects_digest(), "
                     "so the staged engine stamp cannot see a runtime change")
        return

    before = module._console_effects_digest()
    after = with_modified_runtime(module._console_effects_digest)
    restored = module._console_effects_digest()

    check(before != after,
          "editing the effects runtime does not change the Genesis staged-engine "
          "digest, so a warm staged tree keeps the old runtime")
    check(before == restored, "the Genesis digest is not a function of contents")

    # And the stamp must actually include it, not merely have the helper.
    source = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    stamp = source[source.index("def stage_engine_source"):]
    stamp = stamp[:stamp.index("def ", 10)]
    check("_console_effects_digest()" in stamp,
          "stage_engine_source builds its stamp without _console_effects_digest(), "
          "so the digest exists but is never compared")


def test_gb_revision_covers_runtime() -> None:
    module = load("rr_gb_engine_patch", ROOT / "scripts" / "gb_engine_patch.py")
    if not hasattr(module, "EFFECTIVE_PATCH_REVISION"):
        check(False, "scripts/gb_engine_patch.py has no EFFECTIVE_PATCH_REVISION, "
                     "so the GB tree identity cannot see a runtime change")
        return

    base = module.EFFECTIVE_PATCH_REVISION
    edited = with_modified_runtime(module._console_effects_digest)
    restored = module._console_effects_digest()

    check(module.EFFECTIVE_PATCH_REVISION == base,
          "the GB effective revision is not stable across reads")
    check(edited != restored,
          "editing the effects runtime does not change the Game Boy tree "
          "identity, so a stale patched tree keeps the old runtime")
    check(base == f"{module.PATCH_REVISION}-{restored}",
          "EFFECTIVE_PATCH_REVISION does not actually carry the runtime digest")

    # build_gb.py must use the content-aware value, not the bare string.
    build_gb = (ROOT / "scripts" / "build_gb.py").read_text(encoding="utf-8")
    check("EFFECTIVE_PATCH_REVISION" in build_gb,
          "scripts/build_gb.py keys its caches on PATCH_REVISION rather than "
          "EFFECTIVE_PATCH_REVISION, so a runtime edit leaves a stale build "
          "looking current")


def test_runtime_is_a_single_shared_file() -> None:
    """All three consoles embed one file, so one fix reaches all of them."""
    for name in ("build_snes.py", "build_genesis.py", "gb_engine_patch.py"):
        source = (ROOT / "scripts" / name).read_text(encoding="utf-8")
        check("runner_effects_console.c" in source,
              f"{name} does not read scripts/runner_effects_console.c")


def main() -> int:
    test_snes_cache_key_covers_runtime()
    test_genesis_stamp_covers_runtime()
    test_gb_revision_covers_runtime()
    test_runtime_is_a_single_shared_file()

    if FAILURES:
        for failure in FAILURES:
            print(f"FAIL {failure}")
        print(f"effects_cache_identity_test: {len(FAILURES)} failure(s)")
        return 1
    print("effects cache identity ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
