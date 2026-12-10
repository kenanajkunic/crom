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
  detail: null,
  artStamp: 0,
  selectMode: false,
  selected: new Set(),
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
  image.src = `/icons/platforms/${file}`;
  image.alt = '';
  image.loading = 'lazy';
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

function gradientColors(slug) {
  const palettes = [
    ['#2a3f66', '#111827'], ['#4f2c62', '#171021'], ['#5a3130', '#1e1212'],
    ['#1f4d46', '#0d1917'], ['#57451f', '#1c160b'], ['#284a68', '#0e1822'],
    ['#493a61', '#15111f'], ['#3b4d25', '#12180c'],
  ];
  return palettes[gradientIndex(slug)];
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
   read well in the detail drawer. Cut at a sentence boundary when possible. */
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

function formatDuration(seconds) {
  const total = Math.round(seconds || 0);
  if (total <= 0) return '';
  if (total < 60) return '<1m';
  const hours = Math.floor(total / 3600);
  const minutes = Math.round((total % 3600) / 60);
  if (hours && minutes) return `${hours}h ${minutes}m`;
  if (hours) return `${hours}h`;
  return `${minutes}m`;
}

function formatDateTime(seconds) {
  if (!seconds) return '';
  return new Date(seconds * 1000).toLocaleString(UI_LOCALE, {
    month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit',
    hour12: false,
  });
}

function toast(message, type = '') {
  const node = el('div', `toast ${type}`.trim(), message);
  $('#toasts').append(node);
  setTimeout(() => {
    node.style.transition = 'opacity .25s, transform .25s';
    node.style.opacity = '0';
    node.style.transform = 'translateY(6px)';
    setTimeout(() => node.remove(), 260);
  }, 3200);
}

async function api(path, options = {}) {
  const response = await fetch(path, { credentials: 'same-origin', ...options });
  const type = response.headers.get('content-type') || '';
  let data = null;
  if (type.includes('json')) {
    try { data = await response.json(); } catch (_) { data = null; }
  }
  if (!response.ok) {
    throw new Error((data && data.error) || `Request failed (${response.status})`);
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
    indexPlatformExtensions();
    $('#version').textContent = config.version || '';
    $('#footer-status').textContent = config.emulatorjs
      ? 'EmulatorJS ready for in-browser play'
      : 'EmulatorJS not installed — downloads and saves still work';
    const returning = restoreLibrary();
    renderNav();
    renderStats();
    if (state.page === 'home') {
      await renderHome();
      if (returning && returning.detail)
        openDetail(returning.detail);
    } else if (state.page === 'search') {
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
      if (returning) {
        if (returning.scroll)
          requestAnimationFrame(() => window.scrollTo(0, returning.scroll));
        if (returning.detail)
          openDetail(returning.detail);
      }
    } else {
      await loadGames(true);
      if (returning) {
        if (returning.scroll)
          requestAnimationFrame(() => window.scrollTo(0, returning.scroll));
        if (returning.detail)
          openDetail(returning.detail);
      }
    }
  } catch (error) {
    toast(error.message, 'error');
    $('#view-sub').textContent = 'Could not connect to the crom server.';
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
    indexPlatformExtensions();
    renderNav();
    renderStats();
  } catch (_) { /* non-critical */ }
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

/* Live search: every keystroke can start a request, but only the newest one
   is allowed to render, and a superseded request is aborted. */
let gridRequest = 0;
let gridController = null;
let gridLoadingMore = false;

async function loadGames(reset = true) {
  /* A fresh load wins; pagination waits for it and never runs twice. */
  if (!reset && (gridController || gridLoadingMore)) return;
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
    const data = await api(`/api/games?${queryString(filterParams(reset))}`,
      { signal });
    if (request !== gridRequest) return;
    state.total = data.total;
    state.games = reset ? data.games : state.games.concat(data.games);
    renderGrid();
    renderHead();
    renderChips();
    renderNav();
  } catch (error) {
    if (error.name === 'AbortError' || request !== gridRequest) return;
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

function activeView() {
  const { platform, favorite, status, sort } = state.filters;
  if (favorite) return { title: 'Favorites', eyebrow: 'Collection' };
  if (platform) return { title: platformName(platform), eyebrow: 'Platform' };
  if (status) {
    return {
      title: status === 'playing' ? 'Playing now' : (STATUS_LABELS[status] || status),
      eyebrow: 'Status',
    };
  }
  if (sort === 'recent') return { title: 'Recently played', eyebrow: 'Collection' };
  return { title: 'Library', eyebrow: 'Collection' };
}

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
  const total = typeof state.platformsTotal === 'number'
    ? state.platformsTotal
    : state.total;
  const known = state.platforms.filter((p) => p.count > 0).length;
  $('#view-title').textContent = 'Home';
  $('#view-eyebrow').textContent = 'Collection';
  $('#view-sub').textContent =
    `${Number(total || 0).toLocaleString(UI_LOCALE)} ` +
    `${total === 1 ? 'game' : 'games'} across ` +
    `${known} ${known === 1 ? 'system' : 'systems'}`;
  renderQuickStats(total);
}

function renderHead() {
  if (state.page === 'home') {
    renderHomeHead();
    return;
  }
  if (state.page === 'platforms') {
    const known = state.platforms.filter((platform) => platform.count > 0).length;
    $('#view-title').textContent = 'Platforms';
    $('#view-eyebrow').textContent = 'Library';
    $('#view-sub').textContent =
      `${known} ${known === 1 ? 'system' : 'systems'}`;
    return;
  }
  if (state.page === 'collections') {
    $('#view-title').textContent = 'Collections';
    $('#view-eyebrow').textContent = 'Library';
    $('#view-sub').textContent = 'Smart shelves from your play history';
    return;
  }
  if (state.page === 'search') {
    const query = state.filters.q || '';
    $('#view-title').textContent = 'Search';
    $('#view-eyebrow').textContent = 'Library';
    $('#view-sub').textContent = query
      ? `${state.total.toLocaleString(UI_LOCALE)} ` +
        `${state.total === 1 ? 'result' : 'results'} for “${query}”`
      : 'Search by title or filename';
    const hint = $('#search-hint');
    if (hint) {
      hint.textContent = 'Start typing to search your collection.';
      hint.classList.toggle('hidden', Boolean(query));
    }
    return;
  }
  const view = activeView();
  $('#view-title').textContent = view.title;
  $('#view-eyebrow').textContent = view.eyebrow;
  const count = state.total;
  const parts = [`${count.toLocaleString(UI_LOCALE)} ${count === 1 ? 'game' : 'games'}`];
  if (state.filters.q) parts.push(`matching “${state.filters.q}”`);
  if (state.filters.platform) parts.push(`on ${platformName(state.filters.platform)}`);
  if (state.filters.favorite) parts.push('in your favorites');
  if (state.filters.status)
    parts.push(STATUS_LABELS[state.filters.status] || state.filters.status);
  $('#view-sub').textContent = parts.join(' ');
  renderQuickStats(count);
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
}

function navItem(icon, name, count, active, onClick) {
  const button = el('button', `nav-item${active ? ' active' : ''}`);
  button.type = 'button';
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
    () => setFilters({ platform: '', favorite: false, status: '', sort: 'title', q: '' })));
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
  if (filters.q) chips.push([`“${filters.q}”`, () => { state.filters.q = ''; $('#search-input').value = ''; setFilters({}); }]);
  if (filters.favorite) chips.push(['Favorites', () => setFilters({ favorite: false })]);
  if (filters.status) chips.push([STATUS_LABELS[filters.status] || filters.status, () => setFilters({ status: '' })]);
  if (filters.sort === 'recent') chips.push(['Recently played', () => setFilters({ sort: 'title' })]);
  for (const [label, clear] of chips) {
    const chip = el('span', 'chip');
    chip.append(document.createTextNode(label));
    const close = el('button', '', '×');
    close.type = 'button';
    close.setAttribute('aria-label', `Remove ${label} filter`);
    close.addEventListener('click', clear);
    chip.append(close);
    container.append(chip);
  }
  if (chips.length > 1) {
    const reset = el('button', 'chip-reset', 'Clear all');
    reset.type = 'button';
    reset.addEventListener('click', () => setFilters({
      platform: '', favorite: false, status: '', sort: 'title', q: '',
    }));
    container.append(reset);
  }
}

