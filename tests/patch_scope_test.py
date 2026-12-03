#!/usr/bin/env python3
"""Pin the per-title patch scoping that replaced the console-wide revisions.

The property under test is the whole point of the change: editing one title's
patch must not invalidate any other title's native build. The inverse property
matters just as much -- a core patch must still invalidate everything, because
that is the guard rail the old revision provided and losing it silently is the
failure mode this project cannot afford.

Nothing here compiles anything: the registry is driven with stand-in patches
whose source text is supplied as a string, which is exactly how the real
helpers hand it over.
"""

from __future__ import annotations

import atexit
import json
import pathlib
import shutil
import tempfile
import threading
import time
import subprocess
import sys
import unittest

SCRIPTS = pathlib.Path(__file__).resolve().parent.parent / "scripts"
sys.path.insert(0, str(SCRIPTS))

import patch_scope as ps  # noqa: E402

DKC3 = "Donkey Kong Country 3: Dixie Kong’s Double Trouble! (USA)"
SMW = "Super Mario World"
YI = "Super Mario World 2: Yoshi’s Island"


#: Throwaway modules holding the stand-in patch bodies.
_TEMP_DIR = pathlib.Path(tempfile.mkdtemp(prefix="rr-patch-scope-"))
atexit.register(shutil.rmtree, _TEMP_DIR, True)


def function_with(body: str):
    """A real function object whose source is ``body``.

    ``inspect.getsource`` reads the source from the file the code was compiled
    from, so each patch body is written to its own throwaway module. That keeps
    the test honest: it exercises the same source-reading path the build helpers
    use, rather than a shortcut the helpers could never take.
    """
    module_path = _TEMP_DIR / f"patch_{len(list(_TEMP_DIR.iterdir()))}.py"
    module_path.write_text(
        "def patch(framework):\n" + "".join(f"    {line}\n" for line in body.splitlines()),
        encoding="utf-8")
    namespace: dict = {}
    exec(compile(module_path.read_text(encoding="utf-8"), str(module_path), "exec"),
         namespace)
    return namespace["patch"]


class ScopeDeclarationTests(unittest.TestCase):
    def test_core_is_the_default_spelling(self):
        self.assertIs(ps.normalise_scope(None), ps.CORE)
        self.assertIs(ps.normalise_scope(ps.CORE), ps.CORE)
        self.assertIs(ps.normalise_scope("core"), ps.CORE)

    def test_titles_are_sorted_and_deduplicated(self):
        self.assertEqual(ps.normalise_scope([YI, SMW, YI]), (SMW, YI))

    def test_a_bare_string_is_refused(self):
        """``[title]`` is easy to forget, and the mistake is silent."""
        with self.assertRaises(TypeError) as caught:
            ps.normalise_scope(SMW)
        self.assertIn("bare string", str(caught.exception))

    def test_an_empty_scope_is_refused(self):
        with self.assertRaises(ValueError):
            ps.normalise_scope([])


class RegistrationTests(unittest.TestCase):
    def registry(self, *patches):
        registry = ps.Registry("SNES", "deadbeef")
        for name, scope, revision, body in patches:
            registry.add(name, scope, revision, function_with(body))
        return registry

    def test_a_duplicate_name_is_refused(self):
        registry = self.registry(("one", ps.CORE, "v1", "return 0"))
        with self.assertRaises(ValueError) as caught:
            registry.add("one", ps.CORE, "v1", function_with("return 0"))
        self.assertIn("registered twice", str(caught.exception))

    def test_a_patch_with_no_scope_is_registered_core(self):
        registry = self.registry(("one", None, "v1", "return 0"))
        self.assertEqual(registry.patches[0].scope, ps.CORE)
        self.assertEqual(len(registry.applicable(SMW)), 1)


