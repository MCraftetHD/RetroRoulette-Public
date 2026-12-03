"""Per-title patch scopes: which console patches a given game actually gets.

The build helpers used to carry one revision string per console. Bumping it --
which every fix required -- retired *every* native build of that console, so
repairing Donkey Kong Country 3 meant re-running the recompiler for all
twenty-five SNES titles. The revision had to cover everything because nothing
declared what a patch was for; a patch that only ever runs when
``RR_DKC3_TARGET_LEVEL`` is set was indistinguishable from one that changes how
every ROM is generated.

This module gives each patch an explicit **scope** and derives a **fingerprint**
per game from the patches that actually apply to it. Changing a title-scoped
patch then invalidates that title's build and nothing else.

Two properties matter and both are deliberate:

*   **Core is the default.** A patch that does not say otherwise applies to
    every game of its console, exactly as the old console-wide revision did. New
    patches are therefore safe by omission: forgetting to annotate one makes too
    many games rebuild, never too few. ``--describe`` prints the scopes so the
    mistake is visible in one command.
*   **Identity is the source, not a number somebody has to remember to bump.**
    A patch's identity is ``sha256`` of its own source text, so editing it
    invalidates precisely its scope even when nobody touches a revision string.
    The declared revision is folded in as well, so a deliberate bump still
    works and still reads as intentional in the diff.

Sections let one function hold several titles' code without one title's edit
invalidating the others. A patch whose body contains a marker line::

    /* rr-scope: Donkey Kong Country 3: Dixie Kong's Double Trouble! (USA) */

starts a new section at that line; every line up to the next marker belongs to
it, and everything before the first marker belongs to the patch's own scope.
Markers are read out of the raw source text, so they survive inside the C
string literals these helpers are built around, and a C comment is a comment to
both languages -- nothing is stripped or rewritten at build time.

Consumers:

*   ``scripts/build_snes.py`` and ``scripts/build_genesis.py`` build a
    :class:`Registry`, report the per-game fingerprint in their result JSON, and
    answer ``--describe``.
*   ``src/main.cpp`` asks a helper for that description, keys the native build
    directory and flavour to the fingerprint, and names the patches whose
    identity moved when a build is reported as outdated.
"""

from __future__ import annotations

import hashlib
import re
from typing import Callable, Iterable, Mapping, Sequence

#: Scope of a patch that applies to every game of its console.
CORE = "core"

#: Prefix that starts a per-title section inside a patch body.
_SECTION_MARKER = re.compile(r"rr-scope:\s*(.+?)\s*(?:\*/)?\s*$")


def normalise_scope(scope):
    """Return ``CORE`` or a sorted tuple of titles for any accepted spelling."""
    if scope is None or scope == CORE or scope == "CORE":
        return CORE
    if isinstance(scope, str):
        raise TypeError(
            "a title scope must be a sequence of titles, not a bare string: "
            f"{scope!r} (did you mean [{scope!r}]?)"
        )
    titles = sorted({title.strip() for title in scope if title and title.strip()})
    if not titles:
        raise ValueError("a title scope must name at least one title")
    return tuple(titles)


def _digest(text: str) -> str:
    normalised = "\n".join(line.rstrip() for line in text.strip("\n").splitlines())
    return hashlib.sha256(normalised.encode("utf-8")).hexdigest()


class Section:
    """One independently-invalidating slice of a patch's source."""

    __slots__ = ("scope", "digest")

    def __init__(self, scope, digest: str) -> None:
        self.scope = scope
        self.digest = digest

    def applies_to(self, title: str) -> bool:
        return self.scope is CORE or title in self.scope


class Patch:
    """One named patch, its declared scope, and the identity of its source."""

    __slots__ = ("name", "label", "scope", "revision", "sections")

    def __init__(self, name: str, scope, revision: str, source: str,
                 label: str = "") -> None:
        self.name = name
        self.label = label or name
        self.scope = normalise_scope(scope)
        self.revision = revision
        self.sections = _split_sections(source, self.scope, revision)

    def identity_for(self, title: str) -> str | None:
        """Digest of the parts of this patch that ``title`` compiles.

        ``None`` means the patch does not apply to that game at all. Identity
        comes from the sections that actually apply, so a title-scoped patch is
        unchanged for every game that does not name it, and a ``rr-scope:``
        marker makes one title's code invisible to all the others.

        Note this deliberately does *not* consult the patch's own scope for the
        decision: a core patch can carry a marker for a single title, and that
        title must still be invalidated when the marker's code changes.
        """
        parts = [section.digest for section in self.sections
                 if section.applies_to(title)]
        return _digest("|".join(parts)) if parts else None

    def applies_to(self, title: str) -> bool:
        return any(section.applies_to(title) for section in self.sections)

    def describe(self) -> dict:
        return {
            "name": self.name,
            "label": self.label,
            "scope": CORE if self.scope is CORE else list(self.scope),
            "revision": self.revision,
            "sections": [
                {"scope": CORE if s.scope is CORE else list(s.scope),
                 "digest": s.digest}
                for s in self.sections
            ],
        }