function setFilters(patch) {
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
  /* A filter change hides games; keeping hidden selections could apply bulk
     actions to things the user cannot see. */
  state.selected.clear();
  if (state.selectMode) renderBulkBar();
  renderNav();
  renderChips();
  loadGames(true);
}

/* ---------- grid ---------- */

function placeholder(game) {
  const box = el('div', `placeholder ${gradientClass(game.platform)}`);
  const file = PLATFORM_ICON_FILES[game.platform];
  if (file) {
    const image = el('img', 'placeholder-art');
    image.src = `/icons/platforms/${file}`;
    image.alt = '';
    image.loading = 'lazy';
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
    img.loading = 'lazy';
    img.alt = '';
    img.src = artUrl(game, 'box');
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
  const favorite = el('button', `fav-btn${game.favorite ? ' on' : ''}`);
  favorite.type = 'button';
  favorite.textContent = '★';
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
  const hasFilters = Boolean(state.filters.q || state.filters.platform || state.filters.favorite || state.filters.status || state.filters.sort === 'recent');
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

function gameCard(game) {
  const selected = state.selected.has(game.id);
  const card = el('article', `card${state.selectMode ? ' selectable' : ''}${selected ? ' selected' : ''}`);
  card.tabIndex = 0;
  card.dataset.id = String(game.id);
  card.setAttribute('role', 'button');
  card.setAttribute('aria-label', game.title);
  card.append(artElement(game));
  if (state.selectMode) {
    card.append(el('span', 'select-check', selected ? '✓' : ''));
    card.setAttribute('aria-pressed', selected ? 'true' : 'false');
    card.setAttribute('aria-label', `${game.title}${selected ? ', selected' : ''}`);
  }

  const body = el('div', 'card-body');
  const heading = el('h3', 'card-title');
  heading.append(titleContent(game.title));
  body.append(heading);
  card.append(body);

  card.addEventListener('click', () => {
    if (state.selectMode) {
      toggleSelection(game.id);
      return;
    }
    playGame(game);
  });
  card.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' || event.key === ' ') {
      event.preventDefault();
      if (state.selectMode) toggleSelection(game.id);
      else playGame(game);
    }
  });
  return card;
}

function renderGrid() {
  if (state.view === 'list') {
    renderList();
    return;
  }
  const grid = $('#grid');
  grid.className = 'grid';
  grid.replaceChildren();
  const fragment = document.createDocumentFragment();
  for (const game of state.games) fragment.append(gameCard(game));
  grid.append(fragment);
  renderEmptyState();
  renderLoadMore();
  scheduleGridJustify();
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
  const cards = Array.from(grid.children).filter((node) =>
    node.classList && node.classList.contains('card'));
  if (!cards.length) return;

  const styles = getComputedStyle(grid);
  const padding = (parseFloat(styles.paddingLeft) || 0) +
    (parseFloat(styles.paddingRight) || 0);
  const width = grid.clientWidth - padding;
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

function showHomeChrome() {
  hidePages();
  $('#home').classList.remove('hidden');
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
  hidePages();
  $('#search-page').classList.remove('hidden');
  $('#toolbar').classList.add('hidden');
  $('#grid').classList.toggle('hidden', !hasQuery);
  $('#load-more').classList.toggle('hidden', !hasQuery);
  if (!hasQuery)
    $('#empty').classList.add('hidden');
}

function showPlatformsChrome() {
  hidePages();
  $('#platforms-page').classList.remove('hidden');
  $('#grid').classList.add('hidden');
  $('#toolbar').classList.add('hidden');
  $('#load-more').classList.add('hidden');
  $('#empty').classList.add('hidden');
}

function showCollectionsChrome() {
  hidePages();
  $('#collections-page').classList.remove('hidden');
  $('#grid').classList.add('hidden');
  $('#toolbar').classList.add('hidden');
  $('#load-more').classList.add('hidden');
  $('#empty').classList.add('hidden');
}

function renderPlatformsPage() {
  state.page = 'platforms';
  showPlatformsChrome();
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
    const card = el('button', 'tile-card');
    card.type = 'button';
    const icon = el('span', 'tile-icon');
    icon.append(systemIcon(platform.slug));
    const text = el('span', 'tile-text');
    text.append(el('strong', '', platform.name));
    text.append(el('small', '',
      `${platform.count.toLocaleString(UI_LOCALE)} ${platform.count === 1 ? 'game' : 'games'}`));
    card.append(icon, text, el('span', 'tile-chevron', '›'));
    card.addEventListener('click', () => setFilters({
      platform: platform.slug, favorite: false, status: '', sort: 'title', q: '',
    }));
    grid.append(card);
  }
  page.append(grid);
}

async function renderCollectionsPage() {
  state.page = 'collections';
  showCollectionsChrome();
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
        () => setFilters({ favorite: true, platform: '', status: '', sort: 'title', q: '' })],
      ['Playing', state.playing || 0, 'playing',
        () => setFilters({ favorite: false, platform: '', status: 'playing', sort: 'recent', q: '' })],
      ['Completed', completed.total || 0, 'completed',
        () => setFilters({ favorite: false, platform: '', status: 'completed', sort: 'title', q: '' })],
      ['Unplayed', unplayed.total || 0, 'unplayed',
        () => setFilters({ favorite: false, platform: '', status: 'unplayed', sort: 'title', q: '' })],
      ['Recently added', state.platformsTotal || 0, 'recent',
        () => setFilters({ favorite: false, platform: '', status: '', sort: 'added', q: '' })],
    ];
    const grid = el('div', 'tile-grid');
    for (const [title, count, icon, action] of items) {
      const card = el('button', 'tile-card');
      card.type = 'button';
      const iconWrap = el('span', 'tile-icon');
      iconWrap.append(systemIcon(icon));
      const text = el('span', 'tile-text');
      text.append(el('strong', '', title));
      text.append(el('small', '',
        `${Number(count).toLocaleString(UI_LOCALE)} ${count === 1 ? 'game' : 'games'}`));
      card.append(iconWrap, text, el('span', 'tile-chevron', '›'));
      card.addEventListener('click', action);
      grid.append(card);
    }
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
    const link = el('button', 'home-see-all', 'See all ›');
    link.type = 'button';
    link.addEventListener('click', onSeeAll);
    head.append(link);
  }
  const row = el('div', 'home-shelf-row');
  for (const game of games) row.append(gameCard(game));
  section.append(head, row);
  return section;
}