class FingerprintTests(unittest.TestCase):
    """The invalidation matrix: what moves when a patch changes."""

    def setUp(self):
        self.registry = ps.Registry("SNES", "pin")
        self.registry.add(
            "framework_core", ps.CORE, "v1",
            function_with("framework.write('apu.c', 1)"))
        self.registry.add(
            "dkc3_host", [DKC3], "v1",
            function_with("framework.write('dkc3.c', 1)"))

    def test_a_title_scoped_edit_moves_only_that_title(self):
        before = {title: self.registry.fingerprint(title) for title in (DKC3, SMW)}
        self.registry._patches.clear()
        self.registry.add(
            "framework_core", ps.CORE, "v1",
            function_with("framework.write('apu.c', 1)"))
        self.registry.add(
            "dkc3_host", [DKC3], "v1",
            function_with("framework.write('dkc3.c', 2)"))
        after = {title: self.registry.fingerprint(title) for title in (DKC3, SMW)}
        self.assertNotEqual(before[DKC3], after[DKC3])
        self.assertEqual(before[SMW], after[SMW],
                         "a DKC3-only change must not retire Super Mario World")

    def test_a_core_edit_moves_every_title(self):
        before = {title: self.registry.fingerprint(title) for title in (DKC3, SMW)}
        self.registry._patches.clear()
        self.registry.add(
            "framework_core", ps.CORE, "v1",
            function_with("framework.write('apu.c', 99)"))
        after = {title: self.registry.fingerprint(title) for title in (DKC3, SMW)}
        self.assertNotEqual(before[SMW], after[SMW])
        self.assertNotEqual(before[DKC3], after[DKC3])

    def test_a_revision_bump_still_invalidates(self):
        """The old lever has to keep working; people reach for it."""
        before = self.registry.fingerprint(DKC3)
        self.registry._patches.clear()
        self.registry.add(
            "framework_core", ps.CORE, "v2",
            function_with("framework.write('apu.c', 1)"))
        self.registry.add(
            "dkc3_host", [DKC3], "v1",
            function_with("framework.write('dkc3.c', 1)"))
        self.assertNotEqual(before, self.registry.fingerprint(DKC3))

    def test_whitespace_only_edits_do_not_invalidate(self):
        """Re-indenting a patch is not a behaviour change and costs an hour."""
        before = self.registry.fingerprint(SMW)
        self.registry._patches.clear()
        self.registry.add(
            "framework_core", ps.CORE, "v1",
            function_with("framework.write('apu.c', 1)   "))
        self.registry.add(
            "dkc3_host", [DKC3], "v1",
            function_with("framework.write('dkc3.c', 1)"))
        self.assertEqual(before, self.registry.fingerprint(SMW))

    def test_the_console_pin_is_part_of_every_fingerprint(self):
        other = ps.Registry("SNES", "a-different-pin")
        other.add("framework_core", ps.CORE, "v1",
                  function_with("framework.write('apu.c', 1)"))
        other.add("dkc3_host", [DKC3], "v1",
                  function_with("framework.write('dkc3.c', 1)"))
        self.assertNotEqual(self.registry.fingerprint(SMW), other.fingerprint(SMW))

    def test_a_game_with_no_applicable_patch_still_fingerprints(self):
        registry = ps.Registry("SNES", "pin")
        registry.add("dkc3_host", [DKC3], "v1", function_with("return 0"))
        value = registry.fingerprint(SMW)
        self.assertEqual(len(value), 16)
        self.assertEqual(value, registry.fingerprint(SMW))
        self.assertEqual(registry.applicable(SMW), [])

    def test_fingerprints_are_stable_across_registration_order(self):
        """Dict/JSON output must not depend on the order patches were added."""
        forward = ps.Registry("SNES", "pin")
        reverse = ps.Registry("SNES", "pin")
        bodies = [("a_patch", ps.CORE, "v1", "return 1"),
                  ("b_patch", ps.CORE, "v1", "return 2")]
        for name, scope, revision, body in bodies:
            forward.add(name, scope, revision, function_with(body))
        for name, scope, revision, body in reversed(bodies):
            reverse.add(name, scope, revision, function_with(body))
        self.assertEqual(forward.fingerprint(SMW), reverse.fingerprint(SMW))


