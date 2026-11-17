# The 30 Hz strobe: a field's baseline was taken in the middle of vblank

Investigation record for the flicker reported against the SNES frame-driver path
from 0.14.48 onward, and fixed in 0.14.57 (`rr-interrupt-slice-64`). It is kept
because the same failure mode will reach any title whose vblank handler writes a
"screen off for the transfer" value and the real value in two separate writes —
Super Mario World and Donkey Kong Country both do — and because the two dead ends
below are attractive enough to be re-investigated otherwise.

Short version: the raster journal rebuilt a field from a register file snapshotted
at V=225, which is the beginning of vblank, before the guest's NMI handler had run.
A vblank write that landed on the wrong side of that boundary could be filed at a
key the replay never reaches, and the field was then drawn from a baseline that
still had its display layers switched off.

## What it looked like

Super Mario World, title screen: the wood frame, the logo and the text are
identical on every field, and the sky behind them alternates between its proper
blue and pure black. On the file-select screen the same alternation removes the
colour-maths background the world is drawn on, so the world itself blinks. It
reads as a strobe, not as a fade, and it is present while the screen is static.

The capture that produced the fix is 80 frames at 10 ms, decoded from the
recording with `convert -coalesce`:

| frame pair | point sample at (100,100) | logo pixel at (305,125) |
| --- | --- | --- |
| f023 | `srgba(163,239,232,1)` — sky blue | `srgba(249,213,52,1)` |
| f024 | `srgba(0,0,0,1)` — black | `srgba(249,213,52,1)` — identical |

`compare -metric AE` over the whole frame gives 214 000–234 000 differing pixels
on the alternating pairs and 800–7 000 on the low-motion pairs, whose bounding box
is `398×338+160+114` — the background area, not the logo. A masked diff of f023
against f024 (`-threshold 25% -negate`) has bounding box `640×480+4+29`, 160 465
differing against 172 607 equal pixels: the alternate field is not blank, it is
the *same* screen missing one layer's worth of colour.

Cropped region AEs, f023 vs f024, confirm the failure is regional rather than
global (the global-colour-swap theory that had been on the table):

```
200×120+200+60   14 797      logo and sky, upper left
 80×60 +300+270   4 080      text band
200×80 +250+400  11 203      lower band
```

Period is 2. Period 4 was tested and rejected.

## What the log said

The framework traces each field's journal. Sample from the recording:

```
[raster] n=375 field=1 entries=29 base_inidisp=$0F base_tm=$04 bnd=376
[raster] n=376 field=0 entries=30 base_inidisp=$0F base_tm=$04 bnd=377
```

Two things in that pair matter:

* `base_inidisp` and `base_tm` are **identical**, so both fields were rebuilt from
  the same baseline — the guest was not writing two different states.
* `entries` differs by exactly one. In 527 traced frames, consecutive fields
  differed by ±1 entry 329 times: one register write per frame was landing on
  either side of the field boundary.

`closed_entries` was never 0, which is what killed the "empty journal / black
baseline" theory before the real one was found.

## The mechanism

A field's picture is rebuilt as:

```
picture(field) = baseline(field) + replay(journal(field), at each write's beam line)
```

and, before 0.14.57, `baseline` was snapshotted in `ppu_rasterFieldBoundary()` at
V=225 — the instant the field boundary is crossed, which is also the instant NMI
fires. The guest's vblank handler has written nothing yet at that point; its
writes are supposed to supply the difference through the journal.

They do, as long as the journal's key for a write is one the replay reaches. It is
not always:

```
guest write happens while vPos is still 224
raster_key(224) = 224 + (262 - 225) = 261        <- the journal's last key
ppu_rasterApplyLine(line=224) asks for  key <= 260  <- never applied
```

Writes are keyed relative to the boundary so that vblank writes (V=225..261) sort
ahead of the visible lines (`key 0..36`). A write made by the handler while the
beam-walk model had not yet advanced past 224 sorted *behind* everything instead,
and a write sorted at 261 is dropped by every line of the field.

SMW's setup for this screen is two writes: layers off while the transfer runs,
then the real value a few hundred clocks later. When the second one was misfiled
at 261 the field kept the first — `TM`/`TS`/`CGWSEL` from the middle of the
transfer, no subscreen — and was drawn from the blanked baseline. The next field's
write was filed correctly and drew correctly. Two fields, two pictures, 30 Hz.

Whether the second write beat the beam-walk model depended on how the 65816 work
interleaved with cycle accounting that field, which is why it was periodic but not
tied to anything the guest did, and why it survived every guest-side explanation.

## The change

The baseline belongs where the picture begins — V=0, the first visible line — so:

| | before 0.14.57 | 0.14.57 |
| --- | --- | --- |
| baseline taken at | V=225, mid-vblank | V=0, first visible line |
| vblank writes | replayed, if the key was reachable | inside the baseline, `skip` starts the replay after them |
| a write misfiled at key 261 | lost; the field keeps the blank | irrelevant; it is in the baseline |
| `$420C` in vblank | replayed per line | forwarded to the host, which owns HDMA |

* `ppu_rasterFieldVisible()` snapshots `regs`/`scrollPrev`/`scrollPrev2`/`m7prev`/
  `hdmaen` at V=0 and records `f->skip = f->count`.
* `ppu_rasterFieldBoundary()` no longer snapshots; it rotates the journals, resets
  `count`/`dropped`/`skip` and arms `s_raster_baseline_pending`.
* `ppu_rasterRenderBegin()` replays from `f->skip`, forwarding any `$420C` from the
  skipped prefix before it starts.
* both beam loops in `snes.c` call `ppu_rasterFieldVisible()` when they wrap to
  `v = 0`.

Nothing is written to guest state, and no frame is substituted for another: the
picture is the field the guest drew, rebuilt from the state it actually drew it
with. `early-return` guards keep the hook inert outside the armed raster path, and
`ppu_rasterReset()` clears the pending baseline.

## Verifying it from a log

With `RR_VERBOSE=1` the framework prints, for the first few fields only:

```
[raster] baseline at V=0: 4 vblank write(s) already in it
```

`skip=0` there means the vblank handler wrote nothing before the visible area
started, which is normal for a static screen; a non-zero count is the setup being
folded into the baseline where it belongs.

If a strobe ever survives, the journal-difference report names the culprit:

```
[raster] entries 29 -> 30 (the journal changed size)
[raster] entry 27 key=261 reg=$212D val=$13
```

That fires when consecutive fields disagree about their entry count — the
signature above — and prints the differing field's entries with their register and
beam key. Bounded to six reports per run so a long session cannot flood the log.
The register named there is the one to reason about, and `key=261` means the write
was filed behind the whole field.

## Dead ends, recorded so they are not retried

* **Ninth-bit / PPU register mirroring** — `(match)` reads of `$011`/`$111`/`$01B`,
  `$1F11`, `$13BF`. Not involved; the two fields have identical baselines.
* **"The journal is empty and the baseline black"** — `closed_entries` is never 0
  in any capture.
* **"The guest writes two different screen setups"** — consecutive `[frame-state]`
  differ only once, at a `cgwsel` change 85 frames apart; the alternating fields
  do not differ there.
* **Global colour swap** — point samples across the frame are identical on both
  fields; only the layer-composed region differs.
* **Host-side patching** — the alternation is inside the framework's field-baseline
  timing; nothing in `src/main.cpp` can see or cause it.