function homeEmpty() {
  const box = el('div', 'home-empty');
  box.append(el('h2', '', 'Your shelf is empty'));
  box.append(el('p', '', 'Add a folder of ROMs or upload a game, and crom will build the shelves for you.'));
  const actions = el('div', 'home-empty-actions');
  const manage = el('button', 'btn primary', 'Add a library');
  manage.type = 'button';
  manage.addEventListener('click', () => openManage());
  const upload = el('button', 'btn', 'Upload a game');
  upload.type = 'button';
  upload.addEventListener('click', () => openUpload());
  actions.append(manage, upload);
  box.append(actions);
  return box;
}

async function renderHome() {
  state.page = 'home';
  if (state.selectMode) setSelectMode(false);
  showHomeChrome();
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
      () => setFilters({ status: 'playing', favorite: false, platform: '', sort: 'recent' }));
    if (continueShelf) sections.push(continueShelf);
    const addedShelf = homeShelf('Recently added', added.games || [],
      () => setFilters({ status: '', favorite: false, platform: '', sort: 'added' }));
    if (addedShelf) sections.push(addedShelf);
    home.replaceChildren(...sections);
  } catch (error) {
    const box = el('div', 'home-empty');
    box.append(el('h2', '', 'Could not load your shelf'));
    box.append(el('p', '', error.message));
    const retry = el('button', 'btn', 'Try again');
    retry.type = 'button';
    retry.addEventListener('click', () => renderHome());
    box.append(retry);
    home.replaceChildren(box);
  }
}

function setPage(page) {
  closeDetail();
  if (page === 'home') {
    state.filters.q = '';
    const input = $('#search-input');
    if (input) input.value = '';
    renderHome();
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'platforms') {
    renderPlatformsPage();
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'collections') {
    renderCollectionsPage();
    window.scrollTo({ top: 0 });
    return;
  }
  if (page === 'search') {
    state.page = 'search';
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
    if (input) input.focus();
    window.scrollTo({ top: 0 });
    return;
  }
  state.page = 'library';
  state.filters.q = '';
  enterLibrary();
  renderNav();
  loadGames(true);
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

  for (const game of state.games) {
    const selected = state.selected.has(game.id);
    const row = el('div', `game-row${selected ? ' selected' : ''}`);
    row.tabIndex = 0;
    row.dataset.id = String(game.id);
    row.setAttribute('role', 'button');
    row.setAttribute('aria-label', game.title);
    if (state.selectMode) {
      row.setAttribute('aria-pressed', selected ? 'true' : 'false');
      row.setAttribute('aria-label', `${game.title}${selected ? ', selected' : ''}`);
    }
    row.append(el('span', `select-check${state.selectMode ? '' : ' invisible'}`, selected ? '✓' : ''));

    const cover = el('div', 'row-cover');
    if (game.art && game.art.box) {
      const img = el('img');
      img.loading = 'lazy';
      img.alt = '';
      img.src = artUrl(game, 'box');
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
      const play = el('button', '', '▶');
      play.type = 'button';
      play.title = 'Play';
      play.setAttribute('aria-label', `Play ${game.title}`);
      play.addEventListener('click', (event) => {
        event.stopPropagation();
        playGame(game);
      });
      actions.append(play);
    }
    const favorite = el('button', `row-fav${game.favorite ? ' on' : ''}`, '★');
    favorite.type = 'button';
    favorite.title = game.favorite ? 'Remove from favorites' : 'Add to favorites';
    favorite.setAttribute('aria-label', favorite.title);
    favorite.addEventListener('click', (event) => {
      event.stopPropagation();
      toggleFavorite(game);
    });
    actions.append(favorite);
    row.append(actions);

    row.addEventListener('click', () => {
      if (state.selectMode) toggleSelection(game.id);
      else playGame(game);
    });
    row.addEventListener('keydown', (event) => {
      if (event.key === 'Enter' || event.key === ' ') {
        event.preventDefault();
        if (state.selectMode) toggleSelection(game.id);
        else playGame(game);
      }
    });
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
  $('#select-btn')?.classList.toggle('active', on);
  $('#grid')?.classList.toggle('selecting', on);
  renderGrid();
  renderBulkBar();
}

function toggleSelection(id) {
  if (state.selected.has(id)) state.selected.delete(id);
  else state.selected.add(id);
  const card = $(`[data-id="${id}"]`);
  if (card) {
    const on = state.selected.has(id);
    card.classList.toggle('selected', on);
    card.setAttribute('aria-pressed', on ? 'true' : 'false');
    const title = $('.card-title, .row-title', card)?.textContent || '';
    card.setAttribute('aria-label', `${title}${on ? ', selected' : ''}`);
    const check = $('.select-check', card);
    if (check) check.textContent = on ? '✓' : '';
  }
  renderBulkBar();
}

async function bulkUser(patch) {
  if (!requireWrites()) return;
  const ids = Array.from(state.selected);
  if (!ids.length) {
    toast('Select at least one game first', 'error');
    return;
  }
  const params = new URLSearchParams(patch);
  let updated = 0;
  for (const id of ids) {
    try {
      await api(`/api/games/${id}/user?${queryString(params)}`, { method: 'POST' });
      updated++;
    } catch (_) { /* keep going */ }
  }
  toast(`Updated ${updated} game${updated === 1 ? '' : 's'}`,
    updated === ids.length ? 'success' : 'error');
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
    count ? `${count} selected` : 'Select games'));

  const selectLoaded = el('button', 'btn tiny ghost', 'Select loaded');
  selectLoaded.type = 'button';
  selectLoaded.addEventListener('click', () => {
    for (const game of state.games) state.selected.add(game.id);
    renderGrid();
    renderBulkBar();
  });

  const clear = el('button', 'btn tiny ghost', 'Clear');
  clear.type = 'button';
  clear.disabled = !count;
  clear.addEventListener('click', () => {
    state.selected.clear();
    renderGrid();
    renderBulkBar();
  });

  const favorite = el('button', 'btn tiny ghost', '★ Favorite');
  favorite.type = 'button';
  favorite.disabled = !count;
  favorite.addEventListener('click', () => bulkUser({ favorite: 1 }));

  const unfavorite = el('button', 'btn tiny ghost', 'Unfavorite');
  unfavorite.type = 'button';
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

  const details = el('button', 'btn tiny primary', 'Fill details');
  details.type = 'button';
  details.disabled = !count;
  details.addEventListener('click', () => {
    openMetadataQueue(state.games.filter((game) => state.selected.has(game.id)));
  });

  const done = el('button', 'btn tiny ghost', 'Done');
  done.type = 'button';
  done.addEventListener('click', () => setSelectMode(false));

  bar.append(selectLoaded, clear, favorite, unfavorite, status, details, done);
}

/* ---------- detail drawer ---------- */

/* Locking body was enough when the page scrollbar lived on the viewport; with
   the root scroller it is not, and hiding it would pull the layout sideways.
   Freeze the root instead and pad by the gutter that disappears, so nothing
   moves when a drawer or modal opens. */
function lockPageScroll(lock) {
  const root = document.documentElement;
  if (lock) {
    const gutter = window.innerWidth - root.clientWidth;
    root.style.overflow = 'hidden';
    root.style.paddingRight = gutter > 0 ? `${gutter}px` : '';
  } else {
    root.style.overflow = '';
    root.style.paddingRight = '';
  }
}

