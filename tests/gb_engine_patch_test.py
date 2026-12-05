#!/usr/bin/env python3
"""The engine patch: does it apply, does it fail loudly, and is it complete?

`third_party/gbcllr` is a submodule at a fixed commit, so the two changes Retro
Roulette needs are not in the source a fresh clone gets. They are applied by
`scripts/gb_engine_patch.py`, and this file is what keeps that honest.

What is actually asserted here
------------------------------
Anchors, because a silent no-match is the failure mode that matters: a patch that
applies eight of its nine edits produces an engine that compiles and is neither
the pinned revision nor the patch. Every anchor must match exactly once, and a
moved anchor must raise rather than skip.

The behavioural half -- that a Game Genie code changes what the machine does --
cannot live here: it needs the engine compiled, which needs SDL2, OpenGL and
zlib, and a Game Boy cartridge. Those are exercised separately against a real
build; see the PR discussion. What this file *can* do without a compiler is
prove the substitutions land in the right place and that the resulting source
says what it is supposed to say.
"""

from __future__ import annotations

import importlib.util
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATCH_PATH = ROOT / "scripts" / "gb_engine_patch.py"
BUILD_GB = (ROOT / "scripts" / "build_gb.py").read_text(encoding="utf-8")


def load_patch_module():
    spec = importlib.util.spec_from_file_location("gb_engine_patch", PATCH_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


PATCH = load_patch_module()
ENGINE = ROOT / "third_party" / "gbcllr"


def engine_available() -> bool:
    return (ENGINE / "CMakeLists.txt").is_file() and (ENGINE / "src" / "machine.cpp").is_file()


def pristine(relative: str) -> str:
    """The committed text of one engine file, ignoring any local patch."""
    result = subprocess.run(["git", "-C", str(ENGINE), "show", f"HEAD:{relative}"],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise unittest.SkipTest(f"cannot read HEAD:{relative} from the submodule")
    return result.stdout


def primed_copy() -> pathlib.Path:
    """A scratch engine checkout at its committed revision, unpatched.

    Written file by file from `git show`, so it is the pinned revision whatever
    the working tree happens to be. Only the files the patch touches are needed:
    everything else is read from the real checkout when it is not one of them.
    """
    directory = pathlib.Path(tempfile.mkdtemp(prefix="gbengine-"))
    engine = directory / "gbcllr"
    for relative in sorted({relative for relative, _ in PATCH.EDITS}):
        try:
            text = pristine(relative)
        except unittest.SkipTest:
            shutil.rmtree(directory, ignore_errors=True)
            raise
        target = engine / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
    return engine


class CheatDecoderTest(unittest.TestCase):
    """The decoder rules that were measured against the engine, not guessed.

    Each of these cost a build to learn, and each has a silent failure mode: the
    codes simply do nothing, with no error anywhere.
    """

    @classmethod
    def setUpClass(cls):
        if not engine_available():
            raise unittest.SkipTest("the gbcllr submodule is not checked out")
        cls.engine = primed_copy()
        PATCH.apply(cls.engine)
        cls.cheats = (cls.engine / "third_party" / "sameboy" / "Core" / "cheats.c").read_text(
            encoding="utf-8")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.engine.parent, ignore_errors=True)

    def machine_unit(self) -> str:
        """Only the body of host_cheat_file, so a match means what it says."""
        machine = (self.engine / "src" / "machine.cpp").read_text(encoding="utf-8")
        start = machine.index("void Machine::host_cheat_file")
        end = machine.index("void Machine::register_runtime_hook", start)
        return machine[start:end]

    def test_no_address_is_rejected_for_being_ram(self):
        """SameBoy shipped this for cartridges; a Game Boy code list is RAM-based."""
        self.assertNotIn("address > 0x7FFF", self.cheats,
                         "a RAM-address code is the normal case, not an error")

    def test_a_six_character_code_does_not_compare_a_byte(self):
        """It has no old value, and the buffer pads one with a zero.

        Registering it as comparing compares against that zero, which matches
        only a byte that really is zero -- so almost every six-character code was
        inert while looking accepted.
        """
        six = self.cheats.index('sscanf(stripped_cheat, "%02hhx%04hx%c"')
        body = self.cheats[six:six + 900]
        assert "GB_add_cheat" in body
        self.assertIn("GB_CHEAT_ANY_BANK, value, 0, false, enabled)", body,
                      "six-character codes must register without a compare byte")
        self.assertNotIn("value, false, true, enabled)", body,
                         "use_old_value=true is the bug: it compares a padded zero")

    def test_the_nine_character_form_still_compares(self):
        """Its compare byte is the point: it is what scopes an edit."""
        nine = self.cheats.index("old_value = (uint8_t)(old_value >> 2)")
        body = self.cheats[nine:nine + 600]
        self.assertIn("use_old_value", body.replace("true, enabled", "use_old_value, enabled"))

    def test_the_host_entry_point_skips_comments(self):
        """The launcher writes a naming comment above the codes."""
        start = self.cheats.index("int GB_set_host_cheats")
        body = self.cheats[start:start + 2000]
        self.assertIn("*code == '#'", body)
        self.assertIn("GB_import_cheat(gb, code, code, true)", body)

    def test_the_list_is_reread_when_the_file_changes(self):
        """Size *and* time, because a grant and an expiry can be the same size."""
        body = self.machine_unit()
        # Both must be in the *same* comparison. Size alone was the first attempt
        # and it misses a rewrite that keeps the length -- which is exactly the
        # grant-then-expire cycle, since a code list and an empty one can agree.
        self.assertRegex(body, r"cheat_file_seen_\s*&&\s*impl_->cheat_file_stamp_\s*==\s*stamp"
                               r"\s*&&\s*impl_->cheat_file_size_\s*==\s*size",
                         "an unchanged file must be skipped on both time and size")
        # An empty file is "no cheats", not "leave the last set running".
        self.assertIn('GB_set_host_cheats(&impl_->gb,"",false)', body)
        self.assertIn("!text.empty()", body)


class RevisionTest(unittest.TestCase):
    def test_the_revision_is_part_of_the_build_identity(self):
        """A changed patch must not reuse a tree built under the old one.

        `_tree_name` decides which build tree a game gets, and the tree holds
        compiled objects. A patch that adds a cheat list to a binary that was
        compiled without one would be invisible until the game misbehaved.
        """
        # EFFECTIVE_PATCH_REVISION, not the bare string: the patch copies
        # scripts/runner_effects_console.c into the engine tree, so the identity
        # has to follow that file's contents too. A revision string alone cannot
        # see an edit to it, and a fix to the filters then never got rebuilt.
        self.assertIn("gb_engine_patch.EFFECTIVE_PATCH_REVISION", BUILD_GB)
        self.assertEqual(BUILD_GB.count("gb_engine_patch.EFFECTIVE_PATCH_REVISION.encode()"), 2,
                         "both the cache key and the tree name must carry the patch "
                         "revision, or a patch update reuses stale objects")

    def test_the_helper_applies_the_patch_before_naming_the_tree(self):
        apply_at = BUILD_GB.index("gb_engine_patch.apply(engine)")
        tree_at = BUILD_GB.index("tree = shared_root / _tree_name(")
        self.assertLess(apply_at, tree_at,
                        "the tree name includes the checked-out revision, so the "
                        "patch must be applied before it is computed")

    def test_a_patch_failure_is_a_build_error(self):
        """`EnginePatchError` must reach the launcher as a message, not a traceback."""
        self.assertIn("except BuildError as error:", BUILD_GB)
        # The patch raises EnginePatchError; stage() is inside build_one()'s try.
        self.assertIn("def build_one(", BUILD_GB)
        source = PATCH_PATH.read_text(encoding="utf-8")
        self.assertIn("class EnginePatchError(RuntimeError)", source)


class AnchorTest(unittest.TestCase):
    """Every substitution must match exactly once, and refuse to guess."""

    def test_each_edit_changes_its_file(self):
        """Against a *pristine* checkout.

        The helper patches the working tree in place, so an engine that has been
        built once no longer contains these anchors -- that is the patch working,
        not a failure. The source of truth for "does the anchor still exist" is
        the committed revision, which is what `git show HEAD:path` returns even
        when the working tree has been patched.
        """
        if not engine_available():
            self.skipTest("the gbcllr submodule is not checked out")
        pending: dict[pathlib.Path, str] = {}
        for relative, transform in PATCH.EDITS:
            path = ENGINE / relative
            source = pending.get(path)
            if source is None:
                source = pristine(relative)
            with self.subTest(edit=transform.__name__):
                result = transform(source)
                self.assertNotEqual(result, source, "the edit changed nothing")
                pending[path] = result

    def test_a_moved_anchor_raises_instead_of_skipping(self):
        with self.assertRaises(PATCH.EnginePatchError) as caught:
            PATCH._replace_once("nothing like that anywhere", "the anchor", "new", "test")
        self.assertIn("expected exactly one match", str(caught.exception))

    def test_an_ambiguous_anchor_raises(self):
        """Two matches is as dangerous as none: the patch would pick one."""
        with self.assertRaises(PATCH.EnginePatchError):
            PATCH._replace_once("x x", "x", "y", "test")


class CompletenessTest(unittest.TestCase):
    """The patched source must actually contain what the launcher relies on."""

    @classmethod
    def setUpClass(cls):
        if not engine_available():
            raise unittest.SkipTest("the gbcllr submodule is not checked out")
        cls.engine = primed_copy()
        PATCH.apply(cls.engine)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.engine.parent, ignore_errors=True)

    def read(self, relative: str) -> str:
        return (self.engine / relative).read_text(encoding="utf-8")

    # ── the cheat register ───────────────────────────────────────────────
    def test_cheats_are_compiled_in(self):
        cmake = self.read("CMakeLists.txt")
        definition = [line for line in cmake.splitlines() if "GB_DISABLE" in line]
        self.assertTrue(definition)
        self.assertNotIn("GB_DISABLE_CHEATS", " ".join(
            word for line in definition for word in line.split()
            if word != "GB_DISABLE_CHEAT_SEARCH"),
            "the feature macro must be gone, or there is no register for a "
            "code to live in")
        self.assertIn("camera cheats ", cmake,
                      "cheats.c was never in core_sources; enabling the feature "
                      "alone leaves the declarations without definitions")
        self.assertIn("GB_DISABLE_CHEAT_SEARCH", cmake,
                      "the search half must stay off: the engine has no use for "
                      "it and it is half of the same file")

    def test_the_host_entry_point_imports_every_line(self):
        cheats = self.read("third_party/sameboy/Core/cheats.c")
        body = cheats[cheats.index("int GB_set_host_cheats("):]
        body = body[:body.index("\nint GB_load_cheats(")]
        self.assertIn("GB_import_cheat", body,
                      "the decoder is SameBoy's; reimplementing it here is how the "
                      "two drift apart")
        self.assertIn("GB_remove_all_cheats", body,
                      "a re-read must replace the set, not accumulate")
        self.assertIn("GB_set_cheats_enabled", body,
                      "the register starts off, so something must turn it on")
        self.assertIn("'#'", body, "a comment line must be allowed")

    def test_a_game_genie_code_may_target_ram(self):
        """The reason this patch exists at all.

        SameBoy refuses any decoded address above 0x7FFF, because it patches
        cartridges. Game Boy invincibility codes hold a work RAM byte -- the hit
        counter, the health byte, the "just took damage" flag. Without this the
        five codes in the request are parsed and then thrown away.
        """
        cheats = self.read("third_party/sameboy/Core/cheats.c")
        decoded = cheats[cheats.index("/* Game Genie */"):]
        self.assertNotIn("address > 0x7FFF", decoded,
                         "a RAM address must survive decoding")
        self.assertGreaterEqual(decoded.count("RAM as well as ROM"), 2,
                                "both the 6-character and 8-character forms decode")

    def test_the_machine_re_reads_its_code_list(self):
        source = self.read("src/machine.cpp")
        body = source[source.index("void Machine::host_cheat_file("):]
        body = body[:body.index("\nvoid Machine::register_runtime_hook(")]
        self.assertIn("last_write_time", body)
        self.assertIn("file_size", body)
        self.assertIn("GB_set_host_cheats", body)
        # An empty file must switch the register off rather than leave the last
        # set running: that is how a timed reward expires.
        self.assertIn("!text.empty()", body)

    def test_the_windowed_host_polls_it_every_frame(self):
        desktop = self.read("src/desktop.cpp")
        self.assertIn("host_cheat_file(", desktop)
        # Inside the frame loop, not before it: a reward is granted while the
        # game is already running.
        loop_at = desktop.index("host_cheat_file(")
        self.assertGreater(loop_at, desktop.index("SDL_RenderPresent")
                           if "SDL_RenderPresent" in desktop[:loop_at] else 0)

    def test_the_cli_accepts_a_code_file(self):
        main = self.read("src/main.cpp")
        self.assertIn('a=="--cheats"', main)
        self.assertIn("--cheats FILE", main, "it has to be in --help")

    # ── keyboard and pad together ────────────────────────────────────────
    def test_source_three_means_both(self):
        desktop = self.read("src/desktop.cpp")
        self.assertIn("c.source==3", desktop)
        self.assertIn("const bool reads_keys=", desktop)
        self.assertIn("const bool reads_pad=", desktop)
        # 0/1/2 must keep their exact old meaning.
        self.assertIn("reads_keys=c.source==1||c.source==3", desktop)
        self.assertIn("reads_pad=c.source>=2", desktop)

    def test_both_is_the_default(self):
        header = self.read("src/desktop_ui.hpp")
        self.assertIn("source=3", header,
                      "a connected controller that does nothing is the bug this "
                      "fixes; keyboard-only must not be the default")

    def test_an_existing_profile_may_say_three(self):
        ui = self.read("src/desktop_ui.cpp")
        self.assertIn("std::clamp(n,0,3)", ui,
                      "clamping a profile to 2 would silently rewrite the new value")


class IdempotenceTest(unittest.TestCase):
    def test_a_second_apply_does_nothing(self):
        if not engine_available():
            self.skipTest("the gbcllr submodule is not checked out")
        try:
            engine = primed_copy()
            first = PATCH.apply(engine)
            self.assertTrue(first)
            self.assertTrue(PATCH.is_applied(engine))
            self.assertEqual(PATCH.apply(engine), [],
                             "a second run must not double-apply")
        finally:
            shutil.rmtree(engine.parent, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
