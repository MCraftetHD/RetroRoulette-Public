#!/usr/bin/env python3
"""The Game Boy launch path: does the launcher actually reach the GB builder?

Two defects shipped together and this test exists for both:

1. **`.gb` was not in the ROM picker.** The filter string went
   ``*.nes *.unf *.unif *.sfc *.smc *.bin *.md *.gen *.smd``, so a Game Boy
   cartridge was invisible in the import dialog. The scan-folder list and the
   "no files found" message were missing it too, which read as "there are no
   Game Boy ROMs here" rather than "this build cannot see them".

2. **A Game Boy cartridge was dispatched to the NES recompiler.**
   ``buildNative`` consulted ``console`` for SNES and Genesis and then fell
   through to the NES branch for *everything else*. A GB title therefore had a
   NESRecomp cycle project pointed at a Game Boy image, which failed at
   ``third_party/nesrecomp/runner/cyc/project.cmake`` and surfaced to the player
   as "This ROM may use an unsupported mapper or board" -- a true statement
   about an NES cartridge and a lie about a Game Boy one.

Both are read from the source rather than reviewed from memory, because both
are one missing line away from coming back. The profile half of this file is
parsed and re-implemented, not grepped: what matters is the content of
``desktop.cfg``, and that an existing one is edited rather than overwritten.
"""

from __future__ import annotations

import pathlib
import re
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
MAIN_CPP = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
BUILD_GB = (ROOT / "scripts" / "build_gb.py").read_text(encoding="utf-8")


def python_function_body(source: str, name: str) -> str:
    """The text of one Python function, by indentation (dedented top-level).

    `function_body` above is written for C++ and counts braces; an f-string in
    Python contains `{...}` and makes it return a fragment. Python's own
    structure is indentation, so use that instead of inventing a parser.
    """
    lines = source.splitlines()
    start = None
    for index, line in enumerate(lines):
        if re.match(rf"^def {re.escape(name)}\b", line):
            start = index
            break
    if start is None:
        raise ValueError(f"no top-level def {name} in the source")
    body = [lines[start]]
    for line in lines[start + 1:]:
        if line.strip() and not line.startswith((" ", "\t")):
            break
        body.append(line)
    return "\n".join(body)


def code_only(source: str) -> str:
    """Drop comments and string/char literals, keeping line structure.

    A name inside a comment or a string is not an identifier a compiler checks,
    and this test is only about identifiers. Keeping the newlines means a
    failure can still be read against the source.
    """
    out = []
    index = 0
    length = len(source)
    while index < length:
        char = source[index]
        if source.startswith("//", index):
            end = source.find("\n", index)
            index = length if end < 0 else end
            continue
        if source.startswith("/*", index):
            end = source.find("*/", index + 2)
            chunk = source[index:length if end < 0 else end + 2]
            out.append("\n" * chunk.count("\n"))
            index = length if end < 0 else end + 2
            continue
        if char in "\"'":
            quote = char
            index += 1
            while index < length:
                if source[index] == "\\":
                    index += 2
                    continue
                if source[index] == quote:
                    index += 1
                    break
                index += 1
            continue
        out.append(char)
        index += 1
    return "".join(out)


