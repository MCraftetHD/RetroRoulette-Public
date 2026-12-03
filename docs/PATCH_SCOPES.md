# Per-title patch scopes

*Why fixing one game no longer rebuilds every game of its console.*

## The problem this replaced

Every console had one revision string, and every native build of that console
was keyed to it:

| console | the lever | what a bump did |
| --- | --- | --- |
| SNES | `_FRAMEWORK_PATCH_REVISION` in `scripts/build_snes.py` | retired all 25 SNES builds |
| Genesis | `_GENESIS_PATCH_REVISION` in `scripts/build_genesis.py` | retired all 4 Genesis builds |
| NES | `kNesRunnerBuildVersion` in `src/main.cpp` | retired all 17 NES builds |

So a fix for Donkey Kong Country 3's SPC death invalidated Super Mario World,
and the only way to play any SNES title again was to re-run the recompiler for
each one. That was not an oversight — `src/main.cpp` says so:

> a stale binary that silently keeps the old behaviour is the one failure this
> project cannot afford — the fix is then reported as "did nothing".

The revision had to cover everything because nothing declared what a patch was
**for**. A module that only ever runs when `RR_DKC3_TARGET_LEVEL` is set was
indistinguishable from one that changes how every ROM is generated.

## The model

Each patch declares a **scope**: either `CORE` (every title, and the default),
or an explicit list of titles. A per-game **fingerprint** is computed from the
patches that apply to that game, and that fingerprint is what the launcher keys
the build directory and build flavour to.

Two properties are deliberate:

* **Core is the default.** A patch that does not say otherwise applies to every
  game of its console, exactly as the old console-wide revision did. Forgetting
  to annotate a new patch therefore makes *too many* games rebuild, never too
  few. Safe by omission.
* **Identity is the source, not a number to remember to bump.** A patch's
  identity is a digest of its own source text. Editing it invalidates precisely
  its scope even when nobody touches a revision. The declared revision is folded
  in too, so a deliberate bump still works and still reads as intentional.

The old levers still exist and still work. They are no longer the only ones.

## Where the scopes live

| console | declared in | registration |
| --- | --- | --- |
| SNES | `scripts/build_snes.py`, `_PATCH_SCOPES` | `_snes_registry()`, automatic over every `patch_framework_*` function |
| Genesis | `scripts/build_genesis.py`, `_PATCH_SCOPES` | `_genesis_registry()` |
| NES | `src/runner_patch_scope.cpp`, `kScopes` | `runnerPatchScopes()` |

All three share the semantics of `scripts/patch_scope.py`; the NES table carries
the same rules in C++ because its patches are functions compiled into the
launcher rather than a Python patch script.

## Splitting one shared function

Several hosted titles live in one function — `patch_framework_new_snes_host`
holds sixteen of them. A `rr-scope:` marker inside the generated source cuts it
into independently-invalidating sections:

```c
/* ── Donkey Kong Country 3: Dixie Kong's Double Trouble! (USA) ───── */
/* rr-scope: Donkey Kong Country 3: Dixie Kong’s Double Trouble! */
static struct { ... } s_rr_dkc3 = { ... };
```

Everything up to the next marker belongs to that title. Markers are read out of
the raw source text, so they survive inside the C string literals the patches
are built around, and a C comment is inert to the compiler — nothing is stripped
or rewritten at build time. Everything before the first marker belongs to the
patch's own scope.

Several titles can share one marker: `/* rr-scope: A; B */`.

## Using it

See what every game gets, and why:

```bash
python3 scripts/build_snes.py --describe | less
python3 scripts/build_genesis.py --describe | less
```

The output lists each patch's scope, each game's fingerprint, and the identity
of every patch that game compiles. A scope typo — a title that does not exist —
shows up here immediately, and `tests/patch_scope_test.py` fails on it as well.

## The practical effect

Before, editing anything in `scripts/build_snes.py` moved one value for all 25
SNES titles. Now:

| the edit | SNES titles retired |
| --- | --- |
| a line inside DKC3's section of the shared module | **1** (DKC3) |
| a line inside `patch_framework_dkc_host` | 3 (the three DKC titles) |
| a line inside `patch_framework_apu_port_ring` (CORE) | **25** — still everything |
| bumping `_FRAMEWORK_PATCH_REVISION` | 25 — the deliberate lever |

Both directions were verified against the real helpers, not mocks.

## The trade, and what guards it

Scoping gives up the blanket guarantee that *any* change forces *every* rebuild.
What is left is: a change forces exactly the rebuilds its declared scope says.
The risks and their guards:

