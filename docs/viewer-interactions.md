# Viewer interactions

Retro Roulette can sell viewer interactions for **Channel Points or Bits**, per
effect. This is the streamer-facing side: what each reward is, how the Bits
grammar works, and what to do when something does not fire.

## What you get

Nine effects. The two old rewards (`Reset Game`, `Rewind`) keep their names and
channel ids, so an existing channel keeps working after the update.

| Action string | Reward title | What it does | Channel Points | Bits |
| --- | --- | --- | :-: | :-: |
| `reset` | Reset Game | Restarts the current game | ✓ | ✓ |
| `rewind` | Rewind | Rewinds the run; viewers may pick 1–60 s | ✓ | ✓ |
| `skip` | Skip This Game | Ends the run early and moves on | ✓ | ✓ |
| `invincible` | Temporary Invincibility | Invulnerability; **queues** if the current game cannot use it | ✓ | ✓ |
| `slowmo` | Slow Motion | Slows gameplay, then restores it | ✓ | ✓ |
| `chaos` | Controller Chaos | Inverted controls, swapped buttons, input lag | ✓ | ✓ |
| `pixelate` | Pixelate Screen | Heavy pixelation over gameplay | ✓ | ✓ |
| `ink` | Ink Splat | Ink splats over the screen | ✓ | ✓ |
| `zoom` | Zoom and Shake | Zoom plus camera shake | ✓ | ✓ |

Every effect has its own **on/off switch, price, currency and duration** in
*Settings → Twitch*.

## Setting it up

1. Create a Twitch application and put its Client ID in *Settings → Twitch*.
   Add `http://localhost:43870/twitch-auth/` as a redirect URL in the Twitch
   developer console.
2. For each effect, tick **On**, set a **Price**, choose **Currency**, and set a
   **Duration** where the row offers one.
3. Press **CONNECT & CREATE REWARDS**. Every enabled Channel Points reward is
   created or updated in your channel in one pass; any reward that fails is
   reported and the rest still get created.
4. Copy the OBS browser-source URL if you want the on-stream alert.

Channel Points rewards are created by Retro Roulette, so you do not need to add
them by hand. If you disable an effect, its reward is simply not created — an
existing reward with that title is left alone but no longer subscribed, so it
will not fire.

## Bits

Bits purchases are **cheered**, not redeemed. A viewer writes the effect name as
a cheer word:

```
Cheer500 pixelate
Cheer800 ink please
Cheer1200 chaos go
```

Rules that matter in practice:

- The cheer must contain the **effect name** as a whole word. `pixelated` does
  not buy a pixelate; `unrewind` does not buy a rewind.
- The cheer must be **at least the effect's price**. A smaller cheer applies
  nothing and says so in the status bar.
- If a cheer names two effects, the longer name wins (`ink pixelate` buys a
  pixelate).
- **Bits cannot be refunded.** Twitch offers no way to give bits back, so the
  price is checked before anything happens. A cheer that is too small buys
  nothing rather than half an effect.

Only the effects you set to **Bits** respond to cheers; the rest stay
Channel-Points-only. Channel Points and Bits can be mixed freely, one choice per
effect.

## Refunds and queueing

The rule is uniform and visible on stream:

- **Channel Points refund automatically** when an effect cannot run — no game is
  running, rewind is unavailable, a control file cannot be written. The
  redemption is cancelled and the points go back.
- **Invincibility queues instead of refunding.** If a viewer buys it during a
  game that has no invincibility spec, it waits and applies to the next game that
  supports one. The alert says `INVINCIBILITY QUEUED` rather than implying it
  started. It is fulfilled, not refunded, so the viewer cannot keep the points
  and still receive the effect later.
- **Invalid viewer input is refunded.** A rewind prompt answered with `999` or
  `abc` is refused and cancelled rather than silently clamped to something you
  never agreed to give.

## Known limitations

- **Visual effects do not apply when an HD texture pack is active.** The filters
  work on the CPU picture on its way to the screen; the GPU HD-pack path bypasses
  that buffer. Slow motion and controller chaos still work in that case, because
  they do not touch pixels.
- **Visual effects, slow motion and controller chaos act on the *picture and
  input*, never on the emulated machine.** Screenshots and `--hash-out`
  comparisons still see the unmodified game. That is deliberate: a filter must
  not be able to make a run look different to the verification tools.
- **`skip` costs a heart**, exactly like losing the level. It reuses the normal
  life-loss path, so the split is recorded and the seed advances; it is not a free
  stage.
- Effects apply to the NES runner. SNES and Genesis titles do not run through the
  patched host.

## If an effect does not fire

1. Check the row is **On** and the currency is what you expect.
2. For Bits, check the cheer named the effect and covered the price — the status
   bar says which of those failed.
3. Check the game window is focused and running; most effects refuse with a
   refund when no game is active.
4. If visual filters do nothing but slow motion works, an HD texture pack is
   probably active.
