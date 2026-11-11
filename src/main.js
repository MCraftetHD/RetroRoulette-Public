import { Browser } from 'jsnes';
import { DEFAULT_SETTINGS, GAMES, makeRun } from './roulette.js';
import './style.css';

const app = document.querySelector('#app');
const gameById = new Map(GAMES.map((game) => [game.id, game]));
const stored = loadSettings();
const state = {
  settings: stored,
  view: 'launcher',
  run: [],
  stage: 0,
  lives: stored.lives,
  seed: '',
  sortAscending: true,
  paused: false,
  browser: null,
  loadId: 0,
  result: '',
};

function loadSettings() {
  try {
    const saved = JSON.parse(localStorage.getItem('retro-roulette-settings'));
    if (saved) return { ...DEFAULT_SETTINGS, ...saved, selectedGames: Array.isArray(saved.selectedGames) ? saved.selectedGames : DEFAULT_SETTINGS.selectedGames };
  } catch { /* use defaults */ }
  return { ...DEFAULT_SETTINGS, selectedGames: [...DEFAULT_SETTINGS.selectedGames] };
}
function saveSettings() { localStorage.setItem('retro-roulette-settings', JSON.stringify(state.settings)); }
function stars(n) { return `<span class="stars" aria-label="${n} out of 5 difficulty">${'★'.repeat(n)}<i>${'★'.repeat(5 - n)}</i></span>`; }
function icon(game, extra = '') { return `<span class="game-icon ${extra}" style="--game-color:${game.color}">${game.icon}</span>`; }
function heartRow(count, max) { return Array.from({ length: max }, (_, i) => `<span class="heart ${i < count ? 'alive' : 'empty'}" aria-hidden="true">♥</span>`).join(''); }

