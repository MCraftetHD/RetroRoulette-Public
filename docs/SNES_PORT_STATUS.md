# SNES support status

Retro Roulette now recognizes the three exact SNES images below and has a
separate SNESRecomp build path. This is an experimental generic frame-driver
integration: it creates a project from the imported ROM, generates C in
per-user application data, and builds the framework's standalone native host.
It does not reuse another revision's title-specific CFGs or patches. A
successful compile is not proof of a playable title.

## Catalogued ROMs

| Title / file | Probe result | SHA-1 | SHA-256 |
|---|---|---|---|
| Donkey Kong Country (USA) (Rev 2).sfc | HiROM, USA, 4 MiB, valid checksum | `cd606e77ab2034438e06891cd2d067dad69b4d1a` | `628147468c3539283197f58f03b94df49758a332831857481ea9cc31645f0527` |
| Super Mario World (USA).sfc | LoROM, USA, 512 KiB, valid checksum | `6b47bb75d16514b6a476aa0c73a683a2a4c18765` | `0838e531fe22c077528febe14cb3ff7c492f1f5fa8de354192bdff7137c27f5b` |
| Super Metroid (USA, Europe) (En,Ja) (Virtual Console, Classic Mini, Switch Online).sfc | LoROM, header region JPN, 3 MiB, valid checksum | `754bfab196c40799a74a79d2bf51dbb850163334` | `5b211848140d0981cb373a8419aa84889b5ddab2fd340ef946b2c594924df417` |
| Super Mario World 2 - Yoshi's Island (USA) (Rev 1).sfc | LoROM, USA, 2 MiB, Super FX (cart type `$15`, GSU-2, 32 KiB Game Pak RAM), valid checksum | `34612a93741f156d6e497462ab7f253cb8a959a0` | `bd763c1a56365c244be92e6cffefd318780a2a19eda7d5baf1c6d5bd6c1b3e06` |
| Teenage Mutant Ninja Turtles IV - Turtles in Time (USA).sfc | LoROM, USA, 1 MiB, no coprocessor, valid checksum | `4f8fc0f45023e0339e501054b253c33f479a001a` | `5b82cdd6f2da56f43680d6a5021faebe2e06036d30602c1a7917aa414cf8b5f4` |

The SMW hash matches the USA image required by the existing
SuperMarioWorldRecomp project's identity. The DKC project currently pins
headerless DKC USA v1.0 (`fa8cacf5bbfc39ee6bbaa557adf89133d60d42f6cf9e1db30d5a36a469f74d15`),
not the supplied Rev 2 image. The Super Metroid project pins the original
3 MiB image (`12b77c4bc9c1832cee8881244659065ee1d84c70c3d29e6eaf92e6798cc2ca72`),
not the supplied VC/Classic Mini/Switch Online dump. The launcher therefore
uses ROM-specific generic generation for all three rather than passing any
mismatched image into those title-specific project CFGs.

## Build flow

- Import accepts `.sfc`/`.smc` as well as the existing NES extensions. Catalog
  lookup is exact by file size and SHA-1; title and console metadata come from
  that entry, never the filename.
- The **Build Native** and **Decompile Only** actions call
  `scripts/build_snes.py`. The helper copies the pinned framework into a
  writable per-game app-data cache (SNESRecomp builds its Rust analyzer there),
  uses the project wizard without submodule cloning, scaffolds under app data,
  checks that the project's SHA-256 identity matches the imported ROM, then
  runs ROM-specific generation and (for a build) CMake.
- Imported ROMs are not altered. Project config, ROM-derived generated C,
  CMake outputs, and executables remain in app data. The install payload
  includes the pinned SNESRecomp sources, code generator, and project wizard,
  but no ROM images or generated title code.
- Every SNES build is keyed to the framework pin **and** the runtime
  compatibility patch revision in `scripts/build_snes.py`
  (`_FRAMEWORK_PATCH_REVISION`, baked into the launcher by CMake). Changing
  either retires existing SNES builds: the library drops their executable,
  shows **Build Native** again, regenerates into a fresh app-data directory,
  and removes the superseded directory once the replacement build starts. The
  helper reports the revision it applied in its result JSON, and the launcher
  refuses to record a build whose reported patch it does not expect, so a stale
  binary cannot be presented as current.
- The host is a separate native window/process. Roulette start selection,
  debugger/RAM monitoring, save-state checkpoints, and a pause bridge are not
  integrated; players start/select levels, pause, and acknowledge clears
  manually. SNES auto-completion is not registered. In particular, ordinary
  room/door/overworld transitions must not be treated as clears.
- First-time SNES generation needs Python 3, Git, Bash (Git Bash on Windows),
  Rust/Cargo, and the CMake/native compiler/SDL toolchain. SNESRecomp's native
  analysis engine is Rust-based and is built during generation when needed.

## Build stamps

A native binary is only launched by a launcher that would build it the same way
now. `buildFlavorFor` has always covered the ROM-specific generation choices and
the framework pin with its runtime patch revision, so bumping
`_FRAMEWORK_PATCH_REVISION` in `scripts/build_snes.py` retired every SNES build;
it could not cover the rest of that script -- the hosted modules, the level
tables, the analysis flags -- or `scripts/build_bnes.py`, because those change
without anyone bumping a revision string.

Each library entry now stores a stamp as well: a SHA-256 of the launcher version,
the console's build script and the flavour, kept in `buildStamp`. Anything that
does not match is stale -- the executable is dropped on load, the table offers
BUILD NATIVE again, a roulette refuses to start the stage, and the launch path
says why in the log. An entry written before stamps existed has no stamp, so it
is retired and rebuilt once; that is deliberate, since its binary predates
whatever this launcher now generates.

The launcher version is part of the stamp on purpose. An update that only
changes how a game is launched does not need a rebuild, but from the outside
that is indistinguishable from one that changes how it is built, and a stale
binary that silently keeps the old behaviour turns a real fix into "did nothing".
Rebuilding costs minutes; believing a fix was applied costs a round of reports.

### Per-title patch scopes: one fix, one rebuild

The paragraph above describes what *was* the rule, and the cost of it: because
`buildFlavorFor` keyed every SNES build to `_FRAMEWORK_PATCH_REVISION`, repairing
Donkey Kong Country 3 retired Super Mario World and the other twenty-three, and
each had to be recompiled before it could be played again. The revision had to be
console-wide because nothing said which titles a patch was for -- a module that
only runs under `RR_DKC3_TARGET_LEVEL` looked exactly like one that changes every
ROM's generation.

Each patch now declares a scope (`_PATCH_SCOPES` in `scripts/build_snes.py`):
CORE, the default and what the old global revision meant, or an explicit list of
titles. A per-game fingerprint is computed from the patches that apply to that
title, and that fingerprint keys the build flavour and the app-data build
directory. So:

*   editing a line in `patch_framework_dkc_host`'s DKC3 section retires **DKC3
    alone**;
*   editing `patch_framework_apu_port_ring`, which every ROM compiles and runs,
    still retires all twenty-five -- the guard rail is unchanged where it
    matters;
*   `_FRAMEWORK_PATCH_REVISION` still exists and still bumps everything, for the
    occasions a deliberate whole-console rebuild is right.

`patch_framework_new_snes_host` holds sixteen titles in one function, so it is
cut into sections by `rr-scope:` markers inside the generated source; those are
C comments, read out of the raw text, inert to the compiler. See
[PATCH_SCOPES.md](PATCH_SCOPES.md) for the rules, for `--describe`, and for the
titles each console's table is held to.

### The table was never half written (rr-spc-lost-76)

`-74` asked "what did the losing instruction consume", and its first run answered
it even though half the report did not print.

The missing half was a bug in `-74` itself: the jump analysis was gated on
`spc->op == 0x1fu`, but the report fires on a run of NOPs, so the losing opcode
is a NOP by definition and the gate could never open. `-75` found the last
indirect jump in the ring instead and analysed that.

What it showed looked decisive. The ring holds both passes through the same
dispatch, at `$085F JMP [$0FA5+X]`:

| pass | index | slot | target |
|---|---|---|---|
| healthy | `$0A` | `$0FAF` | `$0D34`, a real handler |
| fatal | `$68` | `$100D` | `$ECC4`, erased RAM |

`-75` read that as a half-written table — six slots apart, one good, one empty —
and concluded the driver had dispatched while its own image was still uploading.
So it held such a dispatch: rewind the PC to the jump and retry, bounded at 64,
on the theory that the uploader would catch up in between.

**The run refuted it, and the refutation is arithmetic.** Report #1 lands on the
same `pc=$ECCC` in both builds, and the clock moved from `29199038` to
`29199422` — a delta of 384, exactly `64 holds x 6 clocks`, which is one
indirect `JMP` re-executed 64 times and no other work. Every one of the 64
printed the identical `x=$68 -> $ECC4 holds $00`, and all four reports print the
identical `slot0FAF=$340D slot100D=$C4EC`. A table that is being written changes
between samples; this one never changed at all. The hold was therefore inert by
construction: nothing it waited for was moving.

The premise was wrong for a second reason. Slot `$100D` holds `$C4EC` — bytes
`$C4,$EC` — which is a **well-formed pointer**. `-75` tested whether the byte at
the *target* was zero, which is true of `$ECC4`, and read that as an unwritten
slot. It was a written slot pointing into empty RAM.

**The index is what is wrong.** Entries 0–9 of the table form a dense ascending
cluster — `$0B18 $0B72 $0BB6 $0CD7 $0CE6 $0D34 $0D70 $0D8F $0D9B $0DA2` — all of
them in the low half of driver memory. Entry 52, which `x=$68` selects, points at
`$C4EC`, far outside that cluster. The index did not drift; it jumped.

Where it comes from is the five instructions before the jump:

```
$0850  F4 44      MOV A,$44       A=$8B
$0852  FB 54      MOV Y,$54       Y=$11
$0854  DA 00      MOVW $00,YA     dp[$00]=$8B dp[$01]=$11
$0856  8D 00      MOV Y,#$00
$0858  F7 00      MOV A,[$00]+Y   A=ram[$118B]=$34   <- the index
$085D  1C         ASL A           A=$68              <- the byte offset
```

The healthy pass reads `$05` from `$221D`; this one reads `$34` from `$118B`. A
static, out-of-range index is a dispatch that ran against state nobody
initialised for it — not one that arrived early.

`-76` therefore stops pretending to fix anything and **records instead**:
every indirect dispatch is captured *at the jump*, with the two dp bytes that
formed the pointer, the pointer, the index, the slot and the byte at the target.
Two entries differ in the index and in the pointer, which is the fact the last
three revisions could not see.

That required relabelling the old `[spc_lost] state` line. It is printed after
the NOP slide, and the slide is what overwrites these addresses — `$44` holds
`$8B` at the jump and `$4F` eight NOPs later — so reading it as the jump's inputs
is exactly the mistake `-75` made. It is now `state(after slide)`, and the
dispatch ring carries the jump-time values.

`-75`'s deferral is gone. It never blocked anything that mattered and its
mechanism could not have worked.

One test-side lesson, because it cost a failed `ctest` on a build that was
otherwise correct. `-74` asserted that the literal `if (spc->op == 0x1fu) {`
never appears in the patch source, meaning "the report must not key on the
losing opcode". `-76`'s recorder legitimately gates on the dispatch opcodes, so
the ban outlived its reason and failed the build. The gate is now a named
predicate, `rr_spc_lost_is_dispatch()`, asserted by name, and
`tests/patch_scope_test.py` now checks negative assertions the way it already
checked positive ones: a `== npos` claim about text that still exists fails in a
second, anywhere, with the offending text in the message.

`buildFlavorFor` no longer includes the console-wide revision in the SNES or
Genesis flavour, and `nativeBuildVersionMatches` no longer gates those consoles
on `requiredRunnerVersionFor` -- doing either would put the old behaviour back,
since bumping the revision moves every title's "required version" at once. The
revision is still displayed and still checked against the helper's report, so a
launcher and a script that disagree are refused rather than recorded.

## Diagnostics

`RR_VERBOSE=1` in the environment the launcher is started from is forwarded to
the hosted game and switches on the runtime trace added by
`_FRAMEWORK_PATCH_REVISION`. Two families print to the host's stderr:

- `[wai_trace]` / `[interrupt_driver]` / `[interp_cap]` — guest WAI yields,
  interrupt deliveries, and interpreter caps (bounded budgets).
- `[frame-state]` and `[frame-pixels]` — for `RR_FRAME_TRACE` frames from
  `RR_FRAME_TRACE_START` (verbose launches default to 2400 frames from 0, about
  forty seconds, so the window reaches a title screen; the native defaults are
  240 and 0) the display registers the renderer was handed
  (`inidisp`, `tm`/`ts`, `bgmode`, `cgwsel`, `cgadsub`, the window enables and
  the field parity) and an FNV-1a hash of the pixels it produced from them.
  This separates the two ways a picture can alternate between two states on
  consecutive frames — the guest rewriting display registers per field, or the
  host rendering one of the two fields from a stale register baseline — which
  a screenshot pair cannot distinguish. Both lines print when what they report
  *changes*, and once a second otherwise, because three identical lines per
  frame is seven thousand lines a window with the heartbeat buried in it;
  `RR_TRACE_ALL=1` restores the old every-frame output.
- `[raster]` — the raster journal, per rendered frame: which field the beam
  driver replayed, how many register writes that field recorded, the display
  registers it restored as the baseline, and how many V=225 field boundaries
  have been crossed; plus a line at every boundary carrying the entry count of
  the field it closed. `repeat=1` means two renders named the same journal with
  no boundary between them (the same field was presented twice);
  `closed_entries=0` means a boundary closed a field that recorded nothing, so
  the next render had only a baseline to draw — and if the guest held forced
  blank when the boundary fired, that baseline is a blank screen. This is the
  window into "one frame of the picture, one frame black". The per-frame render
  line is sampled the same way as `[frame-state]` (`RR_TRACE_ALL=1` for all of
  them); boundary lines always print.
- `[heartbeat]` — once every 60 fields: the resume position the driver will
  restart from, whether the CPU is WAI-halted, how many NMIs and IRQs were
  delivered in that window, and the state the next delivery depends on —
  `nmi_en=` (NMITIMEN bit 7), `irq_line=`, and `handler=` (an interrupt handler
  is mid-flight across fields). A static picture with zero NMIs is a delivery
  problem; a static picture with 60 NMIs is a handler that never returns. This
  is the first thing to read when a title stops drawing, because every other
  trace is silent by construction at that point. `nmi_en=0` together with
  `handler=1` is a handler that masked NMI and has not returned yet: before
  `rr-interrupt-slice-1` that state was permanent, because a handler that
  outlived its field was thrown away with its frame still on the guest stack.
  `hresume=` counts the fields that continued such a handler instead of taking a
  fresh NMI, and `hslice=`/`hcap=` split those pauses into field-slice yields and
  step-cap bails. `hpc=` is where a suspended handler resumes, and `hsp=` the
  guest stack pointer, which answers whether the handler is still on the stack
  at all. A frozen picture with `handler=1` and `hresume` climbing is a handler
  making slow progress; one with `hresume` stuck at 0 is a guest waiting for an
  interrupt that is not being delivered. `hresume=60` with `nmi=0` and `hidle=0`
  window after window is the third case: a handler that never yields, so the
  field is spent continuing it and no vblank is ever delivered. `hage=` counts
  records ended by the field cap (`rr-interrupt-slice-8`, see `### Interrupt
  runs`); if it climbs alongside `hresume`, the handler is spinning and the cap
  is doing its job — but only when it fires: since `rr-interrupt-slice-12` a
  field in which the SPC touched its ports at all counts as progress and does
  not end the record, so `hage=` climbing now means the handshake really is
  dead, not merely slow. `hmask=` counts records that were ended *and* had the
  NMITIMEN NMI bit put back for them, and `hpark=` counts `WAI` parks the driver
  woke by force after four fields with no interrupt delivered at all
  (`rr-interrupt-slice-9`); both are recoveries, not progress, and a run with
  neither is the normal case. `hgone=` counts handlers whose RTI ran
  inside compiled code (the frame was already gone when the slice ended, so the
  stop point was mainline code), and `habandon=` counts suspensions the driver
  gave up on: a handler that resumes without consuming guest time, or returns an
  outcome the driver cannot continue, is dropped after a few fields rather than
  repeated forever. `hidle=` counts `WAI` waits dropped as idle halts (see
  `### Interrupt runs`); `hstale=` counts records that turned out not to hold the
  interrupt frame at all: their continuation was adopted as mainline code
  instead, because mainline must never suppress the vblank. `hnap` does not
  exist — the rev that printed it (0.13.26) parked 256 fields' worth of time per
  field and wedged the game; see `### Interrupt runs`.
- `[slice_wai]` — one line per handler suspension created by a `WAI`, with the
  continuation PC, the guest stack against the pre-interrupt level, the
  pre-interrupt stack, how much guest time the resumed runs consumed (`ran`),
  and whether this was a fresh handler (`resuming=0`) or a handler being
  continued. `ran` near zero at the same PC field after field is a wait that
  never ends; the first line also dumps the last 12 resume-ring writes, which
  names the site that wrote the continuation (`wai`, `quiescent`, `deadline`,
  `irq_pending`, …). Gated on `RR_VERBOSE` or `RR_INTERRUPT_DIAG`, counted once
  at startup, and bounded to 64 lines so it cannot drown a log.
- `[apu_spin]` — a guest polling one APU port at one instruction for 4,096
  consecutive reads, reported three times per stuck instruction (at 4k, 32k and
  ~262k reads) with the value histogram, the port latches, the SPC's program
  counter and both clocks. Unlike `[apu_poll]` it does not require the value to
  stop changing: a handshake whose latch flips between two values spins just as
  hard, and that is what a desynchronised token looks like.
  `dp=` names the guest's direct page, `expected=` the byte the guest compares
  the port against (its token) and `flag=` the byte beside it, which some
  loaders use as a protocol state and others leave at zero — read `flag=` as
  context, not as a protocol field. `xor=` is `last ^ expected`. A handshake
  that is working flips `xor` between the protocol's two tokens (`$80` for
  Donkey Kong Country's upload) at every checkpoint while the latches keep
  advancing; a `xor` that matches neither token is what waiting on something the
  SPC never sends looks like. The samples are taken at powers of two of the read
  count rather than when the loop stalls, so a healthy busy-wait reports just as
  loudly: judge a report by `xor` against the `last=` histogram, never by the
  read count alone. `spcop=` counts SPC opcodes executed since power-on; the
  delta between two checkpoints is the work the driver did in that window, so a
  large delta is a slow driver and a delta of a few opcodes is an SPC held at the
  CPU's clock. `spc_rd=`/`spc_wr=` are the same idea for the ports themselves:
  how many times the SPC *read* `$F4-$F7` and *wrote* them between the start of
  this spin and this checkpoint. They answer the one question the poll cannot —
  did the SPC look at all? `spc_rd=0` over millions of host clocks is a driver
  that never reaches its receive loop (still initialising, or waiting on a timer
  or a DSP register), so the guest's byte is not being ignored, it is not being
  seen. `spc_rd=` above zero with `spc_wr=0` is the opposite: the SPC reads the
  token and chooses not to answer, which is a protocol skew rather than a
  scheduling one. `spc_wr=` above zero with the guest still stuck means the SPC
  *is* writing and the guest is comparing against the wrong token.
