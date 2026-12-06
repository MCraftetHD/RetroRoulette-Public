# Viewer interactions

Retro Roulette can sell viewer interactions for **Channel Points or Bits**, per
effect. This is the streamer-facing side: what each reward is, how the Bits
grammar works, and what to do when something does not fire.

## What you get

Nine effects. The two old rewards (`Reset Game`, `Rewind`) keep their names and
channel ids, so an existing channel keeps working after the update.

**Every reward name is yours to change** in *Settings → Twitch* — the titles
below are only the defaults. Names are matched to rewards by title, so renamed
rewards are created and updated under the new name.

| Action string | Reward title | What it does | Channel Points | Bits |
| --- | --- | --- | :-: | :-: |
| `reset` | Reset Game | Restarts the current game | ✓ | ✓ |
| `rewind` | Rewind | Rewinds the run by the configured amount | ✓ | ✓ |
| `skip` | Skip This Game | Ends the run early and moves on | ✓ | ✓ |
| `invincible` | Temporary Invincibility | Invulnerability; **queues** if the current game cannot use it | ✓ | ✓ |
| `slowmo` | Slow Motion | Slows gameplay, then restores it | ✓ | ✓ |
| `chaos` | Controller Chaos | Inverted controls, swapped buttons, input lag | ✓ | ✓ |
| `pixelate` | Pixelate Screen | Heavy pixelation over gameplay | ✓ | ✓ |
| `ink` | Ink Splat | Ink splats over the screen | ✓ | ✓ |
| `zoom` | Zoom and Shake | Zoom plus camera shake | ✓ | ✓ |

Every effect has its own **name, on/off switch, price, currency and duration** in
*Settings → Twitch*.

### Where each effect runs

The launcher never sees a game frame, so every effect is applied **inside the
game's own window, by that game's native build** — not by an overlay drawn over
it. What that means per reward:

| Effect | How it reaches the picture |
| --- | --- |
| `ink`, `pixelate`, `zoom`, `chaos`, `slowmo`, `invincible` | The runner rewrites the frame on its way to the screen, and (for `chaos`) the pad word on its way to the machine |
| `rewind` | The game's **own** rewind: NES over its debug socket; SNES and Genesis open their in-game rewind overlay; Game Boy is refused and refunded, because gbcllr exposes no way to ask it for one |

Both channels work on **NES, SNES, Genesis and Game Boy**. An effect never
touches a save state, a screenshot or a hash: it is applied after the game has
composed the frame and before the texture upload, so it cannot change what the
machine actually ran.

### When a pixel effect does not appear

The effect is applied inside the game's process, so the launcher can only see
that it wrote the request -- not what the game did with it. Start the game with
`RR_FX_DEBUG=1` in its environment and the runner reports each step it reached
on stderr:

```
[rr_fx] applied seq=1796298083388
[rr_fx] pixelate/ink armed=1
[rr_fx] frame() reached w=256
[rr_fx] stale or missing seq=-1
```

That separates the three cases that otherwise look identical:

* **no lines at all** -- the build predates the effect runtime, so rebuild it;
* **`no control file` / `control file unreadable`** -- the runner never learned
  where `effects-live.cfg` is, or the path does not exist;
* **`stale or missing seq`** -- the request was read but not accepted, which is
  what a missing `seq` or an expired `ttl_ms` looks like;
* **`applied` but no `frame()`** -- the runtime has the effect, but the console's
  pixel hook is not on the path that uploads the picture. That is a build
  problem, not a settings problem.

Always rebuild the affected title after an effects change. All three consoles
key their build caches on the runtime's contents, so a rebuild is what picks a
new runtime up -- but an old binary stays old until it is rebuilt.

If a reward's card appears but nothing happens in the game, the runner was built
before the effect runtime existed — the library will offer **UPDATE** on that
title. Rebuild it and the effect lands.

### One window name for a capture tool

*Settings → Window & overlay → “Give every game window one name for OBS”*.

With it on, every native game window on every console — NES, SNES, Genesis and
Game Boy — is titled exactly `Retro Roulette`. Exactly, with no per-game suffix:
OBS matches a **Window Capture** source on the complete window name and has no
wildcards, so `Retro Roulette · <game>` would still be a different source for
every cartridge. The launcher's run panel names the game instead.

Set up **one** Window Capture source on `Retro Roulette` and it follows whatever
you launch. Off by default; it applies to the next game launched.

Two consequences worth knowing:

-   Two game windows open at once — two builds running in parallel — share the
    name. A capture source picks one of them; there is no way to tell them apart
    by title, which is the trade the setting makes.
