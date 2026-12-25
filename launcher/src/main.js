// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher page: one screen, four cards. The Rust side (src-tauri/src/main.rs) runs the setup engine and
// streams its lines here as "engine-line" events; "progress <0..1> <text>" lines drive the bar.
import { invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import table from '../settings.json';

const $ = (id) => document.getElementById(id);
const ui = {
  game: $('game'), pick: $('pick'), build: $('build'), rebuild: $('rebuild'), cancel: $('cancel'),
  state: $('state'), bar: $('bar'), fill: $('fill'), ptext: $('progress-text'), log: $('log'),
  logBox: $('log-box'), play: $('play'), playVault: $('play-vault'), playState: $('play-state'), version: $('version'),
  dataPath: $('data-path'), toast: $('toast'),
};

let status = null;
let running = null;      // 'prepare' | 'play' | 'dlss' | 'fsr' | null
let upscalerBefore = 'taau';   // what to go back to when the DLSS or FSR download fails
let dlssFor = 'upscaler';      // the setting a running DLSS download is for: 'upscaler' or 'frame_gen'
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
  ui.playVault.disabled = ui.play.disabled;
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
  if (status.notice) ui.playState.textContent = status.notice;
  await loadSettings();
  await loadMods();
}

// ---- settings, built from settings.json ------------------------------------------------------------------------
const controls = {};     // id -> { setting, input, output? }
let dynamicChoices = null;
const launcherOnly = new Set(table.configs.filter((c) => c.launcher_only).map((c) => c.id));

function sliderText(s, v) {
  const n = Number(v);
  return s.slider.percent ? `${Math.round(n * 100)}%` : String(n);
}

function buildSettings() {
  const root = $('settings-groups');
  for (const g of table.groups) {
    const members = table.settings.filter((s) => s.group === g.id);
    if (!members.length) continue;
    const box = document.createElement('div');
    box.className = 'group';
    box.dataset.group = g.id;
    box.innerHTML = `<h3></h3><div class="grid"></div>`;
    box.querySelector('h3').textContent = g.id;
    const grid = box.querySelector('.grid');
    for (const s of members) {
      const label = document.createElement('label');
      if (s.advanced) label.className = 'adv';
      if (s.help) label.title = s.help;
      label.append(document.createTextNode(s.label));
      let input;
      let output = null;
      if (s.slider) {
        const wrap = document.createElement('div');
        wrap.className = 'slider';
        input = document.createElement('input');
        input.type = 'range';
        input.min = s.slider.min;
        input.max = s.slider.max;
        input.step = s.slider.step;
        output = document.createElement('output');
        wrap.append(input, output);
        label.append(wrap);
        input.addEventListener('input', () => (output.textContent = sliderText(s, input.value)));
      } else {
        input = document.createElement('select');
        for (const c of s.choices) input.add(new Option(c.label, c.value));
        label.append(input);
      }
      input.dataset.id = s.id;
      input.addEventListener('change', () => saveSetting(s, input.value));
      controls[s.id] = { setting: s, input, output };
      grid.append(label);
    }
    root.append(box);
  }
  const adv = $('show-advanced');
  adv.checked = localStorage.getItem('showAdvanced') === '1';
  adv.addEventListener('change', () => {
    localStorage.setItem('showAdvanced', adv.checked ? '1' : '0');
    showAdvanced();
  });
  showAdvanced();
}

function showAdvanced() {
  const on = $('show-advanced').checked;
  for (const el of document.querySelectorAll('#settings-groups .adv')) el.hidden = !on;
  for (const box of document.querySelectorAll('#settings-groups .group')) {
    box.hidden = ![...box.querySelectorAll('label')].some((l) => !l.hidden);
  }
}

function fillDynamic(c, value) {
  const list = (dynamicChoices && dynamicChoices[c.setting.dynamic]) || [];
  if (!list.length) return;
  const sel = c.input;
  sel.length = 0;
  for (const o of list) sel.add(new Option(o.label, o.value));
  if (value && ![...sel.options].some((o) => o.value === value)) sel.add(new Option(`${value} (not found now)`, value));
}

// A file put into the amiibo folder, a monitor or an audio device plugged in meanwhile: looked up again when the window is back in front.
window.addEventListener('focus', async () => {
  const now = await invoke('dynamic_choices').catch(() => null);
  if (!now || JSON.stringify(now) === JSON.stringify(dynamicChoices)) return;
  dynamicChoices = now;
  for (const c of Object.values(controls)) {
    if (!c.setting.dynamic) continue;
    const v = c.input.value;
    fillDynamic(c, v);
    c.input.value = v;
  }
});

// The standalone Heroes' Vault button is there only with the launcher's own "show_vault" switch on (off by default).
function showVault(on) {
  ui.playVault.hidden = !on;
  $('vault-hint').hidden = !on;
}

async function loadSettings() {
  const values = await invoke('get_settings');
  if (!dynamicChoices) dynamicChoices = await invoke('dynamic_choices').catch(() => ({}));
  const built = status && status.engine && status.engine.built;
  for (const c of Object.values(controls)) {
    const s = c.setting;
    const v = values[s.id] ?? s.default;
    if (s.dynamic) fillDynamic(c, v);
    if (s.slider) {
      c.input.value = v;
      c.output.textContent = sliderText(s, v);
    } else if ([...c.input.options].some((o) => o.value === v)) {
      c.input.value = v;
    }
    c.input.disabled = !built && !launcherOnly.has(s.in);
  }
  showVault((values.show_vault ?? '0') === '1');
  upscalerBefore = values.upscaler || 'taau';
  showUpscalerNotes(upscalerBefore);
  $('settings-hint').textContent = built
    ? 'Settings are saved as you change them and apply the next time the game starts.'
    : 'Settings become available once the game is built.';
}