function closeDetail() {
  $('#drawer').classList.add('hidden');
  $('#drawer').setAttribute('aria-hidden', 'true');
  $('#overlay').classList.add('hidden');
  lockPageScroll(false);
  state.detail = null;
}

async function openDetail(id) {
  try {
    const game = await api(`/api/games/${id}`);
    state.detail = game;
    renderDrawer(game);
    $('#overlay').classList.remove('hidden');
    const drawer = $('#drawer');
    drawer.classList.remove('hidden');
    drawer.setAttribute('aria-hidden', 'false');
    lockPageScroll(true);
  } catch (error) {
    toast(error.message, 'error');
  }
}

async function reloadDetail() {
  if (!state.detail) return;
  const id = state.detail.id;
  const body = $('.drawer-body');
  const scroll = body ? body.scrollTop : 0;
  try {
    const game = await api(`/api/games/${id}`);
    state.detail = game;
    renderDrawer(game);
    const next = $('.drawer-body');
    if (next) next.scrollTop = scroll;
  } catch (error) {
    toast(error.message, 'error');
  }
}

function metaChip(text) {
  return el('span', 'meta-chip', text);
}

function drawerMetaCell(label, value, wide = false) {
  if (!value) return null;
  const cell = el('div', `meta-cell${wide ? ' wide' : ''}`);
  cell.append(el('small', '', label), el('span', '', value));
  return cell;
}

function renderDrawer(game) {
  const drawer = $('#drawer');
  drawer.replaceChildren();

  const hero = el('div', 'drawer-hero');
  if (game.art && (game.art.fanart || game.art.screenshot)) {
    const kind = game.art.fanart ? 'fanart' : 'screenshot';
    hero.style.backgroundImage = `url("${artUrl(game, kind)}")`;
    hero.style.backgroundSize = 'cover';
    hero.style.backgroundPosition = 'center 32%';
  } else {
    const [g1, g2] = gradientColors(game.platform);
    hero.style.background = `radial-gradient(130% 100% at 15% 0%, rgba(255,255,255,.13), transparent 58%), linear-gradient(145deg, ${g1}, ${g2})`;
  }

  const close = el('button', 'drawer-close', '×');
  close.type = 'button';
  close.setAttribute('aria-label', 'Close details');
  close.addEventListener('click', closeDetail);
  hero.append(close);

  const content = el('div', 'drawer-hero-content');
  const cover = el('div', 'drawer-cover');
  if (game.art && game.art.box) {
    const image = el('img');
    image.src = artUrl(game, 'box');
    image.alt = '';
    image.addEventListener('error', () => {
      image.remove();
      cover.classList.add('empty');
      cover.append(placeholder(game));
    }, { once: true });
    cover.append(image);
  } else {
    cover.classList.add('empty');
    cover.append(placeholder(game));
  }
  content.append(cover);

  const titleWrap = el('div', 'drawer-title-wrap');
  titleWrap.append(el('h2', '', game.title));
  const subtitleBits = [platformName(game.platform)];
  if (game.year) subtitleBits.push(String(game.year));
  if (game.region) subtitleBits.push(game.region);
  titleWrap.append(el('p', '', subtitleBits.join(' · ')));
  content.append(titleWrap);
  hero.append(content);
  drawer.append(hero);

  const body = el('div', 'drawer-body');

  /* actions */
  const actions = el('div', 'detail-actions');
  const play = el('button', 'btn primary');
  play.type = 'button';
  play.append(el('span', '', '▶'), document.createTextNode(game.core ? 'Play' : 'Play unavailable'));
  play.disabled = !game.core;
  if (!game.core) play.title = 'No emulator core is mapped for this platform yet';
  play.addEventListener('click', () => playGame(game));
  actions.append(play);

  const download = el('a', 'btn');
  download.href = `/api/games/${game.id}/rom`;
  download.append(el('span', '', '↓'), document.createTextNode('Download'));
  actions.append(download);

  const favorite = el('button', `btn${game.favorite ? ' primary' : ''}`);
  favorite.type = 'button';
  favorite.append(el('span', '', '★'), document.createTextNode(game.favorite ? 'Favorited' : 'Favorite'));
  favorite.addEventListener('click', async () => {
    await toggleFavorite(game);
    favorite.classList.toggle('primary', Boolean(game.favorite));
    favorite.lastChild.textContent = game.favorite ? 'Favorited' : 'Favorite';
  });
  actions.append(favorite);

  const edit = el('button', 'btn');
  edit.type = 'button';
  edit.append(el('span', '', '✎'), document.createTextNode('Edit metadata'));
  edit.addEventListener('click', () => openMetadataEditor(game));
  actions.append(edit);
  body.append(actions);

  /* chips */
  const chips = el('div', 'meta-chips');
  const chipValues = [];
  if (game.genre) chipValues.push(game.genre);
  if (game.players) chipValues.push(`${game.players} players`);
  if (game.revision) chipValues.push(game.revision);
  if (game.disc) chipValues.push(`Disc ${game.disc}`);
  if (game.size) chipValues.push(formatSize(game.size));
  if (game.rating !== null && game.rating !== undefined) chipValues.push(`${Number(game.rating).toFixed(1)} / 10`);
  if (game.favorite) chipValues.push('Favorite');
  for (const value of chipValues) chips.append(metaChip(value));
  body.append(chips);

  if (game.description) {
    body.append(el('p', 'detail-desc', game.description));
  }

  /* status + rating */
  const statusTitle = el('div', 'section-title');
  statusTitle.append(document.createTextNode('Play status'));
  body.append(statusTitle);
  const statusSelect = el('select');
  statusSelect.style.cssText = 'height:38px;padding:0 11px;border:1px solid var(--line);border-radius:9px;background:var(--panel);color:var(--text);font-size:12.5px;min-width:180px;';
  for (const [value, label] of Object.entries(STATUS_LABELS)) {
    const option = el('option', '', label);
    option.value = value;
    if ((game.status || 'unplayed') === value) option.selected = true;
    statusSelect.append(option);
  }
  statusSelect.addEventListener('change', async () => {
    try {
      await updateUser(game.id, { status: statusSelect.value });
      game.status = statusSelect.value;
      const row = state.games.find((item) => item.id === game.id);
      if (row) row.status = game.status;
      updateCardStatus(game);
      toast('Play status updated', 'success');
      refreshCounts();
    } catch (error) { toast(error.message, 'error'); }
  });
  body.append(statusSelect);

  const ratingTitle = el('div', 'section-title');
  ratingTitle.append(document.createTextNode('Your rating'));
  const ratingNote = el('span', '', game.userRating ? `${game.userRating} / 5` : 'Not rated');
  ratingTitle.append(ratingNote);
  body.append(ratingTitle);
  const stars = el('div', 'stars');
  for (let value = 1; value <= 5; value++) {
    const star = el('button', `star${game.userRating >= value ? ' on' : ''}`, '★');
    star.type = 'button';
    star.title = `${value} star${value === 1 ? '' : 's'}`;
    star.addEventListener('click', async () => {
      const next = game.userRating === value ? 0 : value;
      try {
        await updateUser(game.id, { rating: next });
        game.userRating = next || null;
        $$('.star', stars).forEach((node, index) => {
          node.classList.toggle('on', index < (game.userRating || 0));
        });
        ratingNote.textContent = game.userRating ? `${game.userRating} / 5` : 'Not rated';
        const row = state.games.find((item) => item.id === game.id);
        if (row) row.userRating = game.userRating;
        refreshCounts();
      } catch (error) { toast(error.message, 'error'); }
    });
    stars.append(star);
  }
  body.append(stars);

  /* details */
  const detailsTitle = el('div', 'section-title');
  detailsTitle.append(document.createTextNode('Details'));
  body.append(detailsTitle);
  const grid = el('div', 'meta-grid');
  const cells = [
    drawerMetaCell('Developer', game.developer),
    drawerMetaCell('Publisher', game.publisher),
    drawerMetaCell('Genre', game.genre),
    drawerMetaCell('Players', game.players),
    drawerMetaCell('Released', game.releaseDate || (game.year ? String(game.year) : null)),
    drawerMetaCell('Platform', platformName(game.platform)),
    drawerMetaCell('Region', game.region),
    drawerMetaCell('File size', formatSize(game.size)),
    drawerMetaCell('Last played', game.lastPlayed ? formatDate(game.lastPlayed) : null),
    drawerMetaCell('Time played', formatDuration(game.playSeconds) || null),
    drawerMetaCell('Play count', game.playCount ? String(game.playCount) : null),
  ].filter(Boolean);
  for (const cell of cells) grid.append(cell);
  body.append(grid);

  /* notes */
  const notesTitle = el('div', 'section-title');
  notesTitle.append(document.createTextNode('Notes'));
  const notesSave = el('span', '', 'saved locally');
  notesTitle.append(notesSave);
  body.append(notesTitle);
  const notesBox = el('div', 'notes-box');
  const notes = el('textarea');
  notes.placeholder = 'Notes, cheats, controller mappings…';
  notes.value = game.notes || '';
  const saveNotes = el('button', 'btn tiny ghost', 'Save notes');
  saveNotes.type = 'button';
  saveNotes.addEventListener('click', async () => {
    try {
      await updateUser(game.id, { notes: notes.value });
      game.notes = notes.value;
      notesSave.textContent = 'saved just now';
      toast('Notes saved', 'success');
    } catch (error) { toast(error.message, 'error'); }
  });
  notesBox.append(notes, saveNotes);
  body.append(notesBox);

  /* saves */
  const savesTitle = el('div', 'section-title');
  savesTitle.append(document.createTextNode('Saves & states'));
  savesTitle.append(el('span', '', `${(game.saves || []).length} file${(game.saves || []).length === 1 ? '' : 's'}`));
  body.append(savesTitle);
  const saveList = el('div', 'save-list');
  if (!game.saves || !game.saves.length) {
    const emptySaves = el('p', 'rating-note', 'No save files yet. Upload one below or export a state from the player.');
    saveList.append(emptySaves);
  } else {
    for (const save of game.saves) {
      const row = el('div', 'save-row');
      const kind = el('span', `save-kind ${save.kind}`, save.kind);
      const name = el('span', 'save-name', save.filename);
      const size = el('span', 'save-size', formatSize(save.size));
      const actionsBox = el('div', 'save-actions');
      const link = el('a', '', '↓');
      link.href = `/api/games/${game.id}/saves/${encodeURIComponent(save.kind)}/${encodeURIComponent(save.filename)}`;
      link.title = 'Download';
      const remove = el('button', '', '×');
      remove.type = 'button';
      remove.title = 'Delete save';
      remove.addEventListener('click', async () => {
        if (!confirm(`Delete ${save.filename}?`)) return;
        try {
          await api(`/api/games/${game.id}/saves/${encodeURIComponent(save.kind)}/${encodeURIComponent(save.filename)}`, { method: 'DELETE' });
          toast('Save deleted', 'success');
          reloadDetail();
        } catch (error) { toast(error.message, 'error'); }
      });
      actionsBox.append(link, remove);
      row.append(kind, name, size, actionsBox);
      row.title = formatDateTime(save.updatedAt);
      saveList.append(row);
    }
  }
  body.append(saveList);

  const saveForm = el('div', 'save-form');
  const saveKind = el('select');
  const saveOption = el('option', '', 'Save RAM');
  saveOption.value = 'save';
  const stateOption = el('option', '', 'Save state');
  stateOption.value = 'state';
  saveKind.append(saveOption, stateOption);
  const saveInput = el('input');
  saveInput.type = 'file';
  saveInput.style.display = 'none';
  const saveButton = el('button', 'btn tiny', 'Upload save');
  saveButton.type = 'button';
  saveButton.addEventListener('click', () => saveInput.click());
  saveInput.addEventListener('change', async () => {
    const file = saveInput.files && saveInput.files[0];
    if (!file) return;
    saveButton.disabled = true;
    try {
      await api(`/api/games/${game.id}/saves?kind=${saveKind.value}&filename=${encodeURIComponent(file.name)}`, {
        method: 'POST', body: file,
      });
      toast('Save uploaded', 'success');
      reloadDetail();
    } catch (error) { toast(error.message, 'error'); }
    finally { saveButton.disabled = false; saveInput.value = ''; }
  });
  saveForm.append(saveKind, saveButton, saveInput);
  body.append(saveForm);

  const fileTitle = el('div', 'section-title');
  fileTitle.append(document.createTextNode('File'));
  body.append(fileTitle);
  body.append(el('div', 'file-path', game.path));

  drawer.append(body);
}