-   The name is fixed for the life of the game process. It is resolved once at
    startup and cannot change mid-run, so a source cannot lose the window.
    Nothing the game or the in-game launcher does afterwards renames it.

**Durations belong to the streamer.** A viewer cannot choose how long an effect
lasts or how far to rewind — every viewer gets the amount you configured, and no
reward prompts for a number. A changed duration applies to the next
redemption; nothing is stored on the reward itself.

## Setting it up

1. Create a Twitch application and put its Client ID in *Settings → Twitch*.
   Add `http://localhost:43870/twitch-auth/` as a redirect URL in the Twitch
   developer console.
2. For each effect, set the **Reward name**, tick **On**, set a **Price**, choose
   **Currency**, and set a **Duration** where the row offers one.
3. Press **CONNECT & CREATE REWARDS**. Every enabled Channel Points reward is
   created or updated in your channel in one pass; any reward that fails is
   reported and the rest still get created.
4. Copy the OBS browser-source URL if you want the on-stream alert.

Channel Points rewards are created by Retro Roulette, so you do not need to add
them by hand. If you disable an effect, its reward is simply not created — an
existing reward with that title is left alone but no longer subscribed, so it
will not fire.

### What happens when Retro Roulette closes

The alerts stop with the app, on both screens:

-   The OBS overlay is told to clear and the page removes anything it is
    showing. Without that it kept the last redemption on screen: the browser
    source outlives Retro Roulette, and losing its event stream does not make a
    browser stop painting. It also clears if the stream errors, so a crash
    leaves nothing behind either.
-   The Channel Points rewards are **disabled** on Twitch. Nothing is listening
    once the app is gone, so a redemption would charge a viewer for an effect
    that cannot happen. They are re-enabled by the next **CONNECT & CREATE
    REWARDS**, so this costs you nothing. Only rewards Retro Roulette created are
    touched.

This needs Retro Roulette to be closed normally. If the process is killed
outright there is no chance to disable anything — the overlay still clears
itself, but a viewer could redeem in the gap.

## The OBS overlay

The overlay URL is `http://127.0.0.1:43871/overlay`. Add it as an OBS Browser
Source with a transparent background. It shows two things, both driven by the
same event stream:

- A **centre banner** naming the effect and the viewer, in that effect's own
  colour. Every effect is labelled individually (`TIME REWIND`, `PIXELATE`,
  `CONTROLLER CHAOS`, …), so a viewer can see what was bought without reading
  the chat.
- A **bottom-right notification** for each redemption, which stays for about
  eight seconds and stacks up to five entries, newest nearest the corner. It is
  a short record of who bought what, so a burst of redemptions does not
  overwrite itself.

The overlay works for every effect and both currencies. It is served from
localhost only and needs Retro Roulette running.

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
- **Leftover viewer text is ignored, not refunded.** No Retro Roulette reward
  asks for input any more, so digits that arrive anyway are discarded. Refunding
  a viewer for typing something harmless would cost them their points.

## Known limitations

- **NES: visual effects do not apply when an HD texture pack is active.** The
  filters work on the CPU picture on its way to the screen; the GPU HD-pack path
  bypasses that buffer. Slow motion and controller chaos still work in that case,
  because they do not touch pixels. SNES, Genesis and Game Boy have no such path,
  so their filters always apply.
- **Visual effects, slow motion and controller chaos act on the *picture and
  input*, never on the emulated machine.** Screenshots and `--hash-out`
  comparisons still see the unmodified game. That is deliberate: a filter must
  not be able to make a run look different to the verification tools.
- **`skip` costs a heart**, exactly like losing the level. It reuses the normal
  life-loss path, so the split is recorded and the seed advances; it is not a free
  stage.
- **Game Boy rewind is refused, not faked.** gbcllr rewinds only while its own
  key is held, from a fixed five-second ring, and exposes no channel for the
  launcher to ask for one. A `rewind` redemption on a GB stage is refunded rather
  than pretending.
- **An effect needs a rebuilt title.** Each console build embeds the effect
  runtime at build time, so a title built before it existed shows the overlay card
  and nothing else. The library marks those titles for UPDATE.

## If an effect does not fire

1. Check the row is **On** and the currency is what you expect.
2. For Bits, check the cheer named the effect and covered the price — the status
   bar says which of those failed.
3. Check the game window is focused and running; most effects refuse with a
   refund when no game is active.
4. If *nothing* happens for any effect, the title was built before the effect
   runtime shipped: rebuild it (the library offers UPDATE).
5. On NES only, if visual filters do nothing but slow motion works, an HD texture
   pack is probably active.
