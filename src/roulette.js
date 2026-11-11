export const GAMES = [
  {
    id: 'pacman', title: 'Pac-Man', subtitle: 'Maze muncher', console: 'NES', difficulty: 1,
    year: 1988, studio: 'Namco', rom: "Pac-Man (U) (Namco).nes", color: '#ffcf48', icon: '◉',
    description: 'Clear the maze. Keep moving, watch the ghosts, and grab a power pellet when the pressure rises.',
  },
  {
    id: 'warios-woods', title: "Wario’s Woods", subtitle: 'Puzzle scramble', console: 'NES', difficulty: 2,
    year: 1994, studio: 'Nintendo', rom: "Wario's Woods (U).nes", color: '#ff668a', icon: '▦',
    description: 'Sort the stack: line up matching colors and keep the falling blocks from reaching the top.',
  },
  {
    id: 'yoshis-cookie', title: "Yoshi’s Cookie", subtitle: 'Cookie puzzler', console: 'NES', difficulty: 2,
    year: 1993, studio: 'Nintendo', rom: "Yoshi's Cookie (U).nes", color: '#67e5b2', icon: '✿',
    description: 'Slide whole rows and columns to match cookies. Plan a few moves ahead to clear the board.',
  },
];

export const DEFAULT_SETTINGS = { selectedGames: GAMES.map((game) => game.id), goal: 30, lives: 3, console: 'All consoles' };

export function makeRun(gameIds, goal, seed = Date.now()) {
  const pool = GAMES.filter((game) => gameIds.includes(game.id));
  if (!pool.length) throw new Error('Choose at least one game to start a run.');
  let state = hashSeed(seed);
  const random = () => {
    state += 0x6D2B79F5;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
  const maxDifficulty = Math.max(...pool.map((game) => game.difficulty));
  return Array.from({ length: Math.max(1, Math.floor(goal)) }, (_, index) => {
    const progress = goal <= 1 ? 1 : index / (goal - 1);
    const target = 1 + progress * (maxDifficulty - 1);
    const weights = pool.map((game) => Math.exp(-Math.abs(game.difficulty - target) * 1.4));
    const weightTotal = weights.reduce((sum, value) => sum + value, 0);
    let roll = random() * weightTotal;
    let picked = pool[pool.length - 1];
    for (let i = 0; i < pool.length; i++) {
      roll -= weights[i];
      if (roll <= 0) { picked = pool[i]; break; }
    }
    return { gameId: picked.id, number: index + 1, progress, pressure: Math.min(5, Math.max(1, Math.ceil(1 + progress * 4))) };
  });
}

function hashSeed(seed) {
  const text = String(seed);
  let hash = 2166136261;
  for (let i = 0; i < text.length; i++) hash = Math.imul(hash ^ text.charCodeAt(i), 16777619);
  return hash >>> 0;
}
