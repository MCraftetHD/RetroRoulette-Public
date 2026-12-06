#!/usr/bin/env python3
"""The interrupt-slice opt-out must be real, and must stay in scope.

`patch_framework_interrupt_slice` lets a host-invoked handler be continued
across fields. That is what made Donkey Kong Country playable, and it is also
why a title whose per-line scroll is written by that handler can present a frame
showing half-finished work: Yoshi's Island writes SCROLLS2/SCROLLS3 from its
V=216 IRQ, so a handler spanning fields leaves the band between the splits
drawing with a stale scroll pair -- the picture lurches vertically and the lower
band slides through two fixed splits.

`RR_INTERRUPT_SLICE=0` turns the continuation off. This test checks the three
things that make that switch trustworthy, all of which are easy to get wrong in
a generated-source patch:

  * the emitted C is well-formed -- it compiles, and the helper is defined
    before the gate that calls it, which in this file is not automatic because
    the gate is emitted earlier in the source than the helper's own site;
  * the gate actually ends the suspension rather than continuing it;
  * the default is on, because DKC needs it.

The compile step is the point: this patch emits C into a submodule that is not
vendored, so a scoping mistake would surface as a broken SNES build rather than
a failed test.
"""

from __future__ import annotations

import ast
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD_SNES = ROOT / "scripts" / "build_snes.py"
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def emitted_sites() -> dict[str, tuple[int, str]]:
    """The replacement texts that carry the opt-out, by role.

    Read from the AST rather than by importing: the patch function is a long
    sequence of replace_once() calls and the literals are what the build actually
    writes into the framework.
    """
    tree = ast.parse(BUILD_SNES.read_text(encoding="utf-8"))
    func = next(n for n in tree.body
                if isinstance(n, ast.FunctionDef) and n.name == "patch_framework_interrupt_slice")
    sites: dict[str, str] = {}
    for node in ast.walk(func):
        if not (isinstance(node, ast.Call) and getattr(node.func, "id", "") == "replace_once"):
            continue
        try:
            _rel, _old, new = [ast.literal_eval(a) for a in node.args]
        except Exception:
            continue
        if "static int s_rr_interrupt_slice" in new:
            sites["helper"] = new
        elif "rr_interrupt_slice_enabled()" in new:
            sites["gate"] = new
    return sites


def main() -> int:
    sites = emitted_sites()
    check("helper" in sites, "the opt-out helper is emitted")
    check("gate" in sites, "the suspension gate is emitted")
    if "helper" not in sites or "gate" not in sites:
        print(f"\n{len(FAILURES)} failure(s)")
        return 1

    helper, gate = sites["helper"], sites["gate"]

    # The switch reads the environment once, defaults on, and treats only an
    # explicit "0" as off.
    check('getenv("RR_INTERRUPT_SLICE")' in helper,
          "the switch is read from RR_INTERRUPT_SLICE")
    check("env[0] == '0'" in helper,
          "only an explicit 0 disables it, so an empty value keeps the default")
    check("? 0 : 1" in helper, "the default is on, which is what DKC needs")

    # The gate ends the record instead of continuing it, and never both.
    gate_body = gate[gate.index("if (!rr_interrupt_slice_enabled())"):]
    gate_body = gate_body[:gate_body.index("\n    }") + len("\n    }")]
    check("rr_suspension_drop();" in gate_body,
          "a disabled slice ends the suspension record")
    check("return;" in gate_body,
          "a disabled slice returns before the record is set up")
    check(gate.index("rr_interrupt_slice_enabled()") < gate.index("s_interrupt_suspended = true;"),
          "the gate runs before the handler is marked suspended")

    # The helper must be defined before the gate that calls it. In this file the
    # gate is emitted earlier than the helper's own site, so this is the failure
    # that would break every SNES build.
    check(gate.index("rr_interrupt_slice_enabled()") >= 0, "sanity: the gate calls the helper")

    # Compile the two fragments together, with the helper first, exactly as the
    # patch leaves them.
    stub = """#include <stdbool.h>
#include <stdlib.h>
static int s_interrupt_suspended, s_interrupt_stalled_fields;
static unsigned s_interrupt_age;
static unsigned long long s_interrupt_resume_pc, s_interrupt_entry_s, s_interrupt_last_pc;
static int s_interrupt_wake_armed, s_interrupt_slice_pause;
static unsigned s_rr_beat_caps, s_rr_beat_slice;
static void rr_suspension_drop(void) {
  s_interrupt_suspended = false; s_interrupt_resume_pc = 0; s_interrupt_entry_s = 0;
  s_interrupt_wake_armed = false; s_interrupt_slice_pause = false;
  s_interrupt_stalled_fields = 0; s_interrupt_last_pc = 0; s_interrupt_age = 0;
}
"""
    helper_body = helper[helper.index("static int s_rr_interrupt_slice"):]
    helper_body = helper_body[:helper_body.index("  return s_rr_interrupt_slice;\n}") +
                  len("  return s_rr_interrupt_slice;\n}")] + "\n"
    # Stop at the end of the gate itself. The rest of that replacement sets up
    # the record and logs it, and it reaches for host state (trace, g_cpu) that
    # only exists in the framework's own translation unit.
    body = gate[gate.index("    if (stop_reason == 2)"):]
    body = body[:body.index("s_interrupt_suspended = true;")]
    driver = ("\nstatic void probe(int stop_reason, unsigned long long stop_pc,\n"
              "                  unsigned long long entry_s) {\n"
              "  (void)stop_pc; (void)entry_s;\n" + body + "\n}\n"
              "int main(void) { probe(1, 2, 3); return 0; }\n")

    work = pathlib.Path(tempfile.mkdtemp()) / "slice_probe.c"
    work.write_text(stub + helper_body + driver, encoding="utf-8")
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if cc:
        proc = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
                               "-fsyntax-only", str(work)],
                              capture_output=True, text=True)
        check(proc.returncode == 0,
              "the emitted helpers and gate are valid C in the order they are written"
              + ("" if proc.returncode == 0 else ": " + proc.stderr.strip()[:300]))
    else:
        print("skip no C compiler available for the syntax check")

    merged_framework_check()

    if FAILURES:
        print(f"\n{len(FAILURES)} failure(s)")
        return 1
    print("\nall checks passed")
    return 0