def function_body(source: str, signature: str) -> str:
    """The text of one C++ function, by brace matching from its signature."""
    start = source.index(signature)
    open_brace = source.index("{", start)
    depth = 0
    for index in range(open_brace, len(source)):
        char = source[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[open_brace:index + 1]
    raise AssertionError(f"unbalanced braces after {signature!r}")


class RomPickerTest(unittest.TestCase):
    """A Game Boy ROM has to be selectable before anything else can happen."""

    @staticmethod
    def default_filter() -> str:
        """The one bucket the dialog opens on, not the whole filter string.

        The Game Boy bucket could be added and still leave the dialog opening on
        a list without `.gb` -- which is the original defect wearing a
        different hat -- so this reads the first `;;`-separated group only.
        """
        body = function_body(MAIN_CPP, "void importRoms()")
        list_start = body.index("getOpenFileNames")
        quoted = body[list_start:].index('"')
        text = body[list_start + quoted + 1:]
        return text[: text.index(";;")]

    def test_default_filter_offers_gb(self):
        default = self.default_filter()
        self.assertIn("*.gb", default)
        self.assertIn("*.gbc", default)
        # And still offers every format that was already there.
        for extension in ("*.nes", "*.unf", "*.unif", "*.sfc", "*.smc",
                          "*.bin", "*.md", "*.gen", "*.smd"):
            with self.subTest(extension=extension):
                self.assertIn(extension, default)

    def test_filter_has_a_game_boy_bucket(self):
        body = function_body(MAIN_CPP, "void importRoms()")
        self.assertIn("Game Boy ROMs (*.gb *.gbc)", body)

    def test_scan_folder_finds_gb(self):
        body = function_body(MAIN_CPP, "void collectRomFilesInDirectory(")
        self.assertIn('QStringLiteral("gb")', body)
        self.assertIn('QStringLiteral("gbc")', body)

    def test_empty_sweep_names_gb(self):
        body = function_body(MAIN_CPP, "void scanRomFolder()")
        self.assertIn(".gb", body)
        self.assertIn(".gbc", body)


class BuildDispatchTest(unittest.TestCase):
    """`buildNative` must route GB to the GB builder and never to NES."""

    def test_gb_has_its_own_branch(self):
        body = function_body(
            MAIN_CPP,
            "void buildNative(const std::string& id, bool decompileOnly,")
        self.assertIn('if (game->console == "GB")', body)
        self.assertIn("buildNativeGameBoy(", body)

    def test_gb_branch_returns_before_the_nes_project(self):
        """Order is the whole point: the NES branch is the fallthrough."""
        body = function_body(
            MAIN_CPP,
            "void buildNative(const std::string& id, bool decompileOnly,")
        gb = body.index('if (game->console == "GB")')
        nes = body.index('nesrecompRoot() + "/runner/cyc/project"')
        self.assertLess(gb, nes,
                        "the GB branch must come before the NES project lookup, "
                        "or a Game Boy cartridge reaches NESRecomp again")

    def test_gb_builder_uses_the_gb_helper(self):
        body = function_body(MAIN_CPP, "void buildNativeGameBoy(")
        self.assertIn("/scripts/build_gb.py", body)
        self.assertIn("--projects-root", body)
        self.assertIn("--result", body)
        # Not "nesrecomp" as a word -- the comment above the function explains
        # the old misroute and must be allowed to say so -- but no code that
        # could reach the NES engine.
        self.assertNotIn("nesrecompRoot()", body)
        self.assertNotIn("runner/cyc", body)
        self.assertNotIn("cycle-nes", body)

    def test_gb_builder_reports_the_right_console(self):
        body = function_body(MAIN_CPP, "void buildNativeGameBoy(")
        self.assertIn("Game Boy native build directory: %1", body)

    def test_gb_build_fails_loudly_without_the_engine(self):
        body = function_body(MAIN_CPP, "void buildNativeGameBoy(")
        self.assertIn("gameboyRoot()", body)
        self.assertIn("Game Boy engine missing", body)

    def test_gb_build_rejects_a_foreign_engine_pin(self):
        """A helper pinned to another engine must not produce a build silently."""
        body = function_body(MAIN_CPP, "void buildNativeGameBoy(")
        self.assertIn('result.value("engine_ref")', body)
        self.assertIn("gameboyEngineRef()", body)


class LaunchPathTest(unittest.TestCase):
    """A GB stage launches the engine's windowed host, not a runner socket."""

    def test_launch_passes_window_rom_and_profile(self):
        launch = MAIN_CPP[
            MAIN_CPP.index('if (game.console == "GB") {\n            /* gbcllr takes its bindings'):
            MAIN_CPP.index("QString runtimeInvincibilityHolds;")
        ]
        for argument in ("--window", "--rom", "--profile"):
            with self.subTest(argument=argument):
                self.assertIn(f'QStringLiteral("{argument}")', launch)
        self.assertIn("prepareGameboyProfile(", launch)

    def test_no_debug_socket_is_opened_for_gb(self):
        self.assertIn(
            'debugConnectionEnabled_ = game.console != "SNES" && game.console != "GB"',
            MAIN_CPP)

    def test_gb_needs_no_nes_keybinds_file(self):
        body = function_body(
            MAIN_CPP,
            "bool prepareGamepadMappings(const rr::Game& game,")
        head = body[: body.index('if (game.console == "NES")')]
        self.assertIn('if (game.console == "GB") return true;', head)

    def test_rewind_does_not_promise_a_depth_the_engine_lacks(self):
        """gbcllr's ring is a fixed 300 frames; the depth control is not wired."""
        self.assertIn("hold Backspace in the game window (5s)", MAIN_CPP)


class FlavourTest(unittest.TestCase):
    """A GB build must be retired when its engine pin or helper changes."""

    def test_flavour_names_the_engine_pin_and_helper_revision(self):
        body = function_body(MAIN_CPP, "QString baseBuildFlavorFor(")
        self.assertIn('"gbcllr-%1-%2"', body)
        self.assertIn("gameboyEngineRef()", body)
        self.assertIn("gameboyBuildRevision()", body)

    def test_nes_patch_suffix_is_not_appended_to_gb(self):
        body = function_body(MAIN_CPP, "QString buildFlavorFor(")
        self.assertIn('game.console == "GB"', body)

    def test_helper_revision_is_read_from_the_helper(self):
        self.assertRegex(BUILD_GB, r'(?m)^_GB_BUILD_REVISION = "[^"]+"$')


class ProfileWriterTest(unittest.TestCase):
    """Parse `prepareGameboyProfile` and replay its logic.

    The engine owns `desktop.cfg`, so the two things that matter are that a
    fresh file states everything the roulette has an opinion about and that an
    existing file is edited -- a player's own bindings and palettes must survive
    a relaunch. Reviewing that by eye is how the wrong scancodes went in once
    already; this runs the shape of it.
    """

    GAME_VOLUME = 70

    @staticmethod
    def fresh_lines(volume: int, shortcuts: int) -> list[str]:
        source = function_body(MAIN_CPP, "bool prepareGameboyProfile(")
        block = source[source.index("lines = {"):]
        block = block[: block.index("};")]
        lines = []
        for match in re.finditer(r'QStringLiteral\("([^"]*)"\)', block):
            lines.append(match.group(1))
        # Two entries concatenate a value at runtime.
        lines = [line.replace("volume ", f"volume {volume} ")
                 if line.startswith("volume ") else line for line in lines]
        lines = [line.replace("shortcuts ", f"shortcuts {shortcuts} ")
                 if line.startswith("shortcuts ") else line for line in lines]
        return [line.rstrip() for line in lines]

    def test_fresh_profile_states_the_launcher_opinions(self):
        lines = self.fresh_lines(self.GAME_VOLUME, 1)
        joined = "\n".join(lines)
        self.assertTrue(lines[0].startswith("gbcllr-desktop "),
                        "gbcllr's loader does not check the header, but writing "
                        "it keeps the file honest about its format")
        for key in ("volume", "shortcuts", "skip_launcher"):
            with self.subTest(key=key):
                self.assertTrue(any(line.startswith(key + " ") for line in lines),
                                f"{key} missing from a fresh profile")
        self.assertIn(f"volume {self.GAME_VOLUME}", joined)
        self.assertIn("skip_launcher 1", joined)

    def test_fresh_profile_leaves_bindings_to_the_engine(self):
        """A scancode table here cannot be checked against the engine's SDL."""
        lines = self.fresh_lines(self.GAME_VOLUME, 1)
        self.assertFalse(any(line.startswith("keys ") for line in lines))
        self.assertFalse(any(line.startswith("shortcut_keys ") for line in lines))

    def test_fresh_profile_enables_colour(self):
        joined = "\n".join(self.fresh_lines(self.GAME_VOLUME, 1))
        # Palette 1 is gbcllr's "DMG" green; palette 0 is a pass-through.
        self.assertIn("presentation_enabled 1", joined)
        self.assertIn("presentation_palette 1", joined)

    def test_rewind_switch_follows_the_setting(self):
        for unlock, expected in ((True, "shortcuts 1"), (False, "shortcuts 0")):
            with self.subTest(expected=expected):
                joined = "\n".join(self.fresh_lines(self.GAME_VOLUME, int(unlock)))
                self.assertIn(expected, joined)

    def test_existing_profile_is_edited_not_overwritten(self):
        """The engine rewrites desktop.cfg; a launch must not stamp over it."""
        source = function_body(MAIN_CPP, "bool prepareGameboyProfile(")
        self.assertIn("QFileInfo::exists(path)", source)
        # The edit path must set, not replace, each managed key.
        self.assertIn('setLine(QStringLiteral("volume")', source)
        self.assertIn('setLine(QStringLiteral("shortcuts")', source)
        self.assertIn('setLine(QStringLiteral("skip_launcher")', source)
        # And it must append only keys that are absent.
        self.assertIn("lines << prefix + value;", source)

    def test_profile_is_keyed_per_cartridge(self):
        """Two cartridges must never share a battery save."""
        body = function_body(MAIN_CPP, "QString gameboyProfileDirectory(")
        self.assertIn('"/gameboy/"', body)
        self.assertIn("game.id", body)


class ScopeTest(unittest.TestCase):
    """Code added inside the launcher must only name identifiers in scope.

    This is here because a Game Boy branch in `triggerCheatRewindSeconds()`
    tested `rewindEnabled` -- a local of `launchCurrent()` and a parameter of
    `prepareGameboyProfile()`, neither of which is visible in that method. It
    compiled nowhere: the launcher had never been built against these changes,
    and 26 source-reading tests passed over it while the user's build stopped on
    it. Grepping for text cannot catch a name that does not exist; checking that
    every identifier a block introduces is declared in that block's own scope can.
    """

    #: Identifiers the GB additions are allowed to read from the enclosing
    #: class, the file scope, or their own parameters. Everything a GB block uses
    #: has to come from one of these three, and nothing else.
    #  Names that are members or parameters of the functions below, never
    #  locals of the functions that call them. `ok` is deliberately absent: it
    #  is a legal lambda parameter in these bodies and would be a false alarm.
    BOOLEAN_LOCALS = {"enabled", "paused", "muted", "normalize", "unlocked"}

    @staticmethod
    def parameters_of(signature: str) -> set[str]:
        """Parameter names from `void f(int a, const QString& b)`."""
        open_paren = signature.index("(")
        depth = 0
        for index in range(open_paren, len(signature)):
            if signature[index] == "(":
                depth += 1
            elif signature[index] == ")":
                depth -= 1
                if depth == 0:
                    inside = signature[open_paren + 1:index]
                    break
        else:
            raise ValueError(f"unbalanced parentheses in {signature!r}")
        names = set()
        depth = 0
        current = ""
        for char in inside + ",":
            if char in "<([":
                depth += 1
            elif char in ">)]":
                depth -= 1
            if char == "," and depth == 0:
                token = re.sub(r"=.*", "", current).strip()
                match = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*$", token)
                if match:
                    names.add(match.group(1))
                current = ""
            else:
                current += char
        return names

    def test_gb_rewind_branch_only_uses_the_member_flag(self):
        """The rewind gate belongs to the member, not to a missed local.

        `triggerCheatRewindSeconds` already refuses when `!rewindUnlocked_`, so a
        second lock check inside the GB branch would be both out of scope and a
        duplicate decision.
        """
        body = function_body(
            MAIN_CPP,
            "void triggerCheatRewindSeconds(int seconds, "
            "std::function<void(bool, const QString&)> callback) {")
        gb = body.index('activeConsoleName() == QStringLiteral("GB")')
        branch = body[gb: body.index("if (!isNesRunnerConnected())", gb)]
        self.assertNotIn("rewindEnabled", branch,
                         "rewindEnabled is not in scope here; rewindUnlocked_ "
                         "was already checked above")
        self.assertIn("rewindUnlocked_", body[:gb],
                      "the lock guard must still be before the console dispatch")

    def test_boolean_locals_in_added_blocks_are_declared_in_that_block(self):
        """Every bare boolean name a GB block reads must be declared there."""
        checked = 0
        for signature in (
            "void triggerCheatRewindSeconds(int seconds, "
            "std::function<void(bool, const QString&)> callback) {",
            "void requestRewindFromUi() {",
            "bool prepareGameboyProfile(const rr::Game& game, bool rewindEnabled, "
            "QString& error) {",
            "QString gameboyProfileDirectory(const rr::Game& game) {",
        ):
            try:
                body = function_body(MAIN_CPP, signature)
            except ValueError:
                continue  # signature drift is another test's own problem
            params = self.parameters_of(signature)
            code = code_only(body)
            for name in self.BOOLEAN_LOCALS - params:
                with self.subTest(signature=signature[:40], name=name):
                    self.assertIsNone(
                        re.search(rf"\b{re.escape(name)}\b", code),
                        f"{name} is not a parameter and not a member; it "
                        f"cannot be in scope here")
            checked += 1
        self.assertGreater(checked, 2)

    def test_free_functions_the_launcher_calls_are_defined_before_use(self):
        """A helper called from RunWindow must be defined above it."""
        class_at = MAIN_CPP.index("class RunWindow final")
        for function in ("gameboyProfileDirectory", "prepareGameboyProfile",
                         "gameboyRoot", "gameboyEngineRef",
                         "gameboyBuildRevision", "prepareGameboyProfile"):
            with self.subTest(function=function):
                defined = MAIN_CPP.index(f"QString {function}(") \
                    if f"QString {function}(" in MAIN_CPP else MAIN_CPP.index(f"bool {function}(")
                self.assertLess(defined, class_at,
                                f"{function} is called from RunWindow but "
                                f"defined after the class")


class HelperInvocationTest(unittest.TestCase):
    """The helper must drive programs, not the caller's python environment.

    `scripts/build_gb.py` used `sys.executable -m cmake`, which works only when
    the `cmake` *pip package* happens to be installed in the interpreter running
    the helper. The launcher runs it with the system python, where it is not:

        /usr/bin/python3: No module named cmake.__main__

    Every GB build failed on a normal machine while every build succeeded in the
    sandbox that had the module. These tests read the helper for that pattern,
    so it cannot come back.
    """

    def test_helper_does_not_run_cmake_as_a_python_module(self):
        self.assertNotIn('"-m", "cmake"', BUILD_GB,
                         "cmake is a program on PATH, not a module of the "
                         "interpreter the launcher happens to start")
        self.assertNotIn("-m", "cmake", BUILD_GB)

    def test_helper_resolves_cmake_from_path(self):
        body = python_function_body(BUILD_GB, "cmake_executable")
        self.assertIn("shutil.which(\"cmake\")", body)

    def test_helper_names_the_version_the_engine_needs(self):
        """gbcllr's CMakeLists requires 3.24; say so instead of failing inside."""
        body = python_function_body(BUILD_GB, "cmake_executable")
        self.assertIn("(3, 24)", body)
        self.assertIn("3.24", body)

    def test_missing_cmake_is_a_build_error_not_a_traceback(self):
        body = python_function_body(BUILD_GB, "cmake_executable")
        self.assertIn("raise BuildError(", body)

    def test_build_helper_uses_the_resolved_cmake_everywhere(self):
        """Configure and build must not disagree about which cmake they are."""
        self.assertEqual(BUILD_GB.count("cmake_executable(),"), 2,
                         "both the configure and the --build invocation must "
                         "call cmake_executable()")

    def test_helper_explains_a_missing_development_package(self):
        body = python_function_body(BUILD_GB, "explain_configure_failure")
        for package in ("SDL2", "ZLIB", "OpenGL"):
            with self.subTest(package=package):
                self.assertIn(package, body)
        # And it must reach the error the player actually sees.
        self.assertIn("explain_configure_failure(", BUILD_GB)


class BuildSpeedTest(unittest.TestCase):
    """A GB build must not pay for the engine's test suite or per-title engines.

    A fresh engine tree took about three and a half minutes and a build of six
    cartridges took that six times over. Two things caused it and both are cheap
    to reintroduce, so both are read from the source here:

    * the engine's own CTest executables -- about twenty of them, most of the
      build steps, none of the game -- and
    * one private engine tree per cartridge, when a tree's expensive part is the
      engine and a cartridge is a few seconds on top of it.
    """

    def test_engine_tests_are_not_built_for_a_player(self):
        body = python_function_body(BUILD_GB, "_configure_arguments")
        self.assertIn("-DBUILD_TESTING=OFF", body,
                      "the engine's test executables are most of the build and "
                      "none of the game")

    def test_arguments_are_a_list_not_a_shell_string(self):
        """A Windows path with a space is not an escaping puzzle."""
        body = python_function_body(BUILD_GB, "_configure_arguments")
        self.assertIn('"-S", str(tree)', body)
        self.assertIn('"-B", str(tree / "build")', body)
        self.assertNotIn("shell=True", BUILD_GB)

    def test_the_build_is_parallel_and_named_release(self):
        body = python_function_body(BUILD_GB, "_build_command")
        self.assertIn("os.cpu_count()", body,
                      "an unqualified -j 1 build is several times slower")
        self.assertIn('"--config", "Release"',
                      body + BUILD_GB)

    def test_the_result_names_the_tree_it_built(self):
        """A caller that writes outside the tree must know which tree it wrote."""
        body = python_function_body(BUILD_GB, "build_one")
        self.assertIn('"build_tree"', body)
        self.assertIn('"generated"', body)

    def test_cartridges_are_planned_by_sha_not_by_name(self):
        body = python_function_body(BUILD_GB, "plan_cartridges")
        self.assertIn("_load_tree_state", body)
        self.assertIn("_roms_by_sha256", body)
        self.assertIn("GB_TITLES", body)
        # The requested title is always present, and is the primary cartridge.
        self.assertIn("cartridges[title] = rom", body)

    def test_a_tree_is_keyed_to_the_engine_not_the_game(self):
        body = python_function_body(BUILD_GB, "_tree_name")
        self.assertIn("engine_revision(engine)", body)
        self.assertIn("_GB_BUILD_REVISION", body)
        self.assertIn("sys.platform", body,
                      "two platforms must not share cached object files")

    def test_a_slow_build_is_not_mistaken_for_a_dead_one(self):
        """Rebuilding the first title of a cold tree takes real minutes.

        The lock records its owner and, on POSIX, breaks a lock whose owner is
        gone instead of waiting out a timeout -- so a killed build does not block
        the next one, and a live one is never broken mid-write.
        """
        body = python_function_body(BUILD_GB, "_lock_owner_state")
        self.assertIn("os.kill(pid, 0)", body)
        self.assertIn("ProcessLookupError", body)
        self.assertIn('os.name == "nt"', body,
                      "os.kill(pid, 0) terminates on Windows; it must not run there")
        # A live owner must never be broken because the build is slow: age
        # decides only when the owner cannot be asked about.
        self.assertIn('return "alive"', body)
        self.assertIn('state == "unknown"', BUILD_GB)
        # TreeLock is a class, so the indentation helper does not apply; the
        # __init__ signature is the part that decides the timeout.
        self.assertIn("def __init__(self, tree: pathlib.Path, stale: int = 3600)", BUILD_GB,
                      "a lock timeout under a slow build's runtime is a bug")
        enter_at = BUILD_GB.index("    def __enter__(self) -> \"TreeLock\":")
        self.assertIn("_lock_owner_state", BUILD_GB[enter_at:enter_at + 3000])

    def test_a_shared_tree_never_drops_a_cartridge_it_still_has(self):
        """Sibling programs stay, so an older build keeps launching.

        Withdrawing a cartridge would be a reconfigure of the tree, which also
        moves play.json away from the title whose launcher script points at it.
        A tree that only grows is both cheaper and safer; --isolated is how a
        caller asks for a tree that holds one title.
        """
        body = python_function_body(BUILD_GB, "plan_cartridges")
        self.assertNotIn("pop(", body,
                         "a cartridge must not leave a shared tree implicitly")
        self.assertIn("_load_tree_state", body)

    def test_the_tree_is_locked_while_a_build_writes_it(self):
        self.assertIn("with TreeLock(tree)", BUILD_GB)
        body = python_function_body(BUILD_GB, "stage")
        self.assertIn("plan_cartridges(", body)

    def test_the_launcher_hands_the_helper_a_shared_root(self):
        body = function_body(MAIN_CPP, "void buildNativeGameBoy(")
        self.assertIn('"--shared-root", sharedRoot', body,
                      "without it every title gets its own engine tree again")
        self.assertIn('"/gb-engine-cache"', body)

    def test_every_cartridge_is_compiled_into_the_shared_runner(self):
        body = python_function_body(BUILD_GB, "_configure_arguments")
        self.assertIn("GBCLLR_ADDITIONAL_ROMS", body)
        self.assertIn("f\"-DGBCLLR_ROM={primary.resolve()}\"", body,
                      "the requested title must stay the primary cartridge, "
                      "which is the only one the engine applies a per-game "
                      "profile to")

    def test_a_superseded_engine_tree_is_removed(self):
        body = python_function_body(BUILD_GB, "prune_superseded_trees")
        self.assertIn("shutil.rmtree", body)
        self.assertIn("_TREE_LOCK", body,
                      "a tree another build is writing must be left alone")


class StaleBuildTest(unittest.TestCase):
    """A Game Boy build must be retired when the *engine* changes.

    The reported failure: cheat support landed, the library showed the existing
    builds as current with no UPDATE, and launching one exited 1 with
    "gbcllr: unknown option: --cheats". The identity that decides "is this build
    current" did not mention the engine patch, so nothing asked for a rebuild.
    """

    def test_the_identity_covers_the_engine_patch(self):
        body = function_body(MAIN_CPP, "QString gameboyBuildRevision()")
        self.assertIn("scripts/gb_engine_patch.py", body,
                      "the engine patch is part of what a GB build contains")
        self.assertIn("PATCH_REVISION", body)
        self.assertIn("_GB_BUILD_REVISION", body)

    def test_both_revisions_are_in_the_returned_string(self):
        body = function_body(MAIN_CPP, "QString gameboyBuildRevision()")
        self.assertIn("staging + QLatin1Char('+') + engine", body,
                      "the identity must differ when either revision moves")

    def test_reading_the_constant_is_a_start_of_line_match(self):
        """`PATCH_REVISION` is a prefix of nothing else, but `_GB_BUILD_REVISION`
        would also match a line that merely mentions it; anchors make the intent
        explicit."""
        body = function_body(MAIN_CPP, "QString helperScriptConstant(")
        self.assertIn("line.startsWith(name)", body)

    def test_the_stamp_covers_the_patch_script_too(self):
        body = function_body(MAIN_CPP, "QString nativeBuildStampFor(")
        # Read as a *file*, not as prose: the comment above mentions the name.
        self.assertIn('QFile patchScript(supportRoot() + "/scripts/gb_engine_patch.py")', body,
                      "hashing only build_gb.py let an engine edit leave a build "
                      "looking current")
        self.assertIn("digest.addData(patchScript.readAll())", body)
        self.assertIn('if (game.console == "GB") {', body)

    def test_the_revisions_really_differ_when_the_patch_moves(self):
        """Against the real files, the way the launcher reads them."""
        def constant(script, name):
            for line in script.read_text(encoding="utf-8").splitlines():
                if not line.startswith(name):
                    continue
                open_quote, close_quote = line.find('"'), line.rfind('"')
                if open_quote >= 0 and close_quote > open_quote:
                    return line[open_quote + 1:close_quote]
            return None
        staging = constant(ROOT / "scripts" / "build_gb.py", "_GB_BUILD_REVISION")
        engine = constant(ROOT / "scripts" / "gb_engine_patch.py", "PATCH_REVISION")
        self.assertTrue(staging and engine)
        self.assertNotEqual(f"{staging}+{engine}", staging,
                            "a build's identity must not equal the staging "
                            "revision alone, which is what shipped the bug")


class AutoAdvanceTest(unittest.TestCase):
    """A Game Boy stage must not start a detector that cannot work.

    The scene detector asks the runner for a screenshot over a debug socket.
    gbcllr is a recompiled console with no such socket, so the timer would poll
    nothing and the panel would blame the runner. Saying "clear manually" up
    front is the honest answer and is what the player sees.
    """

    def test_a_game_boy_stage_does_not_start_the_scene_detector(self):
        start = MAIN_CPP.index('if (experimentalAutoAdvance_ && game.title != "Tetris") {')
        chain = MAIN_CPP[start:start + 2600]
        gb = chain.index('game.console == "GB"')
        scene = chain.index("sceneAutoAdvanceTimer_.start();")
        self.assertLess(gb, scene,
                        "the Game Boy branch must be reached before the fallback")
        branch = chain[gb:scene]
        self.assertIn("clear manually", branch)
        self.assertIn("no Game Boy completion signal", branch)

    def test_the_text_does_not_blame_the_runner(self):
        """The old wording was written for a runner whose screenshot failed."""
        gb = MAIN_CPP.index("no Game Boy completion signal is verified")
        self.assertIn("clear manually", MAIN_CPP[gb:gb + 80])
        # The GB branch must not also have the *monitoring* claim appended.
        self.assertNotIn("Experimental scene auto-advance monitoring",
                         MAIN_CPP[gb:gb + 400])


class AccessControlTest(unittest.TestCase):
    """A method added to a class must not change who can reach its neighbours.

    This one is here because it happened. ``setOnTop`` was added next to
    ``syncAudioControllerFromSettings`` with a ``private:`` in front of it and a
    ``private:`` after it. That looked tidy and was wrong: the class was
    ``public:`` at that point, so the trailing specifier quietly made a dozen
    existing methods private, and the launcher stopped compiling. The compiler
    caught it; nothing here did.
    """

    def run_window_text(self) -> str:
        start = MAIN_CPP.index("class RunWindow final")
        # The class ends at the first closing brace in column zero after it.
        end = MAIN_CPP.index("\n};", start)
        return MAIN_CPP[start:end]

    def specifiers(self) -> list[str]:
        return [line.strip() for line in self.run_window_text().splitlines()
                if line.strip() in ("public:", "private:", "protected:")]

    def test_the_class_has_the_specifiers_it_always_had(self):
        """Pinned literally, so a new one is a deliberate edit.

        Order and count both matter: an access specifier applies to everything
        after it, so inserting one mid-class silently changes the meaning of
        every declaration below it.
        """
        self.assertEqual(self.specifiers(),
                         ["public:", "protected:", "private:"])

    def test_the_methods_the_launcher_calls_are_reachable(self):
        """Every one of these is called on activeRun_ from MainWindow."""
        body = self.run_window_text()
        # Index of the section each method lives in.
        sections = []
        for line in body.splitlines():
            sections.append(line)
        first_private = body.index("private:")
        for name in ["setOnTop", "syncAudioControllerFromSettings", "setAutoAdvanceEnabled",
                     "setInvincibilityOverride", "triggerCheatForceClear",
                     "triggerCheatRewindSeconds", "triggerCheatRawCommand",
                     "triggerCheatReadRam", "forceQuitRun", "isNesRunnerConnected",
                     "activeConsoleName", "activeGameTitle", "onPlayAgain",
                     "onOpenCheatMenu", "onAudioSettingsChanged"]:
            position = body.index(name)
            self.assertLess(position, first_private,
                            f"{name} is called on activeRun_ from MainWindow, so it "
                            f"must be reachable there; it is below the first private:")

    def test_every_method_called_on_another_instance_is_public(self):
        """The general form of the mistake, so a future one is caught too.

        For each of these classes, find the methods MainWindow calls on another
        instance and check the access specifier in effect where each is declared.
        This is what the compiler does -- and what it did here, which is why the
        build failed and nothing in this file did.
        """
        for class_name, members in self.member_access().items():
            called = {m for m in self.called_on_other_instances() if m in members}
            offenders = sorted(m for m in called if members[m] != "public")
            self.assertEqual(offenders, [],
                             f"{class_name}: called on another instance but not "
                             f"public -- adding an access specifier moved them")

    def called_on_other_instances(self) -> set[str]:
        found = set(re.findall(r"\bactiveRun_->(\w+)\s*\(", MAIN_CPP))
        found |= set(re.findall(r"\brun->(\w+)\s*\(", MAIN_CPP))
        found |= set(re.findall(r"\bactiveRun_->(\w+)\s*=\s*", MAIN_CPP))
        found |= set(re.findall(r"\brun->(\w+)\s*=\s*", MAIN_CPP))
        return found

    def member_access(self) -> dict[str, dict[str, str]]:
        """{class: {member: access}} for top-level members, depth-aware.

        Depth matters: an inline body contains calls that look like declarations
        if you read line by line, and the first version of this check did exactly
        that and reported nonsense.
        """
        result: dict[str, dict[str, str]] = {}
        for match in re.finditer(r"^class (\w+)[^;{]*\{$", MAIN_CPP, re.M):
            name = match.group(1)
            depth, index = 0, match.end() - 1
            while index < len(MAIN_CPP):
                if MAIN_CPP[index] == "{":
                    depth += 1
                elif MAIN_CPP[index] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                index += 1
            body = MAIN_CPP[match.end():index]
            access, members, inner = "private", {}, 0
            for line in body.splitlines():
                if inner == 0:
                    stripped = line.strip()
                    if stripped in ("public:", "private:", "protected:"):
                        access = stripped[:-1]
                        continue
                    declared = re.match(r"\s*(?:[\w:<>,\*&\s]+?)\b(\w+)\s*\(", line)
                    if declared:
                        members.setdefault(declared.group(1), access)
                inner = max(0, inner + line.count("{") - line.count("}"))
            result[name] = members
        return result

    def test_set_on_top_is_not_wrapped_in_its_own_section(self):
        body = self.run_window_text()
        neighbour = body.index("void syncAudioControllerFromSettings(")
        setter = body.index("void setOnTop(")
        self.assertLess(setter, neighbour)
        between = body[setter:neighbour]
        self.assertNotIn("private:", between,
                         "a specifier here makes the rest of the class private; "
                         "this is the exact mistake")
        self.assertNotIn("public:", between,
                         "the class is already public here, so this is redundant "
                         "and hides the mistake rather than fixing it")


class AlwaysOnTopTest(unittest.TestCase):
    """"Never keep any window above the game" must actually win.

    A window that stays on top is only pleasant until the player wants to read
    something behind it, so the option has to be a real override rather than a
    second checkbox with equal standing.
    """

    def test_there_is_an_option(self):
        self.assertIn("Never keep any window above the game", MAIN_CPP)
        self.assertIn('"graphics/neverOnTop"', MAIN_CPP)

    def test_it_overrides_the_panel_setting(self):
        body = function_body(MAIN_CPP, "bool configuredAnyWindowOnTop(")
        self.assertIn('settings.value("graphics/neverOnTop", false)', body)
        # The override must be consulted first, or it does not override.
        self.assertLess(body.index("neverOnTop"), body.index("runPanelOnTop"))
        self.assertIn("return false;", body)

    def test_nothing_else_asks_to_be_on_top(self):
        """The only Qt top-level flag in the app must go through the predicate.

        If a second call site appears, "never" stops being true and nobody would
        notice until a window refused to go behind the game.
        """
        # Count calls, not prose: the comment above the call names it too.
        calls = [line for line in MAIN_CPP.splitlines()
                 if "setWindowFlags(" in line and not line.strip().startswith(("*", "/*", "//"))]
        self.assertEqual(len(calls), 1, calls)
        self.assertIn("setOnTop", MAIN_CPP)
        self.assertIn("Qt::WindowStaysOnTopHint", function_body(MAIN_CPP, "void setOnTop("))

    def test_a_change_applies_without_a_restart(self):
        self.assertIn("activeRun_->setOnTop(configuredAnyWindowOnTop())", MAIN_CPP)

    def test_the_panel_survives_the_flag_change(self):
        """setWindowFlags() hides a window, so it must be shown again."""
        body = function_body(MAIN_CPP, "void setOnTop(")
        self.assertIn("wasVisible", body)
        self.assertIn("if (wasVisible) show();", body)


class VolumeAndInputTest(unittest.TestCase):
    """Two reported defects: no global volume, and a controller that did nothing.

    Both are one-line mistakes with a large effect, so both are read from the
    source rather than trusted to review.
    """

    def test_the_master_slider_reaches_a_game_boy_game(self):
        """The bug was writing the per-game boost *instead of* the master value.

        With the boost at its default 100%, the product is the master value and
        nothing else -- the old code wrote 100 every time, which is why moving
        the global slider did nothing at all.
        """
        profile = function_body(MAIN_CPP, "bool prepareGameboyProfile(")
        self.assertIn("configuredCueVolumePercent()", profile,
                      "the global slider must be one of the two factors")
        self.assertIn("configuredGameVolumePercent(", profile,
                      "and the per-game boost must still apply")
        self.assertIn("perceptualLinearVolume(", profile,
                      "the same curve as the other consoles, or 50% on GB is a "
                      "different loudness from 50% on NES")
        self.assertIn("configuredMasterMuted()", profile,
                      "the mute switch must silence a Game Boy game too")
        self.assertNotIn("std::clamp(configuredGameVolumePercent(qs(game.id)), 0, 100)",
                         profile,
                         "this is the old bug: the boost alone, clamped to 100")

    def test_the_profile_asks_for_keyboard_and_pad(self):
        profile = function_body(MAIN_CPP, "bool prepareGameboyProfile(")
        self.assertIn('QStringLiteral("source 3")', profile,
                      "the engine defaults to keyboard-only, which is why a "
                      "controller was ignored")
        self.assertIn('setLine(QStringLiteral("source")', profile,
                      "an existing profile must be corrected too, not only a "
                      "fresh one -- the reported player has one")

    def test_the_engine_reads_both_sources(self):
        """source 3 only means something because the engine patch adds it."""
        patched = (ROOT / "scripts" / "gb_engine_patch.py").read_text(encoding="utf-8")
        self.assertIn("c.source==3", patched)
        self.assertIn("reads_keys=c.source==1||c.source==3", patched)
        self.assertIn("reads_pad=c.source>=2", patched)


class GameboyCheatListTest(unittest.TestCase):
    """The Game Boy invincibility path: codes, a file, and an expiry."""

    def test_the_engine_is_started_with_a_code_list(self):
        self.assertIn('QStringLiteral("--cheats")', MAIN_CPP)
        self.assertIn("gameboyCheatListPath(game)", MAIN_CPP,
                      "the engine re-reads this file while the game runs")

    def test_an_empty_file_is_written_on_purpose(self):
        """An absent file is a stale state; an empty one is "no cheats"."""
        body = function_body(MAIN_CPP, "bool writeGameboyCheatList(")
        self.assertIn("invincible ? rr::gameGenieCodeList(game.title) : std::string()",
                      body)
        self.assertIn("writeGameboyCheatList(game, false, profileError)", MAIN_CPP,
                      "the launch path must write the empty list, so the engine "
                      "never starts against a file that is not there")

    def test_a_twitch_reward_can_grant_it(self):
        body = function_body(MAIN_CPP, "bool grantInvincibilityFromTwitch(")
        self.assertIn("isGameBoy()", body,
                      "without this branch the reward is refused for every GB title")
        self.assertIn("writeGameboyCheatList(game, true", body)

    def test_and_something_takes_it_away_again(self):
        """A grant with no expiry is a cheat the viewer paid for once, forever."""
        self.assertIn("expireGameboyInvincibility()", MAIN_CPP)
        body = function_body(MAIN_CPP, "void expireGameboyInvincibility(")
        self.assertIn("writeGameboyCheatList(game, false", body)
        self.assertIn("invincibilityUntil_", body)


class WindowsCompatibilityTest(unittest.TestCase):
    """The helper also runs on Windows, and two things there are unforgiving.

    A symlink needs a privilege, and Visual Studio is a multi-config generator.
    Neither can be tested from here, so both are held by name in the source.
    """

    def test_a_symlink_failure_falls_back_to_a_cmake_path(self):
        body = python_function_body(BUILD_GB, "_write_project")
        # NotImplementedError is what a Windows without developer mode raises;
        # catching only OSError would let it escape as a traceback.
        self.assertIn("NotImplementedError", body)
        arguments = python_function_body(BUILD_GB, "_configure_arguments")
        self.assertIn('f"-DGBCLLR_ROOT={engine.resolve()}"', arguments,
                      "the engine path must be passed, not only linked")

    def test_the_runner_name_carries_exe_on_windows(self):
        body = python_function_body(BUILD_GB, "_runner_name")
        self.assertIn('"gbcllr-run.exe"', body)
        self.assertIn('os.name == "nt"', body)

    def test_the_build_asks_for_the_release_config(self):
        self.assertIn('"--config", "Release"',
                      python_function_body(BUILD_GB, "_build_command"))

    def test_no_posix_only_module_is_imported(self):
        for module in ("fcntl", "pwd", "grp", "termios", "signal", "resource"):
            with self.subTest(module=module):
                self.assertNotRegex(BUILD_GB, rf"(?m)^\s*(import|from)\s+{module}\b")

    def test_the_tree_name_is_short_enough_for_windows_paths(self):
        """The tree sits under app data and CMake appends its own depth."""
        body = python_function_body(BUILD_GB, "_tree_name")
        self.assertIn("[:12]", body)


class SubmoduleTest(unittest.TestCase):
    """A fresh clone has to end up with an engine `gameboyRoot()` can find.

    This is the defect that replaced the last one. After the dispatch was fixed,
    every GB build failed with "The pinned gbcllr engine was not found", because
    `third_party/gbcllr` was in `.gitmodules` and in `scripts/build.py`'s spec
    table -- but it was never a *tracked gitlink*, so `git clone` did not create
    the directory and `--init-submodules` never fetched it. Two more faults sat
    behind that one: the launcher's engine path was never compiled in, and the
    nested-submodule hints were passed from the superproject, where the paths do
    not exist, so the init command failed with a pathspec error.
    """

    @staticmethod
    def git_index_output(*extra: str) -> str | None:
        """``git ls-files -s`` for this tree, or None when there is no index.

        Not every copy of this source is a checkout: the Windows setup accepts a
        ZIP, and a ZIP has no .git. ``git ls-files`` then exits 128 with "not a
        git repository" -- an environment fact, not a defect in the repo, so
        treating it as a test failure fails a Windows build for a property that
        cannot be observed there at all.

        None means "could not look". The caller skips, and says so loudly enough
        that a genuine "ran git, learned nothing" is still visible in the log.
        """
        try:
            result = subprocess.run(
                ["git", "-C", str(ROOT), "ls-files", "-s", *extra],
                capture_output=True, text=True)
        except OSError:
            return None
        if result.returncode != 0:
            return None
        return result.stdout

    def gitlink_paths(self) -> set[str] | None:
        output = self.git_index_output()
        if output is None:
            return None
        paths = set()
        for line in output.splitlines():
            parts = line.split()
            if len(parts) >= 4 and parts[0] == "160000":
                paths.add(parts[3])
        return paths

    def test_every_gitmodules_entry_is_a_tracked_gitlink(self):
        """`.gitmodules` alone initialises nothing; the index needs the gitlink."""
        gitmodules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
        declared = set(re.findall(r"^\s*path\s*=\s*(\S+)\s*$", gitmodules, re.M))
        self.assertIn("third_party/gbcllr", declared)
        tracked = self.gitlink_paths()
        if tracked is None:
            self.skipTest("no git index in this copy of the source (a source "
                          "ZIP has none), so gitlinks cannot be inspected")
        for path in sorted(declared):
            with self.subTest(path=path):
                self.assertIn(
                    path, tracked,
                    f"{path} is declared in .gitmodules but has no gitlink in the "
                    f"index, so a fresh clone never creates it")

    def test_gbcllr_gitlink_is_the_pinned_commit(self):
        output = self.git_index_output("--", "third_party/gbcllr")
        if output is None:
            self.skipTest("no git index in this copy of the source (a source "
                          "ZIP has none), so the gitlink cannot be inspected")
        result = output.split()
        pinned = re.search(r"RR_GBCLLR_REF\s+\"([0-9a-f]{40})\"",
                           (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
        self.assertEqual(result[1], pinned,
                         "the gitlink must be the revision RR_GBCLLR_REF names")

    def test_engine_path_is_compiled_into_the_launcher(self):
        """Defined but not passed through is the bug that hit RR_GBCLLR_REF."""
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('RR_GBCLLR_SOURCE_DIR="${GBCLLR_SOURCE_DIR}"', cmake)

    def test_init_submodules_includes_the_gb_engine(self):
        build = (ROOT / "scripts" / "build.py").read_text(encoding="utf-8")
        self.assertIn('"third_party" / "gbcllr"', build)
        # It must be in a table the init loop iterates, not merely mentioned.
        self.assertIn("optional_by_submodule", build)
        self.assertIn("required_by_submodule + optional_by_submodule", build)

    def test_nested_submodule_paths_are_relative_to_the_submodule(self):
        """The hints are used inside `git -C <submodule>`, not from the root.

        Passing them from the superproject produced
        `pathspec 'external' did not match any file(s) known to git`, so the
        engine's own submodules were never initialised.
        """
        build = (ROOT / "scripts" / "build.py").read_text(encoding="utf-8")
        start = build.index("def _init_nested(")
        end = build.index('print("+ Initializing missing', start)
        body = build[start:end]
        self.assertNotIn('"--", *nested', body,
                         "pathspecs are relative to the submodule and must not "
                         "be forwarded from the superproject")
        self.assertIn('"submodule", "update", "--init", "--recursive"', body)


class EnginePathAgreementTest(unittest.TestCase):
    """The three places that name the engine's marker file must agree."""

    MARKER = "cmake/GBCLLRGame.cmake"

    def test_launcher_and_helper_search_the_same_file(self):
        body = function_body(MAIN_CPP, "QString gameboyRoot()")
        self.assertIn(f'"/{self.MARKER}"', body)
        helper = (ROOT / "scripts" / "build_gb.py").read_text(encoding="utf-8")
        self.assertIn(self.MARKER, helper)

    def test_build_py_checks_the_same_file(self):
        # build.py composes the path with `Path /` parts, so the literal
        # "cmake/GBCLLRGame.cmake" never appears; the file name is the check.
        build = (ROOT / "scripts" / "build.py").read_text(encoding="utf-8")
        self.assertIn("GBCLLRGame.cmake", build)


class InstallTest(unittest.TestCase):
    """An installed launcher must be able to reach the GB helper and engine.

    The first version of the GB support was mergeable, compiled and correct on
    a source checkout, and useless from an install: `scripts/build_gb.py` was
    never in the install(FILES) list, and the engine was never installed at all,
    so `gameboyRoot()` would have returned empty on every real machine. Neither
    a build nor a ctest run says anything about that.
    """

    def test_helper_is_installed(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        # The list is multi-line now, so parse the statement rather than
        # assume it fits on one line.
        start = cmake.index("install(FILES\n  scripts/build_snes.py")
        end = cmake.index(")", start)
        statement = cmake[start:end]
        self.assertIn("scripts/build_snes.py", statement)
        self.assertIn("scripts/build_gb.py", statement)
        # The engine patch is applied at runtime from this file, so an install
        # that omits it builds cartridges with no cheat support at all.
        self.assertIn("scripts/gb_engine_patch.py", statement)
        # And the viewer-effects runtime every console runner embeds.
        self.assertIn("scripts/runner_effects_console.c", statement)

    def test_engine_is_installed(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('install(DIRECTORY "${GBCLLR_SOURCE_DIR}/" '
                      'DESTINATION share/retro-roulette/gbcllr', cmake)

    def test_engine_search_paths_match_the_install_destination(self):
        """`gameboyRoot()` looks where `install()` puts it."""
        body = function_body(MAIN_CPP, "QString gameboyRoot()")
        self.assertIn('"/share/retro-roulette/gbcllr"', body)
        # And it must not search for a different engine file than the one the
        # helper checks for, or a checkout would look absent.
        self.assertIn('"/cmake/GBCLLRGame.cmake"', body)


if __name__ == "__main__":
    unittest.main(verbosity=2)
