'use strict';

const UI_LOCALE = 'en-US';
const ART_CACHE_VERSION = '2';

const $ = (selector, root = document) => root.querySelector(selector);
const $$ = (selector, root = document) => Array.from(root.querySelectorAll(selector));

const state = {
  config: { emulatorjs: false, writes: true, version: '' },
  platforms: [],
  libraries: [],
  games: [],
  total: 0,
  limit: 120,
  filters: { platform: '', q: '', favorite: false, status: '', sort: 'title', library: 0 },
  artStamp: 0,
  selectMode: false,
  selected: new Set(),
  lastSelectedIndex: -1,
  cardFocusId: null,
  bulkBusy: false,
  extensionMap: new Map(),
  page: 'home',
  view: (() => {
    try {
      return localStorage.getItem('crom.view') === 'list' ? 'list' : 'grid';
    } catch (_) {
      return 'grid';
    }
  })(),
};

const STATUS_LABELS = {
  unplayed: 'Not played',
  playing: 'Playing',
  completed: 'Completed',
  on_hold: 'On hold',
  dropped: 'Dropped',
  replay: 'Replay',
};

const URL_PAGES = ['home', 'library', 'platforms', 'collections', 'search'];
const URL_SORTS = ['title', 'added', 'year', 'rating', 'recent', 'size'];

const SHORT_PLATFORM = {
  nes: 'NES', snes: 'SNES', n64: 'N64', gc: 'GC', wii: 'WII', wiiu: 'WIIU',
  switch: 'NSW', gb: 'GB', gbc: 'GBC', gba: 'GBA', nds: 'NDS', n3ds: '3DS',
  vb: 'VB', sms: 'SMS', genesis: 'GEN', gamegear: 'GG', segacd: 'SCD',
  saturn: 'SAT', dreamcast: 'DC', psx: 'PS1', ps2: 'PS2', ps3: 'PS3',
  psp: 'PSP', psvita: 'VITA', xbox: 'XB', xbox360: '360', atari2600: '2600',
  atari5200: '5200', atari7800: '7800', lynx: 'LYNX', jaguar: 'JAG',
  pcengine: 'PCE', pcfx: 'PCFX', neogeo: 'NEO', neogeocd: 'NGCD',
  arcade: 'ARC', c64: 'C64', amiga: 'AMI', atarist: 'ST', dos: 'DOS',
  scummvm: 'SCUMM', wonderswan: 'WS', ngp: 'NGP', coleco: 'CV',
  intellivision: 'INTV', vectrex: 'VEC', '3do': '3DO', amstradcpc: 'CPC',
  zxspectrum: 'ZX', msx: 'MSX', x68000: 'X68K', apple2: 'A2', pico8: 'P8',
  gameandwatch: 'G&W', pokemini: 'PM', supervision: 'SV',
};

/* ---------- tiny helpers ---------- */

function queryString(params) {
  // MHD decodes percent escapes but not '+'; URLSearchParams uses '+' for
  // spaces, so normalise it to %20 before sending.
  return params.toString().replace(/\+/g, '%20');
}

function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined && text !== null) node.textContent = text;
  return node;
}

function btn(className, label, onClick) {
  const node = el('button', className, label);
  node.type = 'button';
  if (onClick) node.addEventListener('click', onClick);
  return node;
}

function fieldRow(label, control, hint) {
  const row = el('div', 'form-row');
  row.append(el('label', '', label), control);
  if (hint) row.append(hint);
  return row;
}

/* Lazy, async-decoded image with an optional fade once it is ready. The fade
   class is only added when asked, so small chrome images stay immediate. */
function loadImage(image, src, options = {}) {
  const { lazy = true, fade = false } = options;
  if (lazy) image.loading = 'lazy';
  image.decoding = 'async';
  if (fade) {
    image.classList.add('media-img');
    image.addEventListener('load',
      () => image.classList.add('is-loaded'), { once: true });
  }
  image.src = src;
  if (fade && image.complete) image.classList.add('is-loaded');
  return image;
}

function shortPlatform(slug) {
  if (!slug) return 'ROM';
  const known = SHORT_PLATFORM[slug];
  if (known) return known;
  return slug.toUpperCase().slice(0, 4);
}

/* Small monochrome system glyphs. The same set covers the navigation
   shortcuts and the platform families. */
const SYSTEM_ICONS = {
  home: '<path d="m3.5 10.5 8.5-7 8.5 7"/><path d="M5.5 9.5V20h13V9.5"/><path d="M10 20v-5h4v5"/>',
  search: '<circle cx="11" cy="11" r="6.5"/><path d="m20 20-4.2-4.2"/>',
  platforms: '<rect x="3.5" y="4" width="17" height="6" rx="1"/><rect x="3.5" y="14" width="17" height="6" rx="1"/>',
  collections: '<path d="M6.5 3.5h11v17l-5.5-3.8-5.5 3.8Z"/>',
  completed: '<circle cx="12" cy="12" r="8"/><path d="m8.5 12 2.4 2.4 4.6-4.8"/>',
  unplayed: '<circle cx="12" cy="12" r="8"/>',
  all: '<rect x="4" y="4" width="6" height="6" rx="1"/><rect x="14" y="4" width="6" height="6" rx="1"/><rect x="4" y="14" width="6" height="6" rx="1"/><rect x="14" y="14" width="6" height="6" rx="1"/>',
  favorites: '<path d="m12 3 2.7 5.5 6.1.9-4.4 4.3 1 6.1L12 16.9 6.6 19.8l1-6.1L3.2 9.4l6.1-.9Z"/>',
  playing: '<path d="M9 5.5v13l9-6.5Z"/>',
  recent: '<path d="M3.5 12a8.5 8.5 0 1 0 2.5-6M3.5 4.5v4h4"/><path d="M12 8v4.5l3 1.8"/>',
  handheld: '<rect x="7" y="3" width="10" height="18" rx="1.6"/><rect x="9.5" y="6" width="5" height="4.5" rx=".5"/><path d="M11 14.5v3M9.5 16h3"/><circle cx="15.3" cy="14.7" r=".7"/><circle cx="15.3" cy="17.3" r=".7"/>',
  wide: '<rect x="2.5" y="7" width="19" height="10" rx="2"/><rect x="7" y="9" width="10" height="6" rx=".5"/><path d="M4.7 12h1.6M5.5 11.2v1.6"/><circle cx="18.6" cy="11.5" r=".6"/><circle cx="18.6" cy="13.5" r=".6"/>',
  psp: '<rect x="2" y="7" width="20" height="10" rx="2"/><rect x="8" y="9" width="8" height="6" rx=".5"/><circle cx="5.2" cy="12" r="1"/><circle cx="18.8" cy="11.5" r=".6"/><circle cx="18.8" cy="13.5" r=".6"/>',
  clamshell: '<rect x="4" y="3" width="16" height="8" rx="1.2"/><rect x="4" y="13" width="16" height="8" rx="1.2"/><path d="M9 11h6"/>',
  cartridge: '<path d="M7 3h10v4l-2 2v12H9V9L7 7Z"/><path d="M10 13h4M10 16h4"/>',
  disc: '<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="1.6"/><path d="M6.3 8.3A8 8 0 0 1 10 5.8"/>',
  arcade: '<circle cx="12" cy="6.5" r="2.4"/><path d="M12 8.9v5.6M9 20h6M10 14.5h4"/>',
  console: '<rect x="3" y="6" width="18" height="12" rx="2"/><path d="M7 15h8"/><circle cx="17.5" cy="9.5" r=".7"/>',
  computer: '<rect x="3" y="4" width="18" height="12" rx="1.5"/><path d="M9 20h6M12 16v4"/>',
  hybrid: '<rect x="7.5" y="3" width="9" height="18" rx="1.4"/><rect x="2.5" y="6" width="3" height="12" rx="1"/><rect x="18.5" y="6" width="3" height="12" rx="1"/><path d="M10.5 6.5h3"/>',
  goggles: '<path d="M4 8h16v8H4z"/><circle cx="9" cy="12" r="2"/><circle cx="15" cy="12" r="2"/>',
  generic: '<path d="M7 3h10v4l-2 2v12H9V9L7 7Z"/><path d="M10 13h4M10 16h4"/>',
};

const PLATFORM_ICONS = {
  nes: 'cartridge', snes: 'cartridge', n64: 'cartridge', gc: 'disc',
  wii: 'disc', wiiu: 'disc', switch: 'hybrid',
  gb: 'handheld', gbc: 'handheld', gba: 'wide', nds: 'clamshell',
  n3ds: 'clamshell', vb: 'goggles',
  sms: 'cartridge', genesis: 'cartridge', gamegear: 'wide', segacd: 'disc',
  saturn: 'disc', dreamcast: 'disc',
  psx: 'disc', ps2: 'disc', ps3: 'disc', psp: 'psp', psvita: 'psp',
  xbox: 'console', xbox360: 'console',
  atari2600: 'cartridge', atari5200: 'cartridge', atari7800: 'cartridge',
  lynx: 'wide', jaguar: 'cartridge',
  pcengine: 'cartridge', pcfx: 'disc', neogeo: 'arcade',
  neogeocd: 'disc', arcade: 'arcade',
  c64: 'computer', amiga: 'computer', atarist: 'computer', dos: 'computer',
  scummvm: 'computer',
  wonderswan: 'wide', ngp: 'wide', coleco: 'cartridge',
  intellivision: 'cartridge', vectrex: 'console', '3do': 'disc',
  amstradcpc: 'computer', zxspectrum: 'computer', msx: 'computer',
  x68000: 'computer', apple2: 'computer', pico8: 'cartridge',
  gameandwatch: 'handheld', pokemini: 'handheld', supervision: 'handheld',
};

function indexPlatformExtensions() {
  const map = new Map();
  for (const platform of state.platforms) {
    for (const extension of platform.extensions || []) {
      const key = String(extension).toLowerCase();
      if (!map.has(key))
        map.set(key, []);
      map.get(key).push(platform);
    }
  }
  state.extensionMap = map;
}

const PLATFORM_ICON_FILES = {
  '3do': '3do.svg', amiga: 'amiga.svg', amstradcpc: 'amstradcpc.svg',
  apple2: 'apple2.svg', arcade: 'arcade.svg', atari2600: 'atari2600.svg',
  atari5200: 'atari5200.ico', atari7800: 'atari7800.svg',
  atarist: 'atarist.svg', c64: 'c64.ico', coleco: 'coleco.ico',
  dos: 'dos.ico', dreamcast: 'dreamcast.svg', gameandwatch: 'gameandwatch.ico',
  gamegear: 'gamegear.svg', gb: 'gb.svg', gba: 'gba.svg', gbc: 'gbc.svg',
  gc: 'gc.svg', genesis: 'genesis.svg', intellivision: 'intellivision.svg',
  jaguar: 'jaguar.svg', lynx: 'lynx.svg', msx: 'msx.ico', n3ds: 'n3ds.svg',
  n64: 'n64.svg', nds: 'nds.svg', neogeo: 'neogeo.svg',
  neogeocd: 'neogeocd.ico', nes: 'nes.svg', ngp: 'ngp.ico',
  pcengine: 'pcengine.ico', pcfx: 'pcfx.ico', pico8: 'pico8.ico',
  pokemini: 'pokemini.ico', ps2: 'ps2.svg', ps3: 'ps3.svg',
  psp: 'psp.svg', psvita: 'psvita.ico', psx: 'psx.svg',
  saturn: 'saturn.ico', scummvm: 'scummvm.ico', segacd: 'segacd.ico',
  sms: 'sms.ico', snes: 'snes.svg', supervision: 'supervision.ico',
  switch: 'switch.svg', vb: 'vb.ico', vectrex: 'vectrex.ico', wii: 'wii.svg',
  wiiu: 'wiiu.svg', wonderswan: 'wonderswan.svg', x68000: 'x68000.ico',
  xbox: 'xbox.svg', xbox360: 'xbox360.svg', zxspectrum: 'zxspectrum.ico',
};

function svgSystemIcon(key) {
  const kind = SYSTEM_ICONS[key]
    ? key
    : (PLATFORM_ICONS[key] || 'generic');
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('aria-hidden', 'true');
  svg.innerHTML = SYSTEM_ICONS[kind];
  return svg;
}

function systemIcon(key) {
  const file = PLATFORM_ICON_FILES[key];
  if (!file) return svgSystemIcon(key);
  const image = el('img', 'platform-art');
  image.alt = '';
  loadImage(image, `/icons/platforms/${file}`);
  image.addEventListener('error', () => {
    image.replaceWith(svgSystemIcon(key));
  }, { once: true });
  return image;
}

function gradientIndex(slug) {
  let hash = 0;
  for (const ch of slug || 'rom') hash = (hash * 31 + ch.charCodeAt(0)) >>> 0;
  return hash % 8;
}

function gradientClass(slug) {
  return `grad-${gradientIndex(slug)}`;
}

function platformName(slug) {
  const found = state.platforms.find((p) => p.slug === slug);
  return found ? found.name : (slug || 'Unknown');
}

function artUrl(game, kind = 'box') {
  const version = state.artStamp
    ? `${ART_CACHE_VERSION}-${state.artStamp}`
    : ART_CACHE_VERSION;
  return `/api/games/${game.id}/art?kind=${kind}&v=${version}`;
}

/* Cover art without an API key: the libretro-thumbnails project keeps one
   repository per console with No-Intro named box art. GitHub serves both its
   tree API and raw files with CORS enabled, so the browser can do the lookup
   and upload the chosen image back to crom. */
const LIBRETRO_REPOS = {
  nes: 'Nintendo_-_Nintendo_Entertainment_System',
  snes: 'Nintendo_-_Super_Nintendo_Entertainment_System',
  n64: 'Nintendo_-_Nintendo_64',
  gb: 'Nintendo_-_Game_Boy',
  gbc: 'Nintendo_-_Game_Boy_Color',
  gba: 'Nintendo_-_Game_Boy_Advance',
  nds: 'Nintendo_-_Nintendo_DS',
  n3ds: 'Nintendo_-_Nintendo_3DS',
  vb: 'Nintendo_-_Virtual_Boy',
  sms: 'Sega_-_Master_System_-_Mark_III',
  genesis: 'Sega_-_Mega_Drive_-_Genesis',
  gamegear: 'Sega_-_Game_Gear',
  segacd: 'Sega_-_Mega-CD_-_Sega_CD',
  saturn: 'Sega_-_Saturn',
  dreamcast: 'Sega_-_Dreamcast',
  psx: 'Sony_-_PlayStation',
  ps2: 'Sony_-_PlayStation_2',
  ps3: 'Sony_-_PlayStation_3',
  psp: 'Sony_-_PlayStation_Portable',
  psvita: 'Sony_-_PlayStation_Vita',
  atari2600: 'Atari_-_2600',
  atari5200: 'Atari_-_5200',
  atari7800: 'Atari_-_7800',
  lynx: 'Atari_-_Lynx',
  jaguar: 'Atari_-_Jaguar',
  atarist: 'Atari_-_ST',
  pcengine: 'NEC_-_PC_Engine_-_TurboGrafx_16',
  pcfx: 'NEC_-_PC-FX',
  neogeo: 'SNK_-_Neo_Geo',
  neogeocd: 'SNK_-_Neo_Geo_CD',
  arcade: 'FBNeo_-_Arcade_Games',
  c64: 'Commodore_-_64',
  amiga: 'Commodore_-_Amiga',
  dos: 'DOS',
  wonderswan: 'Bandai_-_WonderSwan',
  ngp: 'SNK_-_Neo_Geo_Pocket',
  coleco: 'Coleco_-_ColecoVision',
  intellivision: 'Mattel_-_Intellivision',
  vectrex: 'GCE_-_Vectrex',
  '3do': 'The_3DO_Company_-_3DO',
  amstradcpc: 'Amstrad_-_CPC',
  zxspectrum: 'Sinclair_-_ZX_Spectrum',
  msx: 'Microsoft_-_MSX',
  x68000: 'Sharp_-_X68000',
  pokemini: 'Nintendo_-_Pokemon_Mini',
};

const LIBRETRO_ART_FOLDERS = {
  box: 'Named_Boxarts',
  screenshot: 'Named_Snaps',
  title: 'Named_Titles',
};

const libretroTreeCache = new Map();

function normalizedTitle(value) {
  return String(value || '')
    .toLowerCase()
    .replace(/&/g, ' and ')
    .replace(/\bvs\b\.?/g, ' versus ')
    .replace(/\[[^\]]*\]/g, ' ')
    .replace(/\([^)]*\)/g, ' ')
    .replace(/[^a-z0-9]+/g, ' ')
    .trim();
}

function titleTokens(value) {
  return new Set(normalizedTitle(value).split(' ').filter(Boolean));
}

function titleRegions(value) {
  const known = new Set([
    'usa', 'europe', 'japan', 'world', 'korea', 'china', 'brazil', 'australia',
    'canada', 'france', 'germany', 'spain', 'italy', 'netherlands', 'sweden',
    'russia', 'asia',
  ]);
  const regions = new Set();
  const pattern = /\(([^)]*)\)/g;
  let match;
  while ((match = pattern.exec(String(value || '')))) {
    for (let part of match[1].toLowerCase().split(/[,/]/)) {
      part = part.trim();
      if (known.has(part)) regions.add(part);
    }
  }
  return regions;
}

function titleRevision(value) {
  const match = String(value || '').match(/\((rev(?:ision)?[^)]*)\)/i);
  return match ? match[1].toLowerCase().replace(/\s+/g, ' ') : '';
}

const BAD_QUALIFIERS = new Set([
  'demo', 'kiosk', 'beta', 'proto', 'prototype', 'sample', 'preview', 'test',
  'debug', 'review', 'press', 'promo', 'e3', 'taikenban', 'trial',
]);

function titleParentheticals(value) {
  const groups = [];
  const pattern = /\(([^)]*)\)/g;
  let match;
  while ((match = pattern.exec(String(value || '')))) {
    const text = match[1].trim().toLowerCase().replace(/\s+/g, ' ');
    if (text) groups.push(text);
  }
  return groups;
}

function qualifierPenalty(query, candidate) {
  const known = new Set(titleParentheticals(query));
  let penalty = 0;
  for (const group of titleParentheticals(candidate)) {
    if (known.has(group)) continue;
    const parts = group.split(/[,/]/).map((part) => part.trim());
    const bad = parts.some((part) => BAD_QUALIFIERS.has(part));
    penalty += bad ? 350 : 15;
  }
  return penalty;
}

function artScore(query, candidate) {
  const left = normalizedTitle(query);
  const right = normalizedTitle(candidate);
  if (!left || !right) return -1;
  const leftTokens = titleTokens(query);
  const rightTokens = titleTokens(candidate);
  let overlap = 0;
  for (const token of leftTokens) if (rightTokens.has(token)) overlap++;
  const union = leftTokens.size + rightTokens.size - overlap;
  const similarity = union ? overlap / union : 0;
  let score = 0;
  if (left === right) {
    score += 1000;
  } else {
    if (similarity < 0.8) return -1;
    score += 600 * similarity;
  }
  const leftRegions = titleRegions(query);
  const rightRegions = titleRegions(candidate);
  if (leftRegions.size && rightRegions.size) {
    let shared = 0;
    for (const region of leftRegions) if (rightRegions.has(region)) shared++;
    score += 60 * shared;
    if (!shared) score -= 150;
  }
  const revision = titleRevision(query);
  if (revision) {
    if (revision === titleRevision(candidate)) score += 25;
  } else if (!titleRevision(candidate)) {
    score += 15;
  }
  score -= qualifierPenalty(query, candidate);
  return score;
}

function bestArtName(game, names) {
  const query = (game.filename || '').replace(/\.[^.]+$/, '') || game.title || '';
  let best = null;
  let bestScore = 500;
  for (const name of names) {
    const candidate = name.replace(/\.[^.]+$/, '');
    const score = artScore(query, candidate);
    if (score > bestScore) {
      bestScore = score;
      best = name;
    }
  }
  return best;
}

const REGION_PLACES = {
  usa: ['united states', 'united states of america', 'north america'],
  canada: ['canada'],
  europe: ['europe', 'european union', 'united kingdom', 'germany', 'france',
    'spain', 'italy', 'netherlands', 'sweden'],
  japan: ['japan'],
  world: [],
  australia: ['australia'],
  korea: ['south korea', 'korea'],
  china: ['china'],
  brazil: ['brazil'],
};

