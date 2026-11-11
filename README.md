# Retro Roulette

A browser-based NES microgame roulette: pick a custom set of cartridges, choose a screen goal and shared heart pool, then play a seeded sequence that leans toward higher-difficulty games as the run progresses.

## Run locally

```sh
npm install
npm run dev
```

Open the local Vite URL. To create a production bundle, run `npm run build`. Run the sequence/settings tests with `npm test`.

## Current NES library

The launcher currently includes the three NES ROMs already in `NES_ROMs/`, listed alphabetically and rated on a 1–5 game-difficulty scale:

- **Pac-Man** — ★☆☆☆☆
- **Wario’s Woods** — ★★☆☆☆
- **Yoshi’s Cookie** — ★★☆☆☆

The emulator is powered by [JSNES](https://github.com/bfirsh/jsnes) — see note below. Use the arrow keys to move, **X** for A, **Z** for B, and **Enter** for Start. Pause/resume from the arcade panel.

## Roulette rules

- The default goal is 30 screens and the default shared life pool is 3 hearts. Both are configurable before a run.
- Select any combination of the supported games, filter by console, and search the alphabetical list.
- Each run gets a seed and a randomized game sequence with tougher game ratings increasingly favored near the end. The run seed is displayed during play.
- After completing a micro-challenge in the emulated game, use **Screen Clear** to bank the screen and spin onward. Use **I Lost a Heart** to decrement the shared life pool; reaching zero ends the run.
- Settings are saved in this browser.

### Current prototype boundary

NES games do not expose one shared, reliable “level complete” signal. For this first playable prototype, the player confirms a cleared screen with the launcher’s **Screen Clear** button and reports a lost heart with **I Lost a Heart**; game-specific completion/death detection and per-game challenge adapters are not implemented yet. The emulator itself runs the included ROMs in-browser.

## Recompilation research

The requested `mstan/nesrecomp` project is a NES static-recompilation ecosystem, rather than a plug-and-play browser emulator runtime for these ROMs. This first prototype uses JSNES for in-browser play. The game catalog and run logic are separated in `src/roulette.js` so future SNES support, recompilation, or game-specific completion adapters can be added independently.