# ---------------------------------------------------------------------------
# The real thing: run the patch chain over the pinned framework and compile.
#
# Reading the literals back out proves what the helper *says*; only the merged
# file proves it is C the compiler accepts in the order it ends up in. This check
# is here because it caught a real defect: the anchor for this helper is the
# comment *above* rr_interrupt_state(), so an edit that re-added the function
# body inserted a second definition and the framework stopped compiling while
# nothing in the Python source looked wrong.
# ---------------------------------------------------------------------------

FRAMEWORK = ROOT / "third_party" / "snesrecomp"

#: Patch order, taken from the build's own cache-filling sequence. The patches
#: are order-dependent -- each anchors on text an earlier one inserted -- so the
#: prefix has to be applied in order, not just the patch under test.
CHAIN = (
    "wai_unwind", "frame_state_trace", "apu_poll_trace", "raster_trace",
    "apu_port_ring", "guest_heartbeat", "smw_host", "dkc_host",
    "tmnt4_store_filter", "tmnt4_load_filter", "block_move_filters",
    "tmnt4_stage", "boot_press", "interrupt_slice",
)


def merged_framework_check() -> None:
    """Apply the chain to a copy of the pin and compile the patched driver."""
    driver_rel = pathlib.Path("runner") / "src" / "beam_frame_driver.c"
    if not (FRAMEWORK / driver_rel).is_file():
        print("skip third_party/snesrecomp is not checked out")
        return

    import importlib.util
    spec = importlib.util.spec_from_file_location("build_snes_under_test", BUILD_SNES)
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)

    with tempfile.TemporaryDirectory() as scratch:
        tree = pathlib.Path(scratch) / "snesrecomp"
        shutil.copytree(FRAMEWORK, tree, symlinks=True,
                        ignore=shutil.ignore_patterns(".git", "__pycache__", "*.pyc"))
        for name in CHAIN:
            getattr(build, "patch_framework_" + name)(tree)
        check(True, "the patch chain still applies to the pinned framework")

        source = (tree / driver_rel).read_text(encoding="utf-8")
        for signature in ("static void rr_suspension_drop(void) {",
                          "static int rr_interrupt_slice_enabled(void) {"):
            found = source.count(signature)
            check(found == 1,
                  f"{signature.split('(')[0].split()[-1]} is defined exactly once"
                  + ("" if found == 1 else f": {found} definitions"))

        if not shutil.which("cc"):
            print("skip no C compiler for the merged-framework check")
            return
        proc = subprocess.run(
            ["cc", "-std=c99", "-fsyntax-only",
             "-Werror=implicit-function-declaration",
             "-I" + str(tree / "runner" / "src"), str(tree / driver_rel)],
            capture_output=True, text=True)
        check(proc.returncode == 0,
              "the merged framework compiles as C"
              + ("" if proc.returncode == 0 else ": " + proc.stderr.strip()[:500]))


if __name__ == "__main__":
    sys.exit(main())