/* The Wikidata label service falls back to the raw entity id when an item has
   no English label. Never show or save "Q12345" as a name. */
function wikidataName(value) {
  if (!value) return '';
  return /^Q\d+$/.test(value) ? '' : value;
}

function sparqlLiteral(value) {
  return String(value || '')
    .replace(/\\/g, '\\\\')
    .replace(/"/g, '\\"')
    .replace(/[\u0000-\u001f\u007f]/g, ' ')
    .trim();
}

function wikiSlug(title) {
  return String(title || '').trim().replace(/\s+/g, '_');
}

function cleanLookupTitle(title) {
  let value = String(title || '').trim();
  /* Drop No-Intro parentheticals like (USA) (Rev 1) (SGB Enhanced). */
  value = value.replace(/(\s*\([^)]*\))+\s*$/, '');
  return value.trim();
}

/* No-Intro names reorder articles and use dashes, for example
   "Legend of Zelda, The - The Minish Cap". Wikipedia and Wikidata use
   "The Legend of Zelda: The Minish Cap", so try a few spellings. */
function lookupTitleCandidates(title) {
  const base = cleanLookupTitle(title);
  const candidates = [];
  const add = (value) => {
    const trimmed = String(value || '').trim();
    if (trimmed && !candidates.includes(trimmed)) candidates.push(trimmed);
  };
  add(base);
  const moved = base.match(/^(.+?),\s*(The|A|An)\s*(?:-\s*(.+))?$/i);
  if (moved) {
    const article = moved[2];
    const head = moved[1];
    const tail = moved[3];
    add(`${article} ${head}${tail ? `: ${tail}` : ''}`);
  }
  if (base.includes(' - ')) add(base.replace(/\s+-\s+/g, ': '));
  return candidates;
}

/* Keep auto-filled prose short enough to travel in a query string and to
   read well in the overview. Cut at a sentence boundary when possible. */
function trimExtract(text, limit = 1500) {
  if (!text || text.length <= limit) return text || '';
  const cut = text.slice(0, limit);
  const end = Math.max(cut.lastIndexOf('. '), cut.lastIndexOf('! '),
    cut.lastIndexOf('? '));
  if (end > limit * 0.6) return cut.slice(0, end + 1);
  return `${cut.trimEnd()}…`;
}

async function fetchWikipediaSummary(title, signal) {
  if (!title) return null;
  try {
    const response = await fetch(
      `https://en.wikipedia.org/api/rest_v1/page/summary/${encodeURIComponent(wikiSlug(title))}`,
      { headers: { Accept: 'application/json' }, signal },
    );
    if (!response.ok) return null;
    const data = await response.json();
    if (!data || data.type === 'disambiguation') return null;
    const extract = typeof data.extract === 'string' ? data.extract.trim() : '';
    if (!extract) return null;
    /* A title like "RoboCop" also names the film. Wikipedia's short
       description tells us whether we landed on a game article. */
    const description = typeof data.description === 'string' ? data.description : '';
    if (description && !/game/i.test(description)) return null;
    return {
      extract: trimExtract(extract),
      title: data.title || title,
      description,
    };
  } catch (_) {
    return null;
  }
}

function regionAliases(region) {
  const key = String(region || '').trim().toLowerCase();
  if (!key) return [];
  for (const [name, aliases] of Object.entries(REGION_PLACES)) {
    if (name === key || aliases.some((alias) => alias === key)) return aliases;
  }
  return [key];
}

function wikidataQuery(title) {
  return `SELECT ?game ?gameLabel ?date ?precision ?placeLabel ?developerLabel ?publisherLabel ?genreLabel ?platformLabel ?article WHERE {
  SERVICE wikibase:mwapi {
    bd:serviceParam wikibase:api "EntitySearch" .
    bd:serviceParam wikibase:endpoint "www.wikidata.org" .
    bd:serviceParam mwapi:search "${sparqlLiteral(title)}" .
    bd:serviceParam mwapi:language "en" .
    ?game wikibase:apiOutputItem mwapi:item .
  }
  ?game wdt:P31/wdt:P279* wd:Q7889 .
  OPTIONAL {
    ?game p:P577 ?statement .
    ?statement psv:P577 ?dateValue .
    ?dateValue wikibase:timeValue ?date .
    ?dateValue wikibase:timePrecision ?precision .
    OPTIONAL { ?statement pq:P291 ?place . }
  }
  OPTIONAL { ?game wdt:P178 ?developer . }
  OPTIONAL { ?game wdt:P123 ?publisher . }
  OPTIONAL { ?game wdt:P136 ?genre . }
  OPTIONAL { ?game wdt:P400 ?platform . }
  OPTIONAL {
    ?article schema:about ?game .
    ?article schema:isPartOf <https://en.wikipedia.org/> .
  }
  SERVICE wikibase:label { bd:serviceParam wikibase:language "en". }
} LIMIT 400`;
}

function dateRegionScore(places, region) {
  if (!places.length) return 0;
  const aliases = regionAliases(region);
  let score = 0;
  for (const place of places) {
    const normalized = normalizedTitle(place);
    for (const alias of aliases)
      if (normalized === alias || normalized.includes(alias)) score += 2;
  }
  return score;
}

/* Wikidata often knows only a year or month. Do not invent January 1st. */
function formatWikidataDate(value, precision) {
  const match = String(value || '').match(/^(-?\d{4,})-(\d{2})-(\d{2})/);
  if (!match) return '';
  const level = Number(precision) || 11;
  if (level >= 11) return `${match[1]}-${match[2]}-${match[3]}`;
  if (level === 10) return `${match[1]}-${match[2]}`;
  return match[1];
}

function chooseReleaseDate(dates, region) {
  if (!dates.length) return '';
  let best = null;
  let bestScore = -Infinity;
  let bestTime = Infinity;
  for (const entry of dates) {
    const score = dateRegionScore(entry.places, region);
    const time = Date.parse(entry.date) || Infinity;
    if (score > bestScore || (score === bestScore && time < bestTime)) {
      best = entry;
      bestScore = score;
      bestTime = time;
    }
  }
  return best ? formatWikidataDate(best.date, best.precision) : '';
}

async function fetchWikidataDetails(game, signal, titleOverride) {
  const title = cleanLookupTitle(titleOverride || game.title);
  if (!title) return null;
  const url = `https://query.wikidata.org/sparql?format=json&query=${encodeURIComponent(wikidataQuery(title))}`;
  const response = await fetch(url, {
    headers: { Accept: 'application/sparql-results+json' },
    signal,
  });
  if (response.status === 429) {
    throw new Error('Wikidata is rate-limiting lookups right now. Try again in a minute.');
  }
  if (!response.ok) throw new Error(`Wikidata lookup failed (${response.status})`);
  const data = await response.json();
  const rows = (data && data.results && data.results.bindings) || [];
  if (!rows.length) return null;

  const games = new Map();
  for (const row of rows) {
    const id = row.game && row.game.value;
    if (!id) continue;
    let entry = games.get(id);
    if (!entry) {
      entry = {
        id,
        label: '',
        article: '',
        dates: new Map(),
        developers: new Set(),
        publishers: new Set(),
        genres: new Set(),
        platforms: new Set(),
      };
      games.set(id, entry);
    }
    const gameLabel = wikidataName(row.gameLabel && row.gameLabel.value);
    if (!entry.label && gameLabel) entry.label = gameLabel;
    if (!entry.article && row.article) entry.article = row.article.value;
    if (row.date) {
      let date = entry.dates.get(row.date.value);
      if (!date) {
        date = { date: row.date.value, precision: 0, places: [] };
        entry.dates.set(row.date.value, date);
      }
      const precision = Number(row.precision && row.precision.value) || 0;
      if (precision > date.precision) date.precision = precision;
      const place = wikidataName(row.placeLabel && row.placeLabel.value);
      if (place && !date.places.includes(place)) date.places.push(place);
    }
    const developer = wikidataName(row.developerLabel && row.developerLabel.value);
    if (developer) entry.developers.add(developer);
    const publisher = wikidataName(row.publisherLabel && row.publisherLabel.value);
    if (publisher) entry.publishers.add(publisher);
    const genre = wikidataName(row.genreLabel && row.genreLabel.value);
    if (genre) entry.genres.add(genre);
    const platform = wikidataName(row.platformLabel && row.platformLabel.value);
    if (platform) entry.platforms.add(platform);
  }

  const wanted = normalizedTitle(title);
  const platformWanted = normalizedTitle(platformName(game.platform));
  let best = null;
  let bestScore = 0;
  let bestExact = false;
  let bestPlatform = false;
  for (const entry of games.values()) {
    const label = normalizedTitle(entry.label);
    if (!label) continue;
    let score = 0;
    const exact = label === wanted;
    if (exact) {
      score += 400;
    } else {
      const left = titleTokens(title);
      const right = titleTokens(entry.label);
      let overlap = 0;
      for (const token of left) if (right.has(token)) overlap++;
      const union = left.size + right.size - overlap;
      const similarity = union ? overlap / union : 0;
      if (similarity < 0.7) continue;
      score += 260 * similarity;
    }
    let platformMatch = false;
    if (platformWanted) {
      for (const platform of entry.platforms) {
        const candidate = normalizedTitle(platform);
        if (candidate === platformWanted) {
          score += 120;
          platformMatch = true;
        } else if (candidate.includes(platformWanted) ||
                   platformWanted.includes(candidate)) {
          score += 80;
          platformMatch = true;
        }
      }
    }
    if (entry.dates.size) score += 25;
    if (entry.developers.size) score += 10;
    if (score > bestScore) {
      bestScore = score;
      best = entry;
      bestExact = exact;
      bestPlatform = platformMatch;
    }
  }
  if (!best) return null;

  const cleanGenre = Array.from(best.genres)
    .map((genre) => genre.replace(/\s+video games?$/i, '').replace(/\s+games?$/i, ''))
    .filter(Boolean)
    .map((genre) => genre.charAt(0).toUpperCase() + genre.slice(1))
    .join(', ');
  let articleTitle = '';
  if (best.article) {
    const slug = best.article.split('/').pop() || '';
    try {
      articleTitle = decodeURIComponent(slug).replace(/_/g, ' ');
    } catch (_) {
      articleTitle = slug.replace(/_/g, ' ');
    }
  }
  const dates = Array.from(best.dates.values());
  return {
    title: best.label || '',
    articleTitle,
    releaseDate: chooseReleaseDate(dates, game.region),
    developer: Array.from(best.developers).join(', '),
    publisher: Array.from(best.publishers).join(', '),
    genre: cleanGenre,
    platforms: Array.from(best.platforms),
    exact: bestExact,
    platformMatched: bestPlatform,
  };
}

/* The recursive tree call can fail or truncate for large systems (PlayStation,
   DS). Fall back to walking the requested art folder in two small requests. */
async function libretroArtNames(repo, kind) {
  const folderName = LIBRETRO_ART_FOLDERS[kind];
  if (!folderName) return [];
  const cacheKey = `${repo}/${folderName}`;
  const cached = libretroTreeCache.get(cacheKey);
  if (cached) return cached;
  const base = `https://api.github.com/repos/libretro-thumbnails/${repo}/git/trees`;
  const options = { headers: { Accept: 'application/vnd.github+json' } };
  const prefix = `${folderName}/`;
  const collect = (tree) => (tree || [])
    .filter((entry) => entry.type === 'blob' &&
      entry.path.startsWith(prefix))
    .map((entry) => entry.path.slice(prefix.length));

  let names = [];
  const response = await fetch(`${base}/master?recursive=1`, options);
  if (response.status === 403)
    throw new Error('GitHub rate limit reached. Try again later.');
  if (response.ok) {
    const data = await response.json();
    if (!data.truncated) names = collect(data.tree);
  }
  if (!names.length) {
    const rootResponse = await fetch(`${base}/master`, options);
    if (!rootResponse.ok) {
      throw new Error(rootResponse.status === 403
        ? 'GitHub rate limit reached. Try again later.'
        : `Artwork source failed (${rootResponse.status})`);
    }
    const root = await rootResponse.json();
    const folder = (root.tree || []).find((entry) =>
      entry.type === 'tree' && entry.path === folderName);
    if (!folder) {
      libretroTreeCache.set(cacheKey, []);
      return [];
    }
    const subResponse = await fetch(`${base}/${folder.sha}`, options);
    if (!subResponse.ok) {
      throw new Error(subResponse.status === 403
        ? 'GitHub rate limit reached. Try again later.'
        : `Artwork source failed (${subResponse.status})`);
    }
    const sub = await subResponse.json();
    names = (sub.tree || [])
      .filter((entry) => entry.type === 'blob')
      .map((entry) => entry.path);
  }
  libretroTreeCache.set(cacheKey, names);
  return names;
}

function encodeCoverPath(path) {
  return String(path).split('/').map(encodeURIComponent).join('/');
}

async function fetchLibretroArt(game, kind = 'box') {
  const repo = LIBRETRO_REPOS[game.platform];
  if (!repo) throw new Error('No artwork source for this console yet');
  let sourceKind = kind;
  let names = await libretroArtNames(repo, kind);
  let match = bestArtName(game, names);
  if (!match && kind === 'screenshot') {
    /* Some systems have no in-game snaps. A title screen is a useful fallback
       and is stored in the same screenshot slot. */
    names = await libretroArtNames(repo, 'title');
    match = bestArtName(game, names);
    sourceKind = 'title';
  }
  if (!match)
    throw new Error(kind === 'screenshot'
      ? 'No matching screenshot found'
      : 'No matching cover art found');
  const folder = LIBRETRO_ART_FOLDERS[sourceKind];

  /* libretro-thumbnails stores many disc variants as symlinks. GitHub's raw
     endpoint returns the link target as text; follow it a few times. */
  let name = match;
  for (let hop = 0; hop < 3; hop++) {
    const url = `https://raw.githubusercontent.com/libretro-thumbnails/${repo}/master/${folder}/${encodeCoverPath(name)}`;
    const response = await fetch(url);
    if (!response.ok)
      throw new Error(`Artwork download failed (${response.status})`);
    const type = response.headers.get('content-type') || '';
    if (type.startsWith('image/')) {
      const blob = await response.blob();
      if (!blob.size) throw new Error('Artwork file is empty');
      const extension = (name.split('.').pop() || 'png').toLowerCase();
      return {
        blob,
        name,
        extension: extension === 'jpeg' ? 'jpg' : extension,
        sourceKind,
      };
    }
    const target = (await response.text()).trim();
    if (!target || target.length > 512)
      throw new Error('Artwork link is invalid');
    const segments = name.split('/');
    segments.pop();
    for (const part of target.split('/')) {
      if (part === '..') segments.pop();
      else if (part && part !== '.') segments.push(part);
    }
    name = segments.join('/');
    if (!name || name.startsWith('..'))
      throw new Error('Artwork link escapes the artwork folder');
  }
  throw new Error('Could not resolve artwork link');
}

function fetchCoverArt(game) {
  return fetchLibretroArt(game, 'box');
}

function monogram(game) {
  return shortPlatform(game.platform);
}

function formatSize(bytes) {
  if (!bytes && bytes !== 0) return '';
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let value = bytes;
  let unit = 0;
  while (value >= 1024 && unit < units.length - 1) { value /= 1024; unit++; }
  const digits = value >= 100 || unit === 0 ? 0 : value >= 10 ? 1 : 2;
  return `${value.toFixed(digits)} ${units[unit]}`;
}

function formatDate(seconds) {
  if (!seconds) return '';
  return new Date(seconds * 1000).toLocaleDateString(UI_LOCALE, {
    year: 'numeric', month: 'short', day: 'numeric',
  });
}

function toast(message, type = '', options = {}) {
  const node = el('div', `toast ${type}`.trim());
  node.setAttribute('role', type === 'error' ? 'alert' : 'status');
  const text = el('span', 'toast-text', message);
  const close = btn('toast-close', '×');
  close.setAttribute('aria-label', 'Dismiss notification');
  node.append(text, close);

  const duration = options.duration ?? (type === 'error' ? 7000 : 4000);
  let timer = 0;
  let leaving = false;
  const remove = () => {
    if (leaving) return;
    leaving = true;
    clearTimeout(timer);
    node.classList.add('leaving');
    setTimeout(() => node.remove(), 260);
  };
  const start = () => {
    if (!duration) return;
    clearTimeout(timer);
    timer = setTimeout(remove, duration);
  };
  close.addEventListener('click', remove);
  /* Reading a long error should not race a timer. */
  node.addEventListener('pointerenter', () => clearTimeout(timer));
  node.addEventListener('pointerleave', start);
  node.addEventListener('focusin', () => clearTimeout(timer));
  node.addEventListener('focusout', (event) => {
    if (!node.contains(event.relatedTarget)) start();
  });
  $('#toasts').append(node);
  start();
  return { dismiss: remove, node };
}

async function api(path, options = {}) {
  const response = await fetch(path, { credentials: 'same-origin', ...options });
  const type = response.headers.get('content-type') || '';
  let data = null;
  if (type.includes('json')) {
    try { data = await response.json(); } catch (_) { data = null; }
  }
  if (!response.ok) {
    const error = new Error(
      (data && data.error) || `Request failed (${response.status})`,
    );
    error.status = response.status;
    throw error;
  }
  return data;
}

/* Fetch every game in pages for the bulk tools; the list endpoint caps one
   response at 10,000 rows. */
async function fetchAllGames() {
  const games = [];
  const limit = 1000;
  for (;;) {
    const page = await api(`/api/games?limit=${limit}&offset=${games.length}`);
    const batch = Array.isArray(page.games) ? page.games : [];
    games.push(...batch);
    if (!batch.length || games.length >= page.total || games.length > 1000000)
      break;
  }
  return games;
}

/* ---------- data loading ---------- */

async function loadAll() {
  readUrl();
  try {
    const [config, platforms, libraries] = await Promise.all([
      api('/api/config'),
      api('/api/platforms'),
      api('/api/libraries'),
    ]);
    state.config = config;
    state.platforms = platforms.platforms || [];
    state.platformsTotal = platforms.total || 0;
    state.favorites = platforms.favorites || 0;
    state.playing = platforms.playing || 0;
    state.libraries = libraries || [];
    validateFilters();
    syncUrl('replace');
    indexPlatformExtensions();
    $('#version').textContent = config.version || '';
    $('#footer-status').textContent = config.emulatorjs
      ? 'EmulatorJS ready for in-browser play'
      : 'EmulatorJS not installed — downloads and saves still work';
    const returning = restoreLibrary();
    renderNav();
    renderStats();
    renderLibraryFilter();
    syncFilterControls();
    if (state.page === 'home') {
      await renderHome();
    } else if (state.page === 'platforms') {
      renderPlatformsPage();
      animateView($('#platforms-page'));
    } else if (state.page === 'collections') {
      await renderCollectionsPage();
      animateView($('#collections-page'));
    } else if (state.page === 'search') {
      /* Search is collection-wide; ignore filters carried by an old link. */
      state.filters.platform = '';
      state.filters.status = '';
      state.filters.favorite = false;
      state.filters.sort = 'title';
      state.filters.library = 0;
      renderLibraryFilter();
      const input = $('#search-input');
      if (input) input.value = state.filters.q || '';
      syncSearchClear();
      showSearchChrome();
      renderNav();
      if (state.filters.q) {
        await loadGames(true);
      } else {
        state.games = [];
        state.total = 0;
        showSearchChrome();
        renderHead();
      }
    } else {
      await loadGames(true);
    }
    if (returning && returning.scroll)
      requestAnimationFrame(() => window.scrollTo(0, returning.scroll));
    if (returning) {
      syncPageHead();
      focusPage();
    }
  } catch (error) {
    toast(error.message, 'error');
    $('#view-sub').textContent = 'Could not connect to the crom server.';
    $('#page-head').classList.remove('hidden');
  }
  await openEditorFromUrl();
}

/* The game page's Edit action links back here with ?edit=<id>. Reuse the
   library's metadata editor instead of loading a second copy on the play
   page. The query is dropped once the editor opens so a reload is a normal
   visit. */
async function openEditorFromUrl() {
  const params = new URLSearchParams(window.location.search);
  if (!params.has('edit')) return;
  const id = Number(params.get('edit'));
  params.delete('edit');
  const rest = params.toString();
  try {
    history.replaceState(null, '',
      `${window.location.pathname}${rest ? `?${rest}` : ''}${window.location.hash}`);
  } catch (_) { /* history can be unavailable in some embeds */ }
  if (!Number.isSafeInteger(id) || id <= 0) return;
  try {
    const game = await api(`/api/games/${id}`);
    openMetadataEditor(game);
  } catch (error) {
    toast(error.message, 'error');
  }
}