class SectionTests(unittest.TestCase):
    """One function, several titles, independently invalidated."""

    # The markers live inside a C string literal, exactly as they do in the
    # real patch functions, which build the module source in a triple quote.
    BODY = "\n".join([
        'module = r"""',
        "shared = 1",
        "/* rr-scope: Donkey Kong Country 3: Dixie Kong’s Double Trouble! (USA) */",
        "dkc3 = 1",
        "/* rr-scope: Super Mario World 2: Yoshi’s Island */",
        "yi = 1",
        '"""',
    ])

    def registry(self, body: str) -> ps.Registry:
        registry = ps.Registry("SNES", "pin")
        registry.add("monolith", None, "v1", function_with(body))
        return registry

    def test_a_marker_makes_the_code_visible_only_to_that_title(self):
        registry = self.registry(self.BODY)
        identifiers = registry.describe([DKC3, YI, SMW])["games"]
        self.assertNotEqual(identifiers[DKC3]["patches"], identifiers[YI]["patches"])
        # SMW compiles only the base section.
        self.assertEqual(len(identifiers[SMW]["patches"]["monolith"]), 64)

    def test_editing_one_section_leaves_the_other_titles_alone(self):
        before = {title: self.registry(self.BODY).fingerprint(title)
                  for title in (DKC3, YI, SMW)}
        edited = self.BODY.replace("dkc3 = 1", "dkc3 = 2")
        after = {title: self.registry(edited).fingerprint(title)
                 for title in (DKC3, YI, SMW)}
        self.assertNotEqual(before[DKC3], after[DKC3])
        self.assertEqual(before[YI], after[YI])
        self.assertEqual(before[SMW], after[SMW])

    def test_editing_the_base_section_moves_every_title(self):
        before = {title: self.registry(self.BODY).fingerprint(title)
                  for title in (DKC3, YI, SMW)}
        edited = self.BODY.replace("shared = 1", "shared = 2")
        after = {title: self.registry(edited).fingerprint(title)
                 for title in (DKC3, YI, SMW)}
        self.assertNotEqual(before[DKC3], after[DKC3])
        self.assertNotEqual(before[YI], after[YI])
        self.assertNotEqual(before[SMW], after[SMW])

    def test_several_titles_can_share_one_marker(self):
        body = "\n".join([
            'module = r"""',
            "base = 1",
            f"/* rr-scope: {DKC3}; {SMW} */",
            "both = 1",
            '"""',
        ])
        registry = self.registry(body)
        self.assertEqual(len(registry.patches[0].sections), 2)
        before = registry.fingerprint(SMW)
        after = self.registry(body.replace("both = 1", "both = 2")).fingerprint(SMW)
        self.assertNotEqual(before, after)
        # Yoshi is not named, so it is untouched by the shared section.
        self.assertEqual(self.registry(body).fingerprint(YI),
                         self.registry(body.replace("both = 1", "both = 2")).fingerprint(YI))

    def test_a_marker_naming_no_titles_is_refused(self):
        with self.assertRaises(ValueError) as caught:
            self.registry('module = r"""\nbase = 1\n/* rr-scope: */\nmarked = 1\n"""')
        self.assertIn("at least one title", str(caught.exception))

    def test_markers_inside_c_string_literals_are_honoured(self):
        """The real patches build C source in triple-quoted strings."""
        body = "\n".join([
            'module = r"""/* header */',
            'shared code',
            '/* rr-scope: Donkey Kong Country 3: Dixie Kong’s Double Trouble! (USA) */',
            'dkc3 code',
            '"""',
        ])
        registry = self.registry(body)
        before = {title: registry.fingerprint(title) for title in (DKC3, SMW)}
        after = {title: self.registry(body.replace("dkc3 code", "dkc3 code 2"))
                 .fingerprint(title) for title in (DKC3, SMW)}
        self.assertNotEqual(before[DKC3], after[DKC3])
        self.assertEqual(before[SMW], after[SMW])


class RebuildReasonTests(unittest.TestCase):
    def setUp(self):
        self.registry = ps.Registry("SNES", "pin")
        self.registry.add("framework_core", ps.CORE, "v1", function_with("return 1"))
        self.registry.add("dkc3_host", [DKC3], "v1", function_with("return 2"))

    def test_a_first_build_has_a_reason(self):
        self.assertEqual(self.registry.rebuild_reasons(SMW, None), ["first build"])

    def test_names_the_patch_that_moved(self):
        previous = {patch.name: patch.identity_for(DKC3)
                    for patch in self.registry.applicable(DKC3)}
        self.registry._patches.clear()
        self.registry.add("framework_core", ps.CORE, "v1", function_with("return 1"))
        self.registry.add("dkc3_host", [DKC3], "v1", function_with("return 99"))
        self.assertEqual(self.registry.rebuild_reasons(DKC3, previous), ["dkc3_host"])

    def test_an_unchanged_build_has_no_reason(self):
        previous = {patch.name: patch.identity_for(SMW)
                    for patch in self.registry.applicable(SMW)}
        self.assertEqual(self.registry.rebuild_reasons(SMW, previous), [])


class DescriptionTests(unittest.TestCase):
    def test_describe_names_every_game_and_every_patch(self):
        registry = ps.Registry("SNES", "pin", "launcher-hint")
        registry.add("framework_core", ps.CORE, "v1", function_with("return 1"),
                     label="framework runtime")
        registry.add("dkc3_host", [DKC3], "v1", function_with("return 2"),
                     label="DKC3 host")
        payload = registry.describe([DKC3, SMW])
        self.assertEqual(payload["console"], "SNES")
        self.assertEqual(payload["launcher_hint"], "launcher-hint")
        self.assertEqual([p["name"] for p in payload["patches"]],
                         ["framework_core", "dkc3_host"])
        self.assertEqual(payload["patches"][1]["scope"], [DKC3])
        self.assertEqual(payload["patches"][1]["label"], "DKC3 host")
        # The description must be JSON, because the launcher reads it as JSON.
        self.assertEqual(set(json.loads(json.dumps(payload))["games"]), {DKC3, SMW})
        self.assertEqual(set(payload["games"][SMW]["patches"]), {"framework_core"})


