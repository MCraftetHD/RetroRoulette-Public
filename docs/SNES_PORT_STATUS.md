# SNES port status: Donkey Kong Country and Super Mario World

## Compatibility findings

The two repository ROMs are valid SNES images, but neither is the ROM revision
used by the existing title-specific recomp projects:

| Title / file | Detected mapping and region | SHA-256 | Result |
|---|---|---|---|
| Donkey Kong Country (Europe) (En,Fr,De) (Rev 1).sfc | HiROM, EUR, 4 MiB, checksum valid | `8cbfe275d60187fc4453c3251f28399344b4642d40c3fa4ebed9c637806d0337` | Not the USA v1.0 ROM required by DKC1Recomp (`fa8cacf5bbfc39ee6bbaa557adf89133d60d42f6cf9e1db30d5a36a469f74d15`). |
| Super Mario World (Europe) (Rev 1).sfc | LoROM, EUR, 512 KiB, checksum valid | `5cc54b1e5c8d3c7701a5e20514145c3b36f15f26fe0a4fe6d2e43677e4b4eda9` | Not the USA ROM required by SuperMarioWorldRecomp (`0838e531fe22c077528febe14cb3ff7c492f1f5fa8de354192bdff7137c27f5b`). |

SNESRecomp's ROM probe recognizes both images and reports valid checksums. That
only establishes cartridge-image structure; it does **not** establish that a
title-specific generated project, its analysis data, patches, or executable
will work with either revision. The existing projects are USA-targeted, and
must not be silently run against these European images. No generated SNES game
or playable build is included yet.

The framework is pinned as the `third_party/snesrecomp` submodule at
`80a41241e39bfffd384506fbe7ca65b386e03050`. This is framework groundwork, not
an enabled launcher backend.

## Launcher/build integration plan

The launcher currently has an NES-specific path throughout ROM identification,
ROM caching/patching, source generation, build commands, and runner launch. Do
not classify an SNES file as playable merely because the framework can probe
it. Add SNES as a distinct backend with explicit title/revision identities:

1. **Catalog and identity:** add exact file-size plus cryptographic-hash entries
   for each verified supported revision. Keep NES iNES parsing/patching and
   SNES `.sfc` probing separate. Preserve original user-owned ROMs; never ship
   ROM contents in generated builds.
2. **Title project inputs:** provide a pinned, auditable analysis/configuration
   set for each exact ROM revision. First generate code in an isolated workspace
   and compare boot, menu, first-level, input, graphics, audio, and save behavior
   against a trusted reference. Resolve any code/data address or analysis drift
   before labeling that revision playable. Do not reuse USA analysis data just
   because mapping and nominal ROM size agree.
3. **Native build backend:** give each backend its own CMake configure/build
   recipe, build fingerprint, runtime executable discovery, and launch adapter.
   Keep SNES generated output, CMake caches, and downloaded dependencies in
   app-data/build directories, not in the repository. Continue building NES
   titles exactly as before.
4. **Completion signals:** derive game-specific level/run completion from
   verified title behavior and RAM-map evidence. Keep speculative RAM signals
   opt-in; ordinary transitions must not count as clears. Test with real runs,
   not just addresses from a map.
5. **Acceptance:** both European ROMs must import by exact identity, build from a
   clean machine state, launch from the library, accept controls, render and
   play audio, persist saves, and pass repeatable in-game smoke tests before
   being shown as natively playable.

The two supplied memory-map references are useful inputs for the later
completion-detection stage, but do not substitute for confirming addresses and
state transitions against the exact ROM revision.