async function refreshCounts() {
  try {
    const [platforms, libraries] = await Promise.all([
      api('/api/platforms'), api('/api/libraries'),
    ]);
    state.platforms = platforms.platforms || [];
    state.platformsTotal = platforms.total || 0;
    state.favorites = platforms.favorites || 0;
    state.playing = platforms.playing || 0;
    state.libraries = libraries || [];
    validateFilters();
    indexPlatformExtensions();
    renderNav();
    renderStats();
    renderLibraryFilter();
    syncUrl('replace');
  } catch (_) { /* non-critical */ }
}

function libraryName(id) {
  const library = state.libraries.find((entry) => entry.id === Number(id));
  return library ? library.name : '';
}

function renderLibraryFilter() {
  const wrap = $('#library-filter-wrap');
  const select = $('#library-filter');
  if (!wrap || !select) return;
  const libraries = state.libraries || [];
  const show = libraries.length > 1;
  wrap.classList.toggle('hidden', !show);
  if (!show) {
    select.replaceChildren();
    return;
  }
  select.replaceChildren();
  const all = el('option', '', 'All libraries');
  all.value = '0';
  select.append(all);
  for (const library of libraries) {
    const option = el('option', '', library.name);
    option.value = String(library.id);
    select.append(option);
  }
  select.value = String(state.filters.library || 0);
}

function filterParams(reset) {
  const params = new URLSearchParams();
  const filters = state.filters;
  if (filters.platform) params.set('platform', filters.platform);
  if (filters.q) params.set('q', filters.q);
  if (filters.favorite) params.set('favorite', '1');
  if (filters.status) params.set('status', filters.status);
  if (filters.library) params.set('library', String(filters.library));
  if (filters.sort) params.set('sort', filters.sort);
  params.set('limit', String(state.limit));
  params.set('offset', String(reset ? 0 : state.games.length));
  return params;
}

/* Read the page and filters from the address bar. A bare link falls back to
   the page implied by its parameters, so older links keep working. */
function readUrl() {
  const params = new URLSearchParams(window.location.search);
  const requested = params.get('page');
  const hasFilters = ['platform', 'status', 'favorite', 'library', 'sort']
    .some((key) => params.has(key));
  let page = URL_PAGES.includes(requested) ? requested : null;
  if (!page) page = params.has('q') ? 'search' : hasFilters ? 'library' : 'home';
  state.page = page;
  state.filters.platform = params.get('platform') || '';
  const status = params.get('status') || '';
  state.filters.status =
    Object.prototype.hasOwnProperty.call(STATUS_LABELS, status) ? status : '';
  state.filters.favorite = params.get('favorite') === '1';
  state.filters.library = Math.max(0, Math.trunc(Number(params.get('library')) || 0));
  const sort = params.get('sort');
  state.filters.sort = URL_SORTS.includes(sort) ? sort : 'title';
  state.filters.q = page === 'search' ? (params.get('q') || '') : '';
}

/* Keep the address bar in step with the visible page. Page changes push a
   history entry; typing in search and background refreshes replace it. */
function syncUrl(mode = 'replace') {
  const params = new URLSearchParams();
  if (state.page !== 'home') params.set('page', state.page);
  if (state.page === 'search') {
    if (state.filters.q) params.set('q', state.filters.q);
  } else if (state.page === 'library') {
    if (state.filters.platform) params.set('platform', state.filters.platform);
    if (state.filters.status) params.set('status', state.filters.status);
    if (state.filters.favorite) params.set('favorite', '1');
    if (state.filters.library)
      params.set('library', String(state.filters.library));
    if (state.filters.sort && state.filters.sort !== 'title')
      params.set('sort', state.filters.sort);
  }
  /* The metadata editor link is consumed after load; keep it until then. */
  const edit = new URLSearchParams(window.location.search).get('edit');
  if (edit) params.set('edit', edit);
  const query = params.toString();
  const url = query ? `/?${query}` : '/';
  if (`${window.location.pathname}${window.location.search}` === url) return;
  try {
    if (mode === 'push') history.pushState(null, '', url);
    else history.replaceState(null, '', url);
  } catch (_) { /* history can be unavailable in some embeds */ }
}

function syncFilterControls() {
  const sort = $('#sort');
  if (sort) sort.value = state.filters.sort || 'title';
  const status = $('#status-filter');
  if (status) status.value = state.filters.status || '';
  const platform = $('#platform-filter');
  if (platform) platform.value = state.filters.platform || '';
  const library = $('#library-filter');
  if (library) library.value = String(state.filters.library || 0);
  const search = $('#search-input');
  if (search)
    search.value = state.page === 'search' ? (state.filters.q || '') : '';
}

/* A bookmark can outlive a library or a platform. Drop filters that no
   longer resolve instead of showing an empty library. */
function validateFilters() {
  if (state.platforms.length &&
      state.filters.platform &&
      !state.platforms.some((platform) =>
        platform.slug === state.filters.platform && platform.count > 0))
    state.filters.platform = '';
  if (state.libraries.length &&
      state.filters.library &&
      !state.libraries.some((library) => library.id === state.filters.library))
    state.filters.library = 0;
}

/* Live search: every keystroke can start a request, but only the newest one
   is allowed to render, and a superseded request is aborted. */
let gridRequest = 0;
let gridController = null;
let gridLoadingMore = false;
let animateGridNext = false;

/* The grouped library needs the whole title-sorted set so every heading has
   its games. Fetch in 1,000-game pages (the server's page cap) and stop at
   the requested ceiling. */
async function fetchAllMatching(limit = 10000, signal) {
  const params = filterParams(true);
  const games = [];
  let total = 0;
  for (let offset = 0; offset < limit; offset += 1000) {
    params.set('limit', '1000');
    params.set('offset', String(offset));
    const data = await api(`/api/games?${queryString(params)}`, { signal });
    const batch = data.games || [];
    total = Number(data.total) || 0;
    games.push(...batch);
    if (!batch.length || games.length >= total) break;
  }
  return { games, total };
}

async function loadGames(reset = true) {
  /* A fresh load wins; pagination waits for it and never runs twice. */
  if (!reset && (gridController || gridLoadingMore)) return;
  if (reset) state.cardFocusId = null;
  if (!reset) gridLoadingMore = true;
  const request = ++gridRequest;
  if (reset) {
    if (gridController) gridController.abort();
    gridController = new AbortController();
  }
  const signal = reset ? gridController.signal : undefined;
  if (state.page === 'search') showSearchChrome();
  else enterLibrary();
  if (reset) {
    /* Keep the previous results on screen while the new ones load; blanking
       the grid on every keystroke is what makes search feel slow. */
    $('#grid').classList.add('is-loading');
    if (!$('#grid').childElementCount) showGridSkeleton();
  }
  try {
    const sectioned = reset && isSectioned();
    const data = sectioned
      ? await fetchAllMatching(10000, signal)
      : await api(`/api/games?${queryString(filterParams(reset))}`, { signal });
    if (request !== gridRequest) return;
    state.total = data.total;
    state.games = reset ? data.games : state.games.concat(data.games);
    renderGrid();
    renderHead();
    renderChips();
    renderNav();
  } catch (error) {
    if (error.name === 'AbortError' || request !== gridRequest) return;
    animateGridNext = false;
    toast(error.message, 'error');
  } finally {
    if (request === gridRequest) {
      $('#grid').classList.remove('is-loading');
      gridController = null;
    }
    if (!reset) gridLoadingMore = false;
  }
}

/* ---------- header / nav ---------- */

function renderQuickStats(total) {
  const quick = $('#quick-stats');
  if (!quick) return;
  const known = state.platforms.filter((p) => p.count > 0).length;
  const stats = [
    ['Games', Number(total || 0).toLocaleString(UI_LOCALE)],
    ['Platforms', String(known)],
    ['Favorites', String(favoriteCount())],
    ['Playing', String(playingCount())],
  ];
  quick.replaceChildren();
  for (const [label, value] of stats) {
    const box = el('div', 'quick-stat');
    box.append(el('b', '', value), el('small', '', label));
    quick.append(box);
  }
}

function renderHomeHead() {
  syncPageHead();
  const total = typeof state.platformsTotal === 'number'
    ? state.platformsTotal
    : state.total;
  const known = state.platforms.filter((p) => p.count > 0).length;
  $('#view-sub').textContent =
    `${Number(total || 0).toLocaleString(UI_LOCALE)} ` +
    `${total === 1 ? 'game' : 'games'} across ` +
    `${known} ${known === 1 ? 'system' : 'systems'}`;
  renderQuickStats(total);
}

function syncPageHead() {
  const titles = {
    home: 'Home',
    platforms: 'Platforms',
    collections: 'Collections',
    search: 'Search',
  };
  let label = titles[state.page];
  if (!label) {
    const { favorite, platform, status, sort } = state.filters;
    if (favorite) label = 'Favorites';
    else if (platform) label = platformName(platform);
    else if (status)
      label = status === 'playing' ? 'Playing now' : (STATUS_LABELS[status] || status);
    else if (sort === 'recent') label = 'Recently played';
    else label = 'Library';
  }
  const title = $('#view-title');
  if (title) title.textContent = label;
  document.title = label === 'Home' ? 'crom' : `${label} · crom`;
  const head = $('#page-head');
  if (head) head.classList.toggle('hidden', state.page === 'search');
  renderJumpBar();
}

/* Move focus to the new page's name (or the search field) so screen readers
   and keyboard users land in the content, not back at the top bar. */
function focusPage() {
  if (state.page === 'search') {
    const input = $('#search-input');
    if (input) input.focus({ preventScroll: true });
    return;
  }
  const heading = $('#view-title');
  if (heading) heading.focus({ preventScroll: true });
}

function renderHead() {
  renderHeadContent();
}

function renderHeadContent() {
  syncPageHead();
  if (state.page === 'home') {
    renderHomeHead();
    return;
  }
  if (state.page === 'platforms') {
    const known = state.platforms.filter((platform) => platform.count > 0).length;
    $('#view-sub').textContent =
      `${known} ${known === 1 ? 'system' : 'systems'}`;
    return;
  }
  if (state.page === 'collections') {
    $('#view-sub').textContent = 'Smart shelves from your play history';
    return;
  }
  if (state.page === 'search') {
    const query = state.filters.q || '';
    const hint = $('#search-hint');
    if (hint) {
      hint.textContent = query
        ? `${state.total.toLocaleString(UI_LOCALE)} ` +
          `${state.total === 1 ? 'result' : 'results'} for “${query}”`
        : 'Start typing to search your collection.';
    }
    return;
  }
  const count = state.total;
  const parts = [`${count.toLocaleString(UI_LOCALE)} ${count === 1 ? 'game' : 'games'}`];
  if (state.filters.q) parts.push(`matching “${state.filters.q}”`);
  if (state.filters.platform) parts.push(`on ${platformName(state.filters.platform)}`);
  if (state.filters.favorite) parts.push('in your favorites');
  if (state.filters.library) {
    const name = libraryName(state.filters.library);
    if (name) parts.push(`in ${name}`);
  }
  if (state.filters.status)
    parts.push(STATUS_LABELS[state.filters.status] || state.filters.status);
  $('#view-sub').textContent = parts.join(' ');
  renderQuickStats(count);
}

/* The letter index is a fixed strip beside the scrollbar. Clicking a letter
   scrolls to that section instead of filtering, so the whole A–Z library
   stays in one view. */
function isSectioned() {
  return state.page === 'library' && state.filters.sort === 'title';
}

/* Match the database's sort title: lowercase, move trailing ", The" and
   drop a leading article, so headings agree with the A–Z order. */
function sortKey(title) {
  let key = String(title || '').toLowerCase();
  key = key.replace(/,\s*(the|an|a)$/, '');
  key = key.replace(/^(the|an|a)\s+/, '');
  return key.trim();
}

function letterFor(game) {
  const first = sortKey(game.title).charAt(0).toUpperCase();
  return /[A-Z]/.test(first) ? first : '#';
}

function groupByLetter(games) {
  const groups = new Map();
  for (const game of games) {
    const letter = letterFor(game);
    if (!groups.has(letter)) groups.set(letter, []);
    groups.get(letter).push(game);
  }
  return Array.from(groups.entries());
}

function letterHeading(letter, count, tag = 'h2') {
  const heading = el(tag, 'letter-heading');
  heading.id = `letter-${letter === '#' ? 'other' : letter}`;
  heading.dataset.letter = letter;
  heading.tabIndex = -1;
  heading.append(document.createTextNode(letter));
  heading.append(el('span', '', Number(count).toLocaleString(UI_LOCALE)));
  return heading;
}

/* The index stays out of the way until the page scrolls or the pointer
   reaches the edge, like the alphabet index in Contacts. */
let jumpTimer = 0;
let jumpScrubbing = false;
let jumpScrubLetter = null;

function showJump(hold = 1200) {
  const bar = $('#jump-bar');
  if (!bar || bar.classList.contains('hidden')) return;
  bar.classList.add('is-visible');
  clearTimeout(jumpTimer);
  if (hold <= 0) return;
  jumpTimer = setTimeout(() => {
    if (jumpScrubbing) return;
    if (bar.matches(':hover') || bar.contains(document.activeElement)) return;
    bar.classList.remove('is-visible');
    clearJumpPreview();
  }, hold);
}

function setJumpPreview(letter) {
  const preview = $('#jump-preview');
  if (!preview) return;
  preview.textContent = letter;
  preview.classList.add('show');
}

function clearJumpPreview() {
  const preview = $('#jump-preview');
  if (preview) preview.classList.remove('show');
}

/* One tab stop for the whole index; arrows walk the letters. */
function setIndexRoving(letter) {
  const bar = $('#jump-bar');
  if (!bar) return;
  const buttons = Array.from(bar.querySelectorAll('.jump-letter'));
  let chosen = null;
  for (const button of buttons) {
    const on = button.dataset.letter === letter && !button.disabled;
    if (on) chosen = button;
    button.tabIndex = on ? 0 : -1;
  }
  if (chosen) return;
  const first = buttons.find((button) => !button.disabled);
  if (first) first.tabIndex = 0;
}

function activateJumpLetter(letter) {
  jumpToLetter(letter);
  showJump(1400);
  setJumpPreview(letter);
  setTimeout(clearJumpPreview, 700);
}

function renderJumpBar() {
  const bar = $('#jump-bar');
  if (!bar) return;
  const show = isSectioned() && state.games.length > 0;
  bar.classList.toggle('hidden', !show);
  document.body.classList.toggle('has-jump', show);
  if (!show) {
    bar.classList.remove('is-visible');
    clearJumpPreview();
    bar.replaceChildren();
    return;
  }
  const present = new Set(state.games.map(letterFor));
  bar.replaceChildren();
  if (present.has('#')) {
    const button = btn('jump-letter', '#');
    button.dataset.letter = '#';
    button.setAttribute('aria-label', 'Jump to numbers and symbols');
    button.addEventListener('click', () => activateJumpLetter('#'));
    bar.append(button);
  }
  for (const letter of 'ABCDEFGHIJKLMNOPQRSTUVWXYZ') {
    const button = btn('jump-letter', letter);
    button.dataset.letter = letter;
    button.setAttribute('aria-label', `Jump to ${letter}`);
    if (!present.has(letter)) {
      button.classList.add('empty');
      button.disabled = true;
    } else {
      button.addEventListener('click', () => activateJumpLetter(letter));
    }
    bar.append(button);
  }
  const preview = el('span', 'jump-preview');
  preview.id = 'jump-preview';
  preview.setAttribute('aria-hidden', 'true');
  bar.append(preview);
  const first = bar.querySelector('.jump-letter:not(:disabled)');
  if (first) setIndexRoving(first.dataset.letter);
  requestAnimationFrame(updateJumpActive);
}

function jumpToLetter(letter) {
  const target = document.getElementById(
    `letter-${letter === '#' ? 'other' : letter}`);
  if (!target) return;
  /* Jump instantly: a long smooth scroll can be thrown off by images above
     settling into their justified rows while the animation runs. */
  target.focus({ preventScroll: true });
  target.scrollIntoView({ behavior: 'auto', block: 'start' });
  setFirstInSection(target);
  const bar = $('#jump-bar');
  if (!bar) return;
  for (const button of bar.querySelectorAll('.jump-letter')) {
    const on = button.dataset.letter === letter;
    button.classList.toggle('active', on);
    if (on) button.setAttribute('aria-current', 'true');
    else button.removeAttribute('aria-current');
  }
}

function updateJumpActive() {
  const bar = $('#jump-bar');
  if (!bar || bar.classList.contains('hidden')) return;
  const headings = Array.from(
    document.querySelectorAll('#grid .letter-heading[data-letter]'));
  if (!headings.length) return;
  const offset = window.innerWidth <= 780 ? 70 : 84;
  let active = headings[0].dataset.letter;
  for (const heading of headings) {
    if (heading.getBoundingClientRect().top <= offset + 2)
      active = heading.dataset.letter;
    else break;
  }
  if (window.innerHeight + window.scrollY >=
      document.documentElement.scrollHeight - 2)
    active = headings[headings.length - 1].dataset.letter;
  for (const button of bar.querySelectorAll('.jump-letter')) {
    const on = button.dataset.letter === active;
    button.classList.toggle('active', on);
    if (on) button.setAttribute('aria-current', 'true');
    else button.removeAttribute('aria-current');
  }
  const focused = bar.contains(document.activeElement)
    ? document.activeElement.closest?.('.jump-letter')?.dataset.letter
    : null;
  setIndexRoving(focused || active);
}

function bindJumpIndex() {
  const bar = $('#jump-bar');
  if (!bar) return;
  bar.addEventListener('pointerenter', () => showJump(0));
  bar.addEventListener('pointerleave', () => {
    if (jumpScrubbing) return;
    clearJumpPreview();
    showJump(600);
  });
  bar.addEventListener('focusin', (event) => {
    showJump(0);
    const button = event.target.closest?.('.jump-letter');
    if (button) {
      setIndexRoving(button.dataset.letter);
      setJumpPreview(button.dataset.letter);
    }
  });
  bar.addEventListener('focusout', (event) => {
    if (bar.contains(event.relatedTarget)) return;
    clearJumpPreview();
    if (!jumpScrubbing) showJump(600);
  });
  bar.addEventListener('keydown', (event) => {
    const button = event.target.closest?.('.jump-letter');
    if (!button) return;
    if (!['ArrowUp', 'ArrowDown', 'Home', 'End'].includes(event.key)) return;
    event.preventDefault();
    const buttons = Array.from(
      bar.querySelectorAll('.jump-letter:not(:disabled)'));
    const index = buttons.indexOf(button);
    let next = null;
    if (event.key === 'ArrowUp') next = buttons[index - 1] || null;
    else if (event.key === 'ArrowDown') next = buttons[index + 1] || null;
    else if (event.key === 'Home') next = buttons[0];
    else next = buttons[buttons.length - 1];
    if (!next) return;
    setIndexRoving(next.dataset.letter);
    next.focus();
    setJumpPreview(next.dataset.letter);
  });
  bar.addEventListener('pointermove', (event) => {
    if (jumpScrubbing) {
      const under = document.elementFromPoint(event.clientX, event.clientY);
      const letter = under && under.closest
        ? under.closest('.jump-letter')?.dataset.letter
        : null;
      if (letter && letter !== jumpScrubLetter) {
        jumpScrubLetter = letter;
        jumpToLetter(letter);
        setJumpPreview(letter);
      }
      return;
    }
    if (event.pointerType === 'mouse') {
      const letter = event.target.closest('.jump-letter')?.dataset.letter;
      if (letter) setJumpPreview(letter);
    }
  });
  bar.addEventListener('pointerdown', (event) => {
    const letter = event.target.closest('.jump-letter')?.dataset.letter;
    if (!letter) return;
    event.preventDefault();
    jumpScrubbing = true;
    jumpScrubLetter = letter;
    try {
      bar.setPointerCapture?.(event.pointerId);
    } catch (_) { /* synthetic or already-released pointer */ }
    showJump(0);
    jumpToLetter(letter);
    setJumpPreview(letter);
  });
  const endScrub = (event) => {
    if (!jumpScrubbing) return;
    jumpScrubbing = false;
    jumpScrubLetter = null;
    try {
      if (bar.hasPointerCapture?.(event.pointerId))
        bar.releasePointerCapture(event.pointerId);
    } catch (_) { /* pointer already released */ }
    showJump(1200);
    setTimeout(clearJumpPreview, 600);
  };
  bar.addEventListener('pointerup', endScrub);
  bar.addEventListener('pointercancel', endScrub);
}