- `[apu_ring]` — opt-in with `RR_APU_RING=1` (64 lines per report is more log
  than a working upload deserves). The 64 port events that led to an
  `[apu_spin]` report: CPU
  writes into `$2140-$2143` as they became visible to the SPC (`c`), the SPC's
  own writes to `$F4-$F7` (`w`) and its reads of them (`r`), each with the SPC
  clock, program counter and the opcode in progress (`spc=$04C3/$A9`), which
  separates a receive loop from a delay loop. `exec=` is the number of cycles
  the SPC actually ran and must track `clk=`; a widening gap means APU time is
  being skipped rather than executed, which throttles every handshake. The
  clock distance between a `c` line and the `r` line that answers it is the
  echo latency the guest pays per byte. A stuck upload is a short sequence — a token the
  SPC echoed twice, a byte it never saw — and this prints it in order.
- `[spc_pc]` — **automatic, not opt-in**: printed with every `[apu_spin]`
  checkpoint past the first one (a guest that has read one instruction 32768
  times is the stall worth documenting), up to four dumps per run, each followed
  by an `[apu_ring]` dump whether or not `RR_APU_RING` is set
  (`rr-interrupt-slice-10`, gate corrected in `-11`). Sixteen lines, one
  per distinct SPC program counter the core executed, oldest first, each with the
  opcode and three operand bytes at that address plus `a=`, `x=`, `y=`, `sp=`.
  This is the SPC's own loop, and SPC700 opcodes read straight out of the bytes:
  `E5 F4` is `MOV A,$F4` (read the CPU's latch), `C4 xx` is `MOV $xx,A`, `D0 FB`
  is `BNE -5`, `78 xx yy` is `CMP $xxyy`. A driver that has left its receive loop
  shows a loop with no `$F4-$F7` access in it, which is the whole question.
- `[spc_lost]` — **automatic, not opt-in**: printed the first four times the SPC
  walks a run of eight NOPs after a driver has already run (`rr-spc-lost-73`). No
  65816-family driver executes eight `00`s in a row; a run that long is a program
  counter walking through erased RAM, wherever the RAM happens to be. So the run
  length is the trigger, not the address. The last 128 **executed** instructions
  are kept with the register file and the three operand bytes at each, and the
  whole ring is printed once per slide. The last entry before the NOPs is the
  instruction that lost the PC, and its operands say why: `5F nn nn` is `JMP
  abs`, `1F nn nn` is `JMP [$nnnn+X]` (a zeroed pointer table), `6F` is `RET`
  from a stack nothing was pushed to, `3F nn nn` is `CALL` into a hole.

  `-72` gated on the program counter leaving driver memory (`< $0200` or
  `>= $FFC0`) and that was the wrong test. DKC3's slide reaches `$FFC0` only
  after already walking `$FFA0..$FFBF`, a zero-filled stretch the old gate
  accepted, so the first report arrived 200+ bytes into the slide with all 32
  recorded entries already NOPs — the branch that caused it long overwritten.
  The first real run with the corrected trigger showed what the old one hid:
  the driver was healthy (`spc_rd=988 spc_wr=247`, cycling `$053D`/`$0545`)
  right up to `spc_clk=24771899`, then dead.

  `-74` adds what the losing instruction *consumed*. The ring shows code that
  ran, not the bytes it read, and for DKC3 those bytes are the whole question:
  `$085F` is `JMP [$0FA5+X]`, a lawful indirect jump through a pointer table.
  With `X=$0A` it reaches `$0D34` (`3F 64 0B`, real code); with `X=$68` it
  reaches `$ECC4`, whose first bytes are `00 00 00`. The target *address* does
  not give this away — `$ECC4` sits inside the range driver code occupies — so
  the report prints the first bytes **at** the target and says `ZEROED` when
  they are all zero. It also dumps the table window at `$0FA0` and the driver's
  own `$44`/`$54` index bytes, because `$0858` reads the table index through
  the pointer those two build at `$0850`/`$0852`. The transition from a valid
  small index to `$34` is the bug; this report is what makes it visible.

- `[interrupt_slice]` — a handler paused at its field slice (`reason=slice`) or
  at the interrupt step cap (`reason=step-cap`), with the PC it continues from,
  the guest stack pointer, the CPU clock and the slice it was given. Each pause
  is one field in which the mainline did not run; the handler resumes at the
  start of the next field, before anything else, and its interrupt frame stays
  on the guest stack exactly as an uninterrupted run would have left it.
- `[apu_poll]` and `[apu_spin]` are taken at the B-bus funnel every guest read
  of `$2140-$2143` passes through, not in the interpreter's read path: a title
  whose loader runs as recompiled code never enters that path, and the trace
  stayed silent while the guest spun.
- `[apu_poll]` — the first 24 times a guest poll of an APU port stops changing
  value for 20,000 consecutive polls, with the guest PC, the SPC program
  counter, both clocks and the port latches. A sound-driver upload polls one
  port per byte transferred (Donkey Kong Country's boot loader is `LDA $2140 /
  BNE` in a loop), so this separates "the SPC stopped running" from "the SPC
  runs but never answers" without a logic-analyser round trip.

### APU port timing

The framework's port timing is access-exact: an SPC port access happens on its
own cycle and CPU port writes are mapped onto the SPC clock, which is what a
tight upload handshake needs. Three environment variables expose the model for
triage without a rebuild, and a title that stalls in a port poll is worth trying
against them before the trace is read:

- `SNESRECOMP_SPC_ACCESS_CYCLES=0` — instruction-start timing (the pre-2026
  model), the coarse fallback.
- `SNESRECOMP_SPC_READ_BIAS` / `SNESRECOMP_SPC_WRITE_BIAS` — shift the cycle a
  port access is taken to land on, in SPC cycles.

These are probes, not settings: a fix belongs in the runtime, and the trace is
what says which side moved.

### Interrupt runs

A host-invoked handler owns the CPU until its RTI, so nothing bounded it to a
field. Donkey Kong Country's NMI uploads a sound block a byte at a time through
`$2140` and ran 223 million master clocks — ten seconds of guest time — inside
one delivery, which froze the window for eight seconds before the step cap
fired; the cap then discarded the handler mid-upload, with `$4200` already
written to mask NMI, so the guest never received another vblank and the last
picture stayed on screen for the rest of the run. Handlers now run on one
field's slice and continue from the same PC on the next field, and a step-cap
hit continues the handler the same way instead of discarding it.
`SNESRECOMP_INTERRUPT_STEP_CAP` (default 262144 interpreted steps) is the
backstop for a genuinely wedged handler — a healthy one yields at its slice
first. The guest executes the same instructions on the same clocks either way:
the slice does not speed a slow handler up, it keeps the host presenting fields
while the handler works, and it removes the state in which a handler that masks
NMI can never be resumed.

A suspension also has to be able to end. Three shapes would otherwise resume the
same PC forever, and each is now detected: the handler's RTI ran inside compiled
code, so the bridge never saw it and the slice ended in mainline code (the guest
stack proves it — a handler whose frame is still pushed keeps S below its
pre-interrupt value); the run returned an outcome the driver has no branch for;
or the handler is resumed at one PC while consuming no guest time, field after
field. The first is adopted as a mainline continuation, the other two are
dropped after a few fields with the guest stack and interrupt mask restored, so
a handler that cannot be continued costs a few fields instead of the run. The
`[interrupt_slice]` trace names which happened, and `hgone=`/`habandon=` count
them in the heartbeat.

Continuing a handler across a field is correct but not free: a field spent
continuing a handler is a field whose vblank NMI is not delivered, and a game
that needs the vblank every field sees one frame where there should be ten.
Donkey Kong Country plays that way: its in-game heartbeat shows `nmi=6` per 60
fields with `hresume=54` and `handler=1`, at a host frame rate of 59.0 fps — the
host is idle, the guest is waiting.

A suspension also has to hold a frame. `hsp=` is the guest stack pointer, so
`hsp` at or above the record's pre-interrupt `S` means the interrupt frame is
*not* on the stack: what is being continued is mainline code, and a field spent
continuing mainline code is a vblank the guest never sees. That check catches
records that lost their frame, but DKC's in-game handler switches to its own
stack (`S=$01FF` while the interrupt frame sits at `$02FE`), so it never fires
there — `hstale=0` for a title running at a tenth speed.

The vblanks in DKC go to a **`WAI` inside the handler**, and the disassembly says
what that is:

```
$80E128  CB      WAI
$80E129  80 FD   BRA $80E128
```

a plain wait-for-interrupt loop. The `[slice_wai]` lines show how it is entered
and how it is resumed: `ran=6190` master clocks on the delivery that reaches it
after the frame's work, then `ran=36` and the same `resume=$80E129` on every
resume, eight times, until the stall guard drops the record — and only then does
the next field deliver an NMI (`nmi=6`, `hresume=54`, `habandon=6` per 60
fields). Resuming a wait-for-interrupt loop cannot work: it re-executes the
`WAI` and yields again 36 clocks later, and the interrupt it waits for cannot be
delivered inside the same run because a second frame cannot be nested in this
one.

So a `WAI` inside a host-invoked handler ends that handler for the field: the
frame is popped, the record dropped, and the field delivers its own interrupt
(`hidle=` counts it, `[slice_idle]` names it). The handler runs again from the
vector next field, which is what the wait was waiting for. `rr-interrupt-slice-3`
(launcher 0.13.26) tried the opposite — parking hardware time a line at a time
and resuming — and wedged DKC on its player-select screen with `nmi=0` for a
minute, because 256 parks per field never let anything else run; that approach is
retired.

`rr-interrupt-slice-8` (launcher 0.13.35) closes the other half of the same
question: slice-6 ended a handler that *reached* a `WAI`, but a handler that
never yields at all had nothing stopping it. The field-start check has carried an
age test since slice-5 — a record continued for four fields is not going to
finish — but the slice-pause branch zeroed the age on every re-suspend, so a
*continued* record never aged past one field and the test could only ever fire
for a record that was resumed, paused and resumed again inside a single field.
DKC's sound upload is the case it was written for: an SPC handshake spin
(`LDA $2140 / EOR $00 / BNE`) with no `WAI` in it, continued field after field,
`nmi=0`, `hresume=60`, `hidle=0`, `INIDISP=$8F`. The picture stayed force-blanked
and the ~9-frame cycle the game had already drawn repeated for thousands of
frames; closing and relaunching the game was the only way out, because a fresh
run's upload happened to complete. The age now belongs to the record, and the cap
ends the handler the way an idle halt ends: frame popped, `I`/`D` cleared, record
dropped, this field delivers its own interrupt, and the handler restarts from the
vector — where its own progress lives. The default is eight fields (~130 ms);
`RR_SUSPEND_FIELD_CAP` overrides it and `0` disables it, which is the first thing
to try if a title is seen losing work that a long handler was doing.

`rr-interrupt-slice-9` (launcher 0.13.36) is what the first run of slice-8
showed: the cap fires and the run still dies. Ending a handler is only half of a
field; the other half is that the field must keep something able to wake it.
DKC's upload handler clears NMITIMEN's NMI bit to own the transfer, and when the
cap ended it eight fields in, nothing put the bit back. The mainline it fell back
into is DKC's own field loop at `$00C223`:

```
[slice_age] age=8 cap=8 dropped=$8AB51C sp=$01FF entry=$01FF … nmi_en=0
[heartbeat] frames=60 pc=$00C224 wai=1 nmi=0 irq=0 nmi_en=0 handler=0 …
```

and that repeated for two thousand fields at one `[frame-pixels]` hash with no
`[raster]` entry at all — the guest parked on `WAI` with the mask clear, waiting
for an NMI that cannot arrive, with no code left that could set the bit. Two
things close it. A record now remembers the mask it was adopted with, and every
path that *abandons* a record (the field cap, the stall guard, the
no-known-outcome path, the stale-record path) restores that mask; a handler that
returns normally keeps whatever it set, because that is the guest's decision.
And a `WAI` park with the mask clear and *no* interrupt delivered for four fields
is treated as the permanent halt it is on hardware: `[slice_park]` names it,
`hpark=` counts it, and the field's own vblank is put back so the guest's
handler runs again. Four quiet fields also prove no raster match, cart IRQ or
coprocessor stop was armed, so a title that legitimately waits on something else
is untouched. The cost when the guess is wrong is one extra NMI in a field the
guest had asked not to be interrupted in, against a frozen picture that lasts
until the game is closed.

`rr-interrupt-slice-12` (launcher 0.13.39) fixes what slice 10's dump found by
accident: the field cap was ending handlers that were working. DKC's sound
upload runs inside the NMI handler and handshakes one byte at a time through
`$2140`; the port ring shows every CPU byte read by the SPC and echoed back a
few dozen SPC cycles later, so the transfer was healthy and simply needed
several fields. The cap ended it anyway —

```
[slice_age] age=8 cap=8 dropped=$8AB51C sp=$01FF entry=$01FF frames=34 nmi_en=1
```

— leaving mainline resumed at a point inside the upload with the handler's frame
gone. The measure is now progress, not duration: a field that moved the APU
port-event counters is a field spent on the handshake, so the record keeps its
age but is not ended (eight *idle* fields still end it, which is the case slice 8
was written for). `RR_SUSPEND_HARD_CAP` (default 600 fields) stops a handler that
dribbles one byte per field from running for a minute. `[slice_age]` reports
`events=` and `hard=` so a log says which of the two limits fired and how much
port traffic the record had made.

The same run corrected a misreading worth recording: `[apu_spin] reads=32768` at
`$8AB517` is **not** a stall. That loop's PC and port never change for the whole
transfer, so the counter accumulates across hundreds of *successful* bytes; the
half-and-half value histogram ($81 / $01, $29 / $A9) is the poll seeing the
previous byte's echo between bytes, which is what a working handshake looks like
sampled at powers of two. `[apu_poll]` — 20,000 consecutive reads with no change
of value — is the line that means stuck.

`rr-interrupt-slice-10` (launcher 0.13.37) is diagnostics only, for the half of
DKC's stall no interrupt-side change can reach: the SPC itself. With slice-9 in
place the field loop keeps running, but the guest still waits on a byte the SPC
never sends, and "the SPC never read the latch" and "the SPC read it and would
not answer" need opposite fixes. `[apu_spin]` already reports `spc_rd=`/`spc_wr=`
for the window; the new `[spc_pc]` dump prints the SPC's own loop — sixteen
program counters with the bytes at each — at a stalled checkpoint. That names the
code the driver is stuck in instead of leaving it to inference from the CPU side.

`rr-interrupt-slice-11` (launcher 0.13.38) is a two-line correction to slice 10's
gate, made after the first run of it: the dump asked for *zero* SPC port writes
during the spin, and DKC's stall writes exactly once, so nothing printed. It now
dumps at any checkpoint past 4096 reads and prints the port-event ring beside it
— the CPU's writes, the SPC's reads of them and the SPC's own writes, in order,
which is the whole handshake rather than one instant of it. The `[apu_spin]` line
itself now carries `spcb=`, the three bytes at the SPC's own program counter, so
even a log without dumps says what the driver is executing.

`rr-interrupt-slice-7` (launcher 0.13.30) is a cleanup of the six revisions that
built this: no behaviour change, and the state machine is smaller. Ending a
suspension was written out eight times, once per exit path, and a record that is
cleared by hand in eight places is how DKC was wedged twice — once with the frame
still pushed, once with a record that outlived its frame. Every path now ends in
`rr_suspension_drop()`, which is the only place the record is cleared, so a new
exit path cannot forget a field. The two `getenv` calls that gated the
diagnostics sat on the per-interrupt path — a hundred times a frame while raster
IRQs are flying — and are now read once into `rr_interrupt_diag()`. The
`[slice_wai] stall` line described the re-resume behaviour that slice-6 removed
and could only ever print a misleading "stall", so it is gone. Two invariants
worth knowing when reading this code: a suspension is always a slice pause
(`slice_pause` is set by the one place that suspends, so the wake-armed branch in
the field loop is retained only because the save-state format carries its flag),
and a record cannot both be suspended and have taken a `WAI`.

### Hosted Super Mario World

The hosted SMW flow plays the level the launcher names by putting that room's
level number into the overworld's own position table — and the room's ninth bit
into `$1F11` — while the player is on the map, and then letting the player enter
a level in the game's own way. The exit table is not touched: a pipe writes it. What that flow may touch in game RAM is not
guesswork any more: every address below was read out of the exact catalogued ROM
(`6b47bb75…`, LoROM, bank 0 at file offset `addr - 0x8000`).

| Address | Actually is | Evidence in the ROM |
| --- | --- | --- |
| `$0DBE` | The **live** lives counter, lives minus one | `$0F48`: `LDA $0DBE / INC A / JSR $9045` — the HUD draws counter + 1; `$D0D8`: `DEC $0DBE / BPL` on death |
| `$0DB4` / `$0DB5` | Per-character **copies** of `$0DBE` | `$20C4`: `STA $0DB4,X` at map entry; `$1E24`: `LDA #$04 / STA $0DB4,X` is a new game's five lives. Nothing else writes them |
| `$1496` / `$0071` | The death animation's frame counter and the reload flag | `$D0C3`: `LDA $13 / AND #$03 / BNE / DEC $1496`; the death routine spends the life only once the counter reaches zero |
| `$0F31-$0F33` | Level timer's hundreds / tens / ones digits | `$D0F5`: `LDA $0F31 / ORA $0F32 / ORA $0F33` decides the time-out |
| `$0DDA` | The game's own copy of the music register | `$4535`: `LDA $0DDA / BMI / STA $1DFB` — bit 7 is the star/P-switch flag |
| `$1DFB` | The music request the sound driver plays | the level's own request is `$00:9739` (`LDA $0DDA / CMP #$40 / BCS`), the map's is `$00:96C8` |
| `$0100` | Game mode. `$0B` load the map, `$0E` map, `$0F` fade into a level, `$13` load it, `$14` level | `$D0F8`: `LDY #$0B / STY $0100` on a death with lives left |
| `$19B8` | Exit table, 32 bytes, one per map screen: the destination room's **low 8 bits** | `$05:D7B3`: `LDX $95` (`$97` if `$5B` bit 0), `$05:D7BD`: `LDA $19B8,X`, `$D7C3 STA $0E` — unconditionally, before the secondary-exit branch |
| `$19D8` | Written beside `$19B8` with "this exit is a secondary one"; **not** part of the room number | `$0D:A52B`: `LDA $0A / AND #$1F / TAX / LDA $5A / STA $19B8,X / LDA $0B / AND #$01 / STA $19D8,X / LDA $0B / LSR / STA $1B93` — the map's own exit setup. There is no `LDA $19D8` anywhere in the ROM, so the loader never sees it |
| `$1B93` | The **secondary exit's number**, not a flag: `0` for a normal exit | same routine: `LDA $0B / LSR / STA $1B93`; `$05:D7D4`: `LDA $1B93 / BEQ $D83B` picks the plain path |
| `$1F11` | The room's **ninth bit**, one byte **per player** — and the same byte picks which half of the position table is read | `$05:D88B`: `LDA $0DD6 / LSR / LSR / TAY / LDA $1F11,Y / AND #$000F / BEQ` else `ADC #$0400`; `$05:D8AE`: `LDA $1F11,Y` (8-bit) `BEQ` / `LDA #$01` / `STA $0F`. The index is the character, not the world: `$04:8E55`: `LDA $0DB3 / AND #$00FF / ASL A / ASL A / STA $0DD6` |
| `$0109` | The room, when the load was not entered from the map: a translevel the loader makes a room of (`< $25` as it is, else `-$24`) | `$05:D842`: `LDA $0109 / BNE $D8A2`; `$D8A2`: `CMP #$25 / SEC / SBC #$24` |
| `$7E:D000` | Overworld position to translevel, one byte per position slot, `+$0400` for a submap | `$05:D89B`: `LDA $7E:D000,X` with X built from `$1F1F,X`/`$1F21,X` at `$D850` (`$D87E`), `+$0400` at `$D895` |
| `$1F17` / `$1F19` / `$1F1F` / `$1F21` | The **position words**, four bytes apart, one set per player (`$1F17,X` with `X = $0DD6`) — not submap bytes | `$04:8540`: `LDX $0DD6 / LDA $849D,Y / AND #$01FF / STA $1F17,X / LSR / LSR / LSR / LSR / STA $1F1F,X`, and the same for `$1F19`/`$1F21` from `$84D3,Y` |
| `$0F31` init | The level's time limit, from the header byte's bottom two bits | `$05:857D`: `LDA $141A / BNE` skips `LDA $05:84D7,X / STA $0F31 / STZ $0F32 / STZ $0F33`; the table is `00 02 03 04` |
| `$141A` | "Entered through an exit", not "came from the map": also gates the time limit and the entrance setup | `$05:857D`, `$05:D7AB`, `$00:96DB` — three `LDA $141A` tests, one meaning |
| `$0E` / `$0F` | Room number, low byte and ninth bit, assembled by the loader | `$05:D7E0`: `LDY $0E` then `LDA $F800,Y` — read straight after the two writes above |
| `$13BF` | The translevel that was **read**, stored for the beaten/secret flags — *before* the room is derived, so it does not say which room's data was loaded | `$05:D899`: `LDA $7E:D000,X / STA $13BF / CMP #$25 / SEC / SBC #$24 / STA $0E` — `$38` for a room `$114`, and `$0E` is what indexes the level data |

`rr-interrupt-slice-53` (launcher 0.14.45) is the first revision that works from
that table, `rr-interrupt-slice-56` (launcher 0.14.48) is the first to point the exit
table, `rr-interrupt-slice-61` (launcher 0.14.54) is the one that stops pointing
it, `rr-interrupt-slice-62` (launcher 0.14.55) is the one that stops
substituting frames and reads the room's ninth bit out of `$1F11` per player, and
`rr-interrupt-slice-63` (launcher 0.14.56) makes the load trace name a load that
moves the room, refuses a clear that was standing before the level started, and
diffs the pair of frames behind a two-frame strobe;
launcher 0.14.49 changes only the level pool and the line that logs it. `rr-interrupt-slice-54` (launcher 0.14.46) is the same
behaviour as one module, `patch_framework_smw_host` in `scripts/build_snes.py`,
which emits the block at the head of this section into `beam_frame_driver.c` and
owns both of its call sites; before that the flow was spread across the heartbeat patch
and the interrupt-slice patch, with the entry point inside the heartbeat's own
verbose gate. The module is built the way this port's other decisions are: named
addresses with the instruction that establishes each one, one `RrSmw` state
struct instead of eight file-scope flags, and one function per concern
(`rr_smw_apply_lives`, `rr_smw_aim_load`, `rr_smw_ow_slot`,
`rr_smw_apply_music`, `rr_smw_apply_clock`, `rr_smw_note_exit`,
`rr_smw_note_level`, `rr_smw_track_map`, `rr_smw_note_clear`) driven by
`rr_smw_step`. The presenter asks it nothing: since 0.14.55 the module has no
say in what reaches the screen.

The three defects it fixes:

- **The flow only ran with `RR_VERBOSE` set.** `rr_smw_step()` — the level
  injection, the auto-advance detector and the per-field state work — was called
  from the heartbeat, after the heartbeat's own `if (!s_rr_beat_on) return;`. A
  normal run therefore never injected anything; only verbose runs, whose logs
  this port has been debugged from, behaved as designed. The step now runs first.
- **The music register copy was being poisoned.** The warp wrote `$0DDA = $FF`
  "to stop the music". Bit 7 of `$0DDA` is the star/P-switch flag, and the
  restart routine at `$4535` is `LDA $0DDA / BMI / STA $1DFB`: with `$FF` left
  there the game itself refuses to start music afterwards, which is exactly the
  reported "no music after dying and coming back to the map". Nothing on the SPC
  or port side was wrong. The register is no longer touched — the level reload
  sets its own music.
- **Three lives were written to the level timer.** The old code wrote `3, 0, 0`
  into `$0F31/$0F32/$0F33` when they were zero, which sets the timer to 300 and
  never touched lives at all.

Three lives then took two more revisions to get right, and both failures are
worth keeping:

- **A per-field clamp shows one life too many and freezes the count.** The HUD
  draws `$0DBE + 1` (`$0F48`), and `$0DB4/$0DB5` are only the copies the map
  makes at entry (`$20C4`). Holding all three at "three lives" therefore showed
  four, and holding them *every field* meant the value a death left behind was
  immediately stood back up again — the displayed count never moved. Lives are
  now one write to `$0DBE` (with the two map copies beside it), made once on
  the first field of the run; the game owns the counter from then on. `RR_SMW_LIVES` overrides the number (3 by
  default, `0` leaves the game alone).
- **The reload hijack ate the death.** The flow also re-injected whenever
  `$0071 = 9` with `$1496 = 1`, reading that as "the guest is reloading the
  level". It is the last field of the death animation (`$D0C3` counts `$1496`
  down; the routine spends the life on the next one), so the injection fired
  before `DEC $0DBE` could run: the level restarted and the life was never
  spent. That branch is gone. A death now plays out — the counter drops, the map
  reloads, and the next level entered is redirected again, because the exit
  table is pointed at the stage's room on every field the player spends on the
  map.

### Choosing the level

A level's number is chosen when the level is **loaded**, not when the player
enters it. Mode `$13` (`$00:96AE`) calls `$05:D796`, and the loader takes the
room from one of three places (`$05:D7AB`, `$05:D842`, `$05:D89B`):

| First test | Second test | Source of the room |
| --- | --- | --- |
| `$141A` non-zero | — | the exit table for the player's screen (`$19B8,$95`), bit 8 from `$1F11[$0DD6>>2]` |
| `$141A` zero | `$0109` non-zero | `$0109` itself: `$D8A2` makes a room of it (`< $25` as it is, otherwise `-$24`), bit 8 from `$1F11[0]` — **held at zero** by this port, because it also gates the music below |
| `$141A` zero | `$0109` zero | the **overworld position table**: `$7E:D000` indexed by the ten bits `$1F1F,X`/`$1F21,X` (X = `$0DD6`, `+$0400` for a submap) hold, i.e. the level under Mario's feet |

`$141A` is therefore **not** "came from the map". It is "came through an exit",
and it gates two other things that cost this port a revision each:

| Site | With `$141A` non-zero |
| --- | --- |
| `$05:857D` `LDA $141A / BNE` | the level's **time limit is never initialised**: `STA $0F31 / STZ $0F32 / STZ $0F33` is skipped, so the clock reads 000 for the whole level |
| `$00:96DB` `LDA $141A / BNE` | the level-entrance overworld setup (`JSL $04DC09`, the map's BG registers for this submap) is skipped |

An earlier revision set `$141A` to 1 for the length of the load in order to reach
the exit table. That is what made custom levels load — and it is also exactly what
emptied the clock, which is the *"time is at 0 permanently, it should be 300"*
report. The flag is no longer written, and neither is the exit table:

- **`$19B8` is not written at all.** It used to be filled with the room's low byte
  on every map field, on the theory that nothing reads it before a load. Something
  does: a **pipe**. A map entry leaves `$141A` at zero — the load trace prints it
  on every line — so the table was not the thing selecting the room on the way in,
  but a pipe inside a level *is* an exit entry with `$141A` set, and it read the
  pointed byte, rebuilt the pipe's room as this stage's room, and dropped Mario at
  a position that was never a pipe exit. That is the *"entering a pipe in a level
  insta killed me"* report.
- **`$7E:D000`** — the overworld's position-to-translevel table — is the one lever
  that selects the room. It is written at the player's own slot, for the length of
  a load that **came from the map**, and nothing else. The slot is the ten-bit
  index the loader builds at `$05:D84D`, plus `$0400` when the submap byte is set,
  and the byte written is the translevel the loader turns back into a room at
  `$05:D8A2`: the room itself below `$100`, and `room & $FF + $24` above it.
  `$0400`'s half of the table is memory the main map never uses, and the byte is
  put back on the first field of the level, so the map draws as the player left it
  when they die.
- **`$0109` is held at zero**, not used as a lever: it is also what the load reads
  to decide whether to request the level's music (`$00:971B`). Writing the room
  there silenced the level and left the previous track playing — the *"it's the
  title screen music, and after dying it's the overworld music"* report.

A load that did **not** come from the map — a pipe, a bonus area, a death — is
left entirely alone. The module tracks which screen the transfer started from and
aims only the ones the map hands over; `[rr_smw] load (not the map's)` marks the
others in the log.

Bit 8 of the room is not a table: the game takes it from `$1F11[$0DD6>>2]`, the
room's ninth bit — one byte per player, and not a submap-per-world table. The
level init clears it on its way in (`$00:96D8 STY $1F11` with `Y = 0`, three
bytes before its own `JSL $05:D796`), which is the open question in
`### Where the room comes from`. That byte is written for the length of the load
and restored on the level's first field. `$0E` and `$13BF` are *outputs* of the load, which is why
writing them cannot select a level — an earlier revision did exactly that, and the
report is worth keeping in full: *"its trowing me into the Test level now shich
should not happen. maybe dont try a teleport but if trying to go to a level it
should lead to the level for the gauntlett"*. `$19D8` (secondary exit), `$1B93`,
`$0100` and `$0DD6` are never written either.

The loader is traced and its answer is logged. `[rr_smw] load%s:` prints what the
loader is looking at, three lines per mode change — whether the transfer came from
the map, `mode`, the value the *game* left in `$141A` and `$0109` before this
module touched either, the position index and its submap byte, the slot, the
screen, the exit byte, `$0E`/`$0F`/`$13BF`, and the music byte with what the sound
driver was last handed. Then, once per entry:

```
[rr_smw] level: asked $009, $13BF=$09 -> $009 (match); ninth bit $1F11[0]=$01 makes the room $109  <- not this stage's
```

`$0E` is scratch by the time a field ends (the background loader writes it), so
the room is read back from `$13BF` — the translevel the loader stored, which
nothing else writes — **and** from `$1F11`, because `$13BF` alone cannot tell a
room's ninth bit (see `### Where the room comes from`). `game[$141A=...]` is the line worth reading first:
zero is the map-entry route (the clock is initialised, the position table is read),
non-zero is an exit entry — a pipe.


### The level clock

`$0F31/$0F32/$0F33` are the timer's hundreds, tens and ones digits, and they are
initialised once, in the load, out of the level's own header (`$05:8570`): the
header byte's bottom two bits index the table at `$05:84D7` — `00 02 03 04`,
i.e. no hundreds, 200, 300, 400 — and the entry goes into `$0F31` with the other
two cleared. This is the block the `$141A` test above skips.

With the flag left alone the block runs, so a map entry gets its level's own
limit. `[rr_smw] clock:` reports it once per entry, on the level's first field:

```
[rr_smw] clock: 300 from the level's header
```

A clock still at 000 on that field after a load the game itself flagged as an
exit entry (`$141A` non-zero) is a clock that was never initialised, and 300 is
put in its place. A clock at 000 after a map entry is the level's own answer —
index 0 of that table is "no time limit" — and is left alone.

### The level's music

The loader works the level's music out and stores it in `$0DDA` with two flags
(`$05:854E`): bit 7 is the star/P-switch flag, carried over from what was there,
and bit 6 means "this is the number that was already loaded, do not restart it".
The request is made far later in the same mode (`$00:9729`) and is skipped in two
cases: `$0DDA >= $40` (`CMP #$40 / BCS`, i.e. either flag), and `$0109` being
neither zero nor `$E9` (`LDA $0109 / BEQ / CMP #$E9 / BNE`). The second is why
`$0109` is not a lever here: naming the room through it silenced the level and
left the previous track playing, which is the *"it's the title screen music, and
after dying it's the overworld music"* report.

Whether a request ever *arrived* cannot be read from `$1DFB`: the NMI empties
that queue into the sound port a frame later (`$00:8179`: `LDA $1DFB /
STA $2142 / STA $1DFF / STZ $1DFB`), so it is almost always zero. `$1DFF` is the
value last handed over, and that is the one compared: if it does not carry the
level's track by the level's second field, it is requested again — four fields
at most, and nothing at all when the game's own request landed.

```
[rr_smw] music: $0DDA=$0A (track $0A) $1DFF=$0A $1DFB=$00
[rr_smw] music: track $05 was never handed over ($1DFF=$0A), asking again
```

`$0DDA` itself is never written outside that repair: bit 7 of it is the
star/P-switch flag and `$4535` is `LDA $0DDA / BMI / STA $1DFB`, so a value left
there silences the map and every level after it. The load trace carries `$0DDA`
and `$1DFF` on every line, so a silent level can be read off one line.

### Pipes, bonus areas and deaths

A load that came from **inside** a level is the game's own, and this module writes
nothing at all on that path. The level sets its own exit up before the loader
runs: `$05:DBA5` — the in-level twin of the map's `$0D:A52B` — reads `$1B95`,
takes one of the two bytes in the table at `$05:DBA9` (`{ $00, $C8 }`), stores it
in `$19B8` for the player's screen and sets `$141A` (`INC $141A`). That is why a
pipe is also the one thing the old exit-table lever could not survive: the aim
rewrote all 32 bytes at the end of the very field the pipe had written its own in.

`[rr_smw] exit entry:` records what the game chose, once per entry:

```
[rr_smw] exit entry: the level's own -- $141A=$01, exit[$05]=$C8 ($1B93=$00 $1B95=$01), $13BF=$59 kept
[rr_smw] load (not the map's): mode=$13 ... screen=$05 exit=$C8 ... $13BF=$59
```

`$13BF` is the level the run is in, so it staying put is the answer to *"did that
pipe take me to another level?"*: the clock is not re-initialised either
(`$05:857D` is skipped for an exit entry), so the HUD's timer carries straight on.

Since `rr-interrupt-slice-68` (launcher 0.14.61) that line also carries the
transition's own bytes — `trans=` `$141D`, `start=` `$1425`, `sub=` `$1B9B`,
`id=` `$13C1`, `game=` `$0D9B`, `fade=` `$0DAE`/`$0DAF`/`$0DB0`, and `$1493`/
`$0DD5` — because a load that never becomes a level is decided entirely by them.

### Donkey Kong Country: the frame routine is handed the level

`rr-interrupt-slice-89` (launcher 0.14.84) hosts Donkey Kong Country the way
Super Mario World is hosted: the launcher picks the levels, the runtime holds the
entrance, and each clear comes back as one line. Sixteen runs, each one a step
closer.

**0.14.68: nothing started.** The module wrote `$7E:0508` -- the routine the game
calls once a frame -- and waited. The log is the intro for twenty-four seconds
and then a jump that only happened when the player pressed Start:

```
[rr_dkc] aim: holding entrance $27 ... (handler=$0000 $050A=$0000 lives=$05)
```

`handler=$0000` is `$0508` empty: the intro and the title screen run their own
frame code and never look at `$0508`, so nothing written there was read.

**0.14.69: the level started, and it was 1-1.** The loader is `$80827B`, and the
field its handler appears in is the field it runs in:

```
$8082E8  LDA $40 / ASL / TAX / LDA.l DATA_81D102,x / STA $1E15
$8082A2  LDA $3E / JSL $BCBAAD / LDA $40 / STA $3E     $3E becomes $40
$8082AC  LDA $3E / BNE ... / LDA #EntranceID_JungleHijinxs_Main / STA $3E
```

That build stopped aiming thirty fields after the jump; the loader ran two
seconds later, `$40` held whatever the intro left, and `$8082AC` supplied its own
default: Jungle Hijinxs, the first level in the game.

**0.14.70: black screen.** Aiming until the level runs was right, but skipping the
intro by writing `$7E:001C` every field was not. The NMI prologue is

```
$A976  JML $80A97A
$A97A  REP #$30 / PHA / PHX / PHY / SEP #$20 / LDA $4210 / LDA #$8F / STA $2100
$A98B  JMP ($001C)
$A98E  ... / LDA $051A / STA $2100 / REP #$30 / PLY / PLX / PLA / RTI
```

so `$1C` is the frame switch: `$80A9` runs a frame, `$A98E` is the do-nothing NMI
that puts `$2100` back from `$051A`. Forcing `$1C = $80A9` one second after
power-on ran the level start while the boot sequence was still going; `$8070`
sets `$051A = $0080`, and the run ended with a blank screen, the CPU parked on a
`WAI` loop (`pc=$00C223`, `sp=$01FF`) and `$1C` left at `$A98E`.

**0.14.71: wait for the game, then take it.** The module writes `$1C` never, and
starts nothing until the game is running its own frames -- `$1C == $80A9`, or a
handler from the level tables already in `$0508`. That is the state the map's own
A press runs in; the level then loads and plays. The wait is the game's boot, and
it reports itself:

```
[rr_dkc] wait: the game is still booting (handler=$0000 $1C=$E677 $050A=$0000) after 300 fields
```

The boot sequence in the 0.14.71 log, one `wait:` line every five seconds:
`$1C` = `$0000` -> `$BC9E` -> `$BC9E` -> `$F387` -> `$F848` -> `$E677`, and the
level starts about twenty-five seconds after launch.

**0.14.72: a run of stages is one process.** The launcher's auto-advance used to
stop the game after every clear and start the next stage from scratch -- for DKC
that meant the twenty-five second boot again, which is what "I completed the
level and it restarted the game" was. Now every consecutive DKC stage after the
current one is handed to the running process:

```
DKC gauntlet: 7 consecutive stage(s) play in this one process
[rr_dkc] levels: 7 stage(s) in this process: $0D $01 $27 $A5 $40 $30 $68
```

Each clear is still one `[rr_dkc] level_complete`, the module arms the next
entrance, and the next level starts from the map as soon as the level ends:

```
[rr_dkc] level_complete
[rr_dkc] next: entrance $01 (stage 2 of 7 in this process)
[rr_dkc] level: entrance $01 (asked $01) handler=$9723 ... seq=2/7
```

The launcher counts those clears against its own stage list without stopping the
game; the last stage of the run falls through to the ordinary path, which stops
the process and launches whatever comes next.

**0.14.74: a subarea is a level like any other.** The aim was rewritten on every
field the level tables were in while the level was not running -- correct for the
one load a stage start causes, wrong for every load the game runs afterwards. A
bonus barrel's subarea is a level in this game: the barrel runs the same loader
(`$8279`) with the subarea's own entrance in `$3E`, and the way out runs it again
with the level's *from-bonus* entrance, the one that puts the Kong back at the
barrel's exit rather than at the start. Writing this stage's entrance over either
of them loaded the main level from its own entrance instead, which is *"going in
subareas just puts me at the beginning of a stage"*.

The aim now belongs to the stage start, not to the level: it is armed when
`$0508` is handed `$8070`, held on every field until `$9723` runs, and spent from
then on. A load the game runs by itself is described once and left alone, and it
is not a reason to start the stage again either -- a start is taken only when one
is owed (the first of the process, the map after a clear, or a game over after
the level tables went quiet for good), not merely because they went quiet for a
moment. The two lines, as `tests/dkc_host_state_test.py` produces them:

```
[rr_dkc] subarea: the game is loading its own level (handler=$8279 $3E=$8A $40=$8A, asked $27) -- left alone
[rr_dkc] subarea: back in the level (handler=$9723 $3E=$8A)
```

`$3E` is the game's there, so `$8A` in that second line is whatever the barrel
came back with -- the from-bonus entrance -- where 0.14.72 would have printed
`asked $27`.

**0.14.75: a clear owes the next stage.** With the subareas working, a completed
stage stopped instead of advancing: the Kong stood on the world map until the run
was abandoned. The cause is in the map's own handler table, `$81F0`:

```
$81F0  {$82D2, $9723}      the map: its loader, then its frame routine
$81E4  {$8279, $9723}      a level: its loader, then its frame routine
```

The map **runs the same `$9723` a level runs**. After a clear the level hands over
to `$82D2` for about a field and `$9723` follows, so the module -- which only
looked outside the level set, and only after a 45-field grace that is longer than
that window -- never saw a moment it was allowed to take. It sat in its "the level
is running" branch, counting fields on the map.

A clear now owes the next stage, and the debt is paid at the first opportunity:
the first field outside the level set (no grace at all -- a stage that has been
cleared does not need to wait), and if the set never lets go, from inside it once
the exit sequence has had its time. Both paths go through the same `$8070` write
the map's A press uses:

```
[rr_dkc] advance: nothing took the next stage after 480 fields (handler=$9723 $057D=$0000 $3E=$27) -- starting entrance $16
[rr_dkc] start: handler $9723 -> $8070 (the frame routine calls it), entrance $16, lives $05 (the clear never came back, jump 2)
```

The 480 fields are eight seconds, which is the level-end tally plus the map's
walk; a stage that ends where the outside branch *can* see it (`$82D2`, the map's
load, or any other handler between the two) is taken immediately instead, and says
so with `(the clear)` as the reason on the `start:` line.

**0.14.76: the clear does not arrive while the level is running.** The subarea
fix made "auto advance did not work" true again, and the run went back to 1-1 a
second time: *"auto advance did not work and im in 1-1 for the second time"*.
`$057D` bit 4 was read only from inside the level's own frame routine (`$9723`),
and the exit door's own sequence takes `$0508` off the level set before the tally
— so the bit was set while the module was looking at something that was not the
level, was never spent, and the stage was started again from its own entrance
when the map came up.

The clear is now read before the handler is dispatched, in every state the module
can be in, and a clear owes the next stage from that moment:

```
[rr_dkc] level_complete
[rr_dkc] next: entrance $16 (stage 2 of 7 in this process)
[rr_dkc] start: handler $82D2 -> $8070 (the frame routine calls it), entrance $16, lives $05 (the clear, jump 2)
```

`tests/dkc_host_state_test.py` pins that exact shape: a level that runs, arms the
clear, then leaves the level set before the door's bit arrives still advances to
the next entrance instead of replaying its own.

**0.14.77: `$9723` is not proof of a level.** The 0.14.76 log is the whole
story in three lines:

```
[rr_dkc] subarea: the game is loading its own level (handler=$822C $3E=$16 $40=$00, asked $D9) -- left alone
[rr_dkc] subarea: back in the level (handler=$9723 $3E=$16)
[rr_dkc] level: entrance $16 (asked $D9 MISMATCH) handler=$9723 ...
```

The game loaded **the world map** through the level tables at boot, the module
took the `$9723` that followed for "a level of ours is playing", and from then on
it was waiting for a stage to end that had never started. Every stage of the run
arrived as the map's own 1-1 — *"all the other times it send me into 1-1"* — and
the one clear it reported was 1-1's.

`$81F0` is `{$82D2, $9723}`, so the map runs the same frame routine a level runs.
What is running is ours only when the entrance it dispatches is the stage's —
`LDA $3E / ASL / ASL / TAX / JSR.w (DATA_80C5BD,x)` is the dispatch. Anything else
that runs `$9723` is the game's own, and a stage is started over it:

```
[rr_dkc] first: the game is running entrance $16 on its own (handler=$9723, after 45 fields) -- starting $D9
[rr_dkc] start: handler $9723 -> $8070 (the frame routine calls it), entrance $D9, lives $05 (the game's own level, jump 2)
[rr_dkc] level: entrance $D9 (asked $D9) handler=$9723 ...
```

The same rule settles the clear: after the exit door the game runs its exit scene
on an entrance of its own (`$08` in that log) and never leaves the level set, so
the stage that the clear owes is started over *that* once `RR_DKC_ADVANCE_TIMEOUT`
(360 fields, six seconds) has passed:

```
[rr_dkc] level_complete
[rr_dkc] next: entrance $0C (stage 2 of 2 in this process)
[rr_dkc] advance: the game is running entrance $08 on its own (handler=$9723, after 360 fields) -- starting $0C
[rr_dkc] start: handler $9723 -> $8070 (the frame routine calls it), entrance $0C, lives $05 (the clear, jump 3)
```

`started` now means what it says — a level that dispatched *our* entrance has
run — so a boot that ends on the map is not mistaken for one, and the subarea fix
is untouched: mid-stage, a level that is not ours is left alone.

**0.14.78: the stage is decided at the load, not at the level.** *"i completed
1-1 and got on a level square which was not a level … it shouldent need to
complete 1-1"* -- two things in one sentence, and the same field to blame.
0.14.77 waited for a level that was not ours to **run** and started the stage
over it. That is a level change from inside a level: the boot's own 1-1 was
still played first, and the second start came out of a level whose `$40` had
already been recycled for something else.

The stage is not decided where the level runs. It is decided in the loader,
`$8082A2`:

```
$80829A  LDA $0527 / BEQ $82A5          the continue barrel's ask, cleared here
$8082A5  LDA $3E / JSL $BCBABD          the level's own data
$8082AB  LDA $40 / STA $3E              <- the entrance IS $40
$8082B1  LDA $3E / BNE $82B8
$8082B3  LDA #$0016 / STA $3E           <- and 1-1 when it is zero
```

The game's own level start walks through the same two fields, `$822C` (the
init) and `$8279` (the loader), one field each: its boot load, a game over's,
the map's A press. So that is where a stage that is owed has to stand. The
boot's own load is now asked for the run's entrance instead -- 1-1 never comes
up, and it takes no level start of its own to do it:

```
[rr_dkc] load: the game is loading entrance $16 for itself (handler=$822C $40=$00) -- asking for $27 instead
[rr_dkc] level: entrance $27 (asked $27) handler=$9723 ...
```

The other half is the map's load. `$82D2` is `LDA $40 / STA $3E` too -- its
`$40` is the square the Kong stands on, and putting the stage's entrance there
leaves him on a square that is not a level. Nothing is written on that field at
all. The map coming up is the end of the stage (a clear, or a game over), and
the next one is started from the map's own frames once they are up -- the map's
A press, one second later:

```
[rr_dkc] map: the game is loading its map (handler=$82D2 $3E=$16 $40=$16, asked $16) -- left alone, the next stage starts from it
[rr_dkc] advance: the game is running entrance $16 on its own (handler=$9723, after 60 fields) -- starting $16
[rr_dkc] start: handler $9723 -> $8070 (the frame routine calls it), entrance $16, lives $05 (the clear, jump 1)
```

What is written where, from `$C0:81E1` down:

```
$822C, $8279   a stage that is owed is asked for here, over the load the game
               is running for itself
$82D2          the map's own load: never written; the map is the stage's end
$9723, $9ADA   the running level: ours only if the entrance is the stage's *and*
               a load has run since the last start -- the map's frames dispatch
               the Kong's square, which is not a level either
anything else  the boot, the intro, a game over screen: the last-resort `$8070`
```

**0.14.79: a start the map throws away is asked for again.** *"random levels
work now but auto advance still dowant work"* -- the loads were right and the
advance was not, and the flag that keeps a start alive was dropped one field too
early. `$82D2` is the map's loader, and its init ends by installing the map's
own frame routine over whatever `$0508` held, so the level start written into it
is replaced before the frame machine ever calls it:

```
[rr_dkc] advance: the game is running entrance $16 on its own (handler=$9723, after 90 fields) -- starting $0C
[rr_dkc] start: handler $9723 -> $8070 ..., entrance $0C (the clear, jump 1)
```

The module's "a start is in flight" flag (`aiming`) was cleared on the first
field it saw something else running, and `aiming` was part of what "a stage is
owed" means -- so from the next field on nothing was owed, the map was left
alone, and the run sat on it. The flag is now spent only when nothing is owed at
all, and the start is asked for again by itself:

```
[rr_dkc] start: the level start was replaced after 10 fields (handler=$9723 $050A=$0000) -- asking again
[rr_dkc] advance: the game is running entrance $16 on its own (handler=$9723, after 45 fields) -- starting $0C
[rr_dkc] start: handler $9723 -> $8070 ..., entrance $0C (the clear, jump 2)
[rr_dkc] level: entrance $0C (asked $0C) handler=$9723 ...
```

Three more things changed around it:

* the settle that starts a stage from the map counts **map frames** (90, a
  second and a half) and starts again from zero on any other handler, instead of
  inheriting the exit sequence's count -- the map's init is not over when its
  first frame runs;
* why a stage is owed is remembered (`the clear`, `the map`, `the stage start`),
  so a retry still says what it is retrying and keeps its own patience;
* the level-start budget is twelve writes rather than six, because a retry is
  not a failure.

**0.14.80: a cleared stage is left in a fifth of a second.** *"it still does not
auto advance after completing a level"*, with a log of the level being cleared
at the very end of it. (Superseded by 0.14.82: a clear now ends the game and
the *launcher* moves the run on; the trace below is what 0.14.80 did.) The log says something the module had been assuming away:
**DKC's own way back to the world map does not finish here.** After the exit
door (`14:20:15.9`, entrance `$07`, `$057D` bit 4) the game runs the exit
sequence as entrance `$31` under `$9723` -- and then drops into its sound-engine
handshake and never comes out:

```
14:20:16.649  [apu_spin] pc=$8AB517 adr=$2140 reads=4096  last=$81 expected=$01
14:20:16.751  [apu_spin] pc=$8AB517 adr=$2140 reads=32768 last=$81 expected=$01
14:20:17.298  [apu_spin] pc=$8AB209 adr=$2141 reads=4096  last=$00 expected=$80
14:20:17.928  [heartbeat] nmi=29 irq=29696  irq_line=1
14:20:18.927  [heartbeat] nmi=60 irq=61440  irq_line=1
14:20:19.925  [heartbeat] nmi=60 irq=61440  irq_line=1
```

Tens of thousands of reads of `$2140` per second, then sixty thousand
interrupts per sixty frames. `$82D2` -- the map's load -- never comes. The same
sequence is in the 0.14.76 log of a cleared stage, so it is not new: it is what
this host does at the end of a level, every time. 0.14.79 waited
`RR_DKC_ADVANCE_TIMEOUT` (360 fields, six seconds) for a map that was never
going to arrive, and then wrote the level start *into* the storm, where it was
not called at all -- the run sat there, and 0.14.79's own log ends two seconds
later with the player quitting.

The next stage is now started **twelve fields (0.2 s) after the clear**, while
the exit animation is still playing and long before the handshake starts (0.73 s
in that log):

```
14:20:15.914 [rr_dkc] level_complete
14:20:15.915 [rr_dkc] next: entrance $0C (stage 2 of 53 in this process)
                     ... 12 fields of the exit sequence as entrance $31 ...
14:20:16.1   [rr_dkc] advance: the game is running entrance $31 on its own (handler=$9723, after 12 fields) -- starting $0C
14:20:16.1   [rr_dkc] start: handler $9723 -> $8070 ..., entrance $0C, lives $03 (the clear, jump 1)
```

The transition is never entered, so it cannot swallow the run. The map path is
still there for the cases where the game *does* hand the map over (a game over,
the first stage of a process): `$82D2` is never written, its frames get 90
fields to settle, and a start the game replaces is asked for again.

**0.14.81: the stage the clear moves the run into was a dead end.** 0.14.80 got
the advance firing -- the 142542 log clears 1-2 (`$0C`) and is running 1-4
(`$01`) one field short of a second later, in the same process:

```
14:32:38.213 [rr_dkc] level_complete
14:32:38.407 [rr_dkc] advance: the game is running entrance $0C on its own (handler=$9723, after 12 fields) -- starting $01
14:32:39.855 [rr_dkc] level: entrance $01 (asked $01) handler=$9723 ... $057D=$0010 lives=$05 seq=2/52
```

`$057D=$0010`: **the clear flag is still set at the start of the new stage.** The
game re-arms it on the way into a level -- `$80CF21` is `TRB #$0010` on `$057D`,
and `$80CF21` sits in the level entry -- and a stage started over the exit
sequence never walks through that door, so the bit the exit door had just set
stayed standing. The module reads a clear only once the bit has been seen clear
(`beat_armed`), so it was never armed again: the level the run had been moved
into could not be completed, and the run would have stopped there for good. The
log has it in the very next report -- `$01` still `$057D=$0010` six hundred
fields later -- and the player quit eleven seconds after the start.

Every start now re-arms the flag, the way the game does, and the next clear is
read like the first one. The whole point of the sequence is that the stages are
consecutive: each clear has to be able to arm the one behind it.

**0.14.82: a clear goes back to the launcher.** *"i think at the end i got sent
into another level. Dont do that."* -- asked what the moment after a clear should
look like, the answer was the launcher's: the game window ends, the run moves on
to the next drawn stage, and the launcher shows and starts it.

So a process owns exactly one stage again. The module still holds the entrance
until `$9723` runs, still reports the clear as `[rr_dkc] level_complete`, and
then its job is done -- `done: the stage is cleared -- the launcher moves the run
on` -- and it writes nothing else. The launcher's clear path is the ordinary one
every other game uses: sound, `stopGame()`, `++stage_`, `updateDisplay()`,
`launchCurrent()`. The next stage is therefore drawn *after* the clear, by the
same ramp as every other stage of the run, and it is a stage the launcher drew
and started -- never a level the running game walked into on its own.

The in-process chain of 0.14.79-0.14.81 is gone from the launcher: no
`RR_DKC_SEQUENCE`, no `dkcSequenceLevelsLeft_`, no clear that only bumps a
counter while the game jumps to its next level 0.2 s later. The module keeps
`RR_DKC_SEQUENCE` as its own multi-stage mode, because it is what the harness
drives to prove a clear arms exactly one stage (`tests/dkc_host_state_test.py`),
and case 19 pins the launcher's mode instead: one entrance, the clear reported,
and afterwards no start, `$0508` still the level's own routine, `$003E` untouched.

**0.14.83: the intro is skipped, not waited through.** (Superseded by 0.14.84:
the skip is a pad in the game's hands, not a faster clock.) *"Only the intro is
soooo long. Can you make it so i can skip everything in the intro and get into
the overworld immediatly?"* It is, and the log says why it was: from power-on to
the first field a level start survives, Donkey Kong Country spends about thirty
seconds on its logos, its title screen and the demo that loads 1-1 -- and every
one of those fields is the module waiting for `$1C == $80A9`:

```
[rr_dkc] wait: the game is still booting (handler=$0000 $1C=$0000 ...) after 1 fields
[rr_dkc] wait: the game is still booting (handler=$0000 $1C=$BC9E ...) after 300 fields
[rr_dkc] wait: the game is still booting (handler=$0000 $1C=$F387 ...) after 900 fields
[rr_dkc] wait: the game is still booting (handler=$0000 $1C=$E677 ...) after 1500 fields
[rr_dkc] load: the game is loading entrance $16 for itself (handler=$822C $40=$00) -- asking for $0C instead
```

1500 fields is twenty-five seconds of game time before the run even starts, and
the level then takes another six. None of that wait needs real time, and **none
of it is written** -- the boot is not skipped by poking the game, it is skipped
by not waiting for it:

* the module answers `rr_skip_intro_turbo()` -- 1 from the first field until the
  drawn stage is running, 0 from then on, never again;
* `host_main.c` reads it once a frame where it already reads its own turbo key:
  `paced_realtime` goes false, which also stops the audio producer from being
  metered, and `disableRender` keeps fifteen fields in sixteen from being drawn.
  The framework's turbo path, one flag at a time, without a key to hold;
* the guest still executes its own code in its own order. The logos still play,
  the title screen still comes up, the demo still loads 1-1 and is still asked
  for `$0C` instead. It just happens in a second or two.

The frame the drawn stage runs is the frame the host goes back to 60 Hz, because
that is the frame the run starts:

```
[rr_dkc] boot: skipping the intro (unpaced) until entrance $27 runs
[rr_dkc] level: entrance $27 (asked $27) handler=$9723 ...
[rr_dkc] boot: the drawn stage is running -- normal speed after 1560 field(s)
```

Two guards: a boot that never arms its frame routine gives the speed back with
its `wait:` give-up, and a skip that outlives two minutes of game time gives it
back too, so a game that never gets there cannot leave the host running hot.

**0.14.84: the intro is pressed through.** *"dont just fast forward. cant you edit
ram to make this faster and cleaner? maybe also some button presses."* The
presses are the right answer, and the RAM is not: what the intro waits on is not
a variable, it is **a hand on the pad**. The title screen sits on its own until
Start, and the file select never picks a file. Thirty seconds of game time, and
twenty-five of them are the game idling for a player who has already chosen.

```
[rr_dkc] press: pressing through the intro (Start, then A) until entrance $0C runs
[rr_dkc] press: 20 tap(s) in and the game is still on its intro (handler=$0000 $1C=$BC9E)
[rr_dkc] press: the intro is over -- 612 field(s), 20 tap(s)
[rr_dkc] level: entrance $0C (asked $0C) handler=$9723 ...
```

`host_main.c` builds the word the guest reads once a frame --
`human | (gamepad << 12)` -- and hands it to `RtlRunFrame`. The module ORs
`rr_boot_press()` into it: Start, then A, three fields held every thirty, until
the field the game's own frame routine is up, at which point it answers 0 and the
pad is the player's again. The bits are the framework's own (`SNES_PAD_START`,
`SNES_PAD_A` in `snes_overlay_draw.h`), so a press is a press.

**Why not RAM.** The obvious poke -- `$7E:001C`, the frame switch, to `$80A9` --
is what left 0.14.70 on a black screen, and the disassembly says why it cannot
work from the boot: `$80A9` is the routine the NMI handler jumps through, and it
opens with `LDA #$01FF / TCS` and `LDA $1A6B / BMI $80F8`, where `$80F8` is
`LDA #$80A9 / STA $1C / WAI / BRA` -- an idle loop behind `$2100 = $80` (force
blank). Reaching it before the boot has finished its own init parks the CPU there
with the picture off. The intro **is** the init; the only honest lever is the one
a player has.

The fast-forward of 0.14.83 is gone with it: no `paced_realtime` override, no
`disableRender` override, no run-ahead override. Frames run at 60 Hz the whole
way through, and the intro is short because the game stops waiting.

**The levers.** `$7E:0508` is what the frame routine calls -- `$80A9` is
`LDA #$01FF / TCS / ... / LDX.w #$0000 / JSR.w ($0508,x)` -- and `$8081C9` is the
table lookup that normally fills it: `STA $050A` (base), `STZ $050C` (index),
then `[$050A + $050C * 2]`. This image's tables, from `$C0:81E0`:

```
$81E1  {$822C}                              the level init ($80822E in v1.0)
$81E4  {$8279, $9723}                       the loader, then the level
$81E8  {$8279, $9ADA, $8279, $9ADA}         the variant level entries
$81F0  {$82D2, $9723}                       the map, then the level
```

`$9723` is `CODE_809713`: `LDA $3E / ASL / ASL / TAX / JSR.w (DATA_80C5BD,x)`,
two words per entrance, so **`$3E` while `$9723` runs is the entrance whose code
is playing** -- which is what the trace reports, and what the launcher's stage
name means. `$822C` and `$8279` are the way *into* a level, `$82D2` is the map.

The start itself is the game's: `$8070` in this Rev 2 image, one byte off v1.0's
`$806F`, found by its bytes and identical in shape --

```
$8070  SEP #$20 / LDA #$01 / STA $4200 / STZ $420C / LDA #$8F / STA $2100
$8084  JSL $80C27B                     the once-only init ($0525 guard)
$8094  LDA #$81E1 / JSR $8081C7        the level's handler table
$809A  LDA #$0080 / STA $051A / STZ $2102 / LDA #$80A9 / JMP $810E
$810E  STA $1C / ... / LDA #$81 / STA $4200 / STZ $4016 / BRA $80F5 (WAI)
```

That is where the map's own A press lands (`$80E1F8` -> `$3E = $40` ->
`JMP $80806F`), so this is the game's level start, not a shortcut around it.

**The pick is an entrance ID.** `$7E:003E` is the byte the loader reads, and
every level, bonus room, Cranky's Cabin, Funky's Flights and Candy's Save Point
in the game shares that 8-bit space. The forty the launcher chooses from are the
`_Main` constants of the DKC disassembly
([Yoshifanatic1/Donkey-Kong-Country-1-Disassembly](https://github.com/Yoshifanatic1/Donkey-Kong-Country-1-Disassembly),
`Misc_Defines_DKC1.asm`: `$16` Jungle Hijinxs, `$0D` Orang-utan Gang, `$27` Mine
Cart Madness, `$E2` Really Gnawty Rampage), so a stage name in the log is the
game's own level name. The aim holds `$3E`, `$40` and `$0527` -- the last is what
makes the loader read `$3E` as an index into `$7EF9FC`, a level's continue
barrel, instead of as an entrance -- on every field from the jump until the level
is running. Lives are written once (`RR_DKC_LIVES`, default 5), because nothing
has loaded a save file.

**The clear is `$057D` bit 4.** `$BCB912` is `LDA #$0010 / TSB $057D` on the exit
door's first use, `$80E296` plays `!Define_DKC1_MusicID_BeatLevel` off it, and
`$80CF21` clears it (`TRB #$0010`) on the way into a level, so it cannot be
stale -- which is also what stops one clear from firing twice. Bit 0 of the same
word is "an exit was taken" of any kind (`$B88383`). A clear ends the stage only
when the run has no stages left; otherwise it arms the next leaf and the next
level starts. A game over -- the level set left and the map up with no clear --
starts the current level again, and so does a start the game never took (up to six
of them). A load the game runs for itself does not: `$3E` and `$40` are its own
from the moment the level runs.

What the log says (0.14.71, a real clear):

```
[rr_dkc] level: entrance $0D (asked $0D) handler=$9723 $1E15=$0041 $0527=$00 $0565=$16 slot0=$01 $057D=$0000 lives=$05
[rr_dkc] state: entrance $0D handler=$9723 slot0=$81 $1E15=$0051 $057D=$0008 lives=$04 fields=1200
[rr_dkc] level_complete
```

`entrance` on the `level:` line is the value the game's own level dispatch is
running on. `asked $27 MISMATCH` would mean the game replaced it; `$1E15` is
`DATA_81D102[$40]` written by the loader (`$0041` for `$0D`), and `$0565` is the
entrance an exit hands over to (`$0016` -- Jungle Hijinxs -- unless the level
sets it).

`tests/dkc_host_state_test.py` drives those transitions against a fake WRAM -- a
whole intro that must be left alone, the wait, the `$1C == $80A9` handover, a
pending start the game has not called yet, the init, the loader copying `$40`
into `$3E`, the running level, a bonus barrel loading a subarea of its own and
coming back into the level with the game's entrance intact, a moment outside the
level tables that must not restart the stage, a world map running `$9723` that
must not be taken for the stage, the game's own boot load of 1-1 being asked for
the stage's entrance instead, the map's own load never being written into, a
start the game's own init replaces being asked for again, a clear left in a
fifth of a second because the game's own way back to the map does not finish, a
clear that arrives
after the level set has been left, the clear, a clear whose next stage
the map never hands over (started anyway after the timeout) and one taken on the
first field outside the set, a run of stages
advancing in place, the
last stage of the run handing back, the map after a clear, a game over, an
uncalled start and a boot that never finishes -- so a change to the module has to
keep them. It reads the module out of the patch, so there is no second copy to
drift.

`level_complete` needs `RR_DKC_AUTO_ADVANCE=1`, which the launcher sets when the
experimental auto-advance is on. Without it the module still starts the level and
still traces, and the clear stays manual.

### A clear is recorded in the field the level leaves

`rr-interrupt-slice-71` (launcher 0.14.64) is the auto-advance regression slice
70 introduced, and the coin report that came with it.

The module reported a clear while reading mode `$14` and nothing else. Slice 70
made the level's own end path shorter — the frame-gated countdown at
`$05:B13F-$B148` is only reached when `$0109` is non-zero, and the module now
holds it at zero — so the level records its clear and leaves `$14` in the same
field. The 0.14.63 log ends the level at 00:47:25:

```
flow: mode=$0C was=$14 ... $1493=$01 $0DD5=$01 00:47:25.266
flow: mode=$0D was=$0C ... $1493=$00 $0DD5=$01
flow: mode=$0E was=$0D ... $1493=$00 $0DD5=$01   (the map)
```

Both flags are set and the first field this module sees is already mode `$0C`.
Nothing was reported, so nothing advanced — and a player who is never advanced
walks straight back into the level they just beat, with its Yoshi coins
restocked. The 0.14.63 log does exactly that: `asked $109 (match)` again five
seconds after the clear. That is the *infinite coin* report.

A clear is now read in mode `$14`, `$0C` or `$0D` — the level and the two modes
its end passes through, `$00:A283` being `LDA #$0B / STA $0100` — and never on
the map, where `$0DD5` stands at `1` or `2` for the whole visit and a report
made from it would be the previous level's answer.

`$13CE` was read as a signal for exactly one release (0.14.64) and is **not**
one: it is the **midway point**. `STA $13CE` at `$05:B155` sits inside the gate's
own timed routine (`$B13F` is `LDA $13 / AND #$03 / BNE`, a frame gate; `$B145`
is `DEC $1DF5`), and the overworld reads it back at `$04:8F35` beside `$0DD5`.
Reading it as a clear advanced the run the moment a player touched a checkpoint.
0.14.65 drops it from the test and keeps it in the level line, where it says
whether the level found its own midpoint already passed:

```
[rr_smw] level: asked $109, $13BF=$2D -> $109 (match); ... $17BB=$09, midway=$00 coins=$00
```

### `$0109` is the room, and it was being handed back

`rr-interrupt-slice-70` (launcher 0.14.63) is the answer to *"i entered a ghost
house and i am somewhere completely different"*. The 0.14.62 log has the room the
loader actually chose in a field nobody had read before:

```
load (not the map's): mode=$0F ... $0E=$C5 $0F=$00 $13BF=$41 ...
```

`$0E` is not scratch there — `$05:D8AC: STA $0E` is the loader storing the room it
just derived. `$C5` is room **`$0C5`**, not the ghost house's `$11D`, and it is
exactly `$0109 - $24` with `$0109 = $E9`.

Two instructions explain it:

```
$05:D842  A0 00        LDY #$00
$05:D844  AD 09 01     LDA $0109
$05:D847  D0 5B        BNE $D8A2     nonzero: $0109 IS the room, the overworld
                                     table is never read; zero: read $7E:D000

$00:A096  AD 09 01     LDA $0109     (mode $0C: the transition a level makes
$00:A099  F0 15        BEQ $A0B0     when it ends)
$00:A0A0  9C 11 1F     STZ $1F11     nonzero: wipe the ninth bit,
$00:A0A8  A9 10        LDA #$10
$00:A0AA  8D 00 01     STA $0100     and re-enter the same level
```

Everything followed from one restore. The module holds `$0109 = 0` for the
*transfer* — that is what makes the loader read the overworld slot the module
lends, and what makes the level start with its own music (`$00:96BE` and
`$00:971A` both play on zero) — and then handed the game's `$E9` back on the
level's first field. Inside the level that value is a named room:

* **every door, pipe and death** took the `$0109` route, so the room became
  `$E9 - $24 = $0C5` — a real level, which is why the report is *"somewhere
  completely different … there is more level"* and not the switch palace;
* **every clear** took the re-entry branch of mode `$0C`, which wipes `$1F11`
  and starts another load, so a finished level re-entered itself instead of
  returning to the map. The log shows it four times (`mode=$0C` at 00:34:55,
  00:35:21, 00:36:00 and 00:36:29, twice out of a running level).

`$0109` is now zero for the whole stay and only goes back on the map. The two
other bytes the loader reads are held with it, and the position slot is lent in
**both halves** — with and without the `$0400` submap bias — because which half
is read is decided by `$1F11[$0DD6>>2]` at the instant the loader runs, and the
guest clears that byte itself (`STZ $1F11` above) inside the same field, after
this module's last write. A field-boundary write cannot win that race; lending
both halves means it does not have to.

The room the loader chose is now on both lines, so the next report names itself:

```
[rr_smw] level: asked $11D, $13BF=$41 -> $11D (match); ninth bit $1F11[0]=$01 ($13C3=$01) makes the room $11D, $17BB=$1D
[rr_smw] load (not the map's): mode=$0F ... $0E=$1D $0F=$01 $13BF=$41 $17BB=$1D ...
```

`$17BB` is `$05:D8A9`'s own record of the room, written one instruction after the
derivation, and `$0E`/`$0F` are the two halves it is made of. If a load ever
carries `$0E=$C5` again, `$0109` was not zero when it ran.

### The room the level loads for itself

`rr-interrupt-slice-69` (launcher 0.14.62) is the ghost-house report: *"the ghost
level never shows up and I go to the bugged switch palace"*. The 0.14.61 log has
it in one byte.

Valley Ghost House is room `$114`, which travels as translevel `$38` with the
ninth bit set. The loader reads `$1F11[$0DD6>>2]` **twice** — once to add `$0400`
to the position slot the overworld table is indexed with (`$05:D88B`), and once
as the room's ninth bit (`$05:D8B7 LDA $1F11,Y / BEQ / LDA #$01 / STA $0F`). The
aimed load:

```
load: mode=$10 ... sub[$0]=$01 slot=$476 ... $13BF=$00
load: mode=$11 ... sub[$0]=$01 slot=$476 ... $13BF=$38
level: asked $114, $13BF=$38 -> $114 (match); ninth bit $1F11[0]=$01 ($13C3=$01) makes the room $114
```

and then, four seconds in, the level's own door:

```
flow: mode=$0F was=$14 trans=$00/01 ...
exit entry: the level's own -- $141A=$00, exit[$01]=$00 ($1B93=$00 $1B95=$00), $13BF=$38 kept
load (not the map's): mode=$0F ... sub[$0]=$00 slot=$076 ... $13BF=$38
```

`sub[$0]=$00 slot=$076`: the ninth bit is back to the map's zero, so the slot
falls back to the map's own `$D076` and the room derives as `$014` — the yellow
switch palace, which is already beaten and ends itself at once. Every one of the
twenty loads after that first one carries `sub[$0]=$00`, and the run never
reaches mode `$14` again. That is the *"bugged switch palace"*.

The byte was correct on the way in and released on the level's first field, on
the argument that everything the aim touches belongs to the map. The loader
disagrees: a level that loads a room **for itself** — a door, a pipe, a boss
door, a death — runs the same derivation again, out of the same three bytes, and
it runs it while the run is still inside the level.

So the three bytes now stay lent until the run is back on the map:

| byte | why it stays |
| --- | --- |
| `$7E:D000[slot]` | the room's low eight bits, read for the slot `$1F11` selects |
| `$1F11[index]` | the ninth bit **and** which half of the position table is read |
| `$13C3` | the byte `$1F11` is a cache of (`$04:9AA2`), refilled on every overworld setup |

They are re-asserted on every field of the stay, because the overworld's setup
merges `$13C3` into `$1F11` and a byte put back after this module's last write is
a room whose ninth bit is gone. They are released the moment the mode is the map
(`$0B` or `$0E`), which is before the map reads `$1F11` itself. `$0109` and the
overworld position are still released on the level's first field: `$0109` is a
music lever in the loader (`$00:971B`) and has no business standing in a level
that is already running.

The line that says it is fixed is the one that used to say `sub[$0]=$00`: every
load inside the level should now read `sub[$0]=$01 slot=$476`, and the `level:`
line after a re-entry should still report `makes the room $114`.

### A load that never becomes a level

The castle report this revision answers is not the room being wrong: the load
trace says the room matched (`$13BF=$0E` for Ludwig's Castle, ninth bit intact)
and the level ran for five seconds. What followed was the mode walking
`$0F -> $10 -> $11 -> $12 -> $13` and starting again at `$0F`, six times in
seven seconds, with no `level:` line in between — the run never reached mode
`$14` again.

`$0100`'s jump table at `$00:9329` says why that is invisible in the mode alone:
`$0F` and `$13` are the *same* routine, the mosaic fade at `$00:9F37`
(`CE B1 0D` `DEC $0DB1`, `$0DAE` stepped by the tables at `$9F2F`/`$9F31` until
it equals `$9F33`/`$9F34`, then `EE 00 01` `INC $0100`). Which end of the walk a
field is at is `$0DAF` — `$00` counts up into the level, `$01` counts down out of
it — and `$13` becomes `$14` only if it is `$00`.

Every step after that is a question about a byte the *previous* transition left
standing:

| mode | handler | what it reads |
| --- | --- | --- |
| `$10` | `$00:968E` | `$1425`, then `$141A`/`$141D`/`$0109`, then `$13C1 == $56`; the level's start routine `$91B1` runs only when all of them say so, and the handler then falls into the fade-out setup at `$00:93CA` |
| `$11` | `$00:96D5` | `$141A`, `$141D` |
| `$12` | `$00:A59C` | `$0D9B` bit 7 (a boss/ending mode routes it to `$97BC`, which jumps the fade) |
| `$0F`/`$13` | `$00:9F37` | `$0DAF`, `$0DAE`, `$0DB0` |

Two of them set the mode straight back to `$0F`: `$00:C8FB`
(`INC $141D` then `LDA #$0F / STA $0100`) for a transition — a door, a goal
tape, a boss door, a pipe — and `$00:D277` (`INC $141A` then the same store) for
a door. A transition whose destination does not take, therefore, does not fail
once: it stores `$0F` again, and the walk repeats.

`[rr_smw] flow:` prints one line per change of `$0100` — about ten for a healthy
entry, and the whole loop when one is stalling:

```
[rr_smw] flow: mode=$13 was=$12 trans=$01/00 start=$00 sub=$01 id=$0E game=$00 fade=$02/00/$20 $13BF=$0E $1493=$00 $0DD5=$00 $0109=$E9
```

Nothing about the run is changed by that line. What *is* changed is when the
entry guard re-arms: it used to re-arm on the map only, so a load the level made
for itself kept the state of the entry before it. `$1493` standing from the exit
that caused the load was never taken back, the room reloaded with a clear
already latched on its first field, and the walk above could not end. A pipe, a
door, a boss door and a death all enter through the same window, and all of them
are entries now.

### The picture is the guest's

Three revisions substituted a frame of their own for the guest's, and all three
are gone in `rr-interrupt-slice-62` (launcher 0.14.55):

| What was substituted | Why it was there | Why it went |
| --- | --- | --- |
| the last complete frame across the title card's transition | that transition blanks the display on alternate fields | a held frame, released when the next screen is lit, is itself a jump from one picture to another — the same flicker, one field later |
| the last complete frame over a short dark run (two fields or fewer) | a present that lands inside the NMI draws the blanked field (`$00:81A4: LDA #$80 / STA $2100`) | the cover ran out after two fields, so a longer transition snapped from frozen picture to black and back |
| the last complete frame across a level's fade-in, with a zero controller word | VRAM and CGRAM are rebuilt a field at a time | the freeze outlasted the flicker, and a masked controller during a level's opening is a missed jump |

What reaches the screen is now exactly the field the guest drew, and the
controller is the player's on every field. If a transition still flickers it is
the guest's own blanking, and the answer is to run the guest *faster* through
those fields, not to paint over them.

### The strobe: a field's baseline was taken in the middle of vblank

`rr-interrupt-slice-64` (launcher 0.14.57) is the first revision that changes the
*picture* rather than the log, and it is the fix for the flicker this port has
been reported for since 0.14.48 — the title screen and the file-select screen
alternating between the complete screen and one with the world behind it
missing.

The bundled capture shows it in the pixels: the same logo, wood frame and text
on both fields, and on every other field the colour-maths background gone to
black. Identical display registers at the baseline, so it is not the guest
writing two different states.

The raster journal rebuilds a frame-model host's picture from the register file
at the field's start plus every display-register write, replayed at the beam line
it was written on. That start was snapshotted **at V=225**, the instant the field
boundary is crossed — which is the start of vblank, *before* the guest's NMI
handler has written anything. The handler's writes are supposed to make up the
difference, and they do — unless they are recorded with a key past the field's
last line, where the replay can never apply them:

```
$D8AE-style write      vPos is still 224 when the guest makes it
raster_key(224)        224 + (262 - 225) = 261      <- the journal's last key
ppu_rasterApplyLine     line 224 asks for <= 260      <- never replayed
```

SMW writes its screen setup twice per vblank: once with the layers off while it
transfers, once with the real value. When the second write was attributed to line
224 it stayed in the journal unapplied, and the baseline the field was drawn from
still carried the first — so that field lost `TM`/`TS`/`CGWSEL` and with them the
subscreen the world is drawn on. The next field's write landed properly and drew
correctly. Two fields, two pictures, 30 Hz strobe.

A field's picture is the register state at the start of its **visible** area plus
what is written during it, so that is where the baseline is taken now:

| | before 0.14.57 | 0.14.57 |
| --- | --- | --- |
| baseline taken at | V=225, mid-vblank | V=0, first visible line |
| vblank writes | replayed, if the beam line was sane | inside the baseline, and marked `skip` so the replay starts after them |
| a write misfiled at line 224 | lost — the field kept the blank | irrelevant, it is in the baseline |
| `$420C` in vblank | replayed per line | forwarded to the host, which owns HDMA |

Nothing is written to guest state and no frame is substituted, so this is not a
cover: it is the same field the guest drew, rebuilt from the state it actually
drew it with.

Two lines in the log say whether it fired, and they are the two that were missing
all along:

```
[raster] baseline at V=0: 4 vblank write(s) already in it
[raster] entries 29 -> 30 (the journal changed size)
[raster] entry 27 key=261 reg=$212D val=$13
```

The second pair appears when two consecutive fields disagree about how many
writes they recorded — one write landing on either side of the boundary, which is
the stroke's signature — and it names the register and the beam line it was filed
at. If the strobe ever survives a future revision, that line is the one to read.

0.14.58 (`rr-interrupt-slice-65`) leaves all of that alone and only stops the
baseline line from repeating: it is worth reading once per run, not sixty times a
second, so it prints for the first four fields and then stays quiet. The
journal-difference report keeps its own cap. The investigation record, with the
measurements and the theories that were ruled out, is in
[`raster-field-baseline.md`](raster-field-baseline.md).

### The death flag was being wiped on the way into a level

0.14.59 (`rr-interrupt-slice-66`) removes a guest write rather than adding one.
The clear detector's entry guard used to clear **`$0DD5`** as well as `$1493` on
a level's first field, on the reading that both are the level's *result*. Only
one of them is.

`$0DD5` carries the entry too. Read out of the catalogued ROM:

| address | instruction | meaning |
| --- | --- | --- |
| `$00:D0CE` | `LDA #$80 / STA $0DD5` | the death routine: this entry was a death |
| `$04:E624` | `LDA #$E0 / STA $0DD5` | a keyhole entry |
| `$05:B165` | `LDA #$00 / STA $0DD5 / STA $0100` | a normal level end |
| `$00:A269` | `LDA $0DD5 / BEQ / BPL` | the level-end routine, reading it back |

Wiping it on the first field of the next level therefore told a level entered
after a death that it had been entered cleanly, which is the ordinary way back
into a ghost house or a castle once a run has started. `$0DD5` is now recorded
at entry instead of cleared, and the clear test asks whether the level *changed*
it: a value standing at the first field that is still standing thirty fields
later is not that level's answer, and a value that moved is. `$1493` -- the
goaltape/keyhole timer, which reads zero on a healthy entry -- is still cleared,
so the false-clear guard the slice-63 revision added is unchanged.

The log line that names it:

```
[rr_smw] entry: a clear was standing before the level started ($1493=$00 $0DD5=$80); $1493 cleared, $0DD5 remembered
```

### The wrong warp: `$1F11` is a cache, and the ninth bit lives in `$13C3`

0.14.60 (`rr-interrupt-slice-67`) is the fix for the reported wrong warp — a
ghost house or a castle entered from the map dropping the player into a switch
palace instead — and it is the ninth bit, exactly as the module's own note
predicted, with one detail that note had wrong.

A room number above `$0FF` is carried in two pieces: the low eight bits in the
overworld's position table (`$7E:D000`) and the ninth in `$1F11[player]`. The
module lent `$1F11` the value for the length of the load. But `$1F11` is not the
source of that bit — it is a **cache**, and the overworld refills it:

```
$04:9A93  LDA $0DD6 / LSR / LSR / TAX
$04:9A9C  LDA $1F11,X
$04:9A9F  AND #$FF00            keep the high byte only
$04:9AA2  ORA $13C3             merge the submap's own ninth bit
$04:9AA5  STA $1F11,X           and write the cache back
```

So a ninth bit written into `$1F11` alone is undone the next time the guest syncs
the cache from `$13C3`, which for a room on an ordinary submap is zero. The
loader then reads what the cache says:

```
$05:D8B7  LDA $1F11,Y / BEQ / LDA #$01 / STA $0F     the ninth bit of the room
```

Valley Ghost House is room `$114`, which travels as translevel `$38`;
`$05:D8AB` strips the `$24` back to `$14`, and with the ninth bit gone the room
is `$014` — the yellow switch palace, a level that is already beaten, so it opens
on its message screen and ends by itself. That is the wrong warp: every room in
the pool at `$100` and above can do it, which is most of the ghost houses, most
of the castles, and the fortresses.

`$13C3` is now pinned for the load as well as `$1F11`, to the same value, and
both are put back on the level's first field. Whatever order the guest syncs them
in, the cache and its source agree.

The level line now reports both halves, so a wrong warp names itself:

```
[rr_smw] level: asked $114, $13BF=$38 -> $114 (match); ninth bit $1F11[0]=$01 ($13C3=$01) makes the room $114
```

With the ninth bit lost the same line reads `$1F11[0]=$00 ($13C3=$00) ... makes
the room $014  <- not this stage's`.

### What 0.14.56 changes, and why it is not another diagnostic

The 0.14.55 log answered the question it was built to answer — every level
entry was the room that was asked for — and the symptom came back anyway, so
this revision changes behaviour in two places and only widens the log where the
log was structurally blind.

**A load that moves the room was being dropped.** The load trace printed three
lines per game mode and then went quiet for that mode. Every load a level makes
runs in the same two modes, so the load that decides a fortress is over and
hands the run on — the switch-palace load this port keeps being reported for —
was the fourth in its mode and was never printed. A support log could therefore
show a room nobody asked for with no line saying which load chose it. A load
that changes `$0E`/`$0F` is now always reported; the per-mode cap only quiets a
load that repeats itself. The line also carries the two secondary-exit bytes
(`$1B93`/`$1B95`), because `$05:D7D4 LDA $1B93 / BEQ $D83B` picks the remap
through `$05:F800` *before* `$0E` is turned into level data:

```
[rr_smw] load (not the map's): mode=$13 game[$141A=$00 $0109=$E9 sec=$00/$00] pos=$0000 sub[0]=$00 slot=$076 screen=$00 exit=$00 $0E=$14 $0F=$00 $13BF=$00 $0DDA=$02 $1DFF=$80
```

**A clear that was standing when the level started is not a clear.** `$1493`
(the goaltape/keyhole flag) and `$0DD5` (the exit type) are the level's *result*:
the level writes both at its end, the launcher advances on them, and nothing
checked that the level had run. A pair left standing from the previous level —
or the map's own exit type — read as "this stage is finished" on its first
field, which is the shape of *"the level ends by itself a second after it
starts"*. Two guards, neither of them a write to the loader's levers:

- on an entry field, a `$1493`/`$0DD5` pair that is already nonzero is reported
  and cleared, and a normal entry (both zero, which is every entry seen so far)
  writes nothing at all;
- `level_complete` is only believed after the level has run 30 fields — half a
  second, past the fade-in and the first input.

Both are in the module's own state: `rr_smw_note_entry` and a field count in
`RrSmw`, reset when the map is drawn again.

**The strobe's pixels are now named.** A visible two-frame strobe is, in the
log, only two hashes in a 1,2,1,2 cycle, and the 0.14.55 log has exactly that —
two pictures alternating for a hundred fields while `[frame-state]` reported one
unchanged register baseline and `[raster]` one unchanged journal. Which *pixels*
differ decides the owner: every row is the field model, a band is HDMA or the
raster journal, a small box is a sprite or the OAM ring, and the three have
nothing in common. `rr_frame_cycle_observe` keeps the last two pictures and, when
the cycle is confirmed, diffs the pair and prints the rows that differ with the
column span each differs over (eight reports per process, inside the frame-trace
window):

```
[frame-cycle] row=8 x=96..160 bytes=256
[frame-cycle] n=392 pair=9ae5883a4825fa55/b7071ff36755537f rows=2 of 224 bytes=512 first_row=8 last_row=209
```

That is the smallest thing that turns "it flickers" into a fix with an owner,
and it is deliberately not a cover: nothing is substituted for the guest's
frame.

### Where the room comes from

The loader has two ways in, and both end in the same two bytes: `$0E`/`$0F`, the
room number whose low byte indexes the level-data pointers.

```
$141A != 0   the exit table:  $05:D7BD LDA $19B8,X / STA $17BB / STA $0E
$141A == 0   $0109 non-zero:  $05:D842 LDA $0109 / BNE $D8A2
             otherwise:       $05:D89B LDA $7E:D000,X     (the level under Mario)

both:        $05:D899 STA $13BF ; CMP #$25 / SEC / SBC #$24 / STA $0E
             $05:D8AE LDA $1F11,Y / BEQ / LDA #$01 / STA $0F
```

Two things follow, and both bit this port:

- **`$13BF` is not the room.** It is the level number that was *read*, stored
  before the room is derived: `$38` for a room `$114`. A line that reads the
  room back out of `$13BF` therefore says "match" for a room the game never
  loaded.
- **The ninth bit is `$1F11[$0DD6>>2]`, and it also picks the half of
  `$7E:D000`.** `$0DD6` is the player's own offset (`$04:8E55`), so `$1F11` is
  one byte per player. Miss it and `$38` becomes room `$014`: the yellow switch
  palace, message screen and all — and it ends by itself, because that switch is
  already pressed.

That is the "a haunted level turned into the switch palace" report, and the
module now prints both halves on the level's first field, before `$1F11` is
released:

```
[rr_smw] level: asked $114, $13BF=$38 -> $114 (match); ninth bit $1F11[0]=$01 makes the room $114
[rr_smw] level: asked $114, $13BF=$38 -> $114 (match); ninth bit $1F11[0]=$00 makes the room $014  <- not this stage's
```

The second line is a load whose ninth bit did not survive, and it is what a
report needs to name. It is not yet known which write does it: the byte is set
per position by the overworld (`$04:9A93` merges `$13C3` into `$1F11`), and the
mode-`$13` handler itself writes `$00:96D8 STY $1F11` with `Y = 0` in the same
straight line as its `JSL $05:D796` — inside the one field a per-field hook
cannot reach. 0.14.55 therefore stops *depending* on the byte being ours for
anything but the report, and stops saving and restoring seven bytes from
`$1F11`: `$1F13` onwards is the position data `$1F17`/`$1F19`/`$1F1F`/`$1F21`
holds, four bytes apart (`$04:8540`), so writing it back was writing the
player's own overworld position.

### The level pool

The gauntlet picks a room number per stage (`kSmwLevels` in `src/main.cpp`) and
hands it to the hosted flow as `RR_SMW_TARGET_LEVEL`. Every entry is now a room
that has level data, grouped by the world it is actually in, and named, so a
support log says what a stage was given:

```
[launcher] SMW random level: 0x15 Donut Plains 1 (stage 7/53, difficulty 4/10, ramp target 2.0)
```

The pool was checked entry by entry against Lunar Magic's numbering, where the
numbers that are missing are exactly the rooms that have no level data — a room
without data is what SMW shows as the **test level** (`$1FF`), and that is the
screen the port used to land on. Three things changed:

- `$10E` (Bowser's Castle back door) was in the Vanilla Dome group and is not a
  level a gauntlet should hand anyone; it is gone, and Vanilla Dome now runs its
  own seven (`$11A`, `$118`, `$10A`, `119`, `$107`, `$00B`, `$109`).
- `$10B` (Donut Secret 2) and `$117` (Chocolate Secret) were filed under Vanilla
  Dome and Star/Special World; they are back in their own worlds.
- Star World 4 (`$135`) and four of the eight Special World levels (`$12B`
  Tubular, `$12C` Way Cool, `$12D` Awesome, and the existing four) were missing
  and are in, so the Special World stage has all eight.

That is 61 rooms for a 53-stage run, so the no-repeat rule (`s_usedSmwLevels`)
never has to reset in a normal run.

### Easier levels first

Both level pools were a flat `bounded()` draw over every level not yet played, so
the first stage of a run was as likely to be 6-2 as 1-1. The opening stages are
the ones a run is most likely to end on, which made the hardest part of a run
its first minute. That is the *"the levels in the beginning are too hard for me"*
report.

Every entry in `kSmwLevels` and `kDkcLevels` now carries a `difficulty` (1..10):
the level's position in its game's world order, nudged for the levels that play
rougher than their number (mine carts, water, darkness, ice, ghost houses) and
for castles and bosses. A stage is drawn against the difficulty the run is asking
for at that point — `levelDifficultyRamp()` in `src/main.cpp`, shared by both
pickers:

| Stage of a 53-stage run | 1 | 6 | 11 | 27 | 53 |
| --- | --- | --- | --- | --- | --- |
| Difficulty asked for | 2.5 | 3.2 | 3.9 | 6.3 | 10.0 |

The draw is weighted, not filtered: a candidate above the target costs more than
one below it, and both tighten as the run goes on.

The first version asked for difficulty **1** on the opening stage, which is
narrower than the pool: only five of its forty levels are rated 4 or easier, and
one of them is rated 2, so 1-1 opened 47% of runs — *"did you break the
randomizer for levels"*. The target now starts at 2.5, which spreads the same
easy end: 1-1 opens 29% of runs instead of 47%, and the easy-first numbers above
are unchanged within a point or two. On top of that, two runs in a row are never
opened on the same level (`avoidRepeatedOpening()` — the pitch redraws, and the
picker's used-set makes the second draw a different level), remembered under
`dkc/lastOpening` and `smw/lastOpening` so a launcher restart does not forget it. Over 4000 simulated 53-stage
runs against the 40-level DKC pool:

| | first stage | middle stage | last stage | opens on a level rated 4 or easier | a level rated 8+ in the first five |
| --- | --- | --- | --- | --- | --- |
| before this, and still `No ramp` | 7.0 | 7.0 | 7.0 | 13% | 97% |
| now, `Steady` | 3.6 | 8.1 | 8.5 | 77% | 17% |

So an opening stage is an easy one three runs in four, a hard level can still turn
up early (it is "more often", not "only"), and the end of a run stays the hard
end — the opposite of what the flat draw did, which put a level rated 8+ inside
the first five stages of 97% of runs. `RampStyle` shapes it: `Gentle` holds the
easy end longer (15%), `Fast` reaches the hard end sooner (31%), and `No ramp`
draws each level with equal weight, exactly as before. The no-repeat rule is
untouched — a level is still
drawn once until its pool is empty — and the picks the DKC lookahead makes for the
stages it queues use each queued stage's own place in the run, so a gauntlet
climbs too.

The pick says what it was drawn against, so a log answers which stage got what:

```
[launcher] DKC random level: 0x16 1-1 Jungle Hijinxs (gauntlet 1/53, difficulty 2/10, ramp target 1.0)
[launcher] SMW random level: 0x105 Yoshi's Island 1 (stage 2/53, difficulty 2/10, ramp target 1.2)
```

### SPC timeline

The framework defaults the SPC to a legacy timeline that rebases its clock per
frame. Hosted SNES games get the framework's reference timeline instead —
`SNESRECOMP_APU_MASTER_CLOCK=1`, where the SPC's time is the CPU's master clock
— because the legacy model loses SPC handshakes that a guest performs inside its
NMI handler. Super Mario World's title screen demonstrates it: on the legacy
timeline alternate fields were presented half updated (the landscape and the
cursor missing, the text block un-scrolled), and on the master-clock timeline
the screen is stable.

That is the hosted titles' reason to run it, and until 0.14.90 it was applied to
every SNES game, which was a deviation nobody had justified: every companion
project the framework lists runs the compiled default. It now follows the two
hosted titles only, and everything else runs the default. Teenage Mutant Ninja
Turtles IV is why the distinction got made — its main loop waits on `$2140` for
a byte its own driver never sends, and the timeline is what decides how the two
sides see each other's writes.

Set `SNESRECOMP_APU_MASTER_CLOCK=1` or `=0` in the launcher's environment to
compare a title against either model; an explicit setting wins for every title.
Every SNES start records which timeline it used (`SNES SPC timeline: master
clock (the hosted titles' timeline)`, `… framework default (per-frame
rebasing)`, or `… inherited from the environment (SNESRECOMP_APU_MASTER_CLOCK=…)`),
so a log alone answers whether the default was in effect for that run.

### Controller map and fast forward

The hosted SNES titles are the only games whose configuration file is read by a
second program with its own `.ini` parser: `config.ini` beside the native
binary, `[GamepadMap]`. That reader treats a value as a bare comma-separated
button list and knows nothing about quoting, so the launcher writes the section
textually; a value written through Qt's INI writer arrives as `"DpadUp` / `Rb"`
and the host rejects the seat's first and last inputs with `Unknown gamepad
button`. The launcher log therefore states what it wrote:

```
SNES gamepad map: Controls=DpadUp,DpadDown,...,Rb Turbo=R2
```

`Turbo` in that section is the host's hold-to-fast-forward command: while the
button is held the frame loop runs unpaced (`host_main.c` `paced_realtime`) and
renders periodically instead of every frame. The launcher binds it to `R2` by
default; the SNES gamepad remapping dialog carries a **Fast forward (hold)** row
that can move it to `L2`, another button, or `None`. Only the hosted SNES
titles need this — NES titles expose a `--input` channel and their own host, so
the launcher does not write a turbo binding for them.

## Super Mario World 2: Yoshi's Island (importable, not playable yet)

The image is catalogued: 2,097,152 bytes, SHA-1
`34612a93741f156d6e497462ab7f253cb8a959a0`, internal title `YOSHI'S ISLAND`,
LoROM, cartridge type `$15`. Both the framework's probe and
`scripts/snes_rom_report.py` agree (lorom / USA / SuperFX / valid checksum), the
wizard scaffolds the title, and generation and the build complete. Its extended
header is the one the framework documents for this game: maker `01`, game code
`YI`, `exRamSize` `$05`, so the SuperFX path hands it 32 KiB of Game Pak RAM
rather than the 64 KiB fallback. The header is therefore not the problem.

What the first run showed (user, launcher 0.14.88, 97.5 s, 5781 frames): the
build was clean and the game ran at 59.3 fps with
`frame service: implementation=LLE`; no off-rails reads, no step-cap bail, no
crash, exit code 0. In that run the player saw the terrain come out as garbage,
a level whose state corrupted and then completed, and the sound drop out and
come back. The log carries 404 `apu_spin` lines -- the guest parked on `$2140`
while the SPC is inside its driver -- which is the shape of the audio dropout.

Nothing in this repository is writing to that game. `rr_smw_step` and
`rr_dkc_step` each return unless their own `RR_*_TARGET_LEVEL` names a level,
and the launch log says `(level -1)` for a title the launcher does not host, so
both modules were inert; `rr_boot_press` answers 0 for every title but the
hosted ones. Two patches do apply to every SNES build and change behaviour
rather than only printing: the WAI unwind and the interrupt slice. Both were
written for Super Mario World and Donkey Kong Country and neither has been
tested against a Super FX cartridge.

The framework is explicit that the coprocessor is not proven beyond one game:
its README qualifies only Star Fox and records this title as a separate
external project. A corrupt GSU-drawn field is what an incomplete GSU model
looks like, and this title leans on the GSU for its object and tilemap work.

The next step is therefore an A/B, not a guess:
`scripts/snes_stock_build.py --rom "<the image>"` builds the same game through
the same framework with none of this project's patches. If the corruption is
identical, it belongs to the GSU model upstream and Yoshi's Island stays
importable-but-unqualified until that model is qualified; if it is clean, the
two behavioural patches above are implicated and get fixed here.

### Yoshi's Island: the vertical-scroll glitch in the Boos fort (2-4)

Reported on Windows: the part of 2-4 where the camera tracks the player
vertically is disorientating to play. Nothing is corrupt -- the tiles, the
palette and the split positions are all correct -- but the picture lurches as it
scrolls, and the lower band slides past the two fixed splits.

The line the game is built on is `SCROLLS2`/`SCROLLS3`. Its scanline handler
compares the current beam line against those two thresholds and rewrites the
affine scroll registers (BGnVOFS for the layers it moves) at each one, so the
top of the screen, the playfield and the bottom band scroll independently. That
is exactly the mechanism this project patches elsewhere in order to keep a
handler alive across a field boundary: `patch_framework_interrupt_slice` pauses a
handler at its field slice and continues it from the same PC on the next field.
On DKC that is what makes the game playable at all. Here it has a visible cost
the same code cannot avoid: a handler spanning fields is rasterized by the next
field *while still holding a half-updated scroll pair*, so the band between its
two splits is drawn with one value updated and the next not. The result reads as
a vertical jump during a vertical scroll, and as a band of content moving through
two splits that do not move.

This is a hypothesis from the code, not a measurement: it predicts that the
glitch disappears when handlers are not carried across fields, and that the
heartbeat's `hnested=`/`hresume=` counters fall to zero when it does.

So the behaviour is switchable now, because the same mechanism cannot be right
for both titles:

```
RR_INTERRUPT_SLICE=0    # run each handler to completion inside its own field
```

The default remains on. The experiment is one run of 2-4 with the variable set:
if the lurch goes, the fix is to enable the opt-out for the titles whose scroll
is written from a scanline handler rather than to change the slice that DKC
depends on. `[heartbeat]` reports `hnested=` and `hresume=` for exactly this
check -- both should stay at zero while the switch is off.

Level randomization and auto advance are still not written. The hook is known
-- `$7E:021A` is the level index the loader takes, computed by the world map's
`level_select` at `$17E03E` -- but whether the loader honours a rewritten value,
and which byte moves on a clear rather than on a death, have to be read out of a
run that is not corrupting itself first. `scripts/yi_probe.py` does that over
the framework's debug server once the picture is worth looking at.

## Teenage Mutant Ninja Turtles IV: Turtles in Time (catalogued)

1,048,576 bytes, SHA-1 `4f8fc0f45023e0339e501054b253c33f479a001a`, internal
title `T.M.N.T. 4`, LoROM, cartridge type `$00`, no coprocessor, valid
checksum. It generates and builds through the same generic path as Super
Metroid and needs no coprocessor work.

It boots to the Mirage/Konami copyright screen and then freezes with vertical
stripes. The deadlock is entirely in the CPU half; nothing in the APU is
involved.

The NMI entry at `$00:8174` uses `$003C` as a "vblank work already done"
flag. It reads the flag into `Y` (`$018A LDY $003C`), writes `$01` over it
(`$018C STA $003C`) and branches on the *oldvalue* (`$018E BEQ $019F`): zero
means do the full vblank update at `$019F`, non-zero means skip it and take the
short path at `$0190`. A routine at `$00:8324` sets `$003C = $80` (`$032E`) and
then spins in `LDA $003C / BMI` (`$0331`/`$0334`) until that NMI entry overwrites
it — the guest's way of waiting for the next vblank. It only takes that path
when its own shadow of NMITIMEN (`$1E7A`, `$0327`) says NMI is enabled; the
sibling routine at `$00:82F8` clears `$4200` outright and waits on `$4212`
instead.

Two framework behaviours turned that wait into a permanent wedge, both visible
in one `RR_INTERRUPT_DIAG` run:

1. The slice-suspended handler is interrupted by the next field's NMI only when
   `g_snes->nmiEnabled` is set *at that moment*, and the guest's own critical
   section had just cleared it (`$02F8`: `STA $4200` with A=$00). The heartbeat
   says it plainly: `nmi_en=0`, `hnested=1`, `nmi=2`. The one delivery that can
   release the spin could never happen, so the log shows `resume=$008334`
   paused at every field boundary for the rest of the run.
2. The stall net needed `ran < 1024u` guest clocks, i.e. it only recognised a
   handler that consumed *no* time. A handler spinning on an unclearable flag
   burns a whole field of guest clocks per resume, so it looked healthy. The
   mainline was never scheduled again, `sp` collapsed from `$1DF6` to `$017C`,
   and by ~3 s the CPU was executing at `$84:5406` — an unmapped address, byte
   `$00`, a BRK storm. That is where the sixteen `[brk]` reports come from.

0.14.102 (`rr-vblank-nest-20`) fixes both: the nesting gate now reads the
NMITIMEN bit as "at handler entry **or** now", so a handler that cleared the
mask itself for a critical section still receives the edge that its own code is
waiting for; and the stall net measures progress by stop PC instead of by
elapsed clocks, abandoning a record after three fields at the same PC. Either
one alone would end the wedge — the first makes the guest's wait succeed, the
second bounds it if some other title reaches a similar spin.

Note what this is *not*: the main loop at `$009F21` polling `$2140` never got a
chance to run again, so the earlier "the guest waits for a sound-driver reply"
reading had the dependency backwards. The APU is past its IPL upload
(`apu_hs` shows 33,146 bytes taken) and its driver sits in `$05AF`, polling.

### The nested return, and the mask the guest left cleared

0.14.102 removed the stripes and the handler now completes — `guest: 10 windows,
NMI delivered in 10, suspended handler in 0` — but the picture still stopped.
That run shows two further defects, both in the nesting support.

**The nested return went to mainline.** `rr_nested_restore()` took the older
handler's continuation from `interp_bridge_lle_resume_pc()`, which is the
*mainline* continuation, not the interrupt's return address. The log has it
plain: `[interrupt_nest] return resume=$009E1D` on a record that had been
suspended at `$008334`. The next field therefore ran mainline code as if it were
the handler; when that code hit its own RTS the driver saw `completed` and
unwound an interrupt frame nobody had pushed — sp fell six bytes, the pc came
back as `$E39FE4`, and the guest executed unmapped addresses (`$6B0097`,
`$540001`) and BRK-stormed through `$00:0097` before limping into its idle loop.
The saved resume pc is the only correct source: the nested frame is pushed *at*
it, so the inner RTI provably returns there.

**Then the guest sat with NMITIMEN clear.** Its main loop is
`JSL $009D16 / LDA $94 / ADC $3A / STA $94 / BRA` at `$008154`; `$009D16` only
queues work when `$1E2C` is set, and the vblank handler is what sets it. The NMI
bit is enabled once, before the loop, by `JSL $008256` (`$1E7A = $81`,
`$4200 = $81`), and the only code that clears it is the critical-section pair
`JSL $0082F5` (`$4200 = $00`, wait on `$4212`, force blank) / `JSL $008311`
(restore from `$1E7A`, 28 call sites). Being thrown out of the handler between
those two left `$4200 = $00` with nothing left that could set it again: nine
heartbeats at `pc=$00815E nmi_en=0 nmi=0`, twelve rendered fields, ten seconds.
The dead-park kick that already exists for a `WAI` with an empty mask has to
recognise this shape too — a mainline pc that has not left a 64-byte window for
four fields, with no interrupt delivered, is the same dead end.

0.14.103 (`rr-nest-return-21`) carries both. The shape of the guest's demand is
worth keeping in mind, because it is the general one: this title has a *critical
section* that turns interrupts off around a vblank wait and re-arms them
afterwards, so any bug that unwinds an interrupt handler from the wrong place
leaves the machine halted rather than merely wrong.

### Hosted TMNT IV: the scene counter is `$7E:1786`

Two earlier revisions of this module wrote the drawn stage into `$7E:1782`
(`rr-tmnt4-stage-22` … `-24`) on the theory that it was the stage index, because
`$84:AE00` dispatches on it through a ten-entry table. A run proved otherwise —
the value was in place for the whole game and the game still played scene 1:

```
[tmnt4] scene index 4 requested
[tmnt4] change field=1   stage=$00 from=$FF …   ← boot
[tmnt4] change field=3   stage=$04 from=$00 …   ← the module's store
[tmnt4] change field=172 stage=$00 from=$04 …   ← the guest's own store
[tmnt4] change field=173 stage=$04 from=$00 …   ← the module, again
```

`$1782` stayed at 4 from field 173 to the end of the run ("SCENE 1 — BIG APPLE,
3 AM" on screen). It is a state word, not the stage. `$7E:1784` is the mode the
same engine dispatches on through `$84:AA16` (nine entries, entry 0 = in-game),
not a stage number either.

The scene the game actually counts is `$7E:1786`, and the code says so four
times over:

```
$84:9AD8  EE 86 17      INC $1786        advancing to the next scene
$84:9B0D  AD 86 17      LDA $1786        fed to $049D25 as the scene number
$84:9B36  AD 86 17      LDA $1786        compared before the sub-scene path
$84:ADF3  AD 86 17      LDA $1786        ...
          8D 82 00      STA $0082        ... into the direct-page index that
$82:9357  A5 82         LDA $0082          selects the scene's record
          0A A8               ASL / TAY
          B9 29 F4      LDA $81F429,Y    the ten-entry scene-record table
```

and `$7E:1788` is its sub-scene (`$84:9B4D  EE 88 17  INC $1788`). Both are zero
at the guest's own scene start: `$84:98AA`, `$84:9F26`, `$84:F1F9` and `$84:F2B7`
each store zero into `$1786`, and `$84:A402` stores zero into `$1788` next to the
`$1782` store that misled the first two revisions.

The ten records behind `$81:F429` are the game's own scene list, in its own text
encoding ('A' = `$B0` in the card font): `SCENE 1 BIG APPLE, 3 AM`, `SCENE 2
ALLEYCAT BLUES`, `SCENE 3 SEWER SURFIN'`, `SCENE 4 TECHNODROME — LET'S KICK
SHELL`, `SCENE 5 PREHISTORIC TURTLESAURUS`, `SCENE 6 SKULL AND CROSSBONES`,
`SCENE 7 BURY MY SHELL AT WOUNDED KNEE`, `SCENE 8 NEON NIGHT-RIDERS`,
`SCENE 9 STARBASE — WHERE NO TURTLE HAS GONE BEFORE`, `SCENE 10 TECHNODROME —
THE FINAL SHELL SHOCK`. Index 0 is the game's own start, so the drawn pool is
1..9 and a `gameLevel` outside it leaves the game's own start alone.

`rr-tmnt4-scene-25` replaces the zero in `$1786` with the run's scene every field
it reads zero, and stops after the scene has held for 120 fields — two seconds,
long enough that the level is running, which is when the game must own the
counter again or the scene could never end. It writes nothing else. The trace
reports the counter's life rather than a verdict:

```
[tmnt4] scene change field=… scene=4 from=255 sub=0 target=4 wrote=1 armed=1
[tmnt4] scene 4 held for 120 fields at field …; substitution off, the game owns
        the counter again
```

### The scene substitution is on probation (`rr-tmnt4-watch-26`)

`rr-tmnt4-scene-25` did not change the scene either. Its run is informative:

```
[tmnt4] scene change field=3   scene=2 from=0 sub=0 target=2 wrote=2 armed=1
[tmnt4] scene 2 held for 120 fields at field 123 ...; substitution off
[tmnt4] scene change field=172 scene=0 from=2 sub=0 target=2 wrote=2 armed=0
```

The disarm counted from boot, so the title screen's two seconds switched the
module off, and the guest's own store at field 172 — the scene start — arrived
with nothing left to replace it. That is a real defect and it is fixed: the held
count now runs from the guest's own store, not from power-on. But it is not
proven to be the whole story, because the ROM shows scene starts that write the
scene sideways as well (`$84:98A6  LDA #$000A / STA $0082` immediately after
`STZ $1786`), so a store the host puts back between fields may still be later
than the code that consumes it.

So this revision does two things at once. It keeps the substitution (with the
disarm fixed) and it reports the engine's own numbers:

* `[tmnt4] watch field=… scene=… sub=… state=… mode=… section=… screen=…
  area=…` — one line whenever any of the seven counters changes, so a run that
  reaches a second scene names the one that moves at the transition, which is
  the only event that can tell them apart;
* `[tmnt4] pair table $7E:FACE (24 scene/sub pairs): …` — a dump of the
  engine's own table, the one `$82:9B2C` reads (`LDA $1BE2 / ASL / TAY /
  LDA $7E:FACE,Y`), which gives the section-to-scene map in the game's numbers
  instead of an inference from its code.

One run through a single scene boundary settles both questions.

### Why every earlier attempt was a frame late (`rr-tmnt4-store-filter-28`)

Four releases produced no scene change, and the reason is in the framework
rather than in the ROM: **guest WRAM stores never pass through `snes_write`.**
`cpu_write8` and `cpu_write16` write `cpu->ram[off]` directly —
`runner/src/cpu_state.c` — so `snes_set_wram_write_log_hook`, the framework's
own WRAM store hook, is never called for a guest store at all. A host module
that runs from `rr_beat_frame` therefore only ever sees the *result* of a
frame's stores, one whole frame after the instruction that mattered. The ROM
makes that fatal here: `$84:98A2` stores zero into `$7E:1786` and `$84:98B4`
has already committed the next scene three instructions later.

The framework already had the right seam, just without the right to change
anything: `cpu_write8`/`cpu_write16` call `g_stage_window_store_hook` from
inside the store, for one fixed address window. `patch_framework_tmnt4_store_filter`
turns that seam into a filter — `uint8 (*g_rr_host_store_filter)(int off,
uint8 value)`, NULL unless a host module installs it, returning the value to
store — so a module can put its value in place **in the same instruction** the
guest writes its own. The TMNT IV module installs one that replaces a store of
zero to `$7E:1786` with the run's scene and reports the first time it does so:

```
[tmnt4] substituted inside the guest's own store at field=…: scene 8 is in
        place before the next instruction reads it
```

That line, or its absence, separates the two remaining possibilities for good:
with the substitution landing inside the store, a run that still starts at
scene 1 means `$7E:1786` is not what selects the level, and nothing is left to
blame on timing.

The store filter is generic but installed by one module, so every other title
pays a single predictable branch per WRAM store and nothing else. The scene
draw now covers all ten scenes (index 0 is the game's own start, which is what a
run gets anyway, so nothing is written for it).

### Recording the guest's own scene start (`rr-tmnt4-trace-29`)

The run on `rr-tmnt4-store-filter-28` drew index 0 — scene 1, the game's own
start — so the module had nothing to substitute and did nothing: a valid draw,
an empty test. The launcher now says so in the status line rather than leaving
it to look like a failure.

What the store filter makes possible is better than another guess: it is called
**from inside every guest store, in order**, so it can record the RAM the game
writes when it starts a scene — the tables that a between-fields hook can only
ever see the end of. This revision records the first 420 stores to DP `$60-$9F`,
`$1780-$1793` and `$1BE0-$1BFF` from the moment the guest stores zero into
`$7E:1786`, which is where the scene setup happens:

```
[tmnt4] scene start at field=…: recording the next 420 stores to DP $60-$9F,
        $1780-$1793 and $1BE0-$1BFF
[tmnt4] store +000 $0072=06
[tmnt4] store +001 $0082=00
…
```

That sequence is the answer either way: it contains the scene number the guest
commits, in the game's own numbers, in the order it commits it — including
values that live for less than a frame and which every per-field sample so far
has missed.

### What the substitution actually does (`rr-tmnt4-trace-29` result)

The first run with a live substitution drew scene 8 and landed it inside the
guest's own store — and the game stopped starting. The recorder shows why:

```
[tmnt4] substituted inside the guest's own store at field=1: scene 7 is in place …
[tmnt4] store +000 $1787=07    store +001 $1788=07    … +012 $1793=07
[tmnt4] store +013 $1BE0=07    … +044 $1BFF=07
[tmnt4] store +045 $0094=00    $0095=00 alternating … (wait loop, never returns)
```

`$7E:1786` is not a passive selector: the guest **reads it back and spreads it**
over `$1787-$1793` and the whole of `$1BE0-$1BFF` before anything else runs. With
zero there, those are a clean clear. With a drawn scene there, the progress
block is seeded with a scene whose level data was never loaded, and the game
waits forever. So the scene number alone can never be enough — whatever chooses
the level's data has already run by then, and both have to move together.

No ROM site writes `$1787` or `$1BE0-$1BFF` with an `abs,X` store, so that fill
goes through a pointer and cannot be found by pattern. `rr-tmnt4-who-30` names
the routine instead: every traced store now carries `g_last_recomp_func`, the
recompiled function that made it.

```
[tmnt4] store +000 $1787=07 by sub_84_9AC2
```

That turns the next log into a list of routine addresses, which is what the
disassembly needs to identify the fill and the data selection that precedes it.

### The clears are single `MVN`s, and the routines are named (`rr-tmnt4-who-30` result)

The recorder answered on the first run: the block that spreads the scene is not
a loop of stores at all, it is one instruction.

```
$80:8023  A9 00 00     LDA #$0000
$80:8026  8F 00 00 00  STA $00:0000     seed the byte to copy
$80:802A  A9 FD 1F     LDA #$1FFD       count
$80:802D  A2 01 00     LDX #$0001       destination offset
$80:8030  9B / C8      TXY / INY        source offset
$80:8032  54 00 00     MVN $00,$00      replicate it over low WRAM
```

`$80:8855` is the same idiom for `$1D2E` bytes. A block move reaches the store
hook **one byte at a time**, so the earlier trace spent its whole budget inside
a single instruction — which is why the window was useless and why no pattern
search for `STA $1787,X` ever found anything: nothing writes those bytes
individually, the `MVN` does.

The usable result is the routine name that now rides on every store
(`g_last_recomp_func`, or the interpreter's live PC). `rr-tmnt4-watch-31`
narrows the recording to the nine words that carry the decision —
`$70`, `$72`, `$82`, `$8A`, `$1786`, `$1788`, `$1BE2`, `$1BEA`, `$1BEC` — for a
whole run, so the level start names itself off the one table that matters:

```
[tmnt4] $0072<=06 by <routine>      the screen the dispatcher will switch on
[tmnt4] $0082<=00 by <routine>      the index the title record is read with
```

### Memory dumps (`rr-mem-dump-32`)

Watching nine addresses was the wrong shape of instrument: the trace proved the
engine writes the stage words from a script interpreter (`$80:8174` sets `$72`
through 0..7, `$0E`, `$0F`, `$17`; `$80:975A` sets `$82` to `$0B`), so the
interesting state is whatever that script touched, not a fixed list.

The overlay now has **DUMP MEMORY**. It drops a `request` file into the folder
the launcher created for this run and passes as `RR_MEM_DUMP_DIR`; the game
notices within twenty fields and writes, without pausing:

```
<appdata>/memory-dumps/dump-00-field-0002.log     registers, stage windows, diff, every byte
<appdata>/memory-dumps/manifest.txt               one line per dump
```

The dump is **text**, not raw bytes: 128 KiB of `.bin` cannot be attached to
anything, and an unattachable dump is a dump nobody reads. `$7E` — where the game
keeps its state — goes out whole, 32 bytes to a line; rows of `$7F` that are
still all zero are counted and skipped rather than doubling the file for nothing.

Two dumps are taken automatically as well — at boot, and the first time the area
word becomes non-zero, which is the first proof the level is real. A comparison
between those two, byte for byte, is what tells a variable apart from a constant,
and it needs no hypothesis about which address to watch. The folder belongs to
the launch, so the previous run's dumps are removed when the game starts.

### The stage tables are in WRAM, and the dump describes itself (`rr-mem-diff-33`)

The first dumps came back as sidecars only — 128 KiB of `.bin` does not travel —
but the sidecars were enough to kill one assumption and find the real code.

`$7E:1786` **is** the stage index, and the dumps prove it: it reads `01`
throughout the first stage while `$70` climbs `01 → 04 → 0A`. `$84:9AD8`
`INC $1786` and the write at `$84:A9D5` is the only place a stage number is ever
loaded from data:

```
$84:A9C3  A5 82        LDA $82            scene / section
$84:A9C5  0A           ASL A
$84:A9C6  A8           TAY
$84:A9C7  18           CLC
$84:A9C8  B9 5A D9     LDA $D95A,Y        ← offsets, indexed by $82
$84:A9CB  65 00        ADC $00            (+ $8A * 2, the sub-scene)
$84:A9CD  A8           TAY
$84:A9CE  B9 00 00     LDA $0000,Y        ← base patched at runtime: WRAM
$84:A9D2  29 FF 00     AND #$00FF
$84:A9D5  8D 86 17     STA $1786          the stage
$84:A9D8  EB / 29 0F   XBA + AND #$000F → $1788   the sub-scene
$84:A9E2  4A 4A 4A 4A   LSR x4 + AND #$000F → $1784
```

`$84:D95A` reads as *code* in the ROM (`5C 0D DA 04` is `JML $04DA0D`), so this
routine is a **RAM-resident copy of engine code** whose tables are built at
runtime: the scene numbers come out of a table in WRAM that simply does not
exist in the ROM image. `$84:9AB0-$84:9AD0` reads more of the same structure —
`$1790,X`, `$17B4,X`, `$17C8,X`, `$17D4,X`, `$17D8,X` all feed `$72` and its
neighbours, i.e. the section arrays are indexed by a section number and carry
the screen per section.

That also explains why every ROM scan for a scene table came back empty, and why
writing `$1786` by hand poisoned the `$1BE0` block: the number is a *derived*
value, produced from a section index, and everything downstream was built from
the section that was actually loaded.

So the dump now carries its own analysis, because a 128 KiB attachment does not
survive a chat window:

- a byte-for-byte **diff against the boot image** (first 700 differing bytes, long
  runs summarised) — this is the listing that names every variable the game
  built, with no hypothesis about which address to watch;
- hex windows for DP `$0000-$00FF`, the section arrays `$1780-$17FF`, the
  progress block `$1BE0-$1BFF` and the runtime engine table `$D900-$DA7F`.

Reading the scene table out of one of those is the next step, and then the
roulette can pick a **section** — the value the game itself derives the stage
from — instead of overwriting the stage number it derived.

### The stage word is 1-based, and the store worth replacing (`rr-newgame-store-35`)

The dumps answered three things at once.

**`$1786` is the stage, 1-based.** It reads `01` throughout the first stage while
`$70` climbs `01 → 04 → 0A`, and the ROM says so directly at `$84:A2D5`:

```
$84:A2D5  A9 01 00     LDA #$0001
$84:A2D8  8D 86 17     STA $1786      start stage 1
$84:A2DB  8D 70 18     STA $1870      first-time flag, not a copy of the stage
$84:A2DE  A9 00 01     LDA #$0100
$84:A2E1  8D 82 17     STA $1782
```

`$1870` is a boolean — `$84:A254` is literally `LDA $1870 / BEQ` — so overriding it
would have been wrong; `$1786` is the only stage word in that block.

**The table at `$84:D95A` was the wrong lead.** It reads `A5 10 / LDA $D95A,Y`
inside *another* routine, and `$7E:D95A` is zero in every dump; the RAM-resident
copy it seemed to imply does not exist. What does exist is the plain assignment
above, in the new-game path, *before* anything derived from the stage is loaded.

**So the substitution moved there.** Replace the game's own `1` with the drawn
stage, exactly once per run, and everything downstream — the title record at
`$84:ADF3` (`LDA $1786 / STA $0082`), the section tables, the level data — is
derived from the value the roulette chose, by the game itself. The boot clear of
zero, which the guest spreads over `$1787-$1793` and `$1BE0-$1BFF`, is untouched:
that is what kept the title from starting before.

One line records what the game kept, so a single run settles it:

```
[tmnt4] field=201 in play: $1786=09 $1870=01 $1794=01 $82=09 $72=0C $70=13
```

### The stage word is read, never stored (`rr-read-filter-36`)

`rr-newgame-store-35`'s substitution never fired, and the recorder says why
without ambiguity: in a whole run there is exactly **one** store to `$7E:1786` —
the boot clear — and no stage assignment at all.

```
[tmnt4] store +000 $1786=00 by interp@$008032      and nothing else, ever
[tmnt4] scene index 5 requested … (0 substitution(s))
```

The words the module had been writing into that address between fields were its
own, which is why the watch read `scene=5` at field 3 of a run that drew scene 6.
A dead mechanism, still making noise.

So the engine never *stores* the stage; it **reads** it, and `$84:9AD8 INC $1786`
advances it — a read-modify-write, not a store. Stores were the wrong half of the
CPU's bus. `rr-read-filter-36` answers on the other half: `cpu_read8`/`cpu_read16`
call `g_rr_host_load_filter(off, value)` for WRAM, a module can return what the
guest sees, and `$84:ADF3`'s `LDA $1786 / STA $0082` — the title record and
everything derived from the stage — gets the drawn stage.

Keeping memory untouched is not tidiness, it is the fix: `MVN` copies *memory*
rather than reading through `cpu_read8`, so the engine's own clear-and-spread
still copies the game's bytes and the `$1BE0` block is never seeded with a stage
whose data was not loaded. That seeding is exactly what stopped the game starting
when the value was substituted at the store.

```
[tmnt4] read of $1786 at field=171 answers 6 (memory holds 1)
```

### `$1786` is zero-based, and index 0 must still be tested (`rr-scene-zero-based-37`)

A plain stage-1 run settles the numbering: `$1786` reads **0** at every dump —
field 2, 423 and 1020 — while the area climbs 1 → 4 and the card reads SCENE 1.
So the word is the scene's own number, zero-based, and `rr-read-filter-36`'s
`+1` (taken from one run that happened to read 1) was wrong by one.

The same run also showed a launcher problem: it drew index 0, the module treated
index 0 as "nothing drawn", and no read was ever answered — one run in ten tested
nothing at all. Index 0 is scene 1, a real draw, so the module now runs for it
too: it answers reads with 0, which changes nothing, and the read counter still
proves the seam is live.

Every answer now names its reader, which is the whole point of this revision:

```
[tmnt4] read of $1786 at field=171 by <routine> answers 5 (memory holds 0)
```

If those readers are the card's own (`$84:ADF3` → `$0082` → `$81:F429`) and not
the level loader, then the stage number is decoration and the level's data is
chosen elsewhere — and the routine names say which.

This title still has no verified completion signal, so its clear stays manual —
the scene is drawn and applied, and the player acknowledges it.

## Qualification still required

For each exact ROM revision, verify a clean generation and build, cold boot,
title/menu and start flow, controls, first level/room, rendering, audio, SRAM,
stability, and the whole campaign against a trusted reference. Then test any
per-game RAM-map candidate across starts, deaths, transitions, and clears
before enabling automatic completion. The user-provided SNES and SMW memory-map
references have not yet been validated against runtime behavior here. Until
those checks are complete, the library's SNES builds are experimental and
manual clear acknowledgement is the supported roulette behavior.

### TMNT IV startup experiment: `rr-tmnt4-startup-46`

The `20261122-165453` log exercised draws 7, 0, 0, 2, 0, 3, 4 and 8.
None reached a scalar `$1786` read in the hosted filter. Boot block-copy
traffic had accounted for the earlier apparent scene reads. `$70` transitions
occurred well after field 200; its becoming nonzero is not proof of gameplay.

This revision removes area read substitution entirely. For nonzero draws it
uses the existing controller-input seam to send two-field Start taps every 60
fields, starting at field 180 and stopping at field 3600. The first scalar scene
read stops automatic input immediately, even between scheduled pulses. Index
zero and untargeted games get no automatic presses. There are no automatic A
presses, area writes, scene writes, cartridge edits, or timing/CPU redirects.
MVN/MVP still copy unfiltered guest bytes. Scalar scene reads retain the existing
read-only draw substitution.

This is an unverified startup experiment, not evidence that a drawn stage has
loaded. The first scene read could belong to a demo rather than a new game;
that distinction still needs runtime confirmation. If no scene read occurs,
automatic input expires and the log explicitly reports that loading remains
unconfirmed. A full ROM run is needed to verify menu traversal, scene selection,
and the absence of unexpected pauses. ROM codegen/runtime identity is unchanged.

### Scene-read tracing after working navigation (`rr-tmnt4-scene-trace-47`)

The user confirmed controller navigation and gameplay work with revision 46,
but only scene 1 loads. The new log still has no scalar `$1786` hits. Preserve
that working startup behavior while identifying the actual selector.

The user supplied these original bytes at headerless file offset `$217B0`:

```
20 a0 10 00 94 22 74 1c a9 00 02 9d 2e 00 6b 0a
 a8 b9 a6 d6 e0 80 1a d0 04 8d c8 05 6b 8d a8 06
```

At `$04:97B8` the sequence is `LDA #$0200 / STA $002E,X / RTL`
(in 16-bit accumulator mode). The libretro start-level cheat bytes decoded as
`$97BA=index, $97BB=$85, $97BC=$81, $97BD=$00` would introduce a BRK when
executed with that alignment. Do not apply these blindly or claim the snippet
establishes a scene variable.

Revision 47 adds observation only, not another selection override. Scalar reads
of candidate `$82/$8A/$1786` locations and the `$1E70-$1E8B` direct-page window
(including the `$7F` counterparts), plus reads at the previously hypothesized
consumer PCs, record exact interpreter PC, physical WRAM offset, raw byte,
caller, and field. Two budgets of 128 distinct PC/address pairs (before/after
field 900) limit output and reserve room after menu startup. AOT accesses rely
on the caller label rather than the interpreter PC. These diagnostic reads do
not count as a scene hit or stop automatic navigation. Block copies still bypass
the filter. Memory dumps also label the `$1E70` window explicitly.

Next evidence needed: `[tmnt4-scene-read]` lines through the actual scene card
and gameplay. No scene-selection fix is claimed by this diagnostic revision.

### Observed selector handoff (`rr-tmnt4-scene-handoff-48`)

The `20261122-174318` trace supplies the first actual scalar selector path:

```
field=754 pc=$04C501 wram=$00082 raw=00
field=763 pc=$029305 wram=$00082 raw=00
field=797 pc=$029358 wram=$00082 raw=00
field=959 pc=$0480F3 wram=$00082 raw=00
```

Other reads of `$82` span scene-card and gameplay routines. A later run also
reads `$82=$0B`, so it must not be treated as an unconditional 0..9 override.
The old `$1786` assumptions above are superseded by this runtime evidence.

Revision 48 arms one read-only handoff on physical `$7E:0082 == 0`, at the
observed interpreter PC `$04:C501` (including its `$84` mirror). It does not
arm on elapsed time, block copies, other addresses/PCs, or nonzero demo values.
Once armed, zero reads of `$82` answer the nonzero draw, including both setup
and gameplay consumers. A nonzero guest scene read or store releases the
handoff permanently; no later zero can re-arm it. A guest increment can read
the substituted selector and store the resulting next scene normally. Index
zero and untargeted games pass through unchanged. Automatic Start input stops
on the handoff, not on unrelated diagnostic reads.

No stores are changed, no memory is written by the read filter, and codegen
and runtime ROM bytes remain identical. Navigation and block-copy behavior
are unchanged. Tests exercise arming, mirrors, demo exclusion, high-byte and
other-address passthrough, all ten draws, guest progression/release, and input
cessation. Actual nonzero scene loading still requires runtime validation.

### Window-interrupted startup and experimental auto-advance (`rr-tmnt4-auto-49`)

The user confirmed revision 48 selects the drawn scene and plays correctly.
Keep its read-only handoff intact. For interrupted menu navigation, hosted pad
polling now occurs beside TickScript, after paused/modal paths have been ruled
out, rather than before those paths. Start holds span eight guest fields rather
than two; the 60-field period, delay, timeout and handoff stop remain unchanged.
The schedule uses guest fields, not wall time. Repeated polls without a guest
field change return the same bits. Actual window-drag behavior needs validation.

TMNT now participates in the existing experimental auto-advance toggle, excluding
Softcore Medals like SMW/DKC. RR_TMNT4_AUTO_ADVANCE enables an experimental
completion marker when all of the following hold:

- the observed setup read armed the scene handoff (including index zero);
- the `$04:80F3` gameplay selector consumer has been observed;
- a scalar guest store to `$82` writes exactly drawn-index + 1;
- this process has not emitted completion already.

Zero resets, high-byte stores, pre-game writes and unrelated selector jumps do
not report completion; unrelated nonzero jumps disarm the gameplay observation.
No stores are modified. The marker is `[rr_tmnt4] level_complete`, emitted once
and flushed. The launcher validates the running title and its auto-advance/mode
settings, then uses its existing completion path to end this process and launch
the next drawn stage. It never injects another stage inside the current process.
The stdout parser retains partial lines so a split marker is not lost.

This is a progression-based experimental detector, not a runtime-verified boss
clear signature. In particular, whether the final boss produces selector 10
still needs a completed-scene log. If a game-over/reset path uses the same
sequential store after gameplay, this heuristic will need a tighter guard.
Manual clear remains available. No claim of verified final-boss completion is
made. Compiled C module tests cover all draws, enable/disable, setup/gameplay
arming, rejected values, one-shot reporting, progression, and paused input
polls. Full framework patch application and DKC regression tests pass. The Qt
launcher cannot be compiled in the current sandbox (Qt/pkg-config unavailable).

### Player-owned turtle selection (`rr-tmnt4-turtle-select-50`)

Stop automatic Start presses at the earliest later-menu dispatcher state in
the observed `4 -> 5 -> 6 -> 7 -> 8 -> 9 -> 12` sequence. The player handles
mode selection and turtle confirmation; no more automatic Start presses can
confirm the default Leo or resume after returning to an earlier menu. State
25, the earlier title transition, does not trigger this handoff. This deliberately
hands control back before the exact character-selection screen rather than
assuming which later state corresponds to its confirmation step.

The player can choose a different turtle with the game's normal controls.
There is no launcher-imposed selection timeout (any native game countdown is
unchanged). The existing read-only scene handoff remains armed for when the
player confirms their choice, even beyond the automatic-input timeout. Index
zero, the chosen scene, ROM/RAM ownership and experimental clear detection are
unchanged. Tests verify permanent input release on later-menu entry, backtracking,
long waits, early-title transitions, and scene selection after manual confirmation.

### Pause and resume around turtle choice (`rr-tmnt4-menu-resume-51`)

Replace revision 50's permanent early-menu handoff with a reversible navigation
state machine. Continue automatic Start taps through mode states 5/6, pause in
character-select state 7, and resume on a forward transition to 8 or 9. Returning
to earlier menus while paused is not treated as confirmation. No timer advances
the player out of character choice; the game itself receives the normal human
controls and its own countdown behavior is unchanged. After confirmation, allow
12 guest fields of button release and restart the bounded automatic-input clock.
Thus a long character-selection wait does not exhaust resumed menu navigation.

Stop input permanently at gameplay dispatcher 12, not merely at the scene-read
handoff (which can occur earlier in startup). State 25 remains an earlier title
transition and must not be mistaken for gameplay. Menu automation now also
applies to drawn index zero, while its scene stays the game's own start.

These state labels are the implementation's interpretation of the previously
observed `4 -> 5 -> 6 -> 7 -> 8 -> 9 -> 12` flow; real interaction is still needed
to verify the pause aligns with the character screen on the user's build. Tests
cover mode navigation, unlimited launcher wait, backing out, confirmation,
release gap, resumed taps after timeout-length waits, scene handoff independence,
and permanent input stop at gameplay. No RAM/character writes, scene selection
changes, or completion-detector changes are introduced.

### Verified turtle-select state alignment (`rr-tmnt4-menu-resume-52`)

Runtime trace `retro-roulette-20261122-181931.log` proved that revision 51's
inferred `4 -> 5 -> 6 -> 7 -> 8 -> 9 -> 12` menu labels did not match actual
execution: `$7E:0070` (`area`) progressed `0` (Konami/Mirage logos, fields
`0..478`) -> `1` (1-field transition, `479`) -> `2` (title screen at `$7E:0072=4`
and mode menu at `$7E:0072=5..7`, `480..645`) -> `3` (character selection
fading in `$7E:0072=0..5`, live at `6` from `716`, confirmed to `14/15` on the
automatic Start pulse at `720..727`) -> `25` (`$19`, post-confirm scene setup
with `$04:C501` handoff at `754`) -> `4` (Scene 1 card with `$02:9305`/`$02:9358`
at `755..872+`). Because `$70` never reached `7` before confirmation, automatic
Start never paused and confirmed Leonardo immediately.

`rr_tmnt4_boot_press()` now follows the verified runtime sequence:
- Automate Start taps through logos/intro (`$70=0,1`) and title/mode selection
  (`$70=2`), including drawn index 0.
- Pause automatic Start as soon as character selection (`$70=3` prior to
  `$04:C501` scene setup) is entered, with no launcher timeout.
- Stay paused if the player backs out to earlier menus (`$70=0..2`), and resume
  with a 12-field release gap and fresh 3420-field clock only on forward
  post-turtle confirmation (`$70=25`, `$70=4`, or `scene_seen`).
- Stop automatic input permanently once gameplay begins (`gameplay_seen` from
  the observed `$04:80F3` selector read, or post-scene `$70=12`), preserving
  the existing read-only `$0082` handoff and experimental clear detector.

Compiled C regression tests verify the updated state machine, scene handoff,
read-trace budget, and experimental completion guard. End-to-end interactive
turtle selection, resumed post-confirm progression, and gameplay stop still
require an actual ROM run.

### ROM-verified character-select pause (`rr-tmnt4-menu-resume-53`)

Follow-up runtime trace `retro-roulette-20261123-023827.log` on revision 52
confirmed that `rr_tmnt4_boot_press()` paused at `$70=3` (`field=646`), yet
Leonardo was still selected on the prior automatic `Start` pulse at
`field=600..607`. Disassembling the ROM area dispatcher at `$00:A56C` proved
why revision 52 was one area too late:

- `$70=0` (`$04:A774`): Konami/Mirage logos, title screen, and mode menu
  (`$7E:1782 = 0..3`: 1 Player / 2 Players / VS Battle / Options).
- `$70=1` (`$04:D2D4`): 1-field transition into character selection (`field=479`).
- `$70=2` (`$04:93DC`): Player / turtle selection (`screen=0..4` loads and fades
  in without reading buttons; `screen=5` at `$04:956B` reads D-pad for turtle
  and `$D0F0` to confirm; `screen=6..7` plays confirm voice and fades out).
- `$70=3` (`$04:F453`): Opening newsroom cutscene (`screen=6..13` skippable
  via `Start`/face buttons at `$04:FA77`, advancing to `$70=25` -> `$04:C501`).

`rr_tmnt4_boot_press()` now pauses automatic `Start` on `$70=2` (before
`scene_seen`) instead of `$70=3`, and resumes on forward transition to `$70=3`,
`$70=25`, `$70=4`, or `scene_seen` (with the 12-field release gap and fresh
3420-field clock), then stops permanently on gameplay (`gameplay_seen` or
post-scene `$70=12`). Regression tests in `tests/tmnt4_filters_test.py` verify
the updated `$70=0..1 -> 2 (pause) -> 3 (resume) -> 25 -> 4 -> gameplay` flow.