class CatalogAgreementTests(unittest.TestCase):
    """A scope naming a title that does not exist would silently never apply.

    The three consoles each declare their titles in a different place (two Python
    tuples, one C++ table), so nothing at runtime notices a typo or a renamed
    game: the patch simply stops matching and the title keeps a stale binary.
    These tests read the catalog -- the single source of truth for titles -- and
    fail on any disagreement.
    """

    @staticmethod
    def catalog_titles(console: str) -> list[str]:
        import re  # noqa: PLC0415

        source = (pathlib.Path(__file__).resolve().parent.parent
                  / "src" / "rom_catalog.cpp").read_text(encoding="utf-8")
        body = source[source.index("static const std::vector<SupportedRom> catalog{"):
                      source.index("return catalog")]
        # Entries begin at a fixed indent, which is how the initialisers are
        # written; splitting on the nested genre braces would break them apart.
        starts = [match.start() for match in re.finditer(r'\n\s{8}\{"', body)]
        starts.append(len(body))
        titles = []
        for start, end in zip(starts, starts[1:]):
            chunk = body[start:end]
            found = re.search(r'"((?:[^"\\]|\\.)*)"\s*,\s*"(?:[^"\\]|\\.)*"', chunk)
            # Any console without an explicit name in this list defaults to NES,
            # so a new console must be added here or its titles are counted as
            # NES and every NES expectation breaks.
            console_match = re.search(r'"(SNES|Genesis|GB)"', chunk)
            if found and (console_match.group(1) if console_match else "NES") == console:
                titles.append(found.group(1).replace("\\'", "'"))
        return titles

    def test_the_snes_title_list_matches_the_catalog(self):
        import build_snes  # noqa: PLC0415

        catalog = self.catalog_titles("SNES")
        self.assertEqual(len(catalog), 25, catalog)
        self.assertEqual(list(build_snes.SNES_TITLES), catalog,
                         "SNES_TITLES drifted from src/rom_catalog.cpp")

    def test_the_genesis_title_list_matches_the_catalog(self):
        import build_genesis  # noqa: PLC0415

        catalog = self.catalog_titles("Genesis")
        self.assertEqual(len(catalog), 4, catalog)
        self.assertEqual(list(build_genesis.GENESIS_TITLES), catalog,
                         "GENESIS_TITLES drifted from src/rom_catalog.cpp")

    def test_the_nes_catalog_has_the_expected_titles(self):
        """The NES scope table is held to this list, so pin the list itself."""
        catalog = self.catalog_titles("NES")
        self.assertEqual(len(catalog), 17, catalog)

    def test_every_declared_scope_names_a_real_title(self):
        import build_snes  # noqa: PLC0415
        import build_genesis  # noqa: PLC0415

        for module, titles in ((build_snes, set(build_snes.SNES_TITLES)),
                               (build_genesis, set(build_genesis.GENESIS_TITLES))):
            for patch in module._snes_registry().patches if module is build_snes \
                    else module._genesis_registry().patches:
                if patch.scope is ps.CORE:
                    continue
                for title in patch.scope:
                    with self.subTest(patch=patch.name, title=title):
                        self.assertIn(title, titles,
                                      f"{patch.name} is scoped to a title the "
                                      f"catalog does not have: {title!r}")

    def test_nes_scopes_name_real_titles(self):
        """The NES table is C++, so it is read as text rather than executed."""
        import re  # noqa: PLC0415

        source = (pathlib.Path(__file__).resolve().parent.parent
                  / "src" / "runner_patch_scope.cpp").read_text(encoding="utf-8")
        catalog = set(self.catalog_titles("NES"))
        # Every quoted string inside a {} that follows a "title" key.
        for match in re.finditer(r'"([^"]+)"\}', source):
            title = match.group(1).replace("\\'", "'")
            with self.subTest(title=title):
                self.assertIn(title, catalog,
                              f"runner_patch_scope.cpp names a title the catalog "
                              f"does not have: {title!r}")


class LauncherSourceTests(unittest.TestCase):
    """Cheap guard rails for the launcher half, which needs Qt to compile.

    There is no Qt in every environment that runs these tests, so the launcher's
    per-title-scope code cannot always be compiled here. These checks are not a
    substitute for that build; they pin the two mistakes that broke it once:

    * `rr::Game::console` and `rr::Game::title` are `std::string`, not QString, so
      they cannot be passed to a `const QString&` parameter or have
      `.toStdString()` called on them;
    * a lambda that captures `gameId` does not have `game`, so the game must be
      resolved again from the id it does capture.
    """

    MAIN = pathlib.Path(__file__).resolve().parent.parent / "src" / "main.cpp"

    def source(self) -> str:
        return self.MAIN.read_text(encoding="utf-8")

    def test_qstring_fields_are_converted_explicitly(self):
        import re  # noqa: PLC0415

        source = self.source()
        # Anything handing a Game field to a QString parameter must go through
        # qs(). `.toStdString()` on a std::string is the other half of the bug.
        for match in re.finditer(r"game\.(?:console|title)\.toStdString\(\)", source):
            self.fail(f"Game fields are std::string already: {match.group(0)}")
        for match in re.finditer(r"patchDescription\(game\.console\)", source):
            self.fail(f"patchDescription takes QString: {match.group(0)}")

    def test_every_build_flavour_keys_to_the_fingerprint(self):
        source = self.source()
        self.assertIn("patchFingerprintFor(game)", source)
        # The NES flavour must append it, or player-scoped steps would not move
        # that title's build at all.
        self.assertIn('QStringLiteral("-patches-")', source)

    def test_the_console_wide_revision_is_not_a_gate_for_snes_or_genesis(self):
        """Keeping it would restore "one bump retires everything".

        The check names the consoles it covers, because SNES and Genesis are not
        the only ones whose flavour is authoritative: a Game Boy build carries
        its engine pin and helper revision in the flavour too, and gating it on
        a version string would be the same mistake in a fourth place. Matching
        the literal ``return true;`` after that exact condition is what makes the
        assertion about the gate rather than about how many consoles the line
        happens to list.
        """
        source = self.source()
        self.assertRegex(
            source,
            r'if \(game\.console == "SNES" \|\| game\.console == "Genesis"'
            r'(?: \|\| game\.console == "GB")?\) return true;')

    def test_the_nes_build_path_does_not_reference_a_missing_result(self):
        """The NES completion lambda has no helper result payload."""
        source = self.source()
        index = source.index("patchIdentitiesFor(*builtGame, QJsonObject())")
        preceding = source[max(0, index - 6000):index]
        self.assertNotIn("QJsonObject result", preceding,
                         "the NES path has no `result` in scope")