function favoriteCount() {
  return state.favorites || 0;
}

function playingCount() {
  return state.playing || 0;
}

function renderStats() {
  renderHead();
  renderPlatformFilter();
  syncFilterControls();
}

function navItem(icon, name, count, active, onClick) {
  const button = btn(`nav-item${active ? ' active' : ''}`);
  if (active) button.setAttribute('aria-current', 'page');
  const iconWrap = el('span', 'nav-icon');
  iconWrap.append(systemIcon(icon));
  button.append(iconWrap);
  button.append(el('span', 'nav-name', name));
  if (count !== null && count !== undefined) button.append(el('span', 'nav-count', count.toLocaleString(UI_LOCALE)));
  button.addEventListener('click', onClick);
  return button;
}

function renderPlatformFilter() {
  const select = $('#platform-filter');
  if (!select) return;
  select.replaceChildren();
  const all = el('option', '', 'All platforms');
  all.value = '';
  select.append(all);
  const platforms = state.platforms
    .filter((platform) => platform.count > 0)
    .sort((a, b) => a.name.localeCompare(b.name));
  for (const platform of platforms) {
    const option = el('option', '', platform.name);
    option.value = platform.slug;
    select.append(option);
  }
  select.value = state.filters.platform || '';
}

function renderNav() {
  const main = $('#nav-main');
  main.replaceChildren();
  const library = state.page === 'library';
  main.append(navItem('home', 'Home', null, state.page === 'home',
    () => setPage('home')));
  main.append(navItem('all', 'Library', state.platforms.reduce((n, p) => n + p.count, 0),
    library,
    () => setFilters({ platform: '', favorite: false, status: '', sort: 'title', q: '', library: 0 })));
  main.append(navItem('platforms', 'Platforms', null, state.page === 'platforms',
    () => setPage('platforms')));
  main.append(navItem('collections', 'Collections', null, state.page === 'collections',
    () => setPage('collections')));
  main.append(navItem('search', 'Search', null, state.page === 'search',
    () => setPage('search')));
  renderPlatformFilter();
}

function renderChips() {
  const container = $('#filter-chips');
  if (!container) return;
  container.replaceChildren();
  const filters = state.filters;
  const chips = [];
  if (filters.platform) chips.push([platformName(filters.platform), () => setFilters({ platform: '' })]);
  if (filters.library) {
    const name = libraryName(filters.library);
    if (name) chips.push([name, () => setFilters({ library: 0 })]);
  }
  if (filters.q) chips.push([`“${filters.q}”`, () => { state.filters.q = ''; $('#search-input').value = ''; setFilters({}); }]);
  if (filters.favorite) chips.push(['Favorites', () => setFilters({ favorite: false })]);
  if (filters.status) chips.push([STATUS_LABELS[filters.status] || filters.status, () => setFilters({ status: '' })]);
  if (filters.sort === 'recent') chips.push(['Recently played', () => setFilters({ sort: 'title' })]);
  for (const [label, clear] of chips) {
    const chip = el('span', 'chip');
    chip.append(document.createTextNode(label));
    const close = btn('', '×');
    close.setAttribute('aria-label', `Remove ${label} filter`);
    close.addEventListener('click', clear);
    chip.append(close);
    container.append(chip);
  }
  if (chips.length > 1) {
    const reset = btn('chip-reset', 'Clear all');
    reset.addEventListener('click', () => setFilters({
      platform: '', favorite: false, status: '', sort: 'title', q: '',
      library: 0,
    }));
    container.append(reset);
  }
}

function setFilters(patch) {
  const update = () => {
    state.page = 'library';
    Object.assign(state.filters, patch);
    const sortSelect = $('#sort');
    if (sortSelect && sortSelect.value !== state.filters.sort)
      sortSelect.value = state.filters.sort;
    const statusSelect = $('#status-filter');
    if (statusSelect && statusSelect.value !== (state.filters.status || ''))
      statusSelect.value = state.filters.status || '';
    const platformSelect = $('#platform-filter');
    if (platformSelect && platformSelect.value !== (state.filters.platform || ''))
      platformSelect.value = state.filters.platform || '';
    const librarySelect = $('#library-filter');
    if (librarySelect && librarySelect.value !== String(state.filters.library || 0))
      librarySelect.value = String(state.filters.library || 0);
    /* A filter change hides games; keeping hidden selections could apply bulk
       actions to things the user cannot see. */
    state.selected.clear();
    state.lastSelectedIndex = -1;
    if (state.selectMode) renderBulkBar();
    renderNav();
    renderChips();
    syncUrl('push');
    loadGames(true);
    if (entering) {
      window.scrollTo({ top: 0 });
      syncPageHead();
      focusPage();
    }
  };
  /* A filter within the library only fades the grid; entering the library
     from another view gets the short page fade. */
  const entering = state.page !== 'library';
  if (entering) {
    animateGridNext = true;
    state.cardFocusId = null;
  }
  update();
}

/* ---------- grid ---------- */

function placeholder(game) {
  const box = el('div', `placeholder ${gradientClass(game.platform)}`);
  const file = PLATFORM_ICON_FILES[game.platform];
  if (file) {
    const image = el('img', 'placeholder-art');
    image.alt = '';
    loadImage(image, `/icons/platforms/${file}`);
    box.append(image);
  } else {
    box.append(el('span', 'mono-mark', monogram(game)));
  }
  box.append(el('span', 'placeholder-name', game.platform ? platformName(game.platform) : 'ROM'));
  return box;
}

function artElement(game) {
  const art = el('div', 'art');
  if (game.art && game.art.box) {
    const img = el('img');
    img.alt = '';
    loadImage(img, artUrl(game, 'box'), { fade: true });
    img.addEventListener('error', () => {
      img.remove();
      art.classList.add('empty');
      art.prepend(placeholder(game));
      scheduleGridJustify();
    }, { once: true });
    img.addEventListener('load', scheduleGridJustify, { once: true });
    art.append(img);
  } else {
    art.classList.add('empty');
    art.append(placeholder(game));
  }
  const favorite = btn(`fav-btn${game.favorite ? ' on' : ''}`);
  favorite.textContent = '★';
  favorite.tabIndex = -1;
  favorite.title = game.favorite ? 'Remove from favorites' : 'Add to favorites';
  favorite.setAttribute('aria-label', favorite.title);
  favorite.addEventListener('click', (event) => {
    event.stopPropagation();
    toggleFavorite(game);
  });
  art.append(favorite);
  if (game.core) {
    art.classList.add('playable');
    const play = el('span', 'card-play');
    play.append(el('span', 'play-glyph'));
    art.append(play);
  }
  if (game.status && game.status !== 'unplayed') {
    art.append(el('span', `status-dot ${game.status}`));
  }
  return art;
}

function renderEmptyState() {
  const empty = $('#empty');
  const hasFilters = Boolean(state.filters.q || state.filters.platform || state.filters.library || state.filters.favorite || state.filters.status || state.filters.sort === 'recent');
  if (!state.games.length) {
    empty.classList.remove('hidden');
    const noLibraries = state.libraries.length === 0;
    $('#empty-title').textContent = noLibraries ? 'Add your first library' : hasFilters ? 'Nothing matches' : 'No games yet';
    $('#empty-text').textContent = noLibraries
      ? 'Give crom a folder of ROMs. It will detect platforms, artwork, gamelist.xml metadata and save files.'
      : hasFilters
        ? 'Try a different platform, clear the search, or rescan the library.'
        : 'Drop ROMs into a library folder, then rescan. You can also upload a game directly.';
    $('#empty-action').textContent = noLibraries ? 'Add a library' : hasFilters ? 'Clear filters' : 'Upload a game';
  } else {
    empty.classList.add('hidden');
  }
}

function renderLoadMore() {
  const more = $('#load-more');
  more.classList.toggle('hidden', state.games.length >= state.total || !state.games.length);
  more.textContent = `Load more (${Math.max(0, state.total - state.games.length).toLocaleString(UI_LOCALE)} left)`;
}

function skeletonCards(count) {
  const frag = document.createDocumentFragment();
  for (let i = 0; i < count; i++) {
    const card = el('div', 'sk-card');
    card.append(el('div', 'sk-art skeleton'));
    card.append(el('div', 'sk-title skeleton'));
    frag.append(card);
  }
  return frag;
}

function showGridSkeleton() {
  const grid = $('#grid');
  grid.className = 'grid is-loading';
  grid.replaceChildren(skeletonCards(12));
}

function homeSkeleton() {
  const home = $('#home');
  home.replaceChildren();
  for (let i = 0; i < 2; i++) {
    const section = el('section', 'home-shelf');
    const head = el('div', 'home-shelf-head');
    head.append(el('div', 'sk-label skeleton'));
    const row = el('div', 'home-shelf-row');
    row.append(skeletonCards(10));
    section.append(head, row);
    home.append(section);
  }
}

/* Wrap the first case-insensitive occurrence of the current query so matches
   stand out while typing. Falls back to plain text when there is no match. */
function titleContent(text) {
  const query = (state.filters.q || '').trim();
  if (!query) return document.createTextNode(text);
  const at = text.toLowerCase().indexOf(query.toLowerCase());
  if (at < 0) return document.createTextNode(text);
  const fragment = document.createDocumentFragment();
  if (at) fragment.append(document.createTextNode(text.slice(0, at)));
  fragment.append(el('mark', 'match', text.slice(at, at + query.length)));
  if (at + query.length < text.length)
    fragment.append(document.createTextNode(text.slice(at + query.length)));
  return fragment;
}

/* One interactive target per card: a real link to the overview, or a
   checkbox-style button while selecting. The favourite star sits above it,
   so the card never nests one button inside another. */
function cardHit(game, className, label) {
  if (state.selectMode) {
    const button = btn(className);
    button.tabIndex = -1;
    button.setAttribute('role', 'checkbox');
    button.setAttribute('aria-checked', String(state.selected.has(game.id)));
    button.setAttribute('aria-label', label);
    button.setAttribute('aria-keyshortcuts', 'F');
    button.addEventListener('click', (event) =>
      toggleSelection(game.id, event.shiftKey));
    return button;
  }
  const link = el('a', className);
  link.href = `/game/${game.id}`;
  link.tabIndex = -1;
  link.setAttribute('aria-label', label);
  link.setAttribute('aria-keyshortcuts', 'F');
  link.addEventListener('click', () => rememberLibrary());
  return link;
}

function gameCard(game) {
  const selected = state.selected.has(game.id);
  const card = el('article', `card${state.selectMode ? ' selectable' : ''}${selected ? ' selected' : ''}`);
  card.dataset.id = String(game.id);
  card.append(cardHit(game, 'card-hit', game.title));
  const art = artElement(game);
  card.append(art);
  if (state.selectMode)
    art.append(el('span', 'select-check', selected ? '✓' : ''));

  const body = el('div', 'card-body');
  const title = el('div', 'card-title');
  title.append(titleContent(game.title));
  body.append(title);
  card.append(body);
  return card;
}

function renderGrid() {
  if (state.view === 'list') {
    renderList();
  } else {
    const grid = $('#grid');
    const sectioned = isSectioned();
    grid.className = sectioned ? 'grid sectioned' : 'grid';
    grid.replaceChildren();
    if (sectioned) {
      for (const [letter, games] of groupByLetter(state.games)) {
        const section = el('section', 'letter-section');
        section.append(letterHeading(letter, games.length));
        const row = el('div', 'letter-grid');
        for (const game of games) row.append(gameCard(game));
        section.append(row);
        grid.append(section);
      }
    } else {
      const fragment = document.createDocumentFragment();
      for (const game of state.games) fragment.append(gameCard(game));
      grid.append(fragment);
    }
    renderEmptyState();
    renderLoadMore();
    scheduleGridJustify();
  }
  syncRovingTabindex();
  requestAnimationFrame(updateJumpActive);
  if (animateGridNext) {
    animateGridNext = false;
    animateView($('#grid'));
  }
}

/* Only one card in a grid or shelf is in the tab order at a time; arrow keys
   move focus between cards, so 500 games are not 500 tab stops. */
function cardHits(container) {
  if (!container) return [];
  return Array.from(container.querySelectorAll('.card-hit, .row-hit'))
    .filter((node) => node.offsetParent !== null);
}

function setRovingTabindex(container, active) {
  for (const hit of cardHits(container))
    hit.tabIndex = hit === active ? 0 : -1;
}

function syncRovingTabindex() {
  for (const container of [$('#grid'), $('#home')]) {
    if (!container) continue;
    const hits = cardHits(container);
    if (!hits.length) continue;
    let active = null;
    if (state.cardFocusId) {
      active = hits.find((hit) =>
        hit.closest('[data-id]')?.dataset.id === String(state.cardFocusId));
    }
    setRovingTabindex(container, active || hits[0]);
  }
}

function nearestCard(hits, current, direction) {
  const rect = current.getBoundingClientRect();
  const cx = rect.left + rect.width / 2;
  const cy = rect.top + rect.height / 2;
  let best = null;
  let bestScore = Infinity;
  for (const hit of hits) {
    if (hit === current) continue;
    const r = hit.getBoundingClientRect();
    const x = r.left + r.width / 2;
    const y = r.top + r.height / 2;
    if (direction < 0 && y >= cy - 4) continue;
    if (direction > 0 && y <= cy + 4) continue;
    const score = Math.abs(y - cy) * 1000 + Math.abs(x - cx);
    if (score < bestScore) {
      bestScore = score;
      best = hit;
    }
  }
  return best;
}

/* After jumping to a letter heading, Tab should land on that section's first
   card, not the first card in the whole library. */
function setFirstInSection(heading) {
  let node = heading.nextElementSibling;
  let hit = null;
  while (node && !node.classList.contains('letter-heading')) {
    hit = node.matches('.card-hit, .row-hit')
      ? node
      : node.querySelector('.card-hit, .row-hit');
    if (hit) break;
    node = node.nextElementSibling;
  }
  if (!hit) return;
  const card = hit.closest('[data-id]');
  if (card) state.cardFocusId = card.dataset.id;
  const container = hit.closest('#grid, #home');
  setRovingTabindex(container, hit);
}

/* ---------- justified grid ---------- */

let gridJustifyFrame = 0;

function scheduleGridJustify() {
  if (gridJustifyFrame) cancelAnimationFrame(gridJustifyFrame);
  gridJustifyFrame = requestAnimationFrame(() => {
    gridJustifyFrame = 0;
    justifyGrid();
  });
}

function cardAspect(card) {
  const img = card.querySelector('.art img');
  if (img && img.naturalWidth > 0 && img.naturalHeight > 0)
    return img.naturalWidth / img.naturalHeight;
  return 0.75;
}

/* Scale every row so its covers fill the available width, the way Apple
   Photos and similar galleries do. Rows keep a height close to the base
   cover height, and the final row stays left-aligned at that height. */
function justifyGrid() {
  const grid = $('#grid');
  if (!grid || state.view !== 'grid' || grid.classList.contains('hidden'))
    return;
  const containers = grid.classList.contains('sectioned')
    ? Array.from(grid.querySelectorAll('.letter-grid'))
    : [grid];
  for (const container of containers) justifyContainer(container);
}

function justifyContainer(container) {
  const cards = Array.from(container.children).filter((node) =>
    node.classList && node.classList.contains('card'));
  if (!cards.length) return;

  const styles = getComputedStyle(container);
  const padding = (parseFloat(styles.paddingLeft) || 0) +
    (parseFloat(styles.paddingRight) || 0);
  const width = container.clientWidth - padding;
  const gap = parseFloat(styles.columnGap) || 0;
  const base = parseFloat(styles.getPropertyValue('--cover-h')) || 190;
  if (width <= 0 || !base) return;

  const items = cards.map((card) => ({ card, aspect: cardAspect(card) }));
  const minHeight = base * 0.55;

  const applyRow = (row, height) => {
    for (const item of row) {
      const cardWidth = Math.round(item.aspect * height * 100) / 100;
      item.card.style.width = `${cardWidth}px`;
      const art = item.card.querySelector('.art');
      if (!art) continue;
      art.style.width = `${cardWidth}px`;
      art.style.height = `${Math.round(height * 100) / 100}px`;
    }
  };

  let index = 0;
  while (index < items.length) {
    let sum = 0;
    let bestCount = 0;
    let bestHeight = base;
    let bestDiff = Infinity;
    for (let count = 1; index + count <= items.length; count++) {
      sum += items[index + count - 1].aspect;
      const usable = width - gap * (count - 1) - 1;
      if (usable <= 0) break;
      const height = usable / sum;
      const diff = Math.abs(height - base);
      if (diff < bestDiff) {
        bestDiff = diff;
        bestCount = count;
        bestHeight = height;
      }
      if (height < minHeight) break;
    }
    if (!bestCount) bestCount = 1;
    const isLast = index + bestCount >= items.length;
    const height = isLast ? Math.min(base, bestHeight) : bestHeight;
    applyRow(items.slice(index, index + bestCount), height);
    index += bestCount;
  }
}

/* ---------- home ---------- */

const HOME_SHELF_LIMIT = 10;

function hidePages() {
  for (const id of ['home', 'search-page', 'platforms-page', 'collections-page'])
    $('#' + id).classList.add('hidden');
}

function showSoloPage(id) {
  hidePages();
  $('#' + id).classList.remove('hidden');
  $('#grid').classList.add('hidden');
  $('#toolbar').classList.add('hidden');
  $('#load-more').classList.add('hidden');
  $('#empty').classList.add('hidden');
}

function enterLibrary() {
  state.page = 'library';
  hidePages();
  $('#grid').classList.remove('hidden');
  $('#toolbar').classList.remove('hidden');
  renderNav();
}

function showSearchChrome() {
  const hasQuery = Boolean(state.filters.q);
  syncPageHead();
  hidePages();
  $('#search-page').classList.remove('hidden');
  $('#toolbar').classList.add('hidden');
  $('#grid').classList.toggle('hidden', !hasQuery);
  $('#load-more').classList.toggle('hidden', !hasQuery);
  if (!hasQuery)
    $('#empty').classList.add('hidden');
}

function tileCard(icon, title, count, action) {
  const card = btn('tile-card', undefined, action);
  const iconWrap = el('span', 'tile-icon');
  iconWrap.append(systemIcon(icon));
  const text = el('span', 'tile-text');
  text.append(el('strong', '', title));
  text.append(el('small', '',
    `${Number(count).toLocaleString(UI_LOCALE)} ${count === 1 ? 'game' : 'games'}`));
  card.append(iconWrap, text, el('span', 'tile-chevron', '›'));
  return card;
}

function renderPlatformsPage() {
  state.page = 'platforms';
  showSoloPage('platforms-page');
  renderNav();
  renderHead();
  const page = $('#platforms-page');
  page.replaceChildren();
  const platforms = state.platforms
    .filter((platform) => platform.count > 0)
    .sort((a, b) => a.name.localeCompare(b.name));
  if (!platforms.length) {
    page.append(el('p', 'tile-empty', 'No platforms detected yet.'));
    return;
  }
  const grid = el('div', 'tile-grid');
  for (const platform of platforms) {
    grid.append(tileCard(platform.slug, platform.name, platform.count, () => setFilters({
      platform: platform.slug, favorite: false, status: '', sort: 'title', q: '',
      library: 0,
    })));
  }
  page.append(grid);
}

