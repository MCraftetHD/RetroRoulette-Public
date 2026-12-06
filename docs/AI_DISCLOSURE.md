# AI disclosure

Retro Roulette is developed with **AI-assisted tooling**. This page explains what that means, what it does not mean, and how to report a problem that may have been introduced by AI-generated or AI-edited material.

It applies to the repository’s source code, tests, build scripts, documentation, and commit messages. It does not change the license of any third-party component (see [CREDITS.md](CREDITS.md)).

---

## Short version

- **AI was used during development.** Parts of the code, tests, refactors, research summaries, and documentation were drafted or edited with large language models, including DeepSeek models through the **DeepSeek Harness** agent environment.
- **AI is not used at runtime.** The shipped application has no AI feature, no model, no inference API, and no telemetry. It does not send gameplay, ROMs, saves, history, or controller data to an AI service.
- **Humans remain responsible.** AI output is treated as a draft: it is built, tested, reviewed, and corrected. The maintainers are accountable for what ships.
- **AI output can be wrong.** Treat undocumented behavior as unverified, especially per-title game automation, hardware edge cases, and license/compliance statements.
- **Third-party rights still apply.** AI assistance does not grant rights to game code, ROMs, fonts, or any third-party project. See [CREDITS.md](CREDITS.md) and the engine notices.

---

## Scope of AI assistance

AI-assisted tools have been used for:

- **Implementation and refactoring** — C++/Qt host code, run-state logic, settings UI, pause/rewind plumbing, build orchestration, performance caching, and tests.
- **Research summaries** — reading public RAM maps, disassemblies, and engine source, then proposing stage/completion detection logic. The resulting constants and routines are checked against the cited source and the actual runner behavior where possible.
- **Documentation** — README, settings reference, credits, troubleshooting, and the technical reference. Documentation is written to match the code, but documentation drift is possible.
- **Test generation** — unit tests, smoke tests, and regression cases for hash caching, import, catalog matching, checkpoint validation, and settings behavior.
- **Review support** — identifying stale references, duplicated settings, inconsistent defaults, and likely failure modes.
- **Translation and wording** — improving clarity in English documentation and user-facing messages.

AI has **not** been used to:

- generate, include, download, or distribute ROMs, BIOS files, or copyrighted game assets;
- generate game code from ROMs at runtime (the recompilation engines do that deterministically from the user’s own dump);
- train a model on this repository’s ROMs or on user data;
- provide in-app chat, recommendations, or any network AI service.

---

## What “reviewed” means here

The project’s working rule is:

1. **Build it.** A change must compile in the supported configuration; warnings are treated as defects where practical.
2. **Test it.** `ctest` must pass, and user-visible changes get a manual smoke test where the environment allows.
3. **Check the claim.** Comments and docs that assert a game behavior, address, or hardware detail should point to a source or to observed runner behavior.
4. **Prefer the boring fix.** When an AI proposal adds a dependency or a large abstraction, the simpler host-level solution wins unless measurements justify otherwise.
5. **Do not ship unverified ROM data.** Hash catalogs and stage tables are exact data; a plausible-looking guess is not accepted.

This is a best-effort process, not a formal audit. The project does not claim that every line was independently reviewed by a second human, and it does not claim that AI-assisted code is automatically safer or more correct.

---

## Known risks of AI-assisted development

| Risk | How it shows up | Mitigation |
| --- | --- | --- |
| **Plausible but wrong facts** | A RAM address, stage ID, or license name looks right but is not. | Cite public sources; verify against the runner/log; keep uncertain per-title behavior explicitly marked experimental. |
| **Subtle logic errors** | A refactor compiles but changes timing, ownership, or default behavior. | Tests plus manual smoke tests; keep changes small; log the observable behavior. |
| **Stale documentation** | Settings move, labels change, docs keep the old path. | Treat docs as code; update them in the same change; the settings reference is the single source for option names. |
| **License/compliance mistakes** | An AI summary says “MIT” when the upstream is noncommercial or unlicensed. | Read the actual `LICENSE`/`THIRD_PARTY` file; link it; do not rely on a summary. |
| **Over-broad claims** | “Works on every console” when rewind is a session unlock or save states are NES-only. | Per-console/per-title tables; call out exceptions in the README and technical docs. |
| **Security mistakes** | A local HTTP endpoint, file path, or process launch is handled too casually. | Prefer localhost-only binds, in-memory tokens, validated paths, and explicit user confirmation. |

If you find a case where the documentation overstates support, that is a bug. Report it with the title, console, and what you observed.

---

## Data and privacy

The **application** does not call an AI service. Its network behavior is limited to what the user enables:

- **Twitch integration** (optional): OAuth, Helix reward management, EventSub WebSocket events, and a localhost overlay. Tokens are kept in memory; the Client ID and reward settings are stored locally.
- **Localhost OBS overlay**: served on the loopback interface only.
- **No telemetry, analytics, crash upload, or ROM upload.**

The **development process** may use AI tools hosted by third parties. Prompts and code snippets sent to those tools are governed by those providers’ terms. Do not paste ROM data, personal data, or third-party confidential code into an AI tool. This repository does not include a script that uploads the user’s library or gameplay.

---

## Licensing and authorship

- AI-assisted output is not automatically copyrightable in every jurisdiction, and the project does not claim exclusive authorship of AI-generated portions.
- The project’s own license is **not yet declared** (no root `LICENSE`). Do not assume a license because a file was AI-assisted or because the repository is public.
- The recompilation engines are **PolyForm Noncommercial 1.0.0** (with NESRecomp’s additional permissions); gbcllr is MIT; Qt is LGPLv3/GPLv3/commercial. These licenses are independent of how the host code was written.
- AI tools were not asked to reproduce copyrighted game code, and no ROM is included. Generated C from a user’s ROM is private build output, not a repository asset.

See [CREDITS.md](CREDITS.md) for the complete dependency and license inventory.

---

## For contributors

If you contribute AI-assisted code, tests, or documentation:

- You are responsible for verifying it, not the model.
- Disclose material AI assistance in the pull request description when it affects design, game-specific constants, licensing text, or large amounts of prose.
- Do not submit AI-generated code you cannot explain or maintain.
- Do not paste third-party code without its license and attribution.
- Do not use AI to fabricate test results, hardware behavior, or citations.
- Keep game-specific claims testable: name the game, the console, the observable behavior, and the evidence.

---

## Reporting an AI-related problem

Open an issue at <https://github.com/MCraftetHD/retro-roulette/issues> and include:

- the file, setting, or game behavior affected;
- what you expected and what happened;
- the launcher log (`OPEN LOG FOLDER`) if relevant;
- whether the problem looks like a factual error, a logic bug, a documentation drift, or a licensing/attribution mistake.

Use the label **`ai-disclosure`** if the issue is specifically about incorrect AI-generated content, a missing credit, or an over-broad claim. Do not include ROMs or copyrighted game data in an issue.

---

## Changes to this disclosure

This disclosure describes the project’s practice as of **2026-12-06**. If the project adds an AI-powered feature, changes its development tooling in a material way, or adopts a license, this page must be updated in the same change.

---

## Related documentation

- [README](../README.md) — feature overview and ROM policy.
- [Credits and third-party licenses](CREDITS.md) — every engine, library, tool, and research source.
- [Settings reference](SETTINGS.md) — what the app stores and what it sends.
- [Publishing without shipping ROMs](PUBLISHING.md) — release checks.