class LauncherAgreementTests(unittest.TestCase):
    """The launcher's expectation must equal what a build reports.

    This is the failure that made every Genesis build refuse to be recorded: the
    launcher asked each helper for its fingerprints, but passed one console-wide
    engine pin to Genesis, whose titles are each staged from their own pin. The
    launcher and the helper then disagreed on every Sonic title, and the guard
    that exists to stop a stale binary would not let a correct one be saved
    either.

    So the test reconstructs *the launcher's* argv -- including the per-title
    ``--engine-refs`` a Genesis describe needs -- and compares its answer with
    what the build helper reports for the same title. Two code paths producing
    one number is the property; a compile check cannot see it.
    """

    # src/main.cpp's genesisTitles() + genesisEngineRefFor(), read from source so
    # the test notices if either list drifts.
    def launcher_genesis_refs(self) -> list[tuple[str, str]]:
        import re  # noqa: PLC0415

        main = (pathlib.Path(__file__).resolve().parent.parent
                / "src" / "main.cpp").read_text(encoding="utf-8")
        titles_block = main[main.index("QStringList genesisTitles() {"):
                            main.index("QString genesisEngineRefFor(const QString& title) {")]
        titles = re.findall(r'QStringLiteral\("((?:[^"\\]|\\.)*)"\)', titles_block)
        refs = {}
        ref_fn = main[main.index("QString genesisEngineRefFor(const QString& title) {"):]
        ref_fn = ref_fn[:ref_fn.index("\n}\n")]
        # Each branch: an if-chain naming one or more titles then a ref macro.
        for chunk in re.split(r'\n    if \(', ref_fn)[1:]:
            named = re.findall(r'title == QStringLiteral\("((?:[^"\\]|\\.)*)"\)', chunk)
            macro = re.search(r'return QStringLiteral\((RR_[A-Z0-9_]+)\)', chunk)
            fallback = re.search(r'return QStringLiteral\("([0-9a-f]{40})"\)', chunk)
            if not named:
                continue
            value = ("macro", macro.group(1)) if macro else ("literal", fallback.group(1))
            for title in named:
                refs[title] = value
        self.assertTrue(titles, "could not read genesisTitles() from main.cpp")
        self.assertTrue(refs, "could not read genesisEngineRefFor() from main.cpp")
        return [(title, refs[title]) for title in titles]

    def cmake_setting(self, name: str) -> str:
        import re  # noqa: PLC0415

        cmake = (pathlib.Path(__file__).resolve().parent.parent
                 / "CMakeLists.txt").read_text(encoding="utf-8")
        found = re.search(rf'set\({name} "([0-9a-f]{{40}})"\)', cmake)
        self.assertIsNotNone(found, f"{name} is not pinned in CMakeLists.txt")
        return found.group(1)

    def resolved_ref(self, key) -> str:
        kind, value = key
        return value if kind == "literal" else self.cmake_setting(value)

    def test_the_launcher_and_the_build_helper_agree_on_every_genesis_title(self):
        import build_genesis  # noqa: PLC0415

        refs = self.launcher_genesis_refs()
        arguments = [sys.executable, str(SCRIPTS / "build_genesis.py"), "--describe"]
        for title, key in refs:
            arguments += ["--engine-refs", f"{title}={self.resolved_ref(key)}"]
        described = json.loads(subprocess.run(arguments, capture_output=True,
                                              text=True, check=True, timeout=300).stdout)

        for title, key in refs:
            with self.subTest(title=title):
                # What the launcher expects.
                expected = described["games"][title]["fingerprint"]
                # What a real build reports: the helper fingerprints with the
                # single --engine-ref it was actually given.
                reported = json.loads(subprocess.run(
                    [sys.executable, str(SCRIPTS / "build_genesis.py"), "--describe",
                     "--engine-ref", self.resolved_ref(key)],
                    capture_output=True, text=True, check=True, timeout=300).stdout
                )["games"][title]["fingerprint"]
                self.assertEqual(expected, reported,
                                 f"{title}: launcher and build helper disagree")

    def test_the_launcher_passes_per_title_refs_for_genesis(self):
        """The agreement test above is only as good as this argv being real.

        Reconstructing the argv in a test proves the *helper* agrees with a
        correctly-formed request; it cannot see the launcher sending a different
        one, which is exactly how this broke. So pin the argv itself: Genesis
        describe must send one ``--engine-refs`` per title and must not fall
        back to the single console-wide ``--engine-ref``.
        """
        main = (pathlib.Path(__file__).resolve().parent.parent
                / "src" / "main.cpp").read_text(encoding="utf-8")
        body = main[main.index("PatchDescription& patchDescription(const QString& console) {"):]
        body = body[:body.index("\n}\n")]
        self.assertIn("--engine-refs", body,
                      "Genesis describe must send per-title engine pins")
        self.assertNotIn('"--engine-ref"', body,
                         "Genesis describe must not send one console-wide pin: "
                         "each title is staged from its own")
        # It must drive the argument list from the title list, not a literal.
        self.assertIn("genesisTitles()", body)
        self.assertIn("genesisEngineRefFor(title)", body)

    def test_the_launcher_title_list_matches_the_helpers(self):
        import build_genesis  # noqa: PLC0415

        described_titles = [title for title, _ in self.launcher_genesis_refs()]
        self.assertEqual(described_titles, list(build_genesis.GENESIS_TITLES),
                         "genesisTitles() in main.cpp drifted from the helper")

    def test_snes_needs_no_per_title_ref(self):
        """Every SNES title shares one framework pin, so one ref is right there."""
        import build_snes  # noqa: PLC0415

        described = json.loads(subprocess.run(
            [sys.executable, str(SCRIPTS / "build_snes.py"), "--describe",
             "--framework-ref", "80a41241e39bfffd384506fbe7ca65b386e03050"],
            capture_output=True, text=True, check=True, timeout=300).stdout)
        for title, game in described["games"].items():
            with self.subTest(title=title):
                self.assertEqual(game["ref"], "80a41241e39bfffd384506fbe7ca65b386e03050")

    def test_genesis_titles_name_unique_engine_pins_where_they_should(self):
        """Sonic 2's pin must not be reused by Sonic 3, or a fix would not move it."""
        refs = dict(self.launcher_genesis_refs())
        resolved = {title: self.resolved_ref(key) for title, key in refs.items()}
        self.assertNotEqual(resolved["Knuckles in Sonic 2"],
                            resolved["Sonic 3 & Knuckles"])
        self.assertNotEqual(resolved["Sonic the Hedgehog"],
                            resolved["Sonic 3 & Knuckles"])
        # Sonic 3 and S3&K really do share one engine pin; that is upstream's choice.
        self.assertEqual(resolved["Sonic 3 & Knuckles"],
                         resolved["Sonic the Hedgehog 3"])