function renderLauncher() {
  state.view = 'launcher';
  destroyEmulator();
  const selected = new Set(state.settings.selectedGames);
  app.innerHTML = `
    <header class="topbar">
      <a class="wordmark" href="#" data-action="home" aria-label="Retro Roulette home"><span class="brand-chip">RR</span><span>RETRO<span class="brand-accent">ROULETTE</span></span></a>
      <div class="topbar-right"><span class="status-dot"></span><span class="status-copy">ARCADE SYSTEM ONLINE</span><span class="version-pill">BETA <span>01</span></span></div>
    </header>
    <main class="launcher">
      <section class="hero">
        <div class="hero-copy">
          <div class="eyebrow"><span class="eyebrow-line"></span>THE 8-BIT GAUNTLET <span class="eyebrow-star">✳</span></div>
          <h1>One more<br><span>screen.</span></h1>
          <p class="hero-intro">A new game every round. Clear the screen, keep your hearts, and see how far the roulette takes you.</p>
          <div class="hero-facts"><span><b>03</b> GAMES READY</span><span class="fact-divider"></span><span><b>∞</b> COMBINATIONS</span></div>
        </div>
        <div class="hero-art" aria-hidden="true">
          <div class="orbit orbit-one"></div><div class="orbit orbit-two"></div>
          <div class="pixel-sun">✳</div><div class="hero-game hero-game-back">▦</div><div class="hero-game hero-game-front">◉</div>
          <div class="hero-label label-top">INSERT COIN <span>↗</span></div><div class="hero-label label-bottom">PLAYER 1 <i>●</i> READY</div>
          <div class="tiny-pixel pixel-a"></div><div class="tiny-pixel pixel-b"></div><div class="tiny-pixel pixel-c"></div>
        </div>
      </section>
      <section class="setup-grid">
        <div class="library-panel panel">
          <div class="section-heading"><div><span class="step-number">01</span><div><h2>Pick your games</h2><p>Choose the cartridges in your roulette.</p></div></div><span class="selection-count"><b id="selected-count">${selected.size}</b> / ${GAMES.length} SELECTED</span></div>
          <div class="library-toolbar"><label class="search-box"><span>⌕</span><input id="game-search" type="search" placeholder="Find a game…" aria-label="Find a game" /></label><label class="select-wrap"><span class="sr-only">Filter by console</span><select id="console-filter"><option>All consoles</option><option>NES</option></select><span class="select-arrow">⌄</span></label><button class="sort-button" data-action="sort" aria-label="Games sorted A to Z">A–Z <span>↕</span></button></div>
          <div class="game-list" id="game-list">${renderGameList(GAMES, selected)}</div>
          <div class="library-foot"><span class="legend-dot"></span> YOUR LIBRARY <span class="foot-divider">/</span> ${GAMES.length} PLAYABLE CARTRIDGES<span class="library-foot-right">MORE GAMES COMING SOON <span>↗</span></span></div>
        </div>
        <aside class="settings-panel panel">
          <div class="section-heading"><div><span class="step-number">02</span><div><h2>Set the stakes</h2><p>Your run, your rules.</p></div></div><span class="settings-glyph">⚙</span></div>
          <label class="setting-label" for="goal-input"><span>SCREENS TO WIN</span><span class="setting-note">Finish the run</span></label>
          <div class="goal-control"><button class="stepper" data-action="goal-down" aria-label="Decrease screen goal">−</button><input id="goal-input" type="number" min="1" max="100" value="${state.settings.goal}"/><span class="goal-unit">SCREENS</span><button class="stepper" data-action="goal-up" aria-label="Increase screen goal">+</button></div>
          <div class="goal-presets"><button data-goal="10">10</button><button data-goal="30" class="${state.settings.goal === 30 ? 'active' : ''}">30</button><button data-goal="50">50</button><span>QUICK SET</span></div>
          <div class="setting-separator"></div>
          <div class="lives-setting"><div><span class="setting-label">STARTING HEARTS</span><span class="setting-note">One shared life pool</span></div><div class="heart-picker" role="group" aria-label="Starting hearts">${[1, 2, 3, 4, 5].map((n) => `<button data-lives="${n}" aria-label="${n} starting hearts" class="${state.settings.lives === n ? 'active' : ''}">${n}</button>`).join('')}</div></div>
          <div class="heart-preview">${heartRow(state.settings.lives, state.settings.lives)} <span>${state.settings.lives} ${state.settings.lives === 1 ? 'HEART' : 'HEARTS'} IN THE BANK</span></div>
          <div class="setting-separator bottom-separator"></div>
          <div class="difficulty-key"><span>DIFFICULTY</span>${stars(1)}<span class="difficulty-caption">easy</span><span class="difficulty-spacer"></span>${stars(5)}<span class="difficulty-caption">hard</span></div>
          <button class="start-button" data-action="start" ${selected.size ? '' : 'disabled'}><span>SPIN UP A RUN</span><span class="button-arrow">↗</span></button>
          <p class="settings-caption">GAME ORDER RANDOMIZES · TOUGHER ROUNDS TREND LATER</p>
        </aside>
      </section>
      <footer class="page-footer"><span>© 2026 RETRO ROULETTE</span><span>BUILT FOR THE LOVE OF THE PIXELS <b>✳</b></span><span>NES ERA · 8-BIT FOREVER</span></footer>
    </main>`;
  wireLauncher();
}

function renderGameList(games, selected) {
  if (!games.length) return '<div class="empty-list">No games match that search.</div>';
  return games.map((game) => `<button class="game-row ${selected.has(game.id) ? 'selected' : ''}" data-game="${game.id}" aria-pressed="${selected.has(game.id)}">
    ${icon(game)}<span class="game-info"><span class="game-name">${game.title}</span><span class="game-meta">${game.subtitle} <i>·</i> ${game.year}</span></span>
    <span class="game-difficulty">${stars(game.difficulty)}<span>DIFFICULTY</span></span>
    <span class="console-tag">${game.console}</span><span class="row-check">${selected.has(game.id) ? '✓' : '+'}</span>
  </button>`).join('');
}