async function renderCollectionsPage() {
  state.page = 'collections';
  showSoloPage('collections-page');
  renderNav();
  renderHead();
  const page = $('#collections-page');
  page.replaceChildren(el('p', 'tile-empty', 'Loading collections…'));
  try {
    const [completed, unplayed] = await Promise.all([
      api('/api/games?status=completed&limit=1'),
      api('/api/games?status=unplayed&limit=1'),
    ]);
    const items = [
      ['Favorites', state.favorites || 0, 'favorites',
        () => setFilters({ favorite: true, platform: '', status: '', sort: 'title', q: '', library: 0 })],
      ['Playing', state.playing || 0, 'playing',
        () => setFilters({ favorite: false, platform: '', status: 'playing', sort: 'recent', q: '', library: 0 })],
      ['Completed', completed.total || 0, 'completed',
        () => setFilters({ favorite: false, platform: '', status: 'completed', sort: 'title', q: '', library: 0 })],
      ['Unplayed', unplayed.total || 0, 'unplayed',
        () => setFilters({ favorite: false, platform: '', status: 'unplayed', sort: 'title', q: '', library: 0 })],
      ['Recently added', state.platformsTotal || 0, 'recent',
        () => setFilters({ favorite: false, platform: '', status: '', sort: 'added', q: '', library: 0 })],
    ];
    const grid = el('div', 'tile-grid');
    for (const [title, count, icon, action] of items)
      grid.append(tileCard(icon, title, count, action));
    page.replaceChildren(grid);
  } catch (error) {
    page.replaceChildren(el('p', 'tile-empty', error.message));
  }
}

function homeShelf(title, games, onSeeAll) {
  if (!games.length) return null;
  const section = el('section', 'home-shelf');
  const head = el('div', 'home-shelf-head');
  head.append(el('h2', '', title));
  if (onSeeAll) {
    const link = btn('home-see-all', 'See all ›');
    link.addEventListener('click', onSeeAll);
    head.append(link);
  }
  const row = el('div', 'home-shelf-row');
  for (const game of games) row.append(gameCard(game));

  const scroller = el('div', 'shelf-scroll');
  const left = btn('shelf-arrow left', '‹');
  left.type = 'button';
  left.setAttribute('aria-label', `Scroll ${title} left`);
  left.title = 'Scroll left';
  const right = btn('shelf-arrow right', '›');
  right.type = 'button';
  right.setAttribute('aria-label', `Scroll ${title} right`);
  right.title = 'Scroll right';
  const step = () => Math.max(260, Math.round(row.clientWidth * 0.8));
  left.addEventListener('click', () =>
    row.scrollBy({ left: -step(), behavior: 'smooth' }));
  right.addEventListener('click', () =>
    row.scrollBy({ left: step(), behavior: 'smooth' }));
  const sync = () => {
    left.classList.toggle('off', row.scrollLeft <= 4);
    right.classList.toggle('off',
      row.scrollLeft + row.clientWidth >= row.scrollWidth - 4);
  };
  row.addEventListener('scroll', sync, { passive: true });
  window.addEventListener('resize', sync);
  setTimeout(sync, 350);

  scroller.append(left, row, right);
  section.append(head, scroller);
  return section;
}

function homeEmpty() {
  const box = el('div', 'home-empty');
  box.append(el('h2', '', 'Your shelf is empty'));
  box.append(el('p', '', 'Add a folder of ROMs or upload a game, and crom will build the shelves for you.'));
  const actions = el('div', 'home-empty-actions');
  const manage = btn('btn primary', 'Add a library');
  manage.addEventListener('click', () => openManage(manage));
  const upload = btn('btn', 'Upload a game');
  upload.addEventListener('click', () => openUpload());
  actions.append(manage, upload);
  box.append(actions);
  return box;
}

async function renderHome() {
  state.page = 'home';
  if (state.selectMode) setSelectMode(false);
  showSoloPage('home');
  renderNav();
  renderHomeHead();
  const home = $('#home');
  homeSkeleton();
  const total = typeof state.platformsTotal === 'number'
    ? state.platformsTotal
    : state.total;
  if (!total) {
    home.replaceChildren(homeEmpty());
    return;
  }
  try {
    const [playing, added] = await Promise.all([
      api(`/api/games?status=playing&sort=recent&limit=${HOME_SHELF_LIMIT}`),
      api(`/api/games?sort=added&limit=${HOME_SHELF_LIMIT}`),
    ]);
    const sections = [];
    const continueShelf = homeShelf('Continue playing', playing.games || [],
      () => setFilters({ status: 'playing', favorite: false, platform: '', sort: 'recent', library: 0 }));
    if (continueShelf) sections.push(continueShelf);
    const addedShelf = homeShelf('Recently added', added.games || [],
      () => setFilters({ status: '', favorite: false, platform: '', sort: 'added', library: 0 }));
    if (addedShelf) sections.push(addedShelf);
    home.replaceChildren(...sections);
    syncRovingTabindex();
  } catch (error) {
    const box = el('div', 'home-empty');
    box.append(el('h2', '', 'Could not load your shelf'));
    box.append(el('p', '', error.message));
    const retry = btn('btn', 'Try again');
    retry.addEventListener('click', () => renderHome());
    box.append(retry);
    home.replaceChildren(box);
  }
}

const motionQuery = window.matchMedia('(prefers-reduced-motion: reduce)');

/* A short fade-and-rise for the content that just replaced the previous
   view. Re-adding the class restarts the animation; the top bar and page
   chrome stay put. */
function animateView(node) {
  if (!node || motionQuery.matches) return;
  node.classList.remove('view-enter');
  void node.offsetWidth;
  node.classList.add('view-enter');
}

function applyPage(page, options = {}) {
  state.cardFocusId = null;
  if (page !== 'library' && state.selectMode) setSelectMode(false);
  if (page !== 'library') animateGridNext = false;
  if (page === 'home') {
    state.filters.q = '';
    const input = $('#search-input');
    if (input) input.value = '';
    renderHome();
    animateView($('#home'));
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'platforms') {
    renderPlatformsPage();
    animateView($('#platforms-page'));
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'collections') {
    renderCollectionsPage();
    animateView($('#collections-page'));
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'search') {
    state.page = 'search';
    /* Search covers the whole collection, not whatever library filter was
       active before entering it. */
    state.filters.platform = '';
    state.filters.status = '';
    state.filters.favorite = false;
    state.filters.sort = 'title';
    state.filters.library = 0;
    renderLibraryFilter();
    const input = $('#search-input');
    if (input) input.value = state.filters.q || '';
    syncSearchClear();
    showSearchChrome();
    renderNav();
    if (state.filters.q) {
      loadGames(true);
    } else {
      state.games = [];
      state.total = 0;
      showSearchChrome();
      renderHead();
    }
    if (input && options.focus !== false) input.focus();
    animateView($('#search-page'));
    window.scrollTo({ top: 0 });
    return;
  }
  state.page = 'library';
  state.filters.q = '';
  enterLibrary();
  renderNav();
  syncFilterControls();
  renderChips();
  animateGridNext = true;
  loadGames(true);
  window.scrollTo({ top: 0 });
}

function setPage(page) {
  applyPage(page);
  syncUrl('push');
  syncPageHead();
  focusPage();
}

function renderList() {
  const list = $('#grid');
  list.className = 'game-list';
  list.replaceChildren();
  const head = el('div', 'game-list-head');
  for (const label of ['', '', 'Title', 'Platform', 'Year', 'Status', ''])
    head.append(el('span', '', label));
  if (state.games.length)
    list.append(head);

  const sectioned = isSectioned();
  const counts = new Map();
  if (sectioned) {
    for (const game of state.games) {
      const letter = letterFor(game);
      counts.set(letter, (counts.get(letter) || 0) + 1);
    }
  }
  let currentLetter = null;

  for (const game of state.games) {
    if (sectioned) {
      const letter = letterFor(game);
      if (letter !== currentLetter) {
        list.append(letterHeading(letter, counts.get(letter)));
        currentLetter = letter;
      }
    }
    const selected = state.selected.has(game.id);
    const row = el('div', `game-row${selected ? ' selected' : ''}`);
    row.dataset.id = String(game.id);
    row.append(cardHit(game, 'row-hit', game.title));
    row.append(el('span', `select-check${state.selectMode ? '' : ' invisible'}`, selected ? '✓' : ''));

    const cover = el('div', 'row-cover');
    if (game.art && game.art.box) {
      const img = el('img');
      img.alt = '';
      loadImage(img, artUrl(game, 'box'), { fade: true });
      img.addEventListener('error', () => {
        img.remove();
        cover.classList.add('empty');
        cover.append(el('span', 'row-cover-mark', shortPlatform(game.platform)));
      }, { once: true });
      cover.append(img);
    } else {
      cover.classList.add('empty');
      cover.append(el('span', 'row-cover-mark', shortPlatform(game.platform)));
    }
    row.append(cover);

    const main = el('div', 'row-main');
    const rowTitle = el('div', 'row-title');
    rowTitle.append(titleContent(game.title));
    main.append(rowTitle);
    const metaBits = [];
    if (game.region) metaBits.push(game.region);
    if (game.size) metaBits.push(formatSize(game.size));
    if (game.lastPlayed) metaBits.push(`Played ${formatDate(game.lastPlayed)}`);
    main.append(el('div', 'row-meta', metaBits.join(' · ')));
    row.append(main);

    const platformCell = el('div', 'row-cell platform');
    platformCell.title = platformName(game.platform);
    platformCell.append(systemIcon(game.platform),
      document.createTextNode(platformName(game.platform)));
    row.append(platformCell);
    row.append(el('div', 'row-cell year', game.year ? String(game.year) : '—'));
    row.append(el('div', 'row-cell status', STATUS_LABELS[game.status] || 'Not played'));

    const actions = el('div', 'row-actions');
    if (game.core) {
      const play = btn('', '▶');
      play.tabIndex = -1;
      play.title = 'Play';
      play.setAttribute('aria-label', `Play ${game.title}`);
      play.addEventListener('click', (event) => {
        event.stopPropagation();
        playGame(game);
      });
      actions.append(play);
    }
    const favorite = btn(`row-fav${game.favorite ? ' on' : ''}`, '★');
    favorite.tabIndex = -1;
    favorite.title = game.favorite ? 'Remove from favorites' : 'Add to favorites';
    favorite.setAttribute('aria-label', favorite.title);
    favorite.addEventListener('click', (event) => {
      event.stopPropagation();
      toggleFavorite(game);
    });
    actions.append(favorite);
    row.append(actions);

    list.append(row);
  }
  renderEmptyState();
  renderLoadMore();
}

function updateCardFavorite(game) {
  for (const card of $$(`[data-id="${game.id}"]`)) {
    for (const button of $$('.fav-btn, .row-fav', card)) {
      button.classList.toggle('on', Boolean(game.favorite));
      button.title = game.favorite ? 'Remove from favorites' : 'Add to favorites';
    }
  }
}

/* ---------- selection & bulk actions ---------- */

function setSelectMode(on) {
  if (on && state.page !== 'library') setPage('library');
  state.selectMode = on;
  if (!on) state.selected.clear();
  state.lastSelectedIndex = -1;
  document.body.classList.toggle('selecting', on);
  $('#select-btn')?.classList.toggle('active', on);
  $('#grid')?.classList.toggle('selecting', on);
  renderGrid();
  renderBulkBar();
}

function syncSelectionUI() {
  for (const game of state.games) {
    const card = $(`[data-id="${game.id}"]`);
    if (!card) continue;
    const on = state.selected.has(game.id);
    card.classList.toggle('selected', on);
    const hit = $('.card-hit, .row-hit', card);
    if (hit) hit.setAttribute('aria-checked', on ? 'true' : 'false');
    const check = $('.select-check', card);
    if (check) check.textContent = on ? '✓' : '';
  }
}

function toggleSelection(id, shiftKey = false) {
  const index = state.games.findIndex((game) => game.id === id);
  const on = !state.selected.has(id);
  if (shiftKey && state.lastSelectedIndex >= 0 && index >= 0) {
    /* Shift-click selects the range between the last click and this one,
       matching the file-manager gesture. */
    const from = Math.min(state.lastSelectedIndex, index);
    const to = Math.max(state.lastSelectedIndex, index);
    for (let i = from; i <= to; i++) {
      const game = state.games[i];
      if (!game) continue;
      if (on) state.selected.add(game.id);
      else state.selected.delete(game.id);
    }
  } else if (on) {
    state.selected.add(id);
  } else {
    state.selected.delete(id);
  }
  state.lastSelectedIndex = index;
  syncSelectionUI();
  renderBulkBar();
}

async function selectAllMatching() {
  if (!state.total) return;
  try {
    const { games, total } = await fetchAllMatching(10000);
    for (const game of games) state.selected.add(game.id);
    state.lastSelectedIndex = -1;
    renderGrid();
    renderBulkBar();
    const capped = total > games.length;
    toast(`Selected ${state.selected.size.toLocaleString(UI_LOCALE)} games` +
      (capped ? ' (first 10,000)' : ''), capped ? '' : 'success');
  } catch (error) {
    toast(error.message, 'error');
  }
}

async function bulkUser(patch) {
  if (!requireWrites()) return;
  const ids = Array.from(state.selected);
  if (!ids.length) {
    toast('Select at least one game first', 'error');
    return;
  }
  state.bulkBusy = true;
  renderBulkBar();
  let updated = 0;
  let skipped = 0;
  try {
    /* One request per 400 ids keeps the URL well under the server limit and
       turns a 500-game selection into two round trips, not 500. */
    for (let start = 0; start < ids.length; start += 400) {
      const params = new URLSearchParams(patch);
      params.set('ids', ids.slice(start, start + 400).join(','));
      const data = await api(`/api/games/bulk-user?${queryString(params)}`,
        { method: 'POST' });
      updated += data.updated || 0;
      skipped += data.skipped || 0;
    }
    toast(`Updated ${updated.toLocaleString(UI_LOCALE)} ` +
      `${updated === 1 ? 'game' : 'games'}` +
      (skipped ? ` · ${skipped} skipped` : ''), skipped ? '' : 'success');
  } catch (error) {
    toast(error.message, 'error');
  } finally {
    state.bulkBusy = false;
    renderBulkBar();
  }
  await loadGames(true);
  await refreshCounts();
}

function renderBulkBar() {
  const bar = $('#bulk-bar');
  if (!bar) return;
  if (!state.selectMode) {
    bar.classList.add('hidden');
    bar.replaceChildren();
    return;
  }
  bar.classList.remove('hidden');
  bar.replaceChildren();
  const count = state.selected.size;
  bar.append(el('strong', 'bulk-count',
    state.bulkBusy ? 'Updating…' : count ? `${count} selected` : 'Select games'));

  const selectLoaded = btn('btn tiny ghost', 'Select loaded');
  selectLoaded.addEventListener('click', () => {
    for (const game of state.games) state.selected.add(game.id);
    state.lastSelectedIndex = -1;
    renderGrid();
    renderBulkBar();
  });

  let selectAll = null;
  if (state.total > 0 && count < state.total) {
    selectAll = btn('btn tiny ghost',
      `Select all ${state.total.toLocaleString(UI_LOCALE)}`);
    selectAll.addEventListener('click', selectAllMatching);
  }

  const clear = btn('btn tiny ghost', 'Clear');
  clear.disabled = !count;
  clear.addEventListener('click', () => {
    state.selected.clear();
    state.lastSelectedIndex = -1;
    renderGrid();
    renderBulkBar();
  });

  const favorite = btn('btn tiny ghost', '★ Favorite');
  favorite.disabled = !count;
  favorite.addEventListener('click', () => bulkUser({ favorite: 1 }));

  const unfavorite = btn('btn tiny ghost', 'Unfavorite');
  unfavorite.disabled = !count;
  unfavorite.addEventListener('click', () => bulkUser({ favorite: 0 }));

  const status = el('select', 'bulk-status');
  const placeholder = el('option', '', 'Set status…');
  placeholder.value = '';
  status.append(placeholder);
  for (const [value, label] of Object.entries(STATUS_LABELS)) {
    const option = el('option', '', label);
    option.value = value;
    status.append(option);
  }
  status.disabled = !count;
  status.addEventListener('change', async () => {
    if (!status.value) return;
    const value = status.value;
    status.value = '';
    await bulkUser({ status: value });
  });

  const details = btn('btn tiny primary', 'Fill details');
  details.disabled = !count;
  details.addEventListener('click', async () => {
    let games = state.games.filter((game) => state.selected.has(game.id));
    /* Select-all can include games beyond the loaded page; fetch the same
       filter once so the metadata queue sees the whole selection. */
    if (state.selected.size > games.length) {
      try {
        const data = await fetchAllMatching(10000);
        games = data.games.filter((game) => state.selected.has(game.id));
      } catch (error) {
        toast(error.message, 'error');
        return;
      }
    }
    openMetadataQueue(games);
  });

  const done = btn('btn tiny ghost', 'Done');
  done.addEventListener('click', () => setSelectMode(false));

  bar.append(selectLoaded, clear, favorite, unfavorite, status, details, done);
  if (selectAll) bar.insertBefore(selectAll, clear);
  if (state.bulkBusy) {
    for (const control of bar.querySelectorAll('button, select'))
      control.disabled = true;
  }
}

async function updateUser(id, values) {
  const params = new URLSearchParams();
  for (const [key, value] of Object.entries(values)) params.set(key, value);
  return api(`/api/games/${id}/user?${queryString(params)}`, { method: 'POST' });
}

async function toggleFavorite(game) {
  const next = !game.favorite;
  try {
    await updateUser(game.id, { favorite: next ? 1 : 0 });
    game.favorite = next;
    const row = state.games.find((item) => item.id === game.id);
    if (row) row.favorite = next;
    updateCardFavorite(game);
    refreshCounts();
    if (state.page === 'home') renderHome();
    else if (state.filters.favorite) loadGames(true);
    toast(next ? 'Added to favorites' : 'Removed from favorites', 'success');
  } catch (error) {
    toast(error.message, 'error');
  }
}

const LIBRARY_RETURN_KEY = 'crom.library-return';

function rememberLibrary() {
  try {
    sessionStorage.setItem(LIBRARY_RETURN_KEY, JSON.stringify({
      url: window.location.href,
      scroll: window.scrollY,
    }));
  } catch (_) { /* storage can be disabled */ }
}

function restoreLibrary() {
  let saved = null;
  try {
    const raw = sessionStorage.getItem(LIBRARY_RETURN_KEY);
    if (raw) {
      saved = JSON.parse(raw);
      sessionStorage.removeItem(LIBRARY_RETURN_KEY);
    }
  } catch (_) {
    try { sessionStorage.removeItem(LIBRARY_RETURN_KEY); } catch (_) { /* ignore */ }
  }
  if (!saved) return null;
  return { scroll: Number(saved.scroll) || 0 };
}

function playGame(game) {
  rememberLibrary();
  window.location.assign(`/game/${game.id}`);
}

/* ---------- page-level ROM drop ---------- */

/* The upload dialog has its own dropzone, but dropping a file anywhere else
   on the library should work too. A counter keeps the overlay from flickering
   as the pointer crosses child elements. */
function bindDropUpload() {
  const overlay = $('#drop-overlay');
  if (!overlay) return;
  let depth = 0;
  const hasFiles = (event) =>
    Boolean(event.dataTransfer) &&
    Array.from(event.dataTransfer.types || []).includes('Files');
  const modalOpen = () => Boolean($('#modal-root .modal'));
  const reset = () => {
    depth = 0;
    overlay.classList.add('hidden');
  };
  document.addEventListener('dragenter', (event) => {
    if (!hasFiles(event) || modalOpen() || !state.config.writes) return;
    event.preventDefault();
    depth += 1;
    overlay.classList.remove('hidden');
  });
  document.addEventListener('dragover', (event) => {
    if (!hasFiles(event)) return;
    event.preventDefault();
  });
  document.addEventListener('dragleave', (event) => {
    if (!hasFiles(event)) return;
    depth = Math.max(0, depth - 1);
    if (!depth) overlay.classList.add('hidden');
  });
  document.addEventListener('drop', (event) => {
    if (!hasFiles(event)) return;
    event.preventDefault();
    reset();
    if (modalOpen() || !state.config.writes) return;
    const file = event.dataTransfer.files && event.dataTransfer.files[0];
    if (file) openUpload(file);
  });
  window.addEventListener('blur', reset);
  window.addEventListener('dragend', reset);
}

/* ---------- upload modal ---------- */

let modalReturnFocus = null;
let activeUpload = null;

