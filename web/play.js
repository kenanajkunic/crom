'use strict';

const UI_LOCALE = 'en-US';
const ART_CACHE_VERSION = '2';

const $ = (selector, root = document) => root.querySelector(selector);
const $$ = (selector, root = document) => Array.from(root.querySelectorAll(selector));

const overview = window.location.pathname.startsWith('/game/');
const match = window.location.pathname.match(/^\/(?:play|game)\/(\d+)\/?$/);
let gameId = match ? Number(match[1]) : 0;
document.body.classList.remove('overview-mode', 'emulator-mode');
document.body.classList.add(overview ? 'overview-mode' : 'emulator-mode');

const status = {
  game: null,
  config: { emulatorjs: false, writes: false },
  saves: [],
  syncing: false,
  autosaveTimer: null,
  core: null,
  coreInfo: null,
  saveSignature: null,
  discs: null,
  gameRunning: false,
  selectedSave: null,
  selectedState: null,
  fullscreenOnPlay: false,
  exiting: false,
  unloading: false,
  uploadFile: null,
  played: false,
  bios: null,
  playActive: false,
  playStarted: 0,
  playSeconds: 0,
  playReported: 0,
  playTimer: null,
};

function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined && text !== null) node.textContent = text;
  return node;
}

/* The player page has no shared modal helpers, so this is the small confirm
   dialog it uses instead of window.confirm. */
