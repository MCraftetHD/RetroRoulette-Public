import test from 'node:test';
import assert from 'node:assert/strict';
import { DEFAULT_SETTINGS, GAMES, makeRun } from '../src/roulette.js';

test('the initial library is the three bundled NES games and starts with three hearts', () => {
  assert.equal(GAMES.length, 3);
  assert.ok(GAMES.every((game) => game.console === 'NES' && game.difficulty >= 1 && game.difficulty <= 5));
  assert.equal(DEFAULT_SETTINGS.lives, 3);
  assert.equal(DEFAULT_SETTINGS.goal, 30);
});

test('run length matches the requested screen goal and every round maps to a selected game', () => {
  const run = makeRun(['pacman', 'yoshis-cookie'], 30, 'test-seed');
  assert.equal(run.length, 30);
  assert.ok(run.every((stage) => ['pacman', 'yoshis-cookie'].includes(stage.gameId)));
  assert.deepEqual(run.map((stage) => stage.number), Array.from({ length: 30 }, (_, i) => i + 1));
  assert.ok(run.every((stage) => stage.pressure >= 1 && stage.pressure <= 5));
});

test('a seed reproduces the same roulette sequence', () => {
  assert.deepEqual(makeRun(GAMES.map((game) => game.id), 30, 'same seed'), makeRun(GAMES.map((game) => game.id), 30, 'same seed'));
  assert.notDeepEqual(makeRun(GAMES.map((game) => game.id), 30, 'seed A'), makeRun(GAMES.map((game) => game.id), 30, 'seed B'));
});

test('single-game runs work and an empty game list is rejected', () => {
  assert.ok(makeRun(['pacman'], 1, 1).every((stage) => stage.gameId === 'pacman'));
  assert.throws(() => makeRun([], 10, 1), /Choose at least one game/);
});