function updateCardStatus(game) {
  for (const card of $$(`[data-id="${game.id}"]`)) {
    const rowStatus = $('.row-cell.status', card);
    if (rowStatus) {
      rowStatus.textContent = STATUS_LABELS[game.status] || 'Not played';
      continue;
    }
    let dot = $('.status-dot', card);
    if (!game.status || game.status === 'unplayed') {
      if (dot) dot.remove();
      continue;
    }
    if (!dot) {
      dot = el('span', `status-dot ${game.status}`);
      const art = $('.art', card);
      if (art) art.append(dot);
    } else {
      dot.className = `status-dot ${game.status}`;
    }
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
    const drawerFavorite = $('.detail-actions .btn:last-child');
    if (drawerFavorite && state.detail && state.detail.id === game.id) {
      drawerFavorite.classList.toggle('primary', next);
      if (drawerFavorite.lastChild) drawerFavorite.lastChild.textContent = next ? 'Favorited' : 'Favorite';
    }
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
      page: state.page,
      filters: state.filters,
      scroll: window.scrollY,
      detail: null,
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
  state.page = ['library', 'search'].includes(saved.page)
    ? saved.page
    : 'home';
  if (saved.filters) {
    state.filters = { ...state.filters, ...saved.filters };
    $('#search-input').value = state.filters.q || '';
    $('#sort').value = state.filters.sort || 'title';
    $('#status-filter').value = state.filters.status || '';
  }
  return saved;
}

function playGame(game) {
  rememberLibrary();
  window.location.assign(`/game/${game.id}`);
}

/* ---------- upload modal ---------- */

function openModal(node) {
  const wrap = el('div', 'modal-wrap');
  wrap.append(node);
  wrap.addEventListener('click', (event) => {
    if (event.target === wrap) closeModal();
  });
  $('#modal-root').replaceChildren(wrap);
}

function closeModal() {
  $('#modal-root').replaceChildren();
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

function openUpload() {
  if (!requireWrites()) return;
  if (!state.libraries.length) {
    toast('Add a library first', 'error');
    openManage();
    return;
  }
  const modal = el('div', 'modal');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', 'Upload a game'));
  headText.append(el('p', '', 'The file is written into the matching platform folder and indexed immediately.'));
  head.append(headText);
  const close = el('button', 'icon-btn', '×');
  close.type = 'button';
  close.addEventListener('click', closeModal);
  head.append(close);
  modal.append(head);

  const body = el('div', 'modal-body');
  const platformRow = el('div', 'form-row');
  platformRow.append(el('label', '', 'Platform'));
  const platformSelect = el('select');
  const options = state.platforms.slice().sort((a, b) => {
    if ((b.count > 0) - (a.count > 0)) return (b.count > 0) - (a.count > 0);
    return a.name.localeCompare(b.name);
  });
  for (const platform of options) {
    const option = el('option', '', `${platform.name}${platform.count ? ` (${platform.count})` : ''}`);
    option.value = platform.slug;
    if (state.filters.platform === platform.slug) option.selected = true;
    platformSelect.append(option);
  }
  platformRow.append(platformSelect);
  const detectNote = el('small', 'upload-detect', '');
  platformRow.append(detectNote);
  body.append(platformRow);

  let librarySelect = null;
  if (state.libraries.length > 1) {
    const libraryRow = el('div', 'form-row');
    libraryRow.append(el('label', '', 'Library'));
    librarySelect = el('select');
    for (const library of state.libraries) {
      const option = el('option', '', `${library.name} — ${library.path}`);
      option.value = String(library.id);
      librarySelect.append(option);
    }
    libraryRow.append(librarySelect);
    body.append(libraryRow);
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
  modal.append(body);

  const foot = el('div', 'modal-foot');
  const cancel = el('button', 'btn ghost', 'Cancel');
  cancel.type = 'button';
  cancel.addEventListener('click', closeModal);
  const submit = el('button', 'btn primary', 'Upload');
  submit.type = 'button';
  submit.disabled = true;
  foot.append(cancel, submit);
  modal.append(foot);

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
    xhr.upload.addEventListener('progress', (event) => {
      if (!event.lengthComputable) return;
      progress.classList.remove('hidden');
      progressBar.style.width = `${Math.round((event.loaded / event.total) * 100)}%`;
    });
    submit.disabled = true;
    submit.textContent = 'Uploading…';
    xhr.addEventListener('load', () => {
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
      submit.disabled = false;
      submit.textContent = 'Upload';
      toast('Upload failed', 'error');
    });
    xhr.send(selectedFile);
  });

  openModal(modal);
}

/* ---------- metadata editor ---------- */

function imageExtension(name) {
  const extension = String(name || '').split('.').pop().toLowerCase();
  if (extension === 'jpeg') return 'jpg';
  return ['png', 'jpg', 'webp', 'gif'].includes(extension) ? extension : 'png';
}

function textField(label, value, placeholder = '') {
  const row = el('div', 'form-row');
  row.append(el('label', '', label));
  const input = el('input');
  input.type = 'text';
  input.value = value || '';
  if (placeholder) input.placeholder = placeholder;
  row.append(input);
  return { row, input };
}

function openMetadataEditor(game) {
  if (!requireWrites()) return;

  let objectUrl = null;
  function discard() {
    if (objectUrl) {
      URL.revokeObjectURL(objectUrl);
      objectUrl = null;
    }
    if (shotObjectUrl) {
      URL.revokeObjectURL(shotObjectUrl);
      shotObjectUrl = null;
    }
    closeModal();
  }

  const modal = el('div', 'modal editor');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', 'Edit metadata'));
  headText.append(el('p', '', 'Saved to the ROM folder as gamelist.xml, so it survives rescans.'));
  head.append(headText);
  const close = el('button', 'icon-btn', '×');
  close.type = 'button';
  close.addEventListener('click', discard);
  head.append(close);
  modal.append(head);

  const body = el('div', 'modal-body');

  /* cover art */
  const coverRow = el('div', 'cover-edit');
  const preview = el('div', 'cover-preview');
  const previewImage = el('img');
  previewImage.alt = '';
  previewImage.style.display = 'none';
  const previewEmpty = el('span', '', 'No cover');
  preview.append(previewImage, previewEmpty);
  coverRow.append(preview);

  let pendingArt = null;
  function showPreview(url, isObjectUrl = false) {
    if (objectUrl && objectUrl !== url) {
      URL.revokeObjectURL(objectUrl);
      objectUrl = null;
    }
    if (!url) {
      previewImage.style.display = 'none';
      previewImage.removeAttribute('src');
      previewEmpty.style.display = '';
      return;
    }
    if (isObjectUrl) objectUrl = url;
    previewImage.src = url;
    previewImage.style.display = '';
    previewEmpty.style.display = 'none';
  }
  if (game.art && game.art.box) {
    previewImage.src = artUrl(game, 'box');
    previewImage.style.display = '';
    previewEmpty.style.display = 'none';
  }

  const coverControls = el('div', 'cover-controls');
  coverControls.append(el('small', '', 'Cover art'));
  const coverButtons = el('div', 'cover-row');
  const chooseCover = el('button', 'btn tiny ghost', 'Choose image');
  chooseCover.type = 'button';
  const fetchCover = el('button', 'btn tiny ghost', 'Fetch from libretro');
  fetchCover.type = 'button';
  fetchCover.disabled = !LIBRETRO_REPOS[game.platform];
  if (!LIBRETRO_REPOS[game.platform])
    fetchCover.title = 'No cover source for this console yet';
  coverButtons.append(chooseCover, fetchCover);
  coverControls.append(coverButtons);
  const coverStatus = el('small', 'cover-status', LIBRETRO_REPOS[game.platform]
    ? 'Uses the libretro-thumbnails project. No account or API key needed.'
    : 'Upload an image or place artwork next to the ROM.');
  coverControls.append(coverStatus);
  const coverInput = el('input');
  coverInput.type = 'file';
  coverInput.accept = 'image/png,image/jpeg,image/webp,image/gif';
  coverInput.className = 'hidden';
  coverControls.append(coverInput);
  coverRow.append(coverControls);
  body.append(coverRow);

  /* screenshot */
  const shotRow = el('div', 'cover-edit');
  const shotPreview = el('div', 'cover-preview');
  const shotImage = el('img');
  shotImage.alt = '';
  shotImage.style.display = 'none';
  const shotEmpty = el('span', '', 'No screenshot');
  shotPreview.append(shotImage, shotEmpty);
  shotRow.append(shotPreview);

  let pendingScreenshot = null;
  let shotObjectUrl = null;
  function showShotPreview(url, isObjectUrl = false) {
    if (shotObjectUrl && shotObjectUrl !== url) {
      URL.revokeObjectURL(shotObjectUrl);
      shotObjectUrl = null;
    }
    if (!url) {
      shotImage.style.display = 'none';
      shotImage.removeAttribute('src');
      shotEmpty.style.display = '';
      return;
    }
    if (isObjectUrl) shotObjectUrl = url;
    shotImage.src = url;
    shotImage.style.display = '';
    shotEmpty.style.display = 'none';
  }
  if (game.art && game.art.screenshot) {
    shotImage.src = artUrl(game, 'screenshot');
    shotImage.style.display = '';
    shotEmpty.style.display = 'none';
  }

  const shotControls = el('div', 'cover-controls');
  shotControls.append(el('small', '', 'Screenshot'));
  const shotButtons = el('div', 'cover-row');
  const chooseShot = el('button', 'btn tiny ghost', 'Choose image');
  chooseShot.type = 'button';
  const fetchShot = el('button', 'btn tiny ghost', 'Fetch from libretro');
  fetchShot.type = 'button';
  fetchShot.disabled = !LIBRETRO_REPOS[game.platform];
  if (!LIBRETRO_REPOS[game.platform])
    fetchShot.title = 'No screenshot source for this console yet';
  shotButtons.append(chooseShot, fetchShot);
  shotControls.append(shotButtons);
  const shotStatus = el('small', 'cover-status', LIBRETRO_REPOS[game.platform]
    ? 'In-game snap from libretro-thumbnails; a title screen is used when no snap exists.'
    : 'Upload an image or place a screenshot next to the ROM.');
  shotControls.append(shotStatus);
  const shotInput = el('input');
  shotInput.type = 'file';
  shotInput.accept = 'image/png,image/jpeg,image/webp,image/gif';
  shotInput.className = 'hidden';
  shotControls.append(shotInput);
  shotRow.append(shotControls);
  body.append(shotRow);

  chooseShot.addEventListener('click', () => shotInput.click());
  shotInput.addEventListener('change', () => {
    const file = shotInput.files && shotInput.files[0];
    if (!file) return;
    if (!file.type.startsWith('image/')) {
      toast('Choose an image file', 'error');
      return;
    }
    pendingScreenshot = { blob: file, extension: imageExtension(file.name) };
    showShotPreview(URL.createObjectURL(file), true);
    shotStatus.textContent = `${file.name} · ready to save`;
  });
  fetchShot.addEventListener('click', async () => {
    fetchShot.disabled = true;
    const label = fetchShot.textContent;
    fetchShot.textContent = 'Fetching…';
    shotStatus.textContent = 'Looking through libretro screenshots…';
    try {
      const art = await fetchLibretroArt(game, 'screenshot');
      pendingScreenshot = { blob: art.blob, extension: art.extension };
      showShotPreview(URL.createObjectURL(art.blob), true);
      shotStatus.textContent = art.sourceKind === 'title'
        ? `Matched title screen ${art.name}`
        : `Matched ${art.name}`;
    } catch (error) {
      shotStatus.textContent = error.message;
      toast(error.message, 'error');
    } finally {
      fetchShot.disabled = !LIBRETRO_REPOS[game.platform];
      fetchShot.textContent = label;
    }
  });

  const autoBar = el('div', 'auto-bar');
  const autoButton = el('button', 'btn tiny ghost', '✦ Auto-fill details');
  autoButton.type = 'button';
  const autoStatus = el('small', 'auto-status',
    'Suggests a release date, companies, genre and description. Only empty fields are filled.');
  autoBar.append(autoButton, autoStatus);
  body.append(autoBar);

  chooseCover.addEventListener('click', () => coverInput.click());
  coverInput.addEventListener('change', () => {
    const file = coverInput.files && coverInput.files[0];
    if (!file) return;
    if (!file.type.startsWith('image/')) {
      toast('Choose an image file', 'error');
      return;
    }
    pendingArt = { blob: file, extension: imageExtension(file.name) };
    const url = URL.createObjectURL(file);
    showPreview(url, true);
    coverStatus.textContent = `${file.name} · ready to save`;
  });

  fetchCover.addEventListener('click', async () => {
    fetchCover.disabled = true;
    const label = fetchCover.textContent;
    fetchCover.textContent = 'Fetching…';
    coverStatus.textContent = 'Looking through libretro box art…';
    try {
      const art = await fetchCoverArt(game);
      pendingArt = { blob: art.blob, extension: art.extension };
      const url = URL.createObjectURL(art.blob);
      showPreview(url, true);
      coverStatus.textContent = `Matched ${art.name}`;
    } catch (error) {
      coverStatus.textContent = error.message;
      toast(error.message, 'error');
    } finally {
      fetchCover.disabled = !LIBRETRO_REPOS[game.platform];
      fetchCover.textContent = label;
    }
  });

  const titleField = textField('Title', game.title);
  body.append(titleField.row);

  const consoleField = el('div', 'form-row');
  consoleField.append(el('label', '', 'Console'));
  const consoleSelect = el('select');
  const platformOptions = state.platforms.slice().sort((a, b) =>
    a.name.localeCompare(b.name));
  for (const platform of platformOptions) {
    const option = el('option', '', platform.name);
    option.value = platform.slug;
    if (platform.slug === game.platform) option.selected = true;
    consoleSelect.append(option);
  }
  consoleField.append(consoleSelect);

  const dateField = textField('Release date', game.releaseDate, '1996-08-01 or 1996');
  const regionField = textField('Region', game.region, 'USA, Europe, Japan…');
  const splitOne = el('div', 'form-split three');
  splitOne.append(consoleField, dateField.row, regionField.row);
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

  modal.append(body);

  const foot = el('div', 'modal-foot');
  const cancel = el('button', 'btn ghost', 'Cancel');
  cancel.type = 'button';
  cancel.addEventListener('click', discard);
  const save = el('button', 'btn primary', 'Save metadata');
  save.type = 'button';
  foot.append(cancel, save);
  modal.append(foot);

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
      for (const [kind, pending] of [
        ['box', pendingArt],
        ['screenshot', pendingScreenshot],
      ]) {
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
      if (objectUrl) URL.revokeObjectURL(objectUrl);
      if (shotObjectUrl) URL.revokeObjectURL(shotObjectUrl);
      closeModal();
      toast(pendingArt || pendingScreenshot
        ? 'Metadata and artwork saved'
        : 'Metadata saved', 'success');
      await reloadDetail();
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
  if (!confirm(`Fetch ${imageCount} missing image${imageCount === 1 ? '' : 's'} for ${missing.length} game${missing.length === 1 ? '' : 's'}? This queries libretro-thumbnails on GitHub.`)) return;

  const modal = el('div', 'modal');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', 'Fetching artwork'));
  headText.append(el('p', '',
    `Matching ${imageCount} image${imageCount === 1 ? '' : 's'} across ${missing.length} game${missing.length === 1 ? '' : 's'} against libretro-thumbnails.`));
  head.append(headText);
  const close = el('button', 'icon-btn', '×');
  close.type = 'button';
  close.addEventListener('click', closeModal);
  head.append(close);
  modal.append(head);

  const body = el('div', 'modal-body');
  const status = el('p', 'scrape-status', 'Starting…');
  const progress = el('div', 'progress');
  const bar = el('div');
  progress.append(bar);
  const log = el('div', 'scrape-log');
  body.append(status, progress, log);
  modal.append(body);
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

  const modal = el('div', 'modal wide');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', 'Fill metadata'));
  headText.append(el('p', '', `Looking up ${candidates.length} game${candidates.length === 1 ? '' : 's'} on Wikidata and Wikipedia.` +
    (truncated ? ` ${pending.length - candidates.length} more can be done in another batch.` : '')));
  head.append(headText);
  const close = el('button', 'icon-btn', '×');
  close.type = 'button';
  head.append(close);
  modal.append(head);

  const body = el('div', 'modal-body');
  const status = el('p', 'scrape-status', 'Starting…');
  const progress = el('div', 'progress');
  const bar = el('div');
  progress.append(bar);
  body.append(status, progress);
  const results = el('div', 'queue-results');
  body.append(results);
  modal.append(body);

  const foot = el('div', 'modal-foot');
  const cancel = el('button', 'btn ghost', 'Close');
  cancel.type = 'button';
  foot.append(cancel);
  const apply = el('button', 'btn primary', 'Apply');
  apply.type = 'button';
  apply.disabled = true;
  foot.append(apply);
  modal.append(foot);

  let stopped = false;
  close.addEventListener('click', () => {
    stopped = true;
    closeModal();
  });
  cancel.addEventListener('click', () => {
    stopped = true;
    closeModal();
  });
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

/* ---------- manage libraries ---------- */

async function openManage() {
  if (!requireWrites()) return;
  let libraries = [];
  try { libraries = await api('/api/libraries'); } catch (error) { toast(error.message, 'error'); return; }
  const modal = el('div', 'modal');
  const head = el('div', 'modal-head');
  const headText = el('div');
  headText.append(el('h2', '', 'Libraries'));
  headText.append(el('p', '', 'Each library is a folder crom indexes. Files are never moved or modified.'));
  head.append(headText);
  const close = el('button', 'icon-btn', '×');
  close.type = 'button';
  close.addEventListener('click', closeModal);
  head.append(close);
  modal.append(head);

  const body = el('div', 'modal-body');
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
      const remove = el('button', 'btn tiny danger', 'Remove');
      remove.type = 'button';
      remove.addEventListener('click', async () => {
        if (!confirm(`Remove the library “${library.name}”? Media files will stay on disk.`)) return;
        try {
          await api(`/api/remove-library?id=${library.id}`, { method: 'POST' });
          toast('Library removed', 'success');
          libraries = await api('/api/libraries');
          renderLibraries(libraries);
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
  body.append(el('div', 'divider'));

  const formTitle = el('div', 'section-title');
  formTitle.append(document.createTextNode('Add a library'));
  body.append(formTitle);
  const nameRow = el('div', 'form-row');
  nameRow.append(el('label', '', 'Name'));
  const name = el('input');
  name.type = 'text';
  name.placeholder = 'e.g. Handhelds';
  nameRow.append(name);
  body.append(nameRow);
  const pathRow = el('div', 'form-row');
  pathRow.append(el('label', '', 'Folder on the server'));
  const path = el('input');
  path.type = 'text';
  path.placeholder = '/Users/you/ROMs';
  pathRow.append(path);
  const hint = el('small', '', 'Use an absolute path. If the folder contains platform subfolders (nes, snes, psx…), crom detects them automatically.');
  pathRow.append(hint);
  body.append(pathRow);
  body.append(status);

  const bulkDivider = el('div', 'divider');
  body.append(bulkDivider);
  const artTitle = el('div', 'section-title');
  artTitle.append(document.createTextNode('Bulk tools'));
  body.append(artTitle);
  const artHelp = el('p', 'manage-help',
    'Fill in missing box art and screenshots from libretro-thumbnails, and suggest dates, companies, genre and descriptions from Wikidata and Wikipedia. Existing values are left alone, matches are shown for review, and everything is saved next to each ROM.');
  body.append(artHelp);
  const artRow = el('div', 'manage-actions');
  const fetchAll = el('button', 'btn', 'Fetch missing artwork');
  fetchAll.type = 'button';
  fetchAll.addEventListener('click', () => {
    closeModal();
    fetchMissingArtwork();
  });
  const fillDetails = el('button', 'btn', 'Fill missing details');
  fillDetails.type = 'button';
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
    const biosTitle = el('div', 'section-title');
    biosTitle.append(document.createTextNode('BIOS'));
    body.append(biosTitle);
    body.append(el('p', 'manage-help',
      'Firmware for PlayStation, Sega CD, PC-FX, Saturn, 3DO and Atari Lynx. Files live in the library’s bios/<platform>/ folder and are passed to EmulatorJS automatically.'));

    let biosLibrarySelect = null;
    if (libraries.length > 1) {
      const libRow = el('div', 'form-row');
      libRow.append(el('label', '', 'Library'));
      biosLibrarySelect = el('select');
      for (const library of libraries) {
        const option = el('option', '', library.name);
        option.value = String(library.id);
        biosLibrarySelect.append(option);
      }
      libRow.append(biosLibrarySelect);
      body.append(libRow);
    }

    const platformRow = el('div', 'form-row');
    platformRow.append(el('label', '', 'System'));
    const biosPlatformSelect = el('select');
    platformRow.append(biosPlatformSelect);
    body.append(platformRow);

    const biosStatus = el('p', 'bios-status', '');
    const biosHint = el('p', 'manage-help', '');
    body.append(biosStatus, biosHint);

    const biosActions = el('div', 'manage-actions');
    const biosFile = el('input');
    biosFile.type = 'file';
    biosFile.className = 'hidden';
    const chooseBios = el('button', 'btn', 'Choose BIOS file');
    chooseBios.type = 'button';
    const uploadBios = el('button', 'btn primary', 'Upload BIOS');
    uploadBios.type = 'button';
    uploadBios.disabled = true;
    const removeBios = el('button', 'btn danger', 'Remove BIOS');
    removeBios.type = 'button';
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
      if (!confirm(`Remove ${entry.filename}?`)) return;
      try {
        const params = new URLSearchParams({
          platform: entry.platform,
          library: biosLibraryId(),
        });
        await api(`/api/bios?${queryString(params)}`, { method: 'DELETE' });
        toast('BIOS removed', 'success');
        await refreshBios(entry.platform);
      } catch (error) {
        toast(error.message, 'error');
      }
    });

    refreshBios().catch((error) => toast(error.message, 'error'));
  }

  modal.append(body);

  const foot = el('div', 'modal-foot');
  const cancel = el('button', 'btn ghost', 'Close');
  cancel.type = 'button';
  cancel.addEventListener('click', closeModal);
  const submit = el('button', 'btn primary', 'Add library');
  submit.type = 'button';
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
  foot.append(cancel);
  modal.append(foot);

  openModal(modal);
}

/* ---------- scanning ---------- */

async function rescan() {
  if (!requireWrites()) return;
  if (!state.libraries.length) {
    openManage();
    return;
  }
  const button = $('#scan-btn');
  button.classList.add('spinning');
  button.disabled = true;
  toast('Rescanning libraries…');
  try {
    const result = await api('/api/scan', { method: 'POST' });
    toast(`Scan complete — ${result.games.toLocaleString(UI_LOCALE)} games indexed`, 'success');
    await refreshCounts();
    await loadGames(true);
  } catch (error) {
    toast(error.message, 'error');
  } finally {
    button.classList.remove('spinning');
    button.disabled = false;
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
      return;
    }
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
  $('#sort').addEventListener('change', (event) => {
    state.filters.sort = event.target.value;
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
  $('#select-btn').addEventListener('click', () => setSelectMode(!state.selectMode));
  $('#manage-btn').addEventListener('click', openManage);
  $('#overlay').addEventListener('click', closeDetail);
  $('#empty-action').addEventListener('click', () => {
    if (!state.libraries.length) return openManage();
    if (state.page === 'search') {
      clearSearch();
      return;
    }
    const hasFilters = state.filters.q || state.filters.platform || state.filters.favorite || state.filters.status || state.filters.sort === 'recent';
    if (hasFilters) {
      $('#search-input').value = '';
      state.filters = { platform: '', q: '', favorite: false, status: '', sort: 'title', library: 0 };
      $('#sort').value = 'title';
      renderNav();
      renderChips();
      loadGames(true);
    } else {
      openUpload();
    }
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
      closeDetail();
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
}

/* ---------- start ---------- */

syncViewButtons();
bindEvents();
window.addEventListener('resize', scheduleGridJustify);
loadAll();