* **A patch mis-scoped as too narrow** would leave titles stale. Guarded by the
  core default (you must opt *in* to narrowing), by `--describe`, and by
  `tests/patch_scope_test.py`, which holds every declared title to
  `src/rom_catalog.cpp`.
* **Editing a NES step without bumping its revision** keeps old builds current —
  the NES table has no source text to hash, so its declared revision *is* its
  identity. Same obligation the old integer carried, narrowed to the titles the
  step actually reaches.
* **A helper and launcher that disagree** produce a build the launcher would
  refuse anyway: both helpers report their fingerprint in the result JSON, and
  the launcher refuses to record a build whose fingerprint it does not expect,
  saying which one it got. That guard is only useful if the two agree, so the
  argv matters: **Genesis has one engine pin per title**, and the launcher has
  to describe each title with its own pin (`--engine-refs TITLE=REF`, one per
  title). Describing all four titles with the single console-wide pin made the
  expectation differ from every build's report, and the guard then refused four
  correct builds. `tests/patch_scope_test.py` compares the two paths title by
  title and pins the argv itself.

## What the launcher shows

An out-of-date build now names the patches that moved rather than only a
revision number:

```
Native build needs update (Kr-spc-lost-73; changed: APU port ring / SPC trace).
Use UPDATE beside this ROM in the launcher.
```

"UPDATE OUTDATED" consequently lists only the builds that are actually behind.
The library's "Required Runner" badge still shows the console-wide revisions,
because those remain the whole-console levers.

## Windows: the wizard is told which Python to use

`setup_project.sh` finds its own interpreter:

```sh
PYTHON=${PYTHON:-}
if [ -z "$PYTHON" ]; then
  for _snes_python in python3 python; do
    if "$_snes_python" -c 'import sys; ...' >/dev/null 2>&1; then
      PYTHON=$_snes_python; break
    fi
  done
fi
```

That test is an exit status, and on Windows `python3` in Git Bash is the
Microsoft Store App Execution Alias: a file that exists, resolves on `PATH`, and
cannot execute. The loop settles on it and the failure appears at the first
`fill()` call --

```
setup_project.sh: line 678: .../Microsoft/WindowsApps/python3: Permission denied
SNES build failed: Command failed with exit code 126
```

-- hundreds of lines past the ROM probe that had just succeeded, which makes it
look like a slow or half-finished build rather than a wrong interpreter.

`build_snes.py` already knows a working interpreter: it is the one running it.
It now passes `PYTHON` in the wizard's environment (with `tool_path`, because Git
Bash is MSYS and parses a backslash path as escapes). The wizard keeps its
`PYTHON=${PYTHON:-}` line, so an inherited value wins and nothing else changes.

This is independent of per-title scoping -- the wizard lives in the pinned
submodule, which the scoping work never touched.

## Build cost: three things that were serialised for no reason

Per-title scopes changed *which* builds run. They did nothing about how long one
build takes, and a full-console rebuild still did a lot of avoidable work.

**The patched framework is now shared per console.** It used to be cached inside
each build directory (`<buildDir>/framework`), so all twenty-five SNES titles
each copied 483 files and re-applied thirty-odd textual patches to produce a
tree that came out byte-identical every time — every patch takes the framework
path and nothing else. It now lives in `appDataRoot()/framework-cache/snes`.

The cache key is the source tree's mtimes and sizes, the engine pin, the patch
revision, **and a digest of every patch function's own source**. That last part
is what makes a warm cache safe: an edit inside a patch function changes the
revision string only when somebody remembers to bump it, and this catches the
case where they don't. Measured on this repo: cold 0.40 s, warm 0.055 s.

**Concurrent builds share one cache safely.** Several titles may start at once.
The first version of this change released its lock before doing the copy, so six
builds all wrote the same `.copying` directory and five died with
`FileExistsError` — found by running concurrent builds, not by reading the diff.
`_framework_cache_lock` now holds across the copy and the rename, uses `mkdir`
for atomicity on Windows as well as POSIX, and breaks a lock left behind by a
killed launcher instead of waiting on it forever.

**Compilation now uses the machine.** The SNES helper passed `--parallel 2` and
the launcher did the same for NES, so a sixteen-core box compiled with two jobs.
All three consoles now use one rule (`build_jobs()` in the helpers,
`nativeBuildJobs()` in the launcher): `min(max(2, cores), 16)`, overridable with
`RR_BUILD_JOBS`.