class SourceAssertionTests(unittest.TestCase):
    """Every string core_test greps for must still exist in the file it names.

    `tests/core_test.cpp` pins this project's diagnostics by searching the patch
    sources for exact fragments -- format strings, message wording, the shape of
    a guard. That catches real regressions, but it has one failure mode of its
    own: rewrite a message and the assertion keeps passing its own compile while
    failing at run time, in a test that needs a real Qt build to run at all.

    That is exactly what happened once: `-75` rewrote the `-74` jump report to
    name the jump's own address, and the `-74` assertion went stale. ctest found
    it on the user's machine rather than here. This check runs in a second and
    in any environment, so the next one is caught before it ships.
    """

    ROOT = pathlib.Path(__file__).resolve().parent.parent

    SOURCES = {
        "buildSnes": "scripts/build_snes.py",
        "buildGenesis": "scripts/build_genesis.py",
        "mainCpp": "src/main.cpp",
    }

    def test_every_positive_assertion_names_text_that_exists(self):
        import re  # noqa: PLC0415

        cpp = (self.ROOT / "tests" / "core_test.cpp").read_text(encoding="utf-8")
        sources = {name: (self.ROOT / path).read_text(encoding="utf-8")
                   for name, path in self.SOURCES.items()}
        pattern = re.compile(
            r'check\((buildSnes|buildGenesis|mainCpp)\.find\("'
            r'((?:[^"\\]|\\.)*)"\) != std::string::npos\)')
        checked = 0
        for match in pattern.finditer(cpp):
            checked += 1
            needle = match.group(2).replace('\\"', '"').replace("\\\\", "\\")
            # assertTrue, not assertIn: assertIn prints the whole haystack, and
            # the haystack here is a 12,000-line build script.
            with self.subTest(needle=needle[:70]):
                self.assertTrue(
                    needle in sources[match.group(1)],
                    f"core_test greps for {needle!r}, which is gone from "
                    f"{self.SOURCES[match.group(1)]}")
        self.assertGreater(checked, 50,
                           "the assertion scanner found almost nothing; the "
                           "pattern in core_test.cpp probably changed shape")

    def test_negative_assertions_do_not_forbid_live_text(self):
        """A `== npos` assertion must not ban text the sources actually contain.

        The positive assertions were checked from the start; the negative ones
        were not, and that gap shipped a broken build. `-74` banned the literal
        `if (spc->op == 0x1fu) {` everywhere, on the sound reasoning that its
        report must not key on the losing opcode -- and then `-76` needed that
        exact gate for its dispatch recorder. The ban outlived its reason, the
        new code satisfied the bug it was meant to prevent, and ctest failed on
        the user's machine instead of here.

        A negative assertion is a statement about code that should not exist.
        When that code appears, the assertion is either stale or the code is
        wrong; both need a human, so fail loudly and name the text.
        """
        import re  # noqa: PLC0415

        cpp = (self.ROOT / "tests" / "core_test.cpp").read_text(encoding="utf-8")
        sources = {name: (self.ROOT / path).read_text(encoding="utf-8")
                   for name, path in self.SOURCES.items()}
        pattern = re.compile(
            r'check\((buildSnes|buildGenesis|mainCpp)\.find\("'
            r'((?:[^"\\]|\\.)*)"\) == std::string::npos\)')
        checked = 0
        for match in pattern.finditer(cpp):
            source_name = match.group(1)
            needle = match.group(2).replace('\\"', '"').replace("\\\\", "\\")
            if not needle:
                continue
            checked += 1
            # assertTrue, not assertNotIn: the haystack is a 12,000-line
            # build script and the failure message must be the needle.
            with self.subTest(needle=needle[:70]):
                self.assertTrue(
                    needle not in sources[source_name],
                    f"core_test forbids {needle!r}, but it is present in "
                    f"{self.SOURCES[source_name]}. Either the ban is stale or "
                    f"the new code is: decide, and say which in the comment.")
        self.assertGreater(checked, 3,
                           "the negative-assertion scanner found almost "
                           "nothing; the pattern in core_test.cpp probably "
                           "changed shape")

