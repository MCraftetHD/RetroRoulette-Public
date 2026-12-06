# Would a Rust rewrite pay off?

This note answers a concrete question: should Retro Roulette's host program be
rewritten in Rust, and would that make it faster, simpler, or easier to ship?
The answer is **no for a full rewrite**, with one measured exception worth
keeping in mind (see "Where Rust helps" below). The work that actually made the
launcher faster is in the last section.

## What the host program is

Retro Roulette is a Qt 6 Widgets desktop launcher. It does not emulate anything:
the games are natively recompiled by separate engines and run as child
processes. The host program is therefore a library manager, build orchestrator
and run controller:

| Part | Size / shape | Language today |
| --- | --- | --- |
| `src/main.cpp` — window, library, build UI, run control, patching | 15,586 lines | C++17 / Qt Widgets |
| `src/roulette_core.cpp`, `run_history`, `shared_seed`, patches | 23,228 lines total in `src/` | C++17, mostly Qt-free |
| ROM hash catalog | 52 entries | C++ |
| Game build helpers | 9 Python scripts | Python 3.11+ |
| Recompilation engines | 7 git submodules | C/C++ (the SNES tree already contains a Rust recompiler) |
| Platform glue | Win32 window tracking, POSIX crash handler | C++ |

Qt is not a thin layer here. The host uses 108 distinct Qt headers and relies on
Widgets, Network, Multimedia, WebSockets, `QProcess`, `QSettings` and the event
loop. There are 109 `QProcess` references (native builds, game launch, logs) and
66 `QSettings` references (library, Twitch, window placement, unlocks).

## Where the host actually spends its time

Measured on the development machine (Linux, Qt 6.12.1, 51 installed cartridges,
67 MB of ROM data) before the performance work in this change:

| Phase | Cost |
| --- | ---: |
| Verify imported cartridges at startup (SHA-1 + SHA-256 + CRC-32, serial) | 546 ms |
| First library table build (52 rows) | 381 ms |
| — of which catalog matching re-hashed CRC-only Genesis ROMs | 268 ms |
| Per-title patch fingerprint (`build_snes.py --describe`, once per run) | 110 ms |
| Per-title patch fingerprint (`build_genesis.py --describe`) | 63 ms |
| **Launcher ready** (components above plus Qt/QSS setup) | **≈1.2 s** |

Meanwhile, an actual native build (generate C, configure, compile, link) takes
minutes. A game launch takes hundreds of milliseconds to seconds, dominated by
the child process. **The host's own CPU is not the reason anything feels slow.**
The visible startup cost was redundant file hashing and a synchronous Python
call, not the language the event loop is written in.

## The Rust question, point by point

### Performance

- The GUI would still be painted by a GPU toolkit; a Rust GUI stack (egui,
  Slint, iced, ...) is not measurably faster than Qt for 50 table rows.
- ROM hashing is a few hundred milliseconds per session and is I/O plus SHA
  bound. Rust's `sha1`/`sha2` crates are faster than `QCryptographicHash`, but
  the same gain is available in C++ (`OpenSSL`, `BLAKE3`, or simply hashing in
  parallel, which is what this change does). The measured win came from not
  doing the work twice, not from a faster instruction stream.
- Native build time — the one thing players wait for — is set by the C/C++
  compilers, the recomp engines and `cmake --parallel`. The launcher's language
  cannot change it.
- Launch latency is dominated by the child process and window tracking.

Realistic ceiling for a Rust host: a few tens of milliseconds saved on hashing,
zero on builds, zero on launching. The startup work above was reduced by ~75%
without changing language.

### Dependencies and build steps

A full rewrite does **not** remove dependencies; it replaces them:

- Qt Widgets → a Rust UI stack plus a GPU backend (winit/wgpu, or Slint), which
  brings its own system libraries and GPU assumptions.
- `QMediaPlayer`/`QAudioOutput` → a Rust audio/video stack (`symphonia`,
  `cpal`, `rodio`, FFmpeg bindings).
- `QWebSocket` + the local OBS HTTP server → `tokio` + `tungstenite` + an HTTP
  server crate.
- `QNetworkAccessManager` OAuth/Twitch calls → `reqwest` + TLS.
- `QProcess` orchestration, `QSettings`, `QStandardPaths`, `QSaveFile`,
  deployment (`windeployqt`) → hand-written equivalents or new crates.
- Packaging: a second toolchain (Rust + Cargo) on top of CMake, Python, the
  platform C++ compiler, and the seven engine submodules. Windows setup would
  grow, not shrink.

The game runners still need CMake, Python, MSVC/MinGW and SDL. So the project
would ship *more* moving parts, not fewer.

### Effort and risk

The host is 23k lines that encode hard-won behaviour: exact-ROM patch scopes,
per-title build flavours, Windows window placement, Twitch OAuth/reward
lifecycle, crash logging, 23 test suites. A rewrite is a multi-month project
with a large regression surface, and every regression lands on a player as
"the fix did nothing". The project already uses Rust where it pays off — the
SNES toolchain contains a Rust recompiler — so this is not a language
preference; it is a cost/benefit call.

### Where Rust *would* help (later, maybe)

A small, standalone Rust CLI for `hash + catalog verify + package inspection`
could be pleasant: no Qt, fast startup, easy to test. But it would be an extra
binary and a second toolchain to ship for a task that now costs ~110 ms inside
the launcher. Not worth it today.

**Verdict: keep the Qt/C++ host, fix the host's redundant work.** That is what
this change does.

## What was changed instead

| Change | Effect (measured) |
| --- | --- |
| In-memory ROM hash cache keyed by absolute path + size + mtime, shared by startup, table refresh, build and support reports | Startup re-hash of the same files is gone; table refresh no longer reads ROMs |
| Library verification hashed across `QtConcurrent`'s pool instead of serially | 546 ms → 104–142 ms for 67 MB / 51 ROMs |
| Catalog matching builds one installed index per refresh instead of `any_of` + re-hashing per CRC-only catalog row | 268 ms → 1 ms per refresh; full refresh 381 ms → 115–123 ms |
| Per-title `--describe` JSON cached under app data, keyed by the content of `build_snes.py` / `build_genesis.py`, `patch_scope.py` and the exact arguments | 181 ms per launch → 1 ms after the first run; an edited patch script misses the cache immediately |
| ROM import hashes and copies on the pool with a progress dialog, instead of blocking the GUI thread | Window stays responsive and shows progress while importing a folder |
| Library saves from spin boxes/checkboxes coalesced (400 ms single-shot) | No settings rewrite + `sync()` per spin-box tick |
| Phase timings written to the support log (`[performance]`) | Startup/refresh regressions become measurable instead of anecdotal |

The result is **≈1.2 s → ≈0.35 s warm / ≈0.47 s cold** from process start to a
ready window on this machine. The remaining fixed cost is Qt widget
construction for the table (~115 ms for 52 rows); reusing rows instead of
rebuilding them is a candidate for a later change, but it does not justify a
language rewrite.

If a rewrite is ever attempted, the sane order is: extract the Qt-free core
(`roulette_core`, catalog, history, seed sharing) behind a stable C ABI, then
replace the UI — not the other way round.