function openModal(node, trigger) {
  const wrap = el('div', 'modal-wrap');
  wrap.setAttribute('role', 'dialog');
  wrap.setAttribute('aria-modal', 'true');
  const heading = node.querySelector('h2');
  if (heading) {
    if (!heading.id) heading.id = 'modal-title';
    wrap.setAttribute('aria-labelledby', heading.id);
  }
  wrap.append(node);
  wrap.addEventListener('click', (event) => {
    if (event.target === wrap) closeModal();
  });
  /* Keep Tab inside the dialog. */
  wrap.addEventListener('keydown', (event) => {
    if (event.key !== 'Tab') return;
    const focusable = Array.from(
      wrap.querySelectorAll(
        'button, [href], input, select, textarea, [tabindex]:not([tabindex="-1"])',
      ),
    ).filter((item) => !item.disabled && item.offsetParent !== null);
    if (!focusable.length) return;
    const first = focusable[0];
    const last = focusable[focusable.length - 1];
    if (event.shiftKey && document.activeElement === first) {
      event.preventDefault();
      last.focus();
    } else if (!event.shiftKey && document.activeElement === last) {
      event.preventDefault();
      first.focus();
    }
  });
  /* Callers that open a dialog from a menu must pass the trigger: the menu
     closes on the same click, before an async handler gets here. */
  modalReturnFocus = trigger || document.activeElement;
  $('#modal-root').replaceChildren(wrap);
  const preferred =
    wrap.querySelector('input:not([type="file"]), select, textarea') ||
    wrap.querySelector('button.primary') ||
    wrap.querySelector('button') ||
    wrap;
  if (preferred === wrap) wrap.tabIndex = -1;
  preferred.focus();
}

function closeModal() {
  if (activeUpload) {
    const upload = activeUpload;
    activeUpload = null;
    upload.abort();
  }
  $('#modal-root').replaceChildren();
  const target = modalReturnFocus;
  modalReturnFocus = null;
  if (!target || !target.isConnected) return;
  /* A closed <details> still reports a client rect here, so ask the engine
     whether the element is actually visible before focusing it. */
  const visible = typeof target.checkVisibility === 'function'
    ? target.checkVisibility()
    : target.getClientRects().length > 0;
  if (visible) {
    target.focus();
    return;
  }
  /* The trigger was inside a menu that closed with the dialog; put focus
     back on the menu button rather than dropping it on the body. */
  const menu = target.closest('details');
  menu?.querySelector('summary')?.focus();
}

/* Shared dialog chrome: titled header, close button and body. Callers fill
   the body and, unless footer is false, the returned foot. */
function modalShell(title, subtitle, options = {}) {
  const { className = '', footer = true, onClose = closeModal } = options;
  const modal = el('div', className ? `modal ${className}` : 'modal');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', title));
  if (subtitle) headText.append(el('p', '', subtitle));
  head.append(headText);
  const close = btn('icon-btn', '×', onClose);
  close.setAttribute('aria-label', 'Close');
  head.append(close);
  const body = el('div', 'modal-body');
  const foot = el('div', 'modal-foot');
  modal.append(head, body);
  if (footer) modal.append(foot);
  return { modal, body, foot, close };
}

function modalButtons(foot, primaryLabel, options = {}) {
  const {
    cancelLabel = 'Cancel',
    cancelClass = 'btn ghost',
    primaryClass = 'btn primary',
    onCancel = closeModal,
  } = options;
  const cancel = btn(cancelClass, cancelLabel, onCancel);
  const primary = btn(primaryClass, primaryLabel);
  foot.append(cancel, primary);
  return { cancel, primary };
}

/* Promise-based replacement for window.confirm: same focus trap and chrome
   as every other dialog, and a danger tone for destructive actions. */
function confirmAction({
  title = 'Confirm',
  message = '',
  confirmLabel = 'Confirm',
  danger = false,
} = {}) {
  return new Promise((resolve) => {
    const previous = document.activeElement;
    let settled = false;
    const { modal, foot } = modalShell(title, message, {
      onClose: () => finish(false),
    });
    const wrap = el('div', 'modal-wrap');
    wrap.setAttribute('role', 'dialog');
    wrap.setAttribute('aria-modal', 'true');
    const heading = modal.querySelector('h2');
    if (heading) {
      if (!heading.id) heading.id = 'confirm-title';
      wrap.setAttribute('aria-labelledby', heading.id);
    }
    const cancel = btn('btn ghost', 'Cancel', () => finish(false));
    const confirm = btn(`btn ${danger ? 'danger' : 'primary'}`, confirmLabel,
      () => finish(true));
    foot.append(cancel, confirm);
    wrap.append(modal);
    /* Overlay the current modal instead of replacing it, so a confirmation
       opened from Manage libraries leaves that dialog behind it. */
    document.body.append(wrap);

    const finish = (value) => {
      if (settled) return;
      settled = true;
      document.removeEventListener('keydown', onKey, true);
      wrap.remove();
      if (previous && previous.isConnected) {
        previous.focus();
      } else {
        const fallback = document.querySelector(
          '#modal-root .modal-wrap button, #modal-root .modal-wrap [href]');
        fallback?.focus();
      }
      resolve(value);
    };
    const onKey = (event) => {
      if (event.key === 'Escape') {
        event.preventDefault();
        event.stopPropagation();
        finish(false);
        return;
      }
      if (event.key !== 'Tab') return;
      const focusable = Array.from(wrap.querySelectorAll(
        'button, [href], input, select, textarea, [tabindex]:not([tabindex="-1"])',
      )).filter((node) => !node.disabled && node.offsetParent !== null);
      if (!focusable.length) return;
      const first = focusable[0];
      const last = focusable[focusable.length - 1];
      if (event.shiftKey && document.activeElement === first) {
        event.preventDefault();
        last.focus();
      } else if (!event.shiftKey && document.activeElement === last) {
        event.preventDefault();
        first.focus();
      }
    };
    wrap.addEventListener('click', (event) => {
      if (event.target === wrap) finish(false);
    });
    document.addEventListener('keydown', onKey, true);
    confirm.focus();
  });
}

function requireWrites() {
  if (state.config.writes) return true;
  toast('Writes are restricted to the server machine. Enable CROM_PASSWORD or --allow-remote-writes.', 'error');
  return false;
}

function fileExtension(name) {
  const lower = String(name || '').toLowerCase();
  if (lower.endsWith('.p8.png'))
    return '.p8.png';
  const dot = lower.lastIndexOf('.');
  return dot >= 0 ? lower.slice(dot) : '';
}

async function sniffDiscPlatform(file) {
  try {
    const buffer = await file.slice(0, 1024 * 1024).arrayBuffer();
    const text = new TextDecoder('iso-8859-1').decode(new Uint8Array(buffer));
    if (text.includes('PSP_GAME'))
      return 'psp';
    if (text.includes('BOOT2'))
      return 'ps2';
    if (text.includes('SYSTEM.CNF'))
      return 'psx';
    if (text.includes('SEGA SEGASATURN'))
      return 'saturn';
    if (text.includes('SEGA SEGAKATANA'))
      return 'dreamcast';
  } catch (_) { /* content sniffing is best-effort */ }
  return null;
}

async function detectPlatformForFile(file) {
  const extension = fileExtension(file.name);
  const candidates = state.extensionMap.get(extension) || [];
  if (candidates.length === 1)
    return { platform: candidates[0], reason: extension };
  if (extension === '.iso' || extension === '.bin' || extension === '.img') {
    const slug = await sniffDiscPlatform(file);
    const platform = slug && state.platforms.find((entry) => entry.slug === slug);
    if (platform)
      return { platform, reason: 'disc contents' };
  }
  return null;
}

function openUpload(initialFile = null) {
  if (!requireWrites()) return;
  if (!state.libraries.length) {
    toast('Add a library first', 'error');
    openManage();
    return;
  }
  const { modal, body, foot } = modalShell(
    'Upload a game',
    'The file is written into the matching platform folder and indexed immediately.',
  );

  const options = state.platforms.slice().sort((a, b) => {
    if ((b.count > 0) - (a.count > 0)) return (b.count > 0) - (a.count > 0);
    return a.name.localeCompare(b.name);
  });
  const platformSelect = selectBox('Platform',
    options.map((platform) => [
      platform.slug,
      `${platform.name}${platform.count ? ` (${platform.count})` : ''}`,
    ]),
    state.filters.platform,
  );
  const detectNote = el('small', 'upload-detect', '');
  body.append(fieldRow('Platform', platformSelect, detectNote));

  let librarySelect = null;
  if (state.libraries.length > 1) {
    librarySelect = selectBox('Library',
      state.libraries.map((library) => [
        library.id, `${library.name} — ${library.path}`,
      ]),
    );
    body.append(fieldRow('Library', librarySelect));
  }

  const drop = el('label', 'dropzone');
  const input = el('input');
  input.type = 'file';
  drop.append(input);
  drop.append(el('strong', '', 'Choose a ROM file'));
  drop.append(el('small', '', 'or drop it here · .zip, .nes, .sfc, .gba, .iso, .chd …'));
  const fileName = el('span', 'file-name', '');
  drop.append(fileName);
  body.append(drop);

  let selectedFile = null;
  let detectToken = 0;
  async function chooseFile(file) {
    selectedFile = file || null;
    const token = ++detectToken;
    if (!file) {
      fileName.textContent = '';
      detectNote.textContent = '';
      detectNote.classList.remove('ok');
      submit.disabled = true;
      return;
    }
    fileName.textContent = `${file.name} · ${formatSize(file.size)}`;
    detectNote.textContent = 'Detecting system…';
    detectNote.classList.remove('ok');
    submit.disabled = true;
    let detected = null;
    try {
      detected = await detectPlatformForFile(file);
    } catch (_) { /* detection is best-effort */ }
    if (token !== detectToken)
      return;
    if (detected) {
      platformSelect.value = detected.platform.slug;
      detectNote.textContent = `Detected ${detected.platform.name} (${detected.reason})`;
      detectNote.classList.add('ok');
    } else {
      detectNote.textContent = 'Could not detect the system — choose one above.';
    }
    submit.disabled = !selectedFile;
  }
  platformSelect.addEventListener('change', () => {
    if (!selectedFile) return;
    const chosen = state.platforms.find((entry) => entry.slug === platformSelect.value);
    detectNote.textContent = chosen ? `Using ${chosen.name}` : '';
    detectNote.classList.remove('ok');
  });
  input.addEventListener('change', () => chooseFile(input.files && input.files[0]));
  drop.addEventListener('dragover', (event) => { event.preventDefault(); drop.classList.add('dragover'); });
  drop.addEventListener('dragleave', () => drop.classList.remove('dragover'));
  drop.addEventListener('drop', (event) => {
    event.preventDefault();
    drop.classList.remove('dragover');
    chooseFile(event.dataTransfer.files && event.dataTransfer.files[0]);
  });

  const overwriteRow = el('label', 'check-row');
  const overwrite = el('input');
  overwrite.type = 'checkbox';
  overwriteRow.append(overwrite, document.createTextNode('Replace the file if it already exists'));
  body.append(overwriteRow);

  const progress = el('div', 'progress hidden');
  const progressBar = el('div');
  progress.append(progressBar);
  body.append(progress);

  const { primary: submit } = modalButtons(foot, 'Upload', {
    onCancel: () => {
      if (activeUpload) activeUpload.abort();
      else closeModal();
    },
  });
  submit.disabled = true;

  submit.addEventListener('click', () => {
    if (!selectedFile) { toast('Choose a file first', 'error'); return; }
    const params = new URLSearchParams({
      platform: platformSelect.value,
      filename: selectedFile.name,
    });
    if (librarySelect) params.set('library', librarySelect.value);
    if (overwrite.checked) params.set('overwrite', '1');
    const xhr = new XMLHttpRequest();
    xhr.open('POST', `/api/upload?${queryString(params)}`);
    activeUpload = xhr;
    xhr.upload.addEventListener('progress', (event) => {
      if (!event.lengthComputable) return;
      progress.classList.remove('hidden');
      progressBar.style.width = `${Math.round((event.loaded / event.total) * 100)}%`;
    });
    submit.disabled = true;
    submit.textContent = 'Uploading…';
    xhr.addEventListener('load', () => {
      activeUpload = null;
      submit.disabled = false;
      submit.textContent = 'Upload';
      let data = null;
      try { data = JSON.parse(xhr.responseText); } catch (_) {}
      if (xhr.status >= 200 && xhr.status < 300) {
        toast(data && data.scanned ? `Uploaded — ${data.games} games indexed` : 'Upload complete', 'success');
        closeModal();
        refreshCounts();
        loadGames(true);
      } else {
        toast((data && data.error) || `Upload failed (${xhr.status})`, 'error');
      }
    });
    xhr.addEventListener('error', () => {
      activeUpload = null;
      submit.disabled = false;
      submit.textContent = 'Upload';
      toast('Upload failed', 'error');
    });
    xhr.addEventListener('abort', () => {
      activeUpload = null;
      submit.disabled = false;
      submit.textContent = 'Upload';
      progress.classList.add('hidden');
      progressBar.style.width = '0%';
      toast('Upload cancelled');
    });
    xhr.send(selectedFile);
  });

  if (initialFile) chooseFile(initialFile);
  openModal(modal);
}

/* ---------- metadata editor ---------- */

function imageExtension(name) {
  const extension = String(name || '').split('.').pop().toLowerCase();
  if (extension === 'jpeg') return 'jpg';
  return ['png', 'jpg', 'webp', 'gif'].includes(extension) ? extension : 'png';
}

function textField(label, value, placeholder = '') {
  const input = el('input');
  input.type = 'text';
  input.value = value || '';
  if (placeholder) input.placeholder = placeholder;
  return { row: fieldRow(label, input), input };
}

function selectBox(ariaLabel, entries, selected) {
  const select = el('select');
  select.setAttribute('aria-label', ariaLabel);
  for (const [value, text] of entries) {
    const option = el('option', '', text);
    option.value = String(value);
    option.selected = String(value) === String(selected);
    select.append(option);
  }
  return select;
}

/* One picker for cover art and screenshots: preview, file choice, libretro
   lookup and a status line. Keeps the pending blob and object URL in sync. */
function artField(game, options) {
  const {
    kind,
    title,
    emptyLabel,
    hint,
    fallback,
    fetchStatus,
    disabledTitle,
    isCurrent,
    fetchArt,
    matchLabel = (art) => `Matched ${art.name}`,
  } = options;

  const row = el('div', 'cover-edit');
  const preview = el('div', 'cover-preview');
  const image = el('img');
  image.alt = '';
  image.style.display = 'none';
  const empty = el('span', '', emptyLabel);
  preview.append(image, empty);
  row.append(preview);

  let objectUrl = null;
  function show(url, isObjectUrl = false) {
    if (objectUrl && objectUrl !== url) {
      URL.revokeObjectURL(objectUrl);
      objectUrl = null;
    }
    if (!url) {
      image.style.display = 'none';
      image.removeAttribute('src');
      empty.style.display = '';
      return;
    }
    if (isObjectUrl) objectUrl = url;
    image.src = url;
    image.style.display = '';
    empty.style.display = 'none';
  }
  if (isCurrent) {
    image.src = artUrl(game, kind);
    image.style.display = '';
    empty.style.display = 'none';
  }

  const controls = el('div', 'cover-controls');
  controls.append(el('small', '', title));
  const buttons = el('div', 'cover-row');
  const choose = btn('btn tiny ghost', 'Choose image');
  const fetch = btn('btn tiny ghost', 'Fetch from libretro');
  fetch.disabled = !LIBRETRO_REPOS[game.platform];
  if (fetch.disabled) fetch.title = disabledTitle;
  buttons.append(choose, fetch);
  controls.append(buttons);
  const status = el('small', 'cover-status',
    LIBRETRO_REPOS[game.platform] ? hint : fallback);
  const input = el('input');
  input.type = 'file';
  input.accept = 'image/png,image/jpeg,image/webp,image/gif';
  input.className = 'hidden';
  controls.append(status, input);
  row.append(controls);

  const field = {
    row,
    pending: null,
    dispose() {
      if (objectUrl) URL.revokeObjectURL(objectUrl);
      objectUrl = null;
    },
  };

  choose.addEventListener('click', () => input.click());
  input.addEventListener('change', () => {
    const file = input.files && input.files[0];
    if (!file) return;
    if (!file.type.startsWith('image/')) {
      toast('Choose an image file', 'error');
      return;
    }
    field.pending = { blob: file, extension: imageExtension(file.name) };
    show(URL.createObjectURL(file), true);
    status.textContent = `${file.name} · ready to save`;
  });
  fetch.addEventListener('click', async () => {
    fetch.disabled = true;
    const label = fetch.textContent;
    fetch.textContent = 'Fetching…';
    status.textContent = fetchStatus;
    try {
      const art = await fetchArt();
      field.pending = { blob: art.blob, extension: art.extension };
      show(URL.createObjectURL(art.blob), true);
      status.textContent = matchLabel(art);
    } catch (error) {
      status.textContent = error.message;
      toast(error.message, 'error');
    } finally {
      fetch.disabled = !LIBRETRO_REPOS[game.platform];
      fetch.textContent = label;
    }
  });

  return field;
}

function openMetadataEditor(game) {
  if (!requireWrites()) return;

  const { modal, body, foot, close } = modalShell(
    'Edit metadata',
    'Saved to the ROM folder as gamelist.xml, so it survives rescans.',
    { className: 'editor', onClose: null },
  );

  const cover = artField(game, {
    kind: 'box',
    title: 'Cover art',
    emptyLabel: 'No cover',
    hint: 'Uses the libretro-thumbnails project. No account or API key needed.',
    fallback: 'Upload an image or place artwork next to the ROM.',
    fetchStatus: 'Looking through libretro box art…',
    disabledTitle: 'No cover source for this console yet',
    isCurrent: Boolean(game.art && game.art.box),
    fetchArt: () => fetchCoverArt(game),
  });
  const shot = artField(game, {
    kind: 'screenshot',
    title: 'Screenshot',
    emptyLabel: 'No screenshot',
    hint: 'In-game snap from libretro-thumbnails; a title screen is used when no snap exists.',
    fallback: 'Upload an image or place a screenshot next to the ROM.',
    fetchStatus: 'Looking through libretro screenshots…',
    disabledTitle: 'No screenshot source for this console yet',
    isCurrent: Boolean(game.art && game.art.screenshot),
    fetchArt: () => fetchLibretroArt(game, 'screenshot'),
    matchLabel: (art) => art.sourceKind === 'title'
      ? `Matched title screen ${art.name}`
      : `Matched ${art.name}`,
  });
  body.append(cover.row, shot.row);

  function discard() {
    cover.dispose();
    shot.dispose();
    closeModal();
  }
  close.addEventListener('click', discard);

  const autoBar = el('div', 'auto-bar');
  const autoButton = btn('btn tiny ghost', '✦ Auto-fill details');
  const autoStatus = el('small', 'auto-status',
    'Suggests a release date, companies, genre and description. Only empty fields are filled.');
  autoBar.append(autoButton, autoStatus);
  body.append(autoBar);

  const titleField = textField('Title', game.title);
  body.append(titleField.row);

  const consoleSelect = selectBox('Console',
    state.platforms
      .slice()
      .sort((a, b) => a.name.localeCompare(b.name))
      .map((platform) => [platform.slug, platform.name]),
    game.platform,
  );

  const dateField = textField('Release date', game.releaseDate, '1996-08-01 or 1996');
  const regionField = textField('Region', game.region, 'USA, Europe, Japan…');
  const splitOne = el('div', 'form-split three');
  splitOne.append(fieldRow('Console', consoleSelect), dateField.row, regionField.row);
  body.append(splitOne);

  const developerField = textField('Developer', game.developer);
  const publisherField = textField('Publisher', game.publisher);
  const splitTwo = el('div', 'form-split');
  splitTwo.append(developerField.row, publisherField.row);
  body.append(splitTwo);

  const genreField = textField('Genre', game.genre);
  const playersField = textField('Players', game.players, '1, 2, 1-4…');
  const ratingField = textField('Rating (0–10)', game.rating === null || game.rating === undefined ? '' : String(game.rating));
  const splitThree = el('div', 'form-split three');
  splitThree.append(genreField.row, playersField.row, ratingField.row);
  body.append(splitThree);

  const descriptionField = el('div', 'form-row');
  descriptionField.append(el('label', '', 'Description'));
  const description = el('textarea');
  description.value = game.description || '';
  description.rows = 4;
  description.placeholder = 'What is this game about?';
  descriptionField.append(description);
  body.append(descriptionField);

  autoButton.addEventListener('click', async () => {
    autoButton.disabled = true;
    autoButton.textContent = 'Looking up…';
    autoStatus.textContent = 'Searching Wikipedia and Wikidata…';
    const filled = [];
    try {
      const proposal = await lookupMetadataProposal(game);
      const fields = proposal.fields;
      if (fields.title) {
        titleField.input.value = fields.title;
        filled.push('title');
      }
      if (fields.release_date && !dateField.input.value) {
        dateField.input.value = fields.release_date;
        filled.push('release date');
      }
      if (fields.developer && !developerField.input.value) {
        developerField.input.value = fields.developer;
        filled.push('developer');
      }
      if (fields.publisher && !publisherField.input.value) {
        publisherField.input.value = fields.publisher;
        filled.push('publisher');
      }
      if (fields.genre && !genreField.input.value) {
        genreField.input.value = fields.genre;
        filled.push('genre');
      }
      if (fields.description && !description.value.trim()) {
        description.value = fields.description;
        filled.push('description');
      }
      if (filled.length) {
        const caution = proposal.confidence === 'high'
          ? ' Review the text, then save.'
          : ' This is not a high-confidence match, so double-check it before saving.';
        autoStatus.textContent = `Filled ${filled.join(', ')}.${caution}`;
      } else if (proposal.error) {
        autoStatus.textContent = proposal.error;
      } else {
        autoStatus.textContent = 'No extra details found. Enter them by hand if you like.';
      }
    } catch (error) {
      autoStatus.textContent = error.name === 'AbortError'
        ? 'Lookup took too long. Try again.'
        : error.message;
    } finally {
      autoButton.disabled = false;
      autoButton.textContent = '✦ Auto-fill details';
    }
  });

  const { primary: save } = modalButtons(foot, 'Save metadata', {
    onCancel: discard,
  });

  save.addEventListener('click', async () => {
    const title = titleField.input.value.trim();
    if (!title) {
      toast('A title is required', 'error');
      titleField.input.focus();
      return;
    }
    save.disabled = true;
    save.textContent = 'Saving…';
    try {
      const params = new URLSearchParams();
      params.set('title', title);
      params.set('platform', consoleSelect.value);
      params.set('release_date', dateField.input.value.trim());
      params.set('region', regionField.input.value.trim());
      params.set('developer', developerField.input.value.trim());
      params.set('publisher', publisherField.input.value.trim());
      params.set('genre', genreField.input.value.trim());
      params.set('players', playersField.input.value.trim());
      params.set('rating', ratingField.input.value.trim());
      params.set('description', description.value.trim());
      const query = queryString(params);
      if (query.length > 6000) {
        toast('These fields are too long to save at once. Shorten the description and try again.', 'error');
        return;
      }
      await api(`/api/games/${game.id}/metadata?${query}`, {
        method: 'POST',
      });
      for (const [kind, field] of [['box', cover], ['screenshot', shot]]) {
        const pending = field.pending;
        if (!pending) continue;
        const response = await fetch(
          `/api/games/${game.id}/art?kind=${kind}&ext=${encodeURIComponent(pending.extension)}`,
          { method: 'POST', body: pending.blob, credentials: 'same-origin' },
        );
        if (!response.ok) {
          let data = null;
          try { data = await response.json(); } catch (_) { /* ignore */ }
          throw new Error((data && data.error) || `Artwork upload failed (${response.status})`);
        }
        state.artStamp = Date.now();
      }
      const hadArt = Boolean(cover.pending || shot.pending);
      cover.dispose();
      shot.dispose();
      closeModal();
      toast(hadArt ? 'Metadata and artwork saved' : 'Metadata saved', 'success');
      await loadGames(true);
      await refreshCounts();
    } catch (error) {
      toast(error.message, 'error');
    } finally {
      save.disabled = false;
      save.textContent = 'Save metadata';
    }
  });

  openModal(modal);
}