class FrameworkCacheTests(unittest.TestCase):
    """The patched framework is shared, and sharing it must stay safe.

    `writable_framework` copies 483 files and applies thirty-odd textual
    patches. Every one of those patches takes the framework path and nothing
    else, so the result is identical for every title on the console -- which is
    why the cache moved out of each per-build directory and one copy now serves
    the console.

    The first version of that change released its lock before the copy, so six
    builds starting together all wrote the same `.copying` directory and five
    died with FileExistsError. These tests exist because that was found by
    running concurrent builds, not by reading the diff.
    """

    ROOT = pathlib.Path(__file__).resolve().parent.parent

    def _module(self):
        import importlib.util  # noqa: PLC0415

        spec = importlib.util.spec_from_file_location(
            "build_snes_under_test", self.ROOT / "scripts" / "build_snes.py")
        module = importlib.util.module_from_spec(spec)
        sys.path.insert(0, str(self.ROOT / "scripts"))
        spec.loader.exec_module(module)
        return module

    def test_cache_key_is_stable_and_tracks_the_source(self):
        module = self._module()
        with tempfile.TemporaryDirectory() as tmp:
            src = pathlib.Path(tmp) / "src"
            (src / "runner").mkdir(parents=True)
            (src / "runner" / "a.c").write_text("int a;", encoding="utf-8")
            (src / ".git").mkdir()
            (src / ".git" / "junk").write_text("x", encoding="utf-8")

            first = module._framework_cache_key(src, "ref1")
            self.assertEqual(first, module._framework_cache_key(src, "ref1"),
                             "the key must be stable or every build recopies")
            self.assertNotEqual(first, module._framework_cache_key(src, "ref2"),
                                "a different engine pin must invalidate")
            (src / "runner" / "a.c").write_text("int aaaa;", encoding="utf-8")
            self.assertNotEqual(first, module._framework_cache_key(src, "ref1"),
                                "an edited framework must invalidate")
            after_edit = module._framework_cache_key(src, "ref1")
            (src / ".git" / "junk").write_text("changed", encoding="utf-8")
            self.assertEqual(after_edit, module._framework_cache_key(src, "ref1"),
                             "ignored directories must not move the key")

    def test_the_lock_covers_the_copy_and_recovers_from_a_stale_holder(self):
        module = self._module()
        with tempfile.TemporaryDirectory() as tmp:
            lock = pathlib.Path(tmp) / "fw.lock"
            with module._framework_cache_lock(lock):
                self.assertTrue(lock.exists(), "the lock must exist while held")
            self.assertFalse(lock.exists(), "the lock must be released")
            # A launcher killed mid-build leaves the directory behind.
            lock.mkdir()
            started = time.monotonic()
            with module._framework_cache_lock(lock, timeout=0.3):
                pass
            self.assertFalse(lock.exists())
            self.assertLess(time.monotonic() - started, 30.0,
                            "a stale lock must be broken, not waited on forever")

    def test_concurrent_builds_share_one_cache(self):
        """Six builders, one cache directory, one resulting tree."""
        module = self._module()
        source = self.ROOT / "third_party" / "snesrecomp"
        if not (source / "runner" / "runner.cmake").is_file():
            self.skipTest("snesrecomp submodule is not checked out")

        def build(cache):
            return str(module.writable_framework(source, cache, "ref"))

        with tempfile.TemporaryDirectory() as tmp:
            cache = pathlib.Path(tmp) / "fw"
            results = []
            errors = []
            def worker():
                try:
                    results.append(build(cache))
                except Exception as exc:  # noqa: BLE001 - reported below
                    errors.append(exc)
            threads = [threading.Thread(target=worker) for _ in range(6)]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
            self.assertEqual(errors, [],
                             "concurrent builders must not fight over the cache")
            self.assertEqual(len(set(results)), 1,
                             "every builder must end up with the same tree")
            self.assertFalse(cache.with_name(cache.name + ".copying").exists())
            self.assertFalse(cache.with_name(cache.name + ".lock").exists())