function wireLauncher() {
  const list = document.querySelector('#game-list');
  const refreshGames = () => {
    const query = document.querySelector('#game-search').value.trim().toLowerCase();
    const consoleFilter = document.querySelector('#console-filter').value;
    const direction = state.sortAscending ? 1 : -1;
    const filtered = GAMES.filter((game) => (consoleFilter === 'All consoles' || game.console === consoleFilter) && `${game.title} ${game.subtitle} ${game.studio}`.toLowerCase().includes(query)).sort((a, b) => direction * a.title.localeCompare(b.title));
    list.innerHTML = renderGameList(filtered, new Set(state.settings.selectedGames));
    const sortButton = document.querySelector('[data-action="sort"]');
    sortButton.innerHTML = `${state.sortAscending ? 'A–Z' : 'Z–A'} <span>↕</span>`;
    sortButton.setAttribute('aria-label', `Games sorted ${state.sortAscending ? 'A to Z' : 'Z to A'}`);
    document.querySelector('#selected-count').textContent = state.settings.selectedGames.length;
    document.querySelector('[data-action="start"]').disabled = state.settings.selectedGames.length === 0;
  };
  list.addEventListener('click', (event) => {
    const row = event.target.closest('[data-game]'); if (!row) return;
    const id = row.dataset.game;
    state.settings.selectedGames = state.settings.selectedGames.includes(id) ? state.settings.selectedGames.filter((item) => item !== id) : [...state.settings.selectedGames, id];
    saveSettings(); refreshGames();
  });
  document.querySelector('#game-search').addEventListener('input', refreshGames);
  document.querySelector('#console-filter').addEventListener('change', refreshGames);
  document.querySelector('#goal-input').addEventListener('change', (event) => updateGoal(event.target.value));
  app.onclick = launcherClick;
}

function updateGoal(value) {
  state.settings.goal = Math.min(100, Math.max(1, Number.parseInt(value, 10) || 1));
  const input = document.querySelector('#goal-input'); if (input) input.value = state.settings.goal;
  document.querySelectorAll('[data-goal]').forEach((button) => button.classList.toggle('active', Number(button.dataset.goal) === state.settings.goal));
  saveSettings();
}
function launcherClick(event) {
  const button = event.target.closest('button[data-action],button[data-goal],button[data-lives]'); if (!button) return;
  if (button.dataset.action === 'start') startRun();
  if (button.dataset.action === 'sort') { state.sortAscending = !state.sortAscending; document.querySelector('#game-search').dispatchEvent(new Event('input')); }
  if (button.dataset.action === 'goal-down') updateGoal(state.settings.goal - 1);
  if (button.dataset.action === 'goal-up') updateGoal(state.settings.goal + 1);
  if (button.dataset.goal) updateGoal(button.dataset.goal);
  if (button.dataset.lives) {
    state.settings.lives = Number(button.dataset.lives); saveSettings();
    document.querySelectorAll('[data-lives]').forEach((item) => item.classList.toggle('active', Number(item.dataset.lives) === state.settings.lives));
    document.querySelector('.heart-preview').innerHTML = `${heartRow(state.settings.lives, state.settings.lives)} <span>${state.settings.lives} ${state.settings.lives === 1 ? 'HEART' : 'HEARTS'} IN THE BANK</span>`;
  }
}

function startRun() {
  if (!state.settings.selectedGames.length) return;
  state.seed = `${Math.random().toString(36).slice(2, 7).toUpperCase()}-${Date.now().toString(36).slice(-4).toUpperCase()}`;
  state.run = makeRun(state.settings.selectedGames, state.settings.goal, state.seed);
  state.stage = 0; state.lives = state.settings.lives;
  state.result = ''; state.paused = false;
  renderRun();
}