/* ---------- bulk artwork ---------- */

async function fetchMissingArtwork() {
  if (!requireWrites()) return;
  let games = [];
  try {
    games = await fetchAllGames();
  } catch (error) {
    toast(error.message, 'error');
    return;
  }
  const missing = [];
  for (const game of games) {
    if (!LIBRETRO_REPOS[game.platform]) continue;
    const kinds = [];
    if (!(game.art && game.art.box)) kinds.push('box');
    if (!(game.art && game.art.screenshot)) kinds.push('screenshot');
    if (kinds.length) missing.push({ game, kinds });
  }
  if (!missing.length) {
    toast('Every game either has box art and a screenshot, or uses a console without a libretro source.',
      'success');
    return;
  }
  const imageCount = missing.reduce((sum, entry) => sum + entry.kinds.length, 0);
  const proceed = await confirmAction({
    title: 'Fetch missing artwork',
    message: `Fetch ${imageCount} missing image${imageCount === 1 ? '' : 's'} ` +
      `for ${missing.length} game${missing.length === 1 ? '' : 's'}? ` +
      'This queries libretro-thumbnails on GitHub.',
    confirmLabel: 'Fetch',
  });
  if (!proceed) return;

  const { modal, body } = modalShell(
    'Fetching artwork',
    `Matching ${imageCount} image${imageCount === 1 ? '' : 's'} across ${missing.length} game${missing.length === 1 ? '' : 's'} against libretro-thumbnails.`,
    { footer: false },
  );

  const status = el('p', 'scrape-status', 'Starting…');
  const progress = el('div', 'progress');
  const bar = el('div');
  progress.append(bar);
  const log = el('div', 'scrape-log');
  body.append(status, progress, log);
  openModal(modal);

  let covers = 0;
  let screenshots = 0;
  let skipped = 0;
  for (let index = 0; index < missing.length; index++) {
    const { game, kinds } = missing[index];
    status.textContent = `${index + 1} / ${missing.length} · ${game.title}`;
    for (const kind of kinds) {
      try {
        const art = await fetchLibretroArt(game, kind);
        const response = await fetch(
          `/api/games/${game.id}/art?kind=${kind}&ext=${encodeURIComponent(art.extension)}`,
          { method: 'POST', body: art.blob, credentials: 'same-origin' },
        );
        if (!response.ok) throw new Error(`Upload failed (${response.status})`);
        if (kind === 'box') covers++;
        else screenshots++;
        const label = kind === 'box'
          ? 'cover'
          : (art.sourceKind === 'title' ? 'title screen' : 'screenshot');
        log.prepend(el('div', 'scrape-row ok', `${game.title} — ${label} ${art.name}`));
      } catch (error) {
        skipped++;
        log.prepend(el('div', 'scrape-row missed', `${game.title} (${kind}) — ${error.message}`));
      }
      if (log.childElementCount > 40) log.lastElementChild?.remove();
      await new Promise((resolve) => setTimeout(resolve, 120));
    }
    bar.style.width = `${Math.round(((index + 1) / missing.length) * 100)}%`;
  }
  status.textContent = `Done — added ${covers} cover${covers === 1 ? '' : 's'} and ` +
    `${screenshots} screenshot${screenshots === 1 ? '' : 's'}` +
    (skipped ? `, ${skipped} not matched` : '');
  toast(`Added ${covers} cover${covers === 1 ? '' : 's'} and ${screenshots} screenshot${screenshots === 1 ? '' : 's'}`,
    'success');
  if (covers || screenshots) {
    state.artStamp = Date.now();
    await loadGames(true);
    await refreshCounts();
  }
}

/* ---------- bulk metadata queue ---------- */

function needsMetadata(game) {
  return !game.releaseDate || !game.description || !game.developer ||
    !game.publisher || !game.genre ||
    /\s\([^)]*\)\s*$/.test(game.title || '');
}

function proposalConfidence(details) {
  if (!details) return 'low';
  if (details.exact && details.platformMatched) return 'high';
  if (details.exact || details.platformMatched) return 'medium';
  return 'low';
}

async function lookupMetadataProposal(game) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), 15000);
  try {
    const candidates = lookupTitleCandidates(game.title);
    let details = null;
    let lookupError = '';
    for (const candidate of candidates) {
      try {
        details = await fetchWikidataDetails(game, controller.signal, candidate);
      } catch (error) {
        if (error.name === 'AbortError') throw error;
        lookupError = error.message || '';
        details = null;
        break;
      }
      if (details) break;
    }

    /* Prefer the Wikipedia article Wikidata points at. Falling back to the
       title alone is safe because fetchWikipediaSummary rejects non-games. */
    const summaryTitle = details && details.articleTitle
      ? details.articleTitle
      : candidates[0];
    const summary = await fetchWikipediaSummary(summaryTitle, controller.signal);

    const fields = {};
    if (details) {
      const current = game.title || '';
      if (details.title && current === game.title &&
          /\s\([^)]*\)\s*$/.test(current) && current !== details.title)
        fields.title = details.title;
      if (!game.releaseDate && details.releaseDate)
        fields.release_date = details.releaseDate;
      if (!game.developer && details.developer)
        fields.developer = details.developer;
      if (!game.publisher && details.publisher)
        fields.publisher = details.publisher;
      if (!game.genre && details.genre)
        fields.genre = details.genre;
    }
    if (!game.description && summary)
      fields.description = summary.extract;
    return {
      game,
      fields,
      confidence: proposalConfidence(details),
      error: lookupError,
    };
  } finally {
    clearTimeout(timer);
  }
}

function proposalSummary(fields) {
  return [
    fields.release_date && `Released ${fields.release_date}`,
    fields.developer && `by ${fields.developer}`,
    fields.publisher && `published by ${fields.publisher}`,
    fields.genre,
  ].filter(Boolean).join(' · ');
}

async function openMetadataQueue(games) {
  if (!requireWrites()) return;
  const pending = games.filter(needsMetadata);
  if (!pending.length) {
    toast('Selected games already have full metadata', 'success');
    return;
  }
  /* Keep a single run polite and bounded; large libraries should be done in
     batches with selection mode. */
  const MAX_LOOKUPS = 200;
  const candidates = pending.slice(0, MAX_LOOKUPS);
  const truncated = pending.length > candidates.length;

  let stopped = false;
  const stop = () => {
    stopped = true;
    closeModal();
  };
  const { modal, body, foot } = modalShell(
    'Fill metadata',
    `Looking up ${candidates.length} game${candidates.length === 1 ? '' : 's'} on Wikidata and Wikipedia.` +
      (truncated ? ` ${pending.length - candidates.length} more can be done in another batch.` : ''),
    { className: 'wide', onClose: stop },
  );

  const status = el('p', 'scrape-status', 'Starting…');
  const progress = el('div', 'progress');
  const bar = el('div');
  progress.append(bar);
  body.append(status, progress);
  const results = el('div', 'queue-results');
  body.append(results);

  const { primary: apply } = modalButtons(foot, 'Apply', {
    cancelLabel: 'Close',
    onCancel: stop,
  });
  apply.disabled = true;
  openModal(modal);

  const proposals = [];
  for (let index = 0; index < candidates.length; index++) {
    if (stopped) return;
    const game = candidates[index];
    status.textContent = `Looking up ${index + 1} / ${candidates.length} · ${game.title}`;
    try {
      proposals.push(await lookupMetadataProposal(game));
    } catch (_) {
      proposals.push({ game, fields: {}, confidence: 'low', error: '' });
    }
    bar.style.width = `${Math.round(((index + 1) / candidates.length) * 100)}%`;
    if (index + 1 < candidates.length)
      await new Promise((resolve) => setTimeout(resolve, 120));
  }
  if (stopped) return;

  const useful = proposals.filter((proposal) =>
    Object.keys(proposal.fields).length > 0);
  if (!useful.length) {
    status.textContent = 'No new details were found. The games may already be complete or need a manual edit.';
    progress.classList.add('hidden');
    apply.disabled = true;
    apply.textContent = 'Nothing to apply';
    return;
  }

  status.textContent = `${useful.length} of ${candidates.length} games have suggestions. Untick anything that looks wrong.`;
  progress.classList.add('hidden');

  const rows = [];
  for (const proposal of proposals) {
    const { game, fields, confidence } = proposal;
    const hasFields = Object.keys(fields).length > 0;
    const row = el('label', `queue-row${hasFields ? '' : ' empty'}`);
    const check = el('input');
    check.type = 'checkbox';
    check.disabled = !hasFields;
    /* Medium matches are plausible but not certain; make the user opt in. */
    check.checked = hasFields && confidence === 'high';
    row.append(check);

    const main = el('div', 'queue-main');
    const titleLine = el('strong', '', fields.title || game.title);
    if (fields.title) titleLine.append(el('small', 'queue-was', ` was “${game.title}”`));
    main.append(titleLine);
    const summary = proposalSummary(fields);
    if (summary) main.append(el('small', 'queue-summary', summary));
    if (fields.description) {
      const desc = el('p', 'queue-desc', fields.description);
      main.append(desc);
    } else if (!hasFields) {
      main.append(el('small', 'queue-summary',
        proposal.error || 'No confident match found — edit this one by hand.'));
    }
    row.append(main);

    const badge = el('span', `queue-badge ${hasFields ? confidence : 'none'}`,
      hasFields ? confidence : 'no match');
    row.append(badge);
    results.append(row);
    if (hasFields) rows.push({ proposal, check });
  }

  const updateApply = () => {
    const count = rows.filter((row) => row.check.checked).length;
    apply.textContent = count ? `Apply ${count} update${count === 1 ? '' : 's'}` : 'Apply';
    apply.disabled = count === 0;
  };
  for (const row of rows) row.check.addEventListener('change', updateApply);
  updateApply();

  apply.addEventListener('click', async () => {
    const chosen = rows.filter((row) => row.check.checked);
    if (!chosen.length) return;
    apply.disabled = true;
    let updated = 0;
    let failed = 0;
    for (let index = 0; index < chosen.length; index++) {
      const { proposal } = chosen[index];
      apply.textContent = `Applying ${index + 1} / ${chosen.length}…`;
      const params = new URLSearchParams();
      for (const [key, value] of Object.entries(proposal.fields))
        if (value) params.set(key, value);
      let query = queryString(params);
      if (query.length > 6000 && params.has('description')) {
        params.delete('description');
        query = queryString(params);
      }
      try {
        await api(`/api/games/${proposal.game.id}/metadata?${query}`, {
          method: 'POST',
        });
        updated++;
      } catch (_) {
        failed++;
      }
      await new Promise((resolve) => setTimeout(resolve, 60));
    }
    closeModal();
    toast(`Updated ${updated} game${updated === 1 ? '' : 's'}${failed ? `, ${failed} failed` : ''}`,
      failed ? 'error' : 'success');
    state.artStamp = Date.now();
    await loadGames(true);
    await refreshCounts();
  });
}

/* ---------- organize a library ---------- */

const ORGANIZE_KINDS = { file: 'file', set: 'disc set', folder: 'folder', metadata: 'metadata' };

async function organizeLibrary(library, button) {
  button.disabled = true;
  try {
    const plan = await api(
      `/api/scan?sort=1&dry_run=1&library=${encodeURIComponent(library.id)}`,
      { method: 'POST' },
    );
    if (!plan.moved) {
      const skipped = (plan.skips || []).length;
      toast(
        skipped
          ? `Nothing to move · ${skipped.toLocaleString(UI_LOCALE)} left in place`
          : 'Everything is already organized',
        skipped ? 'error' : 'success',
      );
      return;
    }
    openOrganizePreview(library, plan);
  } catch (error) {
    toast(error.message, 'error');
  } finally {
    button.disabled = false;
  }
}

function openOrganizePreview(library, plan) {
  const moves = plan.moves || [];
  const skips = plan.skips || [];
  const games = plan.moved || 0;
  const counts = [];
  if (games)
    counts.push(`${games.toLocaleString(UI_LOCALE)} ${games === 1 ? 'game' : 'games'} will move`);
  if (skips.length)
    counts.push(`${skips.length.toLocaleString(UI_LOCALE)} ${skips.length === 1 ? 'item stays' : 'items stay'} in place`);
  const back = () => {
    closeModal();
    openManage();
  };
  const { modal, body, foot } = modalShell(
    'Organize library',
    counts.length ? `${counts.join(' · ')}.` : 'Everything is already in place.',
    { onClose: back },
  );

  const addList = (title, items, render) => {
    if (!items.length) return;
    body.append(el('div', 'section-title', title));
    const list = el('div', 'organize-list');
    for (const item of items.slice(0, 50)) {
      const row = el('div', 'organize-row');
      row.append(el('span', 'organize-kind', render(item).kind));
      const paths = el('div', 'organize-paths');
      paths.append(el('span', 'organize-from', render(item).from));
      if (render(item).to) paths.append(el('span', 'organize-to', render(item).to));
      row.append(paths);
      list.append(row);
    }
    body.append(list);
    if (items.length > 50)
      body.append(el('p', 'rating-note', `and ${(items.length - 50).toLocaleString(UI_LOCALE)} more…`));
  };
  addList('Moves', moves, (move) => ({
    kind: ORGANIZE_KINDS[move.kind] || move.kind,
    from: move.from,
    to: `→ ${move.to}`,
  }));
  addList('Left in place', skips, (skip) => ({
    kind: 'skip',
    from: skip.path,
    to: skip.reason,
  }));

  const { cancel, primary: confirmMove } = modalButtons(foot, 'Move files', {
    cancelLabel: 'Cancel',
    cancelClass: 'btn tiny',
    primaryClass: 'btn tiny primary',
    onCancel: back,
  });
  confirmMove.addEventListener('click', async () => {
    confirmMove.disabled = true;
    cancel.disabled = true;
    confirmMove.textContent = 'Moving…';
    try {
      const result = await api(`/api/scan?sort=1&library=${encodeURIComponent(library.id)}`, { method: 'POST' });
      closeModal();
      const moved = result.moved || 0;
      const skipped = result.skipped || 0;
      toast(
        `Moved ${moved.toLocaleString(UI_LOCALE)} ${moved === 1 ? 'game' : 'games'} into platform folders` +
          (skipped ? ` · ${skipped.toLocaleString(UI_LOCALE)} left in place` : ''),
        'success',
      );
      await refreshCounts();
      await loadGames(true);
      openManage();
    } catch (error) {
      confirmMove.disabled = false;
      cancel.disabled = false;
      confirmMove.textContent = 'Move files';
      toast(error.message, 'error');
    }
  });

  openModal(modal);
}

/* ---------- manage libraries ---------- */