class WizardPythonTests(unittest.TestCase):
    """The wizard must be told which Python to use, not left to detect one.

    `setup_project.sh` resolves its interpreter with

        for p in python3 python; do "$p" -c '...' >/dev/null 2>&1; ...

    which tests exit status only. On Windows, Git Bash resolves `python3` to the
    Microsoft Store App Execution Alias, which exists and cannot execute: `-c`
    is attempted, the alias refuses, and the loop either moves on or settles on
    the stub. The failure then surfaces at the first `fill()` call, hundreds of
    lines later and in the wrong place:

        setup_project.sh: line 678: .../WindowsApps/python3: Permission denied

    The helper already knows a working interpreter -- it is the one running it --
    so it passes it along.
    """

    ROOT = pathlib.Path(__file__).resolve().parent.parent

    def test_wizard_receives_an_explicit_python(self):
        source = (self.ROOT / "scripts" / "build_snes.py").read_text(encoding="utf-8")
        self.assertIn('wizard_env["PYTHON"] = tool_path(sys.executable)', source,
                      "the SNES wizard is being left to re-detect Python")
        self.assertIn("], projects_root, wizard_env)", source,
                      "the wizard env is built but never passed to run()")

    def test_detection_loop_cannot_be_trusted_alone(self):
        """Pin the reason, so the fix is not removed as redundant."""
        wizard = (self.ROOT / "third_party" / "snesrecomp" / "tools" /
                  "new_project" / "setup_project.sh").read_text(encoding="utf-8")
        self.assertIn('PYTHON=${PYTHON:-}', wizard,
                      "the wizard no longer honours an inherited PYTHON")


    def test_negative_assertions_use_the_readable_form(self):
        """`!(x.find(y) == npos)` is a double negative waiting to go stale."""
        cpp = (self.ROOT / "tests" / "core_test.cpp").read_text(encoding="utf-8")
        self.assertNotIn("!(buildSnes.find(", cpp)
        self.assertNotIn("!(buildGenesis.find(", cpp)
        self.assertNotIn("!(mainCpp.find(", cpp)


class ShippedHelperTests(unittest.TestCase):
    """The real helpers must expose the registry, or none of the above ships."""

    def test_each_helper_answers_describe(self):
        for script in ("build_snes.py", "build_genesis.py"):
            with self.subTest(script=script):
                output = subprocess.run(
                    [sys.executable, str(SCRIPTS / script), "--describe"],
                    capture_output=True, text=True, timeout=300)
                self.assertEqual(output.returncode, 0, output.stderr)
                payload = json.loads(output.stdout)
                self.assertIn("games", payload)
                self.assertIn("patches", payload)
                self.assertGreater(len(payload["games"]), 0)
                self.assertGreater(len(payload["patches"]), 0)
                for game in payload["games"].values():
                    self.assertEqual(len(game["fingerprint"]), 16)

    def test_describe_is_fast_enough_to_run_on_the_ui_thread(self):
        """The launcher calls this synchronously, with a 1.5 s bound.

        It must never touch a ROM or a build tree; if it ever starts doing real
        work the launcher would silently fall back to console-wide revisions and
        every one of these scopes would stop mattering.
        """
        import time  # noqa: PLC0415

        for script in ("build_snes.py", "build_genesis.py"):
            with self.subTest(script=script):
                started = time.monotonic()
                subprocess.run([sys.executable, str(SCRIPTS / script), "--describe"],
                               capture_output=True, check=True, timeout=60)
                self.assertLess(time.monotonic() - started, 1.5,
                                f"{script} --describe is too slow for the launcher")


if __name__ == "__main__":
    unittest.main(verbosity=2)