function confirmDialog({
  title = 'Confirm',
  message = '',
  confirmLabel = 'Confirm',
  danger = false,
} = {}) {
  return new Promise((resolve) => {
    const previous = document.activeElement;
    let settled = false;
    const wrap = el('div', 'modal-wrap');
    wrap.setAttribute('role', 'dialog');
    wrap.setAttribute('aria-modal', 'true');
    const modal = el('div', 'modal');
    const head = el('div', 'modal-head');
    const headText = el('div');
    const heading = el('h2', '', title);
    heading.id = 'confirm-title';
    headText.append(heading);
    if (message) headText.append(el('p', '', message));
    head.append(headText);
    const close = el('button', 'icon-btn', '×');
    close.type = 'button';
    close.setAttribute('aria-label', 'Close');
    head.append(close);
    const body = el('div', 'modal-body');
    const foot = el('div', 'modal-foot');
    const cancel = el('button', 'btn ghost', 'Cancel');
    cancel.type = 'button';
    const confirm = el('button',
      `btn ${danger ? 'danger' : 'primary'}`, confirmLabel);
    confirm.type = 'button';
    foot.append(cancel, confirm);
    modal.append(head, body, foot);
    wrap.append(modal);
    wrap.setAttribute('aria-labelledby', heading.id);
    document.body.append(wrap);

    const finish = (value) => {
      if (settled) return;
      settled = true;
      document.removeEventListener('keydown', onKey, true);
      wrap.remove();
      if (previous && previous.isConnected) {
        previous.focus();
      } else {
        const close = $('#saves-close');
        if (close && close.offsetParent !== null) close.focus();
        else $('#saves-toggle')?.focus();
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
    close.addEventListener('click', () => finish(false));
    cancel.addEventListener('click', () => finish(false));
    confirm.addEventListener('click', () => finish(true));
    wrap.addEventListener('click', (event) => {
      if (event.target === wrap) finish(false);
    });
    document.addEventListener('keydown', onKey, true);
    confirm.focus();
  });
}

/* Send the game page's Back link to wherever the player came from. The
   referrer covers a normal card click; sessionStorage covers a reload, where
   the referrer is the game page itself. */
const RETURN_KEY = 'crom.library-return';

function setBackLink() {
  const back = $('.play-back');
  if (!back) return;
  let target = '/';
  const usable = (url) =>
    url.origin === window.location.origin &&
    url.pathname.startsWith('/') &&
    !url.pathname.startsWith('//') &&
    url.pathname !== window.location.pathname &&
    !url.pathname.startsWith('/play/');
  try {
    if (document.referrer) {
      const referrer = new URL(document.referrer);
      if (usable(referrer))
        target = `${referrer.pathname}${referrer.search}`;
    }
    if (target === '/') {
      const raw = sessionStorage.getItem(RETURN_KEY);
      if (raw) {
        const saved = JSON.parse(raw);
        if (saved && saved.url) {
          const url = new URL(saved.url, window.location.origin);
          if (usable(url))
            target = `${url.pathname}${url.search}`;
        }
      }
    }
  } catch (_) { /* referrer/storage can be unavailable */ }
  back.href = target;
  back.title = 'Back';
}

/* Cover art fades in once decoded; the container already has the media
   background, so there is no flash of a white box. */
function mediaImage(src) {
  const img = el('img');
  img.decoding = 'async';
  img.classList.add('media-img');
  img.addEventListener('load',
    () => img.classList.add('is-loaded'), { once: true });
  img.src = src;
  if (img.complete) img.classList.add('is-loaded');
  return img;
}

function toast(message, type = '') {
  const node = el('div', `toast ${type}`.trim());
  node.setAttribute('role', type === 'error' ? 'alert' : 'status');
  const text = el('span', 'toast-text', message);
  const close = el('button', 'toast-close', '×');
  close.type = 'button';
  close.setAttribute('aria-label', 'Dismiss notification');
  node.append(text, close);

  const duration = type === 'error' ? 7000 : 4000;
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
    clearTimeout(timer);
    timer = setTimeout(remove, duration);
  };
  close.addEventListener('click', remove);
  node.addEventListener('pointerenter', () => clearTimeout(timer));
  node.addEventListener('pointerleave', start);
  node.addEventListener('focusin', () => clearTimeout(timer));
  node.addEventListener('focusout', (event) => {
    if (!node.contains(event.relatedTarget)) start();
  });
  $('#toasts').append(node);
  start();
}

function formatSize(bytes) {
  if (!bytes && bytes !== 0) return '';
  const units = ['B', 'KB', 'MB', 'GB'];
  let value = bytes;
  let unit = 0;
  while (value >= 1024 && unit < units.length - 1) { value /= 1024; unit++; }
  const digits = value >= 100 || unit === 0 ? 0 : value >= 10 ? 1 : 2;
  return `${value.toFixed(digits)} ${units[unit]}`;
}

function formatDate(seconds) {
  if (!seconds) return 'never';
  return new Date(seconds * 1000).toLocaleString(UI_LOCALE, {
    month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit',
    hour12: false,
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

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function safeName(extension) {
  const base = (status.game && status.game.title ? status.game.title : 'game')
    .replace(/[\\/:*?"<>|\u0000-\u001f]/g, '_')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, 90);
  return `${base || 'game'}.${extension}`;
}

function saveUrl(save) {
  return `/api/games/${gameId}/saves/${encodeURIComponent(save.kind)}/${encodeURIComponent(save.filename)}`;
}

function stateCompatible(save) {
  if (save.kind !== 'state') return true;
  if (save.core) return save.core === status.core;
  return !(status.coreInfo && status.coreInfo.core);
}

function latest(kind) {
  const filtered = status.saves.filter((save) =>
    save.kind === kind && (kind !== 'state' || stateCompatible(save)));
  filtered.sort((a, b) => (b.updatedAt || 0) - (a.updatedAt || 0));
  return filtered[0] || null;
}

function manager() {
  const emulator = window.EJS_emulator;
  return emulator && emulator.gameManager ? emulator.gameManager : null;
}

/* ---------- rendering ---------- */

function renderHeader() {
  const game = status.game;
  document.title = `${game.title} · crom`;
  $('#game-title').textContent = game.title;
  const bits = [game.platformName || game.platform];
  if (game.year) bits.push(String(game.year));
  if (game.region) bits.push(game.region);
  if (game.genre) bits.push(game.genre);
  $('#game-sub').textContent = bits.join(' · ');
  const description = document.querySelector('meta[name="description"]');
  if (description)
    description.content = `${game.title}${game.platformName ? ` for ${game.platformName}` : ''} in your crom library.`;
  $('#download-rom').href = `/api/games/${game.id}/rom`;
  const lobbyDownload = $('#lobby-download');
  if (lobbyDownload) lobbyDownload.href = `/api/games/${game.id}/rom`;

  $('#side-platform').textContent = game.platformName || game.platform || 'ROM';
  $('#side-title').textContent = game.title;
  const meta = [];
  if (game.developer) meta.push(game.developer);
  if (game.year) meta.push(String(game.year));
  if (game.size) meta.push(formatSize(game.size));
  const played = formatDuration(game.playSeconds);
  if (played) meta.push(`${played} played`);
  $('#side-meta').textContent = meta.join(' · ');

  const cover = $('#side-cover');
  cover.replaceChildren();
  if (game.art && game.art.box) {
    const img = mediaImage(
      `/api/games/${game.id}/art?kind=box&v=${ART_CACHE_VERSION}`);
    img.alt = '';
    img.addEventListener('error', () => {
      img.remove();
      cover.append(fallbackCover());
    }, { once: true });
    cover.append(img);
  } else {
    cover.append(fallbackCover());
  }

  const core = status.core || game.core || null;
  $('#core-info').textContent = core
    ? `Core: ${core}${status.config.emulatorjs ? '' : ' · EmulatorJS not installed'}`
    : 'No emulator core mapped';

  if (!status.config.writes) {
    $('#sync-now').disabled = true;
    $('#upload-button').disabled = true;
    $('#sync-status').textContent = 'Writes are disabled for this client';
  }
  renderBiosNote();
}

function renderBiosNote() {
  const note = $('#bios-note');
  const bios = status.bios;
  if (!bios) {
    note.classList.add('hidden');
    return;
  }
  note.classList.remove('hidden');
  note.classList.toggle('warn', !bios.present && bios.required);
  if (bios.present)
    note.textContent = `BIOS: ${bios.filename}`;
  else if (bios.required)
    note.textContent = `No BIOS found — ${bios.name} needs one. Upload it under Libraries → BIOS.`;
  else
    note.textContent = 'No BIOS installed (optional); some games may not boot.';
}

function fallbackCover() {
  const box = el('div', 'placeholder grad-0');
  box.append(el('span', 'mono-mark', (status.game.platform || 'ROM').toUpperCase().slice(0, 4)));
  return box;
}

/* ---------- game overview ---------- */

function renderLobbyCover() {
  const cover = $('#lobby-cover');
  cover.replaceChildren();
  const game = status.game;
  if (game.art && game.art.box) {
    const img = mediaImage(
      `/api/games/${game.id}/art?kind=box&v=${ART_CACHE_VERSION}`);
    img.alt = '';
    img.addEventListener('error', () => {
      img.remove();
      cover.append(fallbackCover());
    }, { once: true });
    cover.append(img);
  } else {
    cover.append(fallbackCover());
  }
}

function renderLobbyBios() {
  const note = $('#lobby-bios');
  const bios = status.bios;
  if (!bios) {
    note.classList.add('hidden');
    return;
  }
  note.classList.remove('hidden');
  note.classList.toggle('warn', !bios.present && bios.required);
  if (bios.present)
    note.textContent = `BIOS: ${bios.filename}`;
  else if (bios.required)
    note.textContent = `No BIOS found — ${bios.name} needs one. Upload it under Libraries → BIOS.`;
  else
    note.textContent = 'No BIOS installed (optional); some games may not boot.';
}

function renderLobbyChoice(kind) {
  const wrap = kind === 'save' ? $('#lobby-save-wrap') : $('#lobby-state-wrap');
  const select = kind === 'save' ? $('#lobby-save') : $('#lobby-state');
  const assets = status.saves
    .filter((save) => save.kind === kind &&
      (kind !== 'state' || stateCompatible(save)))
    .sort((a, b) => (b.updatedAt || 0) - (a.updatedAt || 0));
  if (!assets.length) {
    wrap.classList.add('hidden');
    select.replaceChildren();
    return;
  }
  wrap.classList.remove('hidden');
  select.replaceChildren();
  const none = el('option', '',
    kind === 'save' ? 'Start empty' : 'No state');
  none.value = '';
  select.append(none);
  for (const asset of assets) {
    const option = el('option', '', asset.filename);
    option.value = asset.filename;
    if (asset.core)
      option.textContent += ` · ${asset.core}`;
    select.append(option);
  }
  const selected = kind === 'save' ? status.selectedSave : status.selectedState;
  select.value = selected ? selected.filename : '';
  select.onchange = () => {
    const asset = assets.find((save) => save.filename === select.value) || null;
    if (kind === 'save') status.selectedSave = asset;
    else status.selectedState = asset;
    syncPlayAction();
  };
}

function renderLobbyAdvanced() {
  const info = status.coreInfo;
  const options = (info && info.options) || [];
  const advanced = $('#lobby-advanced');
  const coreWrap = $('#lobby-core-wrap');
  const coreSelect = $('#lobby-core');
  const discNote = $('#lobby-disc-note');
  const multiDisc = status.discs && status.discs.length > 1;

  if (options.length) {
    coreWrap.classList.remove('hidden');
    coreSelect.replaceChildren();
    const fallback = el('option', '', 'Default');
    fallback.value = '';
    coreSelect.append(fallback);
    for (const core of options) {
      const option = el('option', '', core);
      option.value = core;
      coreSelect.append(option);
    }
    coreSelect.value = (info && info.core) || '';
    coreSelect.disabled = !status.config.writes;
    coreSelect.onchange = async () => {
      const next = coreSelect.value;
      if (next === ((status.coreInfo && status.coreInfo.core) || '')) return;
      coreSelect.disabled = true;
      try {
        status.coreInfo = await api(
          `/api/games/${gameId}/core?core=${encodeURIComponent(next)}`,
          { method: 'POST' });
        status.core = status.coreInfo.core || status.game.core || null;
        status.selectedState = latest('state');
        const sidebar = $('#core-select');
        if (sidebar) sidebar.value = status.coreInfo.core || '';
        renderHeader();
        renderLobby();
      } catch (error) {
        toast(error.message, 'error');
        coreSelect.disabled = false;
        coreSelect.value = (status.coreInfo && status.coreInfo.core) || '';
      }
    };
  } else {
    coreWrap.classList.add('hidden');
    coreSelect.replaceChildren();
  }

  if (multiDisc) {
    discNote.classList.remove('hidden');
    discNote.textContent =
      `${status.discs.length} discs · swap from the emulator's disk menu.`;
  } else {
    discNote.classList.add('hidden');
  }
  advanced.classList.toggle('hidden', !options.length && !multiDisc);
}

function renderLobby() {
  const game = status.game;
  if (!game) return;
  $('#lobby-platform').textContent = game.platformName || game.platform || 'ROM';
  $('#lobby-title').textContent = game.title;
  const bits = [];
  if (game.year) bits.push(String(game.year));
  if (game.region) bits.push(game.region);
  if (game.size) bits.push(formatSize(game.size));
  const played = formatDuration(game.playSeconds);
  if (played) bits.push(`${played} played`);
  if (game.saveCount) bits.push(`${game.saveCount} save${game.saveCount === 1 ? '' : 's'}`);
  $('#lobby-meta').textContent = bits.join(' · ');

  const tags = $('#lobby-tags');
  tags.replaceChildren();
  for (const tag of [game.genre, game.developer, game.publisher,
    game.players ? `${game.players} players` : '']) {
    if (tag) tags.append(el('span', 'lobby-tag', tag));
  }
  tags.classList.toggle('hidden', !tags.childElementCount);

  const description = $('#lobby-description');
  description.textContent = game.description || '';
  description.classList.toggle('hidden', !game.description);

  const favorite = $('#lobby-favorite');
  favorite.classList.toggle('on', Boolean(game.favorite));
  favorite.setAttribute('aria-pressed', game.favorite ? 'true' : 'false');
  favorite.querySelector('.label').textContent =
    game.favorite ? 'Favorited' : 'Favorite';

  const edit = $('#lobby-edit');
  if (edit) {
    edit.href = `/?edit=${game.id}`;
    edit.classList.toggle('is-disabled', !status.config.writes);
    edit.setAttribute('aria-disabled', status.config.writes ? 'false' : 'true');
    edit.title = status.config.writes
      ? 'Edit metadata and artwork'
      : 'Writes are disabled for this client';
  }

  renderLobbyCover();
  renderLobbyBios();
  renderLobbyChoice('save');
  renderLobbyChoice('state');
  renderLobbyAdvanced();
  $('#lobby-fullscreen').checked = status.fullscreenOnPlay;
  syncPlayAction();
  $('#sync-now').disabled = true;
}

/* The Play button says whether it resumes a save/state; Start fresh clears
   both picks and begins a clean run. */
function syncPlayAction() {
  const game = status.game;
  const play = $('#lobby-play');
  if (!game || !play) return;
  const core = status.core || game.core;
  const playable = status.config.emulatorjs && Boolean(core);
  const resume = status.selectedState || status.selectedSave;
  play.disabled = !playable;
  play.textContent = status.config.emulatorjs
    ? (core ? (resume ? '▶ Resume' : '▶ Play') : 'No emulator for this platform')
    : 'EmulatorJS not installed';
  play.title = playable
    ? (resume
      ? `Resume ${resume.kind === 'state' ? 'state' : 'save'} from ${formatDate(resume.updatedAt)}`
      : 'Start the emulator')
    : (status.config.emulatorjs
      ? 'No core is mapped for this platform'
      : 'Install EmulatorJS to play in the browser');
  const fresh = $('#lobby-fresh');
  if (fresh) {
    fresh.classList.toggle('hidden', !resume);
    fresh.disabled = !playable;
  }
}

/* ---------- overview tabs ---------- */

function renderOverviewTab(name) {
  const tabs = $$('.overview-tab');
  if (!tabs.length) return;
  const target = tabs.some((tab) => tab.dataset.tab === name) ? name : 'about';
  for (const tab of tabs) {
    const active = tab.dataset.tab === target;
    tab.classList.toggle('is-active', active);
    tab.setAttribute('aria-selected', active ? 'true' : 'false');
    tab.tabIndex = active ? 0 : -1;
  }
  for (const panel of $$('.overview-panel'))
    panel.classList.toggle('hidden', panel.dataset.panel !== target);
  if (window.history && history.replaceState) {
    const suffix = target === 'about' ? '' : `#${target}`;
    history.replaceState(null, '', `${location.pathname}${location.search}${suffix}`);
  }
}

function bindOverviewTabs() {
  const tabs = $$('.overview-tab');
  if (!tabs.length) return;
  for (const tab of tabs) {
    tab.addEventListener('click', () => renderOverviewTab(tab.dataset.tab));
    tab.addEventListener('keydown', (event) => {
      if (event.key !== 'ArrowLeft' && event.key !== 'ArrowRight') return;
      event.preventDefault();
      const index = tabs.indexOf(tab);
      const step = event.key === 'ArrowRight' ? 1 : -1;
      const next = tabs[(index + step + tabs.length) % tabs.length];
      next.focus();
      renderOverviewTab(next.dataset.tab);
    });
  }
  renderOverviewTab(location.hash.replace('#', '') || 'about');
}

function detailRow(label, value) {
  if (value === null || value === undefined || value === '') return null;
  const row = el('div', 'overview-detail-row');
  row.append(el('dt', '', label), el('dd', '', String(value)));
  return row;
}

function renderOverviewDetails() {
  const grid = $('#overview-details');
  const game = status.game;
  if (!grid || !game) return;
  const rows = [
    detailRow('Platform', game.platformName || game.platform),
    detailRow('Developer', game.developer),
    detailRow('Publisher', game.publisher),
    detailRow('Genre', game.genre),
    detailRow('Players', game.players),
    detailRow('Released', game.releaseDate || (game.year ? String(game.year) : '')),
    detailRow('Region', game.region),
    detailRow('Rating',
      game.rating != null ? `${Number(game.rating).toFixed(1)} / 10` : ''),
    detailRow('Core', status.core || game.core),
    detailRow('File', game.filename),
    detailRow('Size', formatSize(game.size)),
    detailRow('Time played', formatDuration(game.playSeconds)),
    detailRow('Last played', game.lastPlayed ? formatDate(game.lastPlayed) : ''),
    detailRow('Play count', game.playCount ? String(game.playCount) : ''),
    detailRow('Saves', game.saveCount
      ? `${game.saveCount} file${game.saveCount === 1 ? '' : 's'}` : ''),
  ].filter(Boolean);
  grid.replaceChildren();
  if (!rows.length) {
    grid.append(el('div', 'overview-empty', 'No details available for this game.'));
    return;
  }
  grid.append(...rows);
}

function renderOverviewNotes() {
  const game = status.game;
  const stars = $('#overview-stars');
  const note = $('#overview-rating-note');
  if (!game || !stars) return;

  function paint() {
    stars.replaceChildren();
    for (let value = 1; value <= 5; value++) {
      const star = el('button', `star${game.userRating >= value ? ' on' : ''}`, '★');
      star.type = 'button';
      star.title = `${value} star${value === 1 ? '' : 's'}`;
      star.disabled = !status.config.writes;
      star.addEventListener('click', async () => {
        const next = game.userRating === value ? 0 : value;
        try {
          await api(`/api/games/${gameId}/user?rating=${next}`, { method: 'POST' });
          game.userRating = next || null;
          paint();
          toast(next ? `Rated ${next} / 5` : 'Rating cleared', 'success');
        } catch (error) {
          toast(error.message, 'error');
        }
      });
      stars.append(star);
    }
    note.textContent = game.userRating ? `${game.userRating} / 5` : 'Not rated';
  }
  paint();

  const box = $('#overview-notes');
  if (!box) return;
  box.value = game.notes || '';
  box.disabled = !status.config.writes;
  box.addEventListener('input', () => {
    $('#overview-notes-state').textContent = 'Unsaved changes';
  });
  const save = $('#overview-notes-save');
  save.disabled = !status.config.writes;
  save.addEventListener('click', async () => {
    save.disabled = true;
    try {
      await api(`/api/games/${gameId}/user?notes=${encodeURIComponent(box.value)}`,
        { method: 'POST' });
      game.notes = box.value;
      $('#overview-notes-state').textContent = 'Saved just now';
      toast('Notes saved', 'success');
    } catch (error) {
      toast(error.message, 'error');
    } finally {
      save.disabled = !status.config.writes;
    }
  });
}

async function startGame() {
  if (status.gameRunning || !status.game) return;
  if (!status.config.emulatorjs) {
    toast('EmulatorJS is not installed', 'error');
    return;
  }
  if (!status.core && !status.game.core) {
    toast('No emulator core is available for this platform', 'error');
    return;
  }
  status.gameRunning = true;
  document.body.classList.remove('overview-mode');
  document.body.classList.add('emulator-mode');
  $('#play-lobby').classList.add('hidden');
  $('#play-stage').classList.remove('hidden');
  window.scrollTo({ top: 0 });
  await startEmulator();
  if (status.autosaveTimer) clearInterval(status.autosaveTimer);
  status.autosaveTimer = setInterval(autosave, 60000);
}

function beginPlay() {
  if (!status.game) return;
  const params = new URLSearchParams({ from: 'overview' });
  params.set('save', status.selectedSave ? status.selectedSave.filename : '');
  params.set('state', status.selectedState ? status.selectedState.filename : '');
  params.set('fullscreen', status.fullscreenOnPlay ? '1' : '0');
  const query = params.toString();
  window.location.assign(`/play/${gameId}${query ? `?${query}` : ''}`);
}

function applySetupParams() {
  const params = new URLSearchParams(window.location.search);
  const saveName = params.get('save');
  const stateName = params.get('state');
  if (params.has('save')) {
    status.selectedSave = saveName
      ? status.saves.find((save) =>
        save.kind === 'save' && save.filename === saveName) || null
      : null;
  }
  if (params.has('state')) {
    status.selectedState = stateName
      ? status.saves.find((save) =>
        save.kind === 'state' && save.filename === stateName) || null
      : null;
  }
  if (params.has('fullscreen'))
    status.fullscreenOnPlay = params.get('fullscreen') === '1';
}

async function exitToOverview() {
  if (status.exiting) return;
  status.exiting = true;
  flushPlayTime(true);
  try { await autosave(true); } catch (_) { /* best effort */ }
  const target = `/game/${gameId}`;
  const fromOverview =
    new URLSearchParams(window.location.search).get('from') === 'overview';
  if (fromOverview) window.history.back();
  else window.location.replace(target);
}

function installExitHook() {
  const emulator = window.EJS_emulator;
  if (!emulator || typeof emulator.on !== 'function') return;
  emulator.on('exit', () => {
    if (status.unloading || status.exiting) return;
    exitToOverview();
  });
}

async function toggleLobbyFavorite() {
  const game = status.game;
  if (!game) return;
  if (!status.config.writes) {
    toast('Writes are disabled for this client', 'error');
    return;
  }
  const next = !game.favorite;
  try {
    await api(`/api/games/${gameId}/user?favorite=${next ? 1 : 0}`,
      { method: 'POST' });
    game.favorite = next;
    renderLobby();
    toast(next ? 'Added to favorites' : 'Removed from favorites', 'success');
  } catch (error) {
    toast(error.message, 'error');
  }
}

function renderSaves() {
  const list = $('#save-list');
  list.replaceChildren();
  const saves = status.saves.slice();
  saves.sort((a, b) => {
    if (a.kind !== b.kind) return a.kind === 'save' ? -1 : 1;
    return (b.updatedAt || 0) - (a.updatedAt || 0);
  });
  $('#save-count').textContent = `${saves.length} file${saves.length === 1 ? '' : 's'}`;
  const tabCount = $('#tab-save-count');
  if (tabCount) tabCount.textContent = String(saves.length);
  if (!saves.length) {
    list.append(el('p', 'side-note', 'No saves yet. Saves and states you create in the player are mirrored here.'));
    return;
  }
  const zip = el('a', 'side-zip-all', 'Download all saves');
  zip.href = `/api/games/${gameId}/saves.zip`;
  zip.title = 'Download every save and state for this game as a zip';
  list.append(zip);
  for (const save of saves) {
    const row = el('div', 'side-save');
    row.append(el('span', `kind ${save.kind}`, save.kind === 'state' ? 'state' : 'save'));
    const name = el('span', 'name', save.filename);
    name.title = `${save.filename} · ${formatDate(save.updatedAt)}` +
      (save.core ? ` · ${save.core}` : '');
    row.append(name);
    row.append(el('span', 'size', formatSize(save.size)));

    const actions = el('div', 'acts');
    if (save.kind === 'state') {
      const load = el('button', '', '↺');
      load.type = 'button';
      load.title = 'Load this state now';
      load.addEventListener('click', () => restoreSave(save));
      actions.append(load);
    }
    const history = el('button', '', '↶');
    history.type = 'button';
    history.title = 'Save history';
    history.addEventListener('click', () => toggleSaveHistory(save, row));
    actions.append(history);
    const download = el('a', '', '↓');
    download.href = saveUrl(save);
    download.title = 'Download';
    actions.append(download);
    const remove = el('button', 'danger', '×');
    remove.type = 'button';
    remove.title = 'Delete';
    remove.addEventListener('click', () => deleteSave(save));
    actions.append(remove);
    row.append(actions);
    list.append(row);
  }
}

function setStatus(text) {
  $('#sync-status').textContent = text;
}

/* ---------- messages ---------- */

function showMessage(kind, detail) {
  const overlay = $('#stage-message');
  overlay.classList.remove('hidden');
  const links = $('#stage-links');
  links.replaceChildren();
  if (kind === 'loading') {
    $('#stage-glyph').textContent = '▶';
    $('#stage-title').textContent = 'Starting player…';
    $('#stage-text').textContent = 'Loading the emulator core and ROM. Large games can take a moment.';
    return;
  }
  if (kind === 'setup') {
    $('#stage-glyph').textContent = '⚙';
    $('#stage-title').textContent = 'EmulatorJS is not installed';
    $('#stage-text').textContent =
      'crom found no emulator at web/emulatorjs/loader.js. Download the EmulatorJS data files, ' +
      'copy the contents of the data folder into web/emulatorjs/, and reload this page. ' +
      'Downloads, artwork and save management work without it.';
    const link = el('a', 'btn tiny', 'EmulatorJS downloads');
    link.href = 'https://emulatorjs.org/docs/getting-started';
    link.target = '_blank';
    link.rel = 'noopener noreferrer';
    links.append(link);
    return;
  }
  if (kind === 'unsupported') {
    $('#stage-glyph').textContent = '▦';
    $('#stage-title').textContent = 'No emulator for this platform yet';
    $('#stage-text').textContent = detail ||
      'EmulatorJS does not ship a core for this system. You can still download the ROM and manage saves here.';
    return;
  }
  $('#stage-glyph').textContent = '!';
  $('#stage-title').textContent = 'Could not start the game';
  $('#stage-text').textContent = detail || 'Unknown error';
}

function hideMessage() {
  $('#stage-message').classList.add('hidden');
}

/* ---------- EmulatorJS ---------- */

function installHooks() {
  window.EJS_onGameStart = function () {
    hideMessage();
    $('#sync-now').disabled = !status.config.writes;
    setStatus(status.config.writes ? 'Saves sync to this machine' : 'Writes are disabled for this client');
    markPlayed();
    startPlayClock();
  };

  window.EJS_onSaveState = function (payload) {
    if (payload && payload.state && status.config.writes) {
      uploadBytes('state', safeName('state'), payload.state).catch((error) => {
        toast(`State sync failed: ${error.message}`, 'error');
      });
    }
    return 0;
  };

  window.EJS_onSaveSave = function (payload) {
    if (payload && payload.save && status.config.writes) {
      uploadSaveRam(payload.save).catch((error) => {
        toast(`Save sync failed: ${error.message}`, 'error');
      });
    }
    return 0;
  };
}

async function startEmulator() {
  const game = status.game;
  if (!status.config.emulatorjs) {
    showMessage('setup');
    return;
  }
  if (!status.core && !game.core) {
    showMessage('unsupported');
    return;
  }

  showMessage('loading');
  installHooks();

  const selectedState = status.selectedState;
  window.EJS_player = '#game';
  window.EJS_core = status.core || game.core;
  window.EJS_gameUrl = status.discs && status.discs.length > 1
    ? `/api/games/${gameId}/discset`
    : `/api/games/${game.id}/rom`;
  window.EJS_gameName = game.title;
  if (status.bios && status.bios.present) {
    /* EmulatorJS names the file after the URL's last segment, so the BIOS
       filename must be part of the URL for the core to find it. */
    window.EJS_biosUrl =
      `/api/games/${game.id}/bios/${encodeURIComponent(status.bios.filename)}`;
  }
  window.EJS_pathtodata = '/emulatorjs/';
  window.EJS_startOnLoaded = true;
  window.EJS_fullscreenOnLoaded = status.fullscreenOnPlay;
  window.EJS_color = '#e4572e';
  window.EJS_language = 'en-US';
  /* Only the PSP and DOS cores require threads. Enabling threaded cores for
     everything makes old systems use heavier builds and needs the matching
     -thread core files on disk. */
  const core = status.core || game.core;
  window.EJS_threads = (core === 'psp' || core === 'ppsspp' ||
    core === 'dos' || core === 'dosbox_pure') &&
    window.crossOriginIsolated === true;
  window.EJS_defaultOptions = { 'save-state-location': 'browser' };
  /* EmulatorJS caches ROMs in IndexedDB by the last URL segment only. Every
     crom ROM URL ends in /rom, so games of the same size would reuse each
     other's cached data. Keep the cache off; cores are served by crom. */
  window.EJS_disableDatabases = true;
  if (selectedState) window.EJS_loadStateURL = saveUrl(selectedState);

  const script = document.createElement('script');
  script.src = '/emulatorjs/loader.js';
  script.addEventListener('error', () => {
    showMessage('setup');
  });
  script.addEventListener('load', async () => {
    const mgr = await waitForManager(20000);
    if (!mgr) {
      showMessage('error', 'EmulatorJS loaded but the emulator never became ready. Check the browser console for the failing core file.');
      return;
    }
    hideMessage();
    installExitHook();
    $('#sync-now').disabled = !status.config.writes;
    setStatus('Emulator ready');
    markPlayed();
    loadServerSave(status.selectedSave, status.selectedState);
  });
  document.body.append(script);
}

async function waitForManager(timeout) {
  const deadline = Date.now() + timeout;
  while (Date.now() < deadline) {
    const mgr = manager();
    if (mgr && mgr.FS) {
      await sleep(900);
      return mgr;
    }
    await sleep(150);
  }
  return null;
}

async function loadServerSave(save, state) {
  if (!save) {
    if (state) setStatus(`Loaded ${state.filename}`);
    return;
  }
  try {
    const response = await fetch(saveUrl(save), { credentials: 'same-origin' });
    if (!response.ok) return;
    const bytes = new Uint8Array(await response.arrayBuffer());
    if (!bytes.byteLength) return;
    const mgr = manager();
    if (!mgr || typeof mgr.getSaveFilePath !== 'function') return;
    const path = mgr.getSaveFilePath();
    if (!path) return;
    mgr.FS.writeFile(path, bytes);
    if (typeof mgr.loadSaveFiles === 'function') mgr.loadSaveFiles();
    setStatus(state
      ? `Loaded ${save.filename} and ${state.filename}`
      : `Loaded ${save.filename}`);
  } catch (_) {
    /* save injection is best-effort */
  }
}

/* ---------- saves ---------- */

async function refreshSaves() {
  try {
    const saves = await api(`/api/games/${gameId}/saves`);
    status.saves = Array.isArray(saves) ? saves : [];
    renderSaves();
    return status.saves;
  } catch (_) {
    return status.saves;
  }
}

async function uploadBytes(kind, filename, bytes) {
  if (!status.config.writes) throw new Error('writes are disabled for this client');
  const params = new URLSearchParams({ kind, filename });
  if (kind === 'state' && status.core)
    params.set('core', status.core);
  const query = params.toString().replace(/\+/g, '%20');
  await api(`/api/games/${gameId}/saves?${query}`, {
    method: 'POST',
    body: bytes,
  });
  await refreshSaves();
}

function saveFingerprint(bytes) {
  let hash = 2166136261;
  for (let index = 0; index < bytes.length; index++) {
    hash ^= bytes[index];
    hash = Math.imul(hash, 16777619);
  }
  return `${bytes.length}:${hash >>> 0}`;
}

async function uploadSaveRam(bytes, force = false) {
  if (!bytes || !bytes.byteLength) return false;
  const signature = saveFingerprint(bytes);
  if (!force && signature === status.saveSignature) return false;
  await uploadBytes('save', safeName('srm'), bytes);
  status.saveSignature = signature;
  return true;
}

async function syncNow() {
  if (status.syncing) return;
  const mgr = manager();
  if (!mgr) {
    toast('The emulator is not ready yet', 'error');
    return;
  }
  status.syncing = true;
  const button = $('#sync-now');
  button.disabled = true;
  setStatus('Syncing save files…');
  try {
    let uploaded = 0;
    let saveFile = null;
    let stateFile = null;
    try {
      saveFile = mgr.getSaveFile ? mgr.getSaveFile() : null;
    } catch (_) { saveFile = null; }
    try {
      stateFile = mgr.getState ? mgr.getState() : null;
    } catch (_) { stateFile = null; }

    if (await uploadSaveRam(saveFile, true))
      uploaded++;
    if (stateFile && stateFile.byteLength) {
      await uploadBytes('state', safeName('state'), stateFile);
      uploaded++;
    }
    if (uploaded) {
      setStatus(`Synced ${uploaded} file${uploaded === 1 ? '' : 's'} at ${new Date().toLocaleTimeString(UI_LOCALE, { hour: '2-digit', minute: '2-digit', hour12: false })}`);
      toast('Saves synced to the server', 'success');
    } else {
      setStatus('Nothing new to sync yet');
      toast('No save data was available to sync', 'error');
    }
  } catch (error) {
    setStatus('Sync failed');
    toast(error.message, 'error');
  } finally {
    status.syncing = false;
    button.disabled = !status.config.writes;
  }
}

async function autosave(force = false) {
  if (status.syncing || !status.config.writes) return;
  if (!force && document.visibilityState === 'hidden') return;
  const checkbox = $('#autosave');
  if (!checkbox.checked) return;
  const mgr = manager();
  if (!mgr) return;
  try {
    const file = mgr.getSaveFile ? mgr.getSaveFile() : null;
    if (!file || !file.byteLength) return;
    status.syncing = true;
    if (await uploadSaveRam(file)) {
      setStatus(`Autosaved SRAM at ${new Date().toLocaleTimeString(UI_LOCALE, { hour: '2-digit', minute: '2-digit', hour12: false })}`);
    }
  } catch (_) {
    /* autosave is best-effort */
  } finally {
    status.syncing = false;
  }
}

function applySaveBytes(save, bytes) {
  const mgr = manager();
  if (!mgr) throw new Error('The emulator is not ready yet');
  if (save.kind === 'state') {
    if (!mgr.loadState) throw new Error('this core does not support save states');
    mgr.loadState(bytes);
  } else {
    const path = mgr.getSaveFilePath();
    mgr.FS.writeFile(path, bytes);
    if (mgr.loadSaveFiles) mgr.loadSaveFiles();
  }
}

async function restoreSave(save) {
  if (save.kind === 'state' && save.core && save.core !== status.core &&
      !(await confirmDialog({
        title: 'Load save state',
        message: `This state was created with ${save.core}. Load it with ${status.core} anyway?`,
        confirmLabel: 'Load',
      })))
    return;
  try {
    const response = await fetch(saveUrl(save), { credentials: 'same-origin' });
    if (!response.ok) throw new Error('could not download save');
    const bytes = new Uint8Array(await response.arrayBuffer());
    applySaveBytes(save, bytes);
    setStatus(`Loaded ${save.filename}`);
    toast(save.kind === 'state'
      ? 'Save state loaded'
      : 'Save RAM restored — restart the game if it does not apply immediately',
    'success');
  } catch (error) {
    toast(error.message, 'error');
  }
}

function versionUrl(save, version) {
  return `${saveUrl(save)}?version=${version}`;
}

async function toggleSaveHistory(save, row) {
  const next = row.nextElementSibling;
  if (next && next.classList.contains('save-history')) {
    next.remove();
    return;
  }
  const panel = el('div', 'save-history');
  panel.append(el('p', 'side-note', 'Loading history…'));
  row.after(panel);
  try {
    const data = await api(`${saveUrl(save)}?versions=1`);
    const versions = data && Array.isArray(data.versions) ? data.versions : [];
    panel.replaceChildren();
    if (!versions.length) {
      panel.append(el('p', 'side-note',
        'No earlier versions yet. One is kept each time this file changes.'));
      return;
    }
    for (const version of versions) {
      const item = el('div', 'history-row');
      item.append(el('span', 'history-date', formatDate(version.version)));
      item.append(el('span', 'history-size', formatSize(version.size)));
      const restore = el('button', '', 'Restore');
      restore.type = 'button';
      restore.addEventListener('click', () => restoreSaveVersion(save, version));
      item.append(restore);
      const link = el('a', '', '↓');
      link.href = versionUrl(save, version.version);
      link.title = 'Download this version';
      item.append(link);
      panel.append(item);
    }
  } catch (error) {
    panel.replaceChildren(el('p', 'side-note', error.message));
  }
}

async function restoreSaveVersion(save, version) {
  if (!(await confirmDialog({
    title: 'Restore version',
    message: `Restore the version from ${formatDate(version.version)}? The current file is kept in history.`,
    confirmLabel: 'Restore',
  }))) return;
  try {
    await api(`${saveUrl(save)}?restore=${version.version}`, { method: 'POST' });
    await refreshSaves();
    const response = await fetch(versionUrl(save, version.version), {
      credentials: 'same-origin',
    });
    if (!response.ok) throw new Error('could not download save version');
    const bytes = new Uint8Array(await response.arrayBuffer());
    applySaveBytes(save, bytes);
    setStatus(`Restored ${save.filename} from ${formatDate(version.version)}`);
    toast('Earlier version restored', 'success');
  } catch (error) {
    toast(error.message, 'error');
  }
}

async function deleteSave(save) {
  if (!(await confirmDialog({
    title: 'Delete save',
    message: `Delete ${save.filename}?`,
    confirmLabel: 'Delete',
    danger: true,
  }))) return;
  try {
    await api(saveUrl(save), { method: 'DELETE' });
    toast('Save deleted', 'success');
    await refreshSaves();
    const close = $('#saves-close');
    if (close && close.offsetParent !== null) close.focus();
    else $('#saves-toggle')?.focus();
  } catch (error) {
    toast(error.message, 'error');
  }
}

/* ---------- upload control ---------- */

function bindUpload() {
  const input = $('#upload-file');
  const button = $('#upload-button');
  const name = $('#upload-name');

  button.addEventListener('click', async () => {
    if (!status.uploadFile) {
      input.click();
      return;
    }
    if (!status.config.writes) {
      toast('Writes are disabled for this client', 'error');
      return;
    }
    button.disabled = true;
    try {
      const kind = $('#upload-kind').value;
      const file = status.uploadFile;
      await uploadBytes(kind, file.name, file);
      toast(`${kind === 'state' ? 'State' : 'Save'} uploaded`, 'success');
      status.uploadFile = null;
      input.value = '';
      name.textContent = '';
      button.textContent = 'Choose file';
    } catch (error) {
      toast(error.message, 'error');
    } finally {
      button.disabled = !status.config.writes;
    }
  });

  input.addEventListener('change', () => {
    const file = input.files && input.files[0];
    status.uploadFile = file || null;
    if (file) {
      name.textContent = `${file.name} · ${formatSize(file.size)}`;
      button.textContent = 'Upload file';
      const lower = file.name.toLowerCase();
      if (lower.endsWith('.state')) $('#upload-kind').value = 'state';
      else if (lower.endsWith('.srm') || lower.endsWith('.sav')) $('#upload-kind').value = 'save';
    } else {
      name.textContent = '';
      button.textContent = 'Choose file';
    }
  });
}

/* ---------- life cycle ---------- */

function setSavesSheet(open) {
  const side = $('#play-side');
  const backdrop = $('#saves-backdrop');
  const toggle = $('#saves-toggle');
  side.classList.toggle('open', open);
  backdrop.classList.toggle('open', open);
  toggle.setAttribute('aria-expanded', open ? 'true' : 'false');
  document.body.classList.toggle('sheet-open', open);
}

/* ---------- play time ---------- */

function playTick(force) {
  if (!status.playStarted) return;
  const now = Date.now();
  if (force || document.visibilityState === 'visible')
    status.playSeconds += (now - status.playStarted) / 1000;
  status.playStarted = now;
}

/* Report only whole seconds so repeated ticks do not drift, and use a beacon
   on unload so closing the tab still records the session. */
function flushPlayTime(force) {
  playTick(Boolean(force));
  const seconds = Math.floor(status.playSeconds - status.playReported);
  if (seconds <= 0 || !status.config.writes) return;
  status.playReported += seconds;
  const url = `/api/games/${gameId}/user?seconds=${seconds}`;
  if (navigator.sendBeacon)
    navigator.sendBeacon(url, new Blob([]));
  else
    fetch(url, {
      method: 'POST', keepalive: true, credentials: 'same-origin',
    }).catch(() => {});
}

function startPlayClock() {
  if (status.playStarted) return;
  status.playActive = true;
  status.playStarted = Date.now();
  if (status.playTimer) clearInterval(status.playTimer);
  status.playTimer = setInterval(() => flushPlayTime(false), 30000);
}

function bindEvents() {
  bindUpload();
  $('#sync-now').addEventListener('click', syncNow);
  $('#autosave').addEventListener('change', (event) => {
    if (event.target.checked) toast('Autosave enabled');
    else toast('Autosave disabled');
  });
  $('#lobby-play').addEventListener('click', beginPlay);
  $('#lobby-fresh').addEventListener('click', () => {
    status.selectedSave = null;
    status.selectedState = null;
    renderLobbyChoice('save');
    renderLobbyChoice('state');
    syncPlayAction();
    beginPlay();
  });
  $('#lobby-favorite').addEventListener('click', toggleLobbyFavorite);
  $('#lobby-edit').addEventListener('click', (event) => {
    if (status.config.writes) return;
    event.preventDefault();
    toast('Writes are disabled for this client', 'error');
  });
  $('#lobby-fullscreen').addEventListener('change', (event) => {
    status.fullscreenOnPlay = event.target.checked;
    try {
      localStorage.setItem('crom.play.fullscreen',
        status.fullscreenOnPlay ? '1' : '0');
    } catch (_) { /* storage can be disabled */ }
  });
  $('#saves-toggle').addEventListener('click', () =>
    setSavesSheet(!$('#play-side').classList.contains('open')));
  $('#saves-close').addEventListener('click', () => setSavesSheet(false));
  $('#saves-backdrop').addEventListener('click', () => setSavesSheet(false));
  document.addEventListener('keydown', (event) => {
    if (event.key === 'Escape' && $('#play-side').classList.contains('open'))
      setSavesSheet(false);
  });
  window.addEventListener('resize', () => {
    if (window.innerWidth > 900) setSavesSheet(false);
  });
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'hidden') {
      flushPlayTime(true);
      status.playStarted = 0;
      autosave(true).catch(() => {});
    } else if (status.playActive && !status.playStarted) {
      status.playStarted = Date.now();
    }
  });
  window.addEventListener('pageshow', (event) => {
    if (event.persisted && overview) window.location.reload();
  });
  window.addEventListener('beforeunload', () => {
    status.unloading = true;
  });
  window.addEventListener('pagehide', () => {
    flushPlayTime(true);
    if (status.autosaveTimer) clearInterval(status.autosaveTimer);
    if (status.playTimer) clearInterval(status.playTimer);
  });
}

async function markPlayed() {
  if (status.played || !status.config.writes) return;
  status.played = true;
  try {
    await api(`/api/games/${gameId}/user?play=1`, { method: 'POST' });
  } catch (_) {
    status.played = false; /* play tracking is optional */
  }
}

async function init() {
  bindEvents();
  setBackLink();
  if (!gameId) {
    showMessage('error', 'This player URL is missing a game id.');
    return;
  }
  try {
    const [game, config, coreInfo, discInfo] = await Promise.all([
      api(`/api/games/${gameId}`),
      api('/api/config'),
      api(`/api/games/${gameId}/core`).catch(() => null),
      api(`/api/games/${gameId}/discs`).catch(() => null),
    ]);
    status.game = game;
    status.config = config;
    status.coreInfo = coreInfo;
    status.core = coreInfo && coreInfo.core ? coreInfo.core : (game.core || null);
    status.saves = Array.isArray(game.saves) ? game.saves : [];
    const discs = discInfo && Array.isArray(discInfo.discs) ? discInfo.discs : [];
    if (discs.length > 1 && (game.platform === 'psx' || game.platform === 'saturn')) {
      status.discs = discs;
      const primary = Number(discInfo.primary);
      if (primary && primary !== gameId) {
        gameId = primary;
        const primaryGame = await api(`/api/games/${gameId}`);
        status.saves = Array.isArray(primaryGame.saves) ? primaryGame.saves : [];
      }
    }
    try {
      const bios = await api(
        `/api/bios?library=${encodeURIComponent(game.libraryId)}`);
      status.bios = (bios.platforms || []).find((entry) =>
        entry.platform === game.platform) || null;
    } catch (_) {
      status.bios = null;
    }
    try {
      status.fullscreenOnPlay =
        localStorage.getItem('crom.play.fullscreen') === '1';
    } catch (_) {
      status.fullscreenOnPlay = false;
    }
    status.selectedSave = latest('save');
    status.selectedState = latest('state');
    applySetupParams();
    renderSaves();
    if (overview) {
      bindOverviewTabs();
      renderHeader();
      renderLobby();
      renderOverviewDetails();
      renderOverviewNotes();
      const savesPanel = $('#overview-saves');
      const side = $('#play-side');
      if (savesPanel && side) savesPanel.append(side);
      if (side) side.classList.remove('hidden');
    } else {
      startGame();
    }
  } catch (error) {
    showMessage('error', error.message);
  }
}

init();