async function openManage(trigger) {
  if (!requireWrites()) return;
  let libraries = [];
  try { libraries = await api('/api/libraries'); } catch (error) { toast(error.message, 'error'); return; }
  const { modal, body, foot } = modalShell(
    'Libraries',
    'Each library is a folder crom indexes. ROM files are only moved when you organize a library.',
  );

  const list = el('div', 'library-list');
  const status = el('p', 'rating-note', '');
  function renderLibraries(items) {
    list.replaceChildren();
    if (!items.length) {
      list.append(el('p', 'rating-note', 'No libraries configured yet.'));
      return;
    }
    for (const library of items) {
      const row = el('div', 'library-row');
      const main = el('div', 'lib-main');
      main.append(el('strong', '', library.name));
      main.append(el('small', '', library.path));
      row.append(main);
      row.append(el('span', 'lib-count', `${library.count} games`));
      const organize = btn('btn tiny', 'Organize');
      organize.addEventListener('click', () => organizeLibrary(library, organize));
      row.append(organize);
      const remove = btn('btn tiny danger', 'Remove');
      remove.addEventListener('click', async () => {
        if (!(await confirmAction({
          title: 'Remove library',
          message: `Remove the library “${library.name}”? Saves move to the orphaned folder; ROM files stay on disk.`,
          confirmLabel: 'Remove',
          danger: true,
        }))) return;
        try {
          await api(`/api/remove-library?id=${library.id}`, { method: 'POST' });
          toast('Library removed', 'success');
          libraries = await api('/api/libraries');
          renderLibraries(libraries);
          document.querySelector('#modal-root .modal-wrap button')?.focus();
          refreshCounts();
          loadGames(true);
        } catch (error) { toast(error.message, 'error'); }
      });
      row.append(remove);
      list.append(row);
    }
  }
  renderLibraries(libraries);
  body.append(list);

  body.append(el('div', 'section-title', 'Maintenance'));
  const maintenanceRow = el('div', 'form-row');
  maintenanceRow.append(el('label', '', 'Reset'));
  const buttons = el('div', 'maintenance-actions');
  const resetButton = (label, question, target, describe, danger, background) => {
    const button = btn(`btn tiny${danger ? ' danger' : ''}`, label);
    button.addEventListener('click', async () => {
      if (!(await confirmAction({
        title: 'Reset',
        message: question,
        confirmLabel: 'Reset',
        danger: true,
      }))) return;
      button.disabled = true;
      try {
        const query = `/api/reset?target=${target}${background ? '&background=1' : ''}`;
        const result = await api(query, { method: 'POST' });
        const final = background ? await waitForScan(button) : result;
        toast(describe(final), 'success');
        libraries = await api('/api/libraries');
        renderLibraries(libraries);
        await refreshCounts();
        await loadGames(true);
      } catch (error) {
        toast(error.message, 'error');
      } finally {
        button.disabled = false;
      }
    });
    buttons.append(button);
  };
  resetButton(
    'Rebuild index',
    'Re-read every file in every library? Favorites, notes and saves are kept.',
    'index',
    (result) => `Index rebuilt — ${result.games.toLocaleString(UI_LOCALE)} games`,
    false,
    true,
  );
  resetButton(
    'Clear cache',
    'Delete cached multi-disc archives? They are rebuilt when needed.',
    'cache',
    () => 'Cache cleared',
  );
  resetButton(
    'Clear orphaned saves',
    'Delete saves that were set aside when their game disappeared? They are kept until you do this.',
    'orphans',
    () => 'Orphaned saves cleared',
    true,
  );
  resetButton(
    'Reset database',
    'Delete the entire index, favorites, notes, play time and save files, then rescan? ROMs and artwork stay on disk. This cannot be undone.',
    'db',
    (result) => `Database reset — ${result.games.toLocaleString(UI_LOCALE)} games indexed`,
    true,
    true,
  );
  maintenanceRow.append(buttons);
  body.append(maintenanceRow);
  body.append(el('div', 'divider'));

  body.append(el('div', 'section-title', 'Add a library'));
  const name = el('input');
  name.type = 'text';
  name.placeholder = 'e.g. Handhelds';
  body.append(fieldRow('Name', name));
  const path = el('input');
  path.type = 'text';
  path.placeholder = '/Users/you/ROMs';
  const hint = el('small', '',
    'Use an absolute path. If the folder contains platform subfolders (nes, snes, psx…), crom detects them automatically.');
  body.append(fieldRow('Folder on the server', path, hint));
  body.append(status);

  const bulkDivider = el('div', 'divider');
  body.append(bulkDivider);
  body.append(el('div', 'section-title', 'Bulk tools'));
  const artHelp = el('p', 'manage-help',
    'Fill in missing box art and screenshots from libretro-thumbnails, and suggest dates, companies, genre and descriptions from Wikidata and Wikipedia. Existing values are left alone, matches are shown for review, and everything is saved next to each ROM.');
  body.append(artHelp);
  const artRow = el('div', 'manage-actions');
  const fetchAll = btn('btn', 'Fetch missing artwork');
  fetchAll.addEventListener('click', () => {
    closeModal();
    fetchMissingArtwork();
  });
  const fillDetails = btn('btn', 'Fill missing details');
  fillDetails.addEventListener('click', async () => {
    closeModal();
    try {
      openMetadataQueue(await fetchAllGames());
    } catch (error) {
      toast(error.message, 'error');
    }
  });
  artRow.append(fetchAll, fillDetails);
  body.append(artRow);

  if (libraries.length) {
    body.append(el('div', 'divider'));
    body.append(el('div', 'section-title', 'BIOS'));
    body.append(el('p', 'manage-help',
      'Firmware for PlayStation, Sega CD, PC-FX, Saturn, 3DO and Atari Lynx. Files live in the library’s bios/<platform>/ folder and are passed to EmulatorJS automatically.'));

    let biosLibrarySelect = null;
    if (libraries.length > 1) {
      biosLibrarySelect = selectBox('Library',
        libraries.map((library) => [library.id, library.name]));
      body.append(fieldRow('Library', biosLibrarySelect));
    }

    const platformRow = el('div', 'form-row');
    platformRow.append(el('label', '', 'System'));
    const biosPlatformSelect = el('select');
    biosPlatformSelect.setAttribute('aria-label', 'System');
    platformRow.append(biosPlatformSelect);
    body.append(platformRow);

    const biosStatus = el('p', 'bios-status', '');
    const biosHint = el('p', 'manage-help', '');
    body.append(biosStatus, biosHint);

    const biosActions = el('div', 'manage-actions');
    const biosFile = el('input');
    biosFile.type = 'file';
    biosFile.className = 'hidden';
    const chooseBios = btn('btn', 'Choose BIOS file');
    const uploadBios = btn('btn primary', 'Upload BIOS');
    uploadBios.disabled = true;
    const removeBios = btn('btn danger', 'Remove BIOS');
    removeBios.disabled = true;
    biosActions.append(chooseBios, uploadBios, removeBios, biosFile);
    body.append(biosActions);

    let biosEntries = [];
    let biosPending = null;
    const biosLibraryId = () => biosLibrarySelect
      ? biosLibrarySelect.value
      : String(libraries[0].id);

    const currentBios = () => biosEntries.find((entry) =>
      entry.platform === biosPlatformSelect.value);

    function updateBiosStatus() {
      const entry = currentBios();
      biosStatus.className = 'bios-status';
      if (!entry) {
        biosStatus.textContent = '';
        biosHint.textContent = '';
        removeBios.disabled = true;
        return;
      }
      if (entry.present) {
        biosStatus.textContent = `Installed: ${entry.filename}`;
        biosStatus.classList.add('ok');
      } else if (entry.required) {
        biosStatus.textContent = 'Missing — this system needs a BIOS to boot games.';
        biosStatus.classList.add('warn');
      } else {
        biosStatus.textContent = 'Not installed (optional, but some games need it).';
      }
      biosHint.textContent = `Expected file: ${entry.accepted.join(', ')}`;
      removeBios.disabled = !entry.present;
    }

    async function refreshBios(preserve) {
      const previous = preserve || biosPlatformSelect.value;
      const data = await api(`/api/bios?library=${encodeURIComponent(biosLibraryId())}`);
      biosEntries = data.platforms || [];
      biosPlatformSelect.replaceChildren();
      for (const entry of biosEntries) {
        const option = el('option', '',
          `${entry.name}${entry.required ? '' : ' (optional)'}`);
        option.value = entry.platform;
        biosPlatformSelect.append(option);
      }
      if (previous && biosEntries.some((entry) => entry.platform === previous))
        biosPlatformSelect.value = previous;
      updateBiosStatus();
    }

    if (biosLibrarySelect) {
      biosLibrarySelect.addEventListener('change', () => {
        biosPending = null;
        biosFile.value = '';
        chooseBios.textContent = 'Choose BIOS file';
        uploadBios.disabled = true;
        refreshBios().catch((error) => toast(error.message, 'error'));
      });
    }
    biosPlatformSelect.addEventListener('change', updateBiosStatus);
    chooseBios.addEventListener('click', () => biosFile.click());
    biosFile.addEventListener('change', () => {
      biosPending = (biosFile.files && biosFile.files[0]) || null;
      if (!biosPending) {
        chooseBios.textContent = 'Choose BIOS file';
        uploadBios.disabled = true;
        return;
      }
      chooseBios.textContent = `${biosPending.name} · ${formatSize(biosPending.size)}`;
      uploadBios.disabled = false;
    });

    uploadBios.addEventListener('click', async () => {
      if (!biosPending) return;
      const platform = biosPlatformSelect.value;
      uploadBios.disabled = true;
      uploadBios.textContent = 'Uploading…';
      try {
        const params = new URLSearchParams({
          platform,
          library: biosLibraryId(),
          filename: biosPending.name,
        });
        const response = await fetch(`/api/bios?${queryString(params)}`, {
          method: 'POST',
          body: biosPending,
          credentials: 'same-origin',
        });
        const data = await response.json().catch(() => null);
        if (!response.ok)
          throw new Error((data && data.error) || `Upload failed (${response.status})`);
        toast('BIOS installed', 'success');
        biosPending = null;
        biosFile.value = '';
        chooseBios.textContent = 'Choose BIOS file';
        await refreshBios(platform);
      } catch (error) {
        toast(error.message, 'error');
      } finally {
        uploadBios.textContent = 'Upload BIOS';
        uploadBios.disabled = !biosPending;
      }
    });

    removeBios.addEventListener('click', async () => {
      const entry = currentBios();
      if (!entry || !entry.present) return;
      if (!(await confirmAction({
        title: 'Remove BIOS',
        message: `Remove ${entry.filename}?`,
        confirmLabel: 'Remove',
        danger: true,
      }))) return;
      try {
        const params = new URLSearchParams({
          platform: entry.platform,
          library: biosLibraryId(),
        });
        await api(`/api/bios?${queryString(params)}`, { method: 'DELETE' });
        toast('BIOS removed', 'success');
        await refreshBios(entry.platform);
        document.querySelector('#modal-root .modal-wrap button')?.focus();
      } catch (error) {
        toast(error.message, 'error');
      }
    });

    refreshBios().catch((error) => toast(error.message, 'error'));
  }

  const submit = btn('btn primary', 'Add library');
  submit.addEventListener('click', async () => {
    if (!name.value.trim() || !path.value.trim()) {
      toast('Name and folder are required', 'error');
      return;
    }
    submit.disabled = true;
    status.textContent = 'Scanning library…';
    try {
      const params = new URLSearchParams({ name: name.value.trim(), path: path.value.trim() });
      await api(`/api/libraries?${queryString(params)}`, { method: 'POST' });
      toast('Library added and scanned', 'success');
      libraries = await api('/api/libraries');
      renderLibraries(libraries);
      name.value = '';
      path.value = '';
      status.textContent = '';
      submit.disabled = false;
      refreshCounts();
      loadGames(true);
    } catch (error) {
      submit.disabled = false;
      status.textContent = '';
      toast(error.message, 'error');
    }
  });
  const formActions = el('div', 'form-actions');
  formActions.append(submit);
  body.insertBefore(formActions, bulkDivider);
  foot.append(btn('btn ghost', 'Close', closeModal));

  openModal(modal, trigger);
}

/* ---------- scanning ---------- */

/* A scan runs in the background so a large library cannot hold the request
   open past a proxy timeout. Poll the status endpoint until it finishes. */
function setScanStatus(visible, text) {
  const bar = $('#scan-status');
  if (!bar) return;
  bar.classList.toggle('hidden', !visible);
  if (text !== undefined) {
    const label = $('#scan-status-text');
    if (label) label.textContent = text;
  }
  if (!visible) {
    const cancel = $('#scan-cancel');
    if (cancel) {
      cancel.disabled = false;
      cancel.textContent = 'Cancel';
    }
  }
}

function scanSummary(status) {
  const bits = [
    `${Number(status.games || 0).toLocaleString(UI_LOCALE)} games indexed`,
  ];
  if (status.added) bits.push(`${status.added} added`);
  if (status.removed) bits.push(`${status.removed} removed`);
  if (status.moved) bits.push(`${status.moved} moved`);
  if (status.skipped) bits.push(`${status.skipped} skipped`);
  return bits.join(' · ');
}

async function cancelScan() {
  const button = $('#scan-cancel');
  if (button) {
    button.disabled = true;
    button.textContent = 'Cancelling…';
  }
  try {
    await api('/api/scan/cancel', { method: 'POST' });
  } catch (error) {
    if (error.status !== 409) toast(error.message, 'error');
  }
}

async function waitForScan(button) {
  let status = null;
  for (let i = 0; i < 1200; i++) {
    await new Promise((resolve) => setTimeout(resolve, 700));
    status = await api('/api/scan');
    if (status.running) {
      const text = `Indexing… ${Number(status.games || 0).toLocaleString(UI_LOCALE)} games`;
      setScanStatus(true, text);
      if (button) button.title = text;
    } else if (button) {
      button.title = '';
    }
    if (!status.running) break;
  }
  if (!status || status.running) throw new Error('The scan is taking too long');
  if (status.error) throw new Error(status.error);
  return status;
}

async function rescan() {
  if (!requireWrites()) return;
  if (!state.libraries.length) {
    openManage();
    return;
  }
  const button = $('#scan-btn');
  button.classList.add('spinning');
  button.disabled = true;
  setScanStatus(true, 'Starting scan…');
  toast('Rescanning libraries…');
  try {
    try {
      await api('/api/scan?background=1', { method: 'POST' });
    } catch (error) {
      /* Another tab may already be scanning; watch that one instead. */
      if (error.status !== 409) throw error;
    }
    const status = await waitForScan(button);
    toast(`Scan complete — ${scanSummary(status)}`, 'success');
    await refreshCounts();
    await loadGames(true);
  } catch (error) {
    if (/cancel/i.test(error.message)) toast('Scan cancelled');
    else toast(error.message, 'error');
  } finally {
    setScanStatus(false);
    button.classList.remove('spinning');
    button.disabled = false;
    button.title = 'Rescan libraries';
  }
}

/* ---------- view ---------- */

function syncViewButtons() {
  $('#view-grid')?.classList.toggle('active', state.view === 'grid');
  $('#view-list')?.classList.toggle('active', state.view === 'list');
}

function setView(view) {
  state.view = view === 'list' ? 'list' : 'grid';
  try {
    localStorage.setItem('crom.view', state.view);
  } catch (_) { /* storage can be disabled */ }
  syncViewButtons();
  renderGrid();
}

/* ---------- events ---------- */

function syncSearchClear() {
  const input = $('#search-input');
  const clear = $('#search-clear');
  const kbd = $('#search-kbd');
  const hasValue = Boolean(input && input.value.trim());
  if (clear) clear.classList.toggle('hidden', !hasValue);
  if (kbd) kbd.classList.toggle('hidden', hasValue);
}

function bindEvents() {
  bindDropUpload();
  let searchTimer = null;
  const searchInput = $('#search-input');
  const clearSearch = () => {
    clearTimeout(searchTimer);
    searchInput.value = '';
    state.filters.q = '';
    state.games = [];
    state.total = 0;
    syncSearchClear();
    showSearchChrome();
    renderHead();
    syncUrl('replace');
    searchInput.focus();
  };
  const runSearch = () => {
    clearTimeout(searchTimer);
    const query = searchInput.value.trim();
    if (query === state.filters.q) return;
    state.filters.q = query;
    if (!query) {
      state.games = [];
      state.total = 0;
      showSearchChrome();
      renderHead();
      syncUrl('replace');
      return;
    }
    syncUrl('replace');
    loadGames(true);
  };
  $('#search-clear')?.addEventListener('click', clearSearch);
  searchInput.addEventListener('input', () => {
    syncSearchClear();
    /* 70ms keeps a fast typist from firing a request per character while
       still feeling immediate; superseded requests are aborted anyway. */
    clearTimeout(searchTimer);
    searchTimer = setTimeout(runSearch, 70);
  });
  searchInput.addEventListener('search', () => {
    if (!searchInput.value) clearSearch();
  });
  searchInput.addEventListener('keydown', (event) => {
    if (event.key === 'Escape' && searchInput.value) {
      event.preventDefault();
      clearSearch();
      return;
    }
    if (event.key === 'Enter') runSearch();
  });
  $('#platform-filter').addEventListener('change', (event) => {
    setFilters({ platform: event.target.value, favorite: false, status: '' });
  });
  $('#library-filter')?.addEventListener('change', (event) => {
    setFilters({ library: Number(event.target.value) || 0 });
  });
  $('#sort').addEventListener('change', (event) => {
    state.filters.sort = event.target.value;
    state.selected.clear();
    state.lastSelectedIndex = -1;
    if (state.selectMode) renderBulkBar();
    syncUrl('push');
    renderChips();
    loadGames(true);
  });
  $('#more-menu').addEventListener('click', (event) => {
    if (event.target.closest('button')) $('#more').open = false;
  });
  document.addEventListener('click', (event) => {
    const more = $('#more');
    if (more && more.open && !more.contains(event.target)) more.open = false;
  });
  $('#status-filter').addEventListener('change', (event) => {
    setFilters({ status: event.target.value });
  });
  $('#view-grid').addEventListener('click', () => setView('grid'));
  $('#view-list').addEventListener('click', () => setView('list'));
  $('#load-more').addEventListener('click', () => loadGames(false));
  $('#upload-btn').addEventListener('click', openUpload);
  $('#scan-btn').addEventListener('click', rescan);
  $('#scan-cancel')?.addEventListener('click', cancelScan);
  $('#select-btn').addEventListener('click', () => setSelectMode(!state.selectMode));
  $('#manage-btn').addEventListener('click', () => openManage($('#manage-btn')));
  $('#empty-action').addEventListener('click', () => {
    if (!state.libraries.length) return openManage();
    if (state.page === 'search') {
      clearSearch();
      return;
    }
    const hasFilters = state.filters.q || state.filters.platform || state.filters.library || state.filters.favorite || state.filters.status || state.filters.sort === 'recent';
    if (hasFilters) {
      $('#search-input').value = '';
      state.filters = { platform: '', q: '', favorite: false, status: '', sort: 'title', library: 0 };
      $('#sort').value = 'title';
      syncFilterControls();
      renderNav();
      renderChips();
      syncUrl('push');
      loadGames(true);
      syncPageHead();
      focusPage();
    } else {
      openUpload();
    }
  });

  window.addEventListener('popstate', () => {
    readUrl();
    validateFilters();
    syncFilterControls();
    applyPage(state.page);
    syncPageHead();
    focusPage();
  });

  window.addEventListener('pageshow', (event) => {
    if (!event.persisted) return;
    /* The browser restored this page from bfcache, so it kept the filters and
       scroll position itself. Drop the saved copy so a later reload does not
       apply stale state. */
    try { sessionStorage.removeItem(LIBRARY_RETURN_KEY); } catch (_) { /* ignore */ }
    refreshCounts();
  });

  document.addEventListener('keydown', (event) => {
    const tag = (event.target && event.target.tagName) || '';
    const typing = tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT';
    if (event.key === 'Escape') {
      closeModal();
      if (state.selectMode) setSelectMode(false);
    }
    if ((event.key === '/' && !typing) ||
        ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'k')) {
      event.preventDefault();
      if (state.page === 'search') $('#search-input').focus();
      else setPage('search');
    }
  });

  document.addEventListener('focusin', (event) => {
    const hit = event.target.closest?.('.card-hit, .row-hit');
    if (!hit) return;
    const container = hit.closest('#grid, #home');
    if (!container) return;
    const card = hit.closest('[data-id]');
    if (card) state.cardFocusId = card.dataset.id;
    setRovingTabindex(container, hit);
  });

  document.addEventListener('keydown', (event) => {
    const hit = event.target.closest?.('.card-hit, .row-hit');
    if (!hit) return;
    if (event.metaKey || event.ctrlKey || event.altKey) return;
    const container = hit.closest('#grid, #home');
    if (!container) return;
    const hits = cardHits(container);
    const index = hits.indexOf(hit);
    if (index < 0) return;
    if (event.key === 'f' || event.key === 'F') {
      const favorite = hit.closest('[data-id]')
        ?.querySelector('.fav-btn, .row-fav');
      if (favorite) {
        event.preventDefault();
        favorite.click();
      }
      return;
    }
    if (event.key === ' ' && hit.tagName === 'A') {
      event.preventDefault();
      hit.click();
      return;
    }
    let next = null;
    if (event.key === 'ArrowLeft') next = hits[index - 1] || null;
    else if (event.key === 'ArrowRight') next = hits[index + 1] || null;
    else if (event.key === 'Home') next = hits[0];
    else if (event.key === 'End') next = hits[hits.length - 1];
    else if (event.key === 'ArrowUp') next = nearestCard(hits, hit, -1);
    else if (event.key === 'ArrowDown') next = nearestCard(hits, hit, 1);
    if (!next) return;
    event.preventDefault();
    next.focus();
  });

  let jumpFrame = 0;
  const syncJump = () => {
    if (jumpFrame) return;
    jumpFrame = requestAnimationFrame(() => {
      jumpFrame = 0;
      updateJumpActive();
      showJump(1800);
    });
  };
  window.addEventListener('scroll', syncJump, { passive: true });
  window.addEventListener('resize', syncJump);
  document.addEventListener('pointermove', (event) => {
    if (event.pointerType !== 'mouse') return;
    if (!isSectioned() || !state.games.length) return;
    if (event.clientX >= window.innerWidth - 56) showJump(900);
  }, { passive: true });
  bindJumpIndex();
}

/* ---------- start ---------- */

syncViewButtons();
bindEvents();
window.addEventListener('resize', scheduleGridJustify);
if ('serviceWorker' in navigator) {
  /* Installed apps get the standalone window; plain HTTP LAN visits simply
     fail the registration and keep working as a website. */
  navigator.serviceWorker.register('/sw.js').catch(() => {});
}
loadAll();
