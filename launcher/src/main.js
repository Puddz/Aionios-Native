// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher page: one screen, four cards. The Rust side (src-tauri/src/main.rs) runs the setup engine and
// streams its lines here as "engine-line" events; "progress <0..1> <text>" lines drive the bar.
import { invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';

const $ = (id) => document.getElementById(id);
const ui = {
  game: $('game'), pick: $('pick'), build: $('build'), rebuild: $('rebuild'), cancel: $('cancel'),
  state: $('state'), bar: $('bar'), fill: $('fill'), ptext: $('progress-text'), log: $('log'),
  logBox: $('log-box'), play: $('play'), playState: $('play-state'), version: $('version'),
  dataPath: $('data-path'), toast: $('toast'),
};

let status = null;
let running = null;      // 'prepare' | 'play' | 'dlss' | null
let upscalerBefore = 'taau';   // what to go back to when the DLSS download fails
let lastError = '';

function toast(text, bad = false) {
  ui.toast.textContent = text;
  ui.toast.className = 'show' + (bad ? ' bad' : '');
  clearTimeout(toast.t);
  toast.t = setTimeout(() => (ui.toast.className = ''), 4500);
}

function appendLog(line) {
  const atEnd = ui.log.scrollTop + ui.log.clientHeight >= ui.log.scrollHeight - 4;
  ui.log.textContent += line + '\n';
  if (ui.log.textContent.length > 200000) ui.log.textContent = ui.log.textContent.slice(-150000);
  if (atEnd) ui.log.scrollTop = ui.log.scrollHeight;
}

function setBusy(job) {
  running = job;
  const busy = !!job;
  ui.build.disabled = busy || !ui.game.value;
  ui.rebuild.disabled = busy || !ui.game.value;
  ui.pick.disabled = busy;
  ui.cancel.hidden = job !== 'prepare';
  ui.play.disabled = busy || !(status && status.engine && status.engine.built);
  ui.play.textContent = job === 'play' ? 'Playing…' : 'Play';
}

async function refresh() {
  status = await invoke('status');
  ui.version.textContent = 'v' + status.version;
  ui.dataPath.textContent = 'Data folder: ' + status.data;
  const eng = status.engine || {};
  if (!status.release_ok) {
    ui.state.textContent = 'This folder is not a complete release (tools\\python or engine\\ is missing).';
    ui.state.className = 'state bad';
  } else if (eng.built) {
    ui.state.textContent = `Built. ${eng.shaders.toLocaleString()} shaders ready.`;
    ui.state.className = 'state ok';
  } else if (eng.exe) {
    ui.state.textContent = 'Partly built: press Build to finish.';
    ui.state.className = 'state warn';
  } else {
    ui.state.textContent = 'Not built yet.';
    ui.state.className = 'state';
  }
  if (eng.game && !ui.game.value) ui.game.value = eng.game;
  setBusy(status.busy ? running || 'prepare' : null);
  await loadSettings();
}

async function loadSettings() {
  const values = await invoke('get_settings');
  const built = status && status.engine && status.engine.built;
  for (const sel of document.querySelectorAll('select[data-key]')) {
    const v = values[sel.dataset.key];
    if (v !== undefined && [...sel.options].some((o) => o.value === v)) sel.value = v;
    sel.disabled = !built;
  }
  const up = document.querySelector('select[data-key="dlss.upscaler"]');
  upscalerBefore = up.value;
  $('dlss-note').hidden = up.value !== 'dlss';
  $('settings-hint').textContent = built
    ? 'Settings are saved as you change them and apply the next time the game starts.'
    : 'Settings become available once the game is built.';
}

function onProgress(line) {
  const m = /^progress\s+([0-9.]+)\s*(.*)$/.exec(line);
  if (!m) return false;
  const f = Math.max(0, Math.min(1, parseFloat(m[1])));
  ui.bar.hidden = false;
  ui.fill.style.width = (f * 100).toFixed(1) + '%';
  ui.ptext.textContent = m[2] + (f < 1 ? `  ·  ${(f * 100).toFixed(0)}%` : '');
  return true;
}

listen('engine-line', ({ payload }) => {
  const { job, line } = payload;
  appendLog(line);
  if (job === 'prepare') {
    if (onProgress(line)) return;
    const w = /^wrong-input\s+\S+\s+(.*)$/.exec(line);
    if (w) { lastError = w[1]; ui.logBox.open = true; }
    const e = /^error:\s*(.*)$/.exec(line);
    if (e) lastError = e[1];
  } else if (job === 'dlss') {
    const m = /^progress\s+([0-9.]+)\s*(.*)$/.exec(line);
    if (m) $('settings-hint').textContent = m[2] + (parseFloat(m[1]) < 1 ? `  ·  ${(parseFloat(m[1]) * 100).toFixed(0)}%` : '');
    const e = /^error:\s*(.*)$/.exec(line);
    if (e) lastError = e[1];
  } else if (job === 'play') {
    if (line.startsWith('progress ')) {
      const m = /^progress\s+[0-9.]+\s*(.*)$/.exec(line);
      ui.playState.textContent = m ? m[1] : '';
    }
  }
});

listen('engine-done', async ({ payload }) => {
  const { job, code } = payload;
  if (job === 'prepare') {
    if (code === 0) {
      toast('The game is ready to play.');
    } else {
      ui.ptext.textContent = lastError ? 'Stopped: ' + lastError : `Stopped (code ${code}). See Details.`;
      ui.logBox.open = true;
      toast(lastError || 'The setup stopped.', true);
    }
  } else if (job === 'dlss') {
    if (code === 0) {
      toast('NVIDIA DLSS is ready. It applies the next time the game starts.');
    } else {
      // Without the DLLs the runtime would fall back on its own; say so now and put the old choice back.
      await invoke('set_setting', { key: 'dlss.upscaler', value: upscalerBefore === 'dlss' ? 'taau' : upscalerBefore }).catch(() => {});
      toast('NVIDIA DLSS could not be downloaded' + (lastError ? ': ' + lastError : '.'), true);
    }
  } else if (job === 'play') {
    ui.playState.textContent = code === 0 ? '' : `The game ended with code ${code}. The log is in the Logs folder.`;
  }
  setBusy(null);
  await refresh();
});

ui.pick.addEventListener('click', async () => {
  const p = await invoke('pick_nup');
  if (p) ui.game.value = p;
  setBusy(running);
});

async function startPrepare(force) {
  lastError = '';
  ui.log.textContent = '';
  ui.bar.hidden = false;
  ui.fill.style.width = '0%';
  ui.ptext.textContent = 'Starting…';
  try {
    await invoke('prepare', { game: ui.game.value || null, force });
    setBusy('prepare');
  } catch (e) {
    toast(String(e), true);
  }
}
ui.build.addEventListener('click', () => startPrepare(false));
ui.rebuild.addEventListener('click', () => startPrepare(true));
ui.cancel.addEventListener('click', () => invoke('cancel'));

ui.play.addEventListener('click', async () => {
  try {
    ui.playState.textContent = '';
    await invoke('play');
    setBusy('play');
  } catch (e) {
    toast(String(e), true);
  }
});

for (const sel of document.querySelectorAll('select[data-key]')) {
  sel.addEventListener('change', async () => {
    try {
      await invoke('set_setting', { key: sel.dataset.key, value: sel.value });
      if (sel.dataset.key === 'dlss.upscaler') {
        $('dlss-note').hidden = sel.value !== 'dlss';
        if (sel.value === 'dlss' && !(status && status.engine && status.engine.dlss)) {
          lastError = '';
          $('settings-hint').textContent = 'Downloading NVIDIA DLSS…';
          await invoke('get_dlss');
          setBusy('dlss');
          return;
        }
        upscalerBefore = sel.value;
      }
      toast('Saved.');
    } catch (e) {
      toast(String(e), true);
    }
  });
}
for (const b of document.querySelectorAll('[data-open]')) {
  b.addEventListener('click', () => invoke('open_folder', { which: b.dataset.open }).catch((e) => toast(String(e), true)));
}

refresh();