// Whose files an upscaler needs: 'dlss' (NVIDIA's), 'fsr' (AMD's) or null. It is also the name of the engine's download
// and of the "are they here" flag in its status.
const upscalerFiles = (value) => (value === 'dlss' ? 'dlss' : value === 'fsr3' || value === 'fsr4' ? 'fsr' : null);
const filesName = { dlss: 'NVIDIA DLSS', fsr: 'AMD FSR' };

function showUpscalerNotes(value) {
  $('dlss-note').hidden = upscalerFiles(value) !== 'dlss';
  $('fsr-note').hidden = upscalerFiles(value) !== 'fsr';
}

async function saveSetting(s, value) {
  try {
    await invoke('set_setting', { id: s.id, value });
    if (s.id === 'iris') await loadMods();
    if (s.id === 'show_vault') showVault(value === '1');
    if (s.id === 'upscaler') {
      showUpscalerNotes(value);
      const files = upscalerFiles(value);
      if (files && !(status && status.engine && status.engine[files])) {
        lastError = '';
        $('settings-hint').textContent = `Downloading ${filesName[files]}…`;
        dlssFor = 'upscaler';
        await invoke(files === 'fsr' ? 'get_fsr' : 'get_dlss');
        setBusy(files);
        return;
      }
      upscalerBefore = value;
    }
    if (s.id === 'frame_gen' && value === '1') {
      // Frame Generation needs two more NVIDIA files; the engine fetches only what is missing, so this is quick when they are there.
      lastError = '';
      dlssFor = 'frame_gen';
      $('settings-hint').textContent = 'Downloading NVIDIA DLSS Frame Generation…';
      await invoke('get_dlss');
      setBusy('dlss');
      return;
    }
    toast('Saved.');
  } catch (e) {
    toast(String(e), true);
    await loadSettings();
  }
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
  } else if (job === 'dlss' || job === 'fsr') {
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
  } else if (job === 'dlss' || job === 'fsr') {
    if (code === 0) {
      toast((dlssFor === 'frame_gen' ? 'DLSS Frame Generation' : filesName[job]) + ' is ready. It applies the next time the game starts.');
    } else if (dlssFor === 'frame_gen') {
      await invoke('set_setting', { id: 'frame_gen', value: '0' }).catch(() => {});
      toast('DLSS Frame Generation could not be downloaded' + (lastError ? ': ' + lastError : '.'), true);
    } else {
      // Without the DLLs the runtime would fall back on its own; say so now and put the old choice back.
      await invoke('set_setting', { id: 'upscaler', value: upscalerFiles(upscalerBefore) === job ? 'taau' : upscalerBefore }).catch(() => {});
      toast(lastError || filesName[job] + ' could not be downloaded.', true);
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

async function startPlay(vault) {
  try {
    ui.playState.textContent = '';
    await invoke('play', { vault });
    setBusy('play');
  } catch (e) {
    toast(String(e), true);
  }
}
ui.play.addEventListener('click', () => startPlay(false));
ui.playVault.addEventListener('click', () => startPlay(true));

async function loadMods() {
  const box = $('mod-list');
  let mods = [];
  try { mods = await invoke('list_mods'); } catch (e) { toast(String(e), true); }
  box.replaceChildren();
  if (!mods.length) {
    const p = document.createElement('p');
    p.className = 'hint';
    p.textContent = 'No mods yet.';
    box.append(p);
    return;
  }
  for (const m of mods) {
    const row = document.createElement('label');
    row.className = 'check mod';
    const cb = document.createElement('input');
    cb.type = 'checkbox';
    cb.checked = m.enabled;
        cb.addEventListener('change', async () => {
      try {
        await invoke('set_mod_enabled', { name: m.name, enabled: cb.checked });
        if (m.iris) await loadSettings();
        toast(cb.checked ? `${m.name} is on.` : `${m.name} is off.`);
      } catch (e) {
        toast(String(e), true);
        cb.checked = !cb.checked;
      }
    });
    const kinds = [m.iris && 'native combat meter · restart required', m.romfs && 'game files', m.cheats && 'cheats', m.code && 'code patches · built in when the game starts'].filter(Boolean);
    const name = document.createElement('span');
    name.textContent = m.name;
    const what = document.createElement('small');
    what.textContent = kinds.length ? kinds.join(', ') : 'nothing the game can load';
    row.append(cb, name, what);
    box.append(row);
  }
}
$('mods-refresh').addEventListener('click', loadMods);
$('install-iris').addEventListener('click', async () => {
  try {
    if (!await invoke('install_iris')) return;
    await loadMods();
    toast('Iris installed. Enable it in Mods and restart the game.');
  } catch (e) {
    toast(String(e), true);
  }
});

$('make-shortcut').addEventListener('click', async () => {
  try {
    toast(`"${await invoke('make_shortcut')}" is on your desktop.`);
  } catch (e) {
    toast(String(e), true);
  }
});
$('import-save').addEventListener('click', async () => {
  try {
    const msg = await invoke('import_save');
    if (msg) toast(msg);
  } catch (e) {
    toast(String(e), true);
  }
});
$('bug-report').addEventListener('click', async () => {
  const b = $('bug-report');
  b.disabled = true;
  try {
    const line = await invoke('bug_report', { note: $('report-note').value });
    toast('Report made: ' + line);
    $('report-note').value = '';
  } catch (e) {
    toast(String(e), true);
  } finally {
    b.disabled = false;
  }
});
for (const b of document.querySelectorAll('[data-open]')) {
  b.addEventListener('click', () => invoke('open_folder', { which: b.dataset.open }).catch((e) => toast(String(e), true)));
}

buildSettings();
refresh();