function renderRun() {
  state.view = 'run';
  const stage = state.run[state.stage];
  const game = gameById.get(stage.gameId);
  const pct = (state.stage / state.run.length) * 100;
  app.innerHTML = `
    <header class="topbar run-topbar"><a class="wordmark" href="#" data-action="home"><span class="brand-chip">RR</span><span>RETRO<span class="brand-accent">ROULETTE</span></span></a><div class="run-top-center"><span class="live-dot"></span> RUN IN PROGRESS <span class="seed-chip">SEED ${state.seed}</span></div><button class="text-button" data-action="quit">✕ <span>QUIT RUN</span></button></header>
    <main class="run-layout">
      <div class="run-header"><div><div class="eyebrow"><span class="eyebrow-line"></span>ROUND ${String(state.stage + 1).padStart(2, '0')} <span class="eyebrow-muted">/ ${String(state.run.length).padStart(2, '0')}</span></div><h1>${game.title}<span class="run-title-dot">.</span></h1></div><div class="round-stats"><div><span class="stat-label">YOUR PROGRESS</span><strong>${state.stage}<small> / ${state.run.length}</small></strong></div><div class="stat-divider"></div><div><span class="stat-label">GLOBAL HEARTS</span><strong class="run-hearts">${heartRow(state.lives, state.settings.lives)}</strong></div></div></div>
      <div class="progress-track"><div style="width:${pct}%"></div></div>
      <section class="arcade-layout">
        <div class="arcade-column"><div class="screen-topline"><span><i></i> NOW PLAYING</span><span>${game.console} <b>·</b> ORIGINAL ROM</span></div><div class="screen-frame" style="--game-color:${game.color}"><div class="screen-inner"><div class="emulator" id="emulator"><div class="loading-screen"><span class="loading-spinner"></span><span>LOADING CARTRIDGE…</span></div></div><div class="screen-reflection"></div></div><div class="screen-scanlines"></div><span class="screen-corner corner-tl"></span><span class="screen-corner corner-br"></span></div>
          <div class="console-bar"><span class="console-mark">8BIT<span>™</span></span><span class="console-light"><i></i> POWER</span><span class="console-controls">D-PAD <b>↑ ↓ ← →</b><span class="control-divider"></span> A <b>X</b> B <b>Z</b> START <b>ENTER</b></span><button class="pause-button" data-action="pause">Ⅱ <span>PAUSE</span></button></div>
          <div class="gameplay-note"><span class="note-icon">ⓘ</span><span>Clear one screen in-game, then tap <b>SCREEN CLEAR</b> to spin to the next challenge.</span></div>
        </div>
        <aside class="challenge-column"><div class="challenge-card"><div class="challenge-card-head"><span>THIS ROUND</span><span class="round-chip">${String(state.stage + 1).padStart(2, '0')}</span></div>${icon(game, 'challenge-icon')}<h2>${game.title}</h2><p class="challenge-subtitle">${game.subtitle} <span>·</span> ${game.year}</p><div class="challenge-stars">${stars(game.difficulty)}<span>GAME DIFFICULTY</span></div><div class="challenge-rule"><span class="rule-mark">↗</span><p>${game.description}</p></div><div class="pressure-row"><span>RUN PRESSURE</span><span>${'◆'.repeat(stage.pressure)}<i>${'◇'.repeat(5 - stage.pressure)}</i></span></div></div>
          <div class="heart-card"><div class="heart-card-top"><span>SHARED LIFE POOL</span><span>♥</span></div><div class="large-hearts">${heartRow(state.lives, state.settings.lives)}</div><p>${state.lives} ${state.lives === 1 ? 'heart' : 'hearts'} left for the whole run</p></div>
          <button class="clear-button" data-action="clear"><span class="clear-star">✳</span><span>SCREEN CLEAR</span><span class="button-arrow">↗</span></button><button class="lose-button" data-action="lose">✕ I LOST A HEART</button>
        </aside>
      </section>
      <footer class="run-footer"><span>ROUND ORDER IS SEEDED &amp; REPRODUCIBLE</span><span>GAME ${String(state.stage + 1).padStart(2, '0')} OF ${String(state.run.length).padStart(2, '0')}</span><span>NES ERA · 8-BIT FOREVER</span></footer>
    </main>`;
  app.onclick = runClick;
  loadGame(game);
}