def _split_sections(source: str, scope, revision: str) -> list[Section]:
    """Cut a patch body into a base section plus one per ``rr-scope:`` marker.

    The base section carries the declared revision, so bumping it invalidates
    the patch's own scope. Marked sections do not need a revision: their
    identity is the code between markers.
    """
    base: list[str] = []
    marked: list[tuple[object, list[str]]] = []
    for line in source.splitlines():
        match = _SECTION_MARKER.search(line)
        if match:
            marked.append((normalise_scope(_marker_titles(match.group(1))), []))
            continue
        if marked:
            marked[-1][1].append(line)
        else:
            base.append(line)
    sections = [Section(scope, _digest(revision + "\n" + "\n".join(base)))]
    for section_scope, lines in marked:
        if section_scope is CORE:
            raise ValueError(
                "an rr-scope marker must name titles; use the patch's own "
                "scope for code that belongs to every game")
        sections.append(Section(section_scope, _digest("\n".join(lines))))
    return sections


def _marker_titles(text: str):
    """A marker names one title, or several separated by ``;``."""
    text = text.strip().rstrip("*/").strip()
    return [part.strip() for part in text.split(";") if part.strip()]


class Registry:
    """The patches of one console and the games it can build."""

    def __init__(self, console: str, ref: str, launcher_hint: str = "") -> None:
        self.console = console
        self.ref = ref or "unpinned"
        self.launcher_hint = launcher_hint
        self._patches: list[Patch] = []
        self._title_refs: dict[str, str] = {}

    def set_title_refs(self, refs: Mapping[str, str]) -> None:
        """Give titles their own engine pin instead of the console-wide one.

        Genesis stages each title from its own engine commit, and that commit is
        part of the title's fingerprint. A single ``ref`` for the whole console
        therefore describes a build that never happens, and the launcher and the
        build helper disagree on every title. SNES does not need this: every
        SNES title shares one framework pin.
        """
        self._title_refs = {title: (ref or "unpinned") for title, ref in refs.items()}

    def ref_for(self, title: str) -> str:
        return self._title_refs.get(title, self.ref)

    def add(self, name: str, scope, revision: str, function: Callable,
            label: str = "") -> Patch:
        """Register ``function`` as the patch called ``name``.

        The source is read from the function object rather than from a file so
        a registry cannot describe code that is not the code being applied.
        """
        try:
            import inspect

            source = inspect.getsource(function)
        except (OSError, TypeError) as exc:  # pragma: no cover - defensive
            raise RuntimeError(
                f"cannot read the source of patch {name!r}: {exc}") from exc
        patch = Patch(name, scope, revision, source, label)
        if any(existing.name == name for existing in self._patches):
            raise ValueError(f"patch {name!r} is registered twice")
        self._patches.append(patch)
        return patch

    @property
    def patches(self) -> Sequence[Patch]:
        return tuple(self._patches)

    def fingerprint(self, title: str) -> str:
        """Identity of every patch ``title`` compiles, in a stable order.

        A game with no applicable patch still gets a fingerprint, so the value
        is never empty and never ``None`` in the launcher.
        """
        parts = [f"{patch.name}={identity}"
                 for patch in sorted(self._patches, key=lambda p: p.name)
                 if (identity := patch.identity_for(title)) is not None]
        return _digest("\n".join([self.console, self.ref_for(title), *parts]))[:16]

    def applicable(self, title: str) -> list[Patch]:
        return [patch for patch in self._patches if patch.applies_to(title)]

    def describe(self, titles: Iterable[str]) -> dict:
        """The JSON the launcher reads: per-game reasoning, not just a hash."""
        games = {}
        for title in titles:
            games[title] = {
                "ref": self.ref_for(title),
                "fingerprint": self.fingerprint(title),
                "patches": {
                    patch.name: patch.identity_for(title)
                    for patch in self.applicable(title)
                },
            }
        return {
            "console": self.console,
            "ref": self.ref,
            "launcher_hint": self.launcher_hint,
            "patches": [patch.describe() for patch in self._patches],
            "games": games,
        }

    def rebuild_reasons(self, title: str,
                        previous: Mapping[str, str] | None) -> list[str]:
        """Patch names whose identity moved since ``previous`` was recorded.

        ``previous`` is the ``{name: identity}`` map a build reported. An empty
        or missing map yields a single ``"first build"`` reason so a caller
        always has something to show.
        """
        if not previous:
            return ["first build"]
        current = {patch.name: patch.identity_for(title)
                   for patch in self.applicable(title)}
        return sorted(name for name, identity in current.items()
                      if previous.get(name) != identity)