async function loadGame(game) {
  destroyEmulator();
  const loadId = ++state.loadId;
  try {
    const response = await fetch(`/NES_ROMs/${encodeURIComponent(game.rom)}`);
    if (!response.ok) throw new Error(`Cartridge could not be loaded (${response.status}).`);
    const bytes = new Uint8Array(await response.arrayBuffer());
    let romData = '';
    const chunk = 0x8000;
    for (let i = 0; i < bytes.length; i += chunk) romData += String.fromCharCode(...bytes.subarray(i, i + chunk));
    if (loadId !== state.loadId || state.view !== 'run') return;
    const container = document.querySelector('#emulator'); if (!container) return;
    state.browser = new Browser({ container, romData, onError: (error) => console.error('NES emulator:', error) });
    state.browser.fitInParent();
  } catch (error) {
    if (loadId !== state.loadId || state.view !== 'run') return;
    const container = document.querySelector('#emulator');
    if (container) container.innerHTML = `<div class="loading-screen error-screen"><span>CARTRIDGE ERROR</span><small>${error.message}</small></div>`;
  }
}
function destroyEmulator() {
  state.loadId++;
  if (state.browser) { state.browser.destroy(); state.browser = null; }
}
function runClick(event) {
  const button = event.target.closest('button[data-action]'); if (!button) return;
  if (button.dataset.action === 'quit') renderLauncher();
  if (button.dataset.action === 'pause') togglePause(button);
  if (button.dataset.action === 'clear') advance();
  if (button.dataset.action === 'lose') loseHeart();
}
function togglePause(button) {
  state.paused = !state.paused;
  if (state.paused) state.browser?.stop(); else state.browser?.start();
  button.innerHTML = state.paused ? '▶ <span>RESUME</span>' : 'Ⅱ <span>PAUSE</span>';
  const emulator = document.querySelector('#emulator');
  emulator?.classList.toggle('paused', state.paused);
  if (state.paused && emulator && !emulator.querySelector('.pause-overlay')) emulator.insertAdjacentHTML('beforeend', '<div class="pause-overlay">PAUSED <span>PRESS RESUME TO CONTINUE</span></div>');
  else emulator?.querySelector('.pause-overlay')?.remove();
}
function advance() {
  if (state.stage + 1 >= state.run.length) { state.result = 'won'; renderResult(); return; }
  state.stage++; state.paused = false; renderRun();
}
function loseHeart() {
  state.lives = Math.max(0, state.lives - 1);
  if (!state.lives) { state.result = 'lost'; renderResult(); return; }
  // Update the shared life indicators without resetting the cartridge.
  document.querySelectorAll('.run-hearts,.large-hearts').forEach((element) => { element.innerHTML = heartRow(state.lives, state.settings.lives); });
  const card = document.querySelector('.heart-card');
  if (card) { const p = card.querySelector('p'); p.textContent = `${state.lives} ${state.lives === 1 ? 'heart' : 'hearts'} left for the whole run`; card.classList.remove('heart-hit'); void card.offsetWidth; card.classList.add('heart-hit'); }
}
function renderResult() {
  destroyEmulator();
  const won = state.result === 'won';
  app.innerHTML = `<header class="topbar"><a class="wordmark" href="#" data-action="home"><span class="brand-chip">RR</span><span>RETRO<span class="brand-accent">ROULETTE</span></span></a><div class="run-top-center"><span class="live-dot"></span> ${won ? 'RUN COMPLETE' : 'RUN OVER'}</div><span class="version-pill">SEED <span>${state.seed}</span></span></header><main class="result-wrap"><div class="result-symbol ${won ? '' : 'result-loss'}">${won ? '✳' : '♥'}</div><div class="eyebrow"><span class="eyebrow-line"></span>${won ? 'A RUN FOR THE HALL OF FAME' : 'THE ROULETTE SPINS AGAIN'}</div><h1>${won ? 'You cleared<br><span>the gauntlet.</span>' : 'Out of hearts.<br><span>Game over.</span>'}</h1><p>${won ? `Every one of ${state.run.length} screens, cleared. That’s a serious 8-bit streak.` : `You made it to screen ${state.stage + 1} of ${state.run.length}. The next run is yours to conquer.`}</p><div class="result-stats"><div><span>SCREENS CLEARED</span><b>${won ? state.run.length : state.stage}</b></div><div><span>GAMES IN ROTATION</span><b>${new Set(state.run.map((s) => s.gameId)).size}</b></div><div><span>SEED</span><b>${state.seed}</b></div></div><div class="result-actions"><button class="start-button" data-action="again"><span>RUN IT BACK</span><span class="button-arrow">↗</span></button><button class="secondary-button" data-action="home">BACK TO LAUNCHER</button></div></main>`;
  app.onclick = (event) => {
    const action = event.target.closest('[data-action]')?.dataset.action;
    if (action === 'again') startRun();
    if (action === 'home') renderLauncher();
  };
}

renderLauncher();
