import { extractZipEntries } from './lib/zip.js';
import { settleSoundFonts } from './lib/soundfont.js';
import { demoLeftoverCandidates, downloadHexen2Demo, isDemoDecompressionSupported, sha256Hex } from './lib/demo-fetch.js';
import {
  getBaseAssetStatus, mapImportedPath, normalizeGamedirName, planCanonicalRenames, sanitizeGamedirName,
  isQuakeDataDir,
} from './lib/paths.js';
import {
  buildEngineArguments, detectModGamedirs, hasMissionPack, launchChoiceForGamedir, mapModImportPath, MISSION_PACK, modImportRoot,
  modOwnedPath, modPanelNote, parseLaunchChoice, planModZipImport,
} from './lib/mods.js';
import {
  createSaveBundle, getPakCompatibilityWarnings, isPakCompatibilityPath, isSavePath, planSaveImport, sha256,
  validateSaveBundle,
} from './lib/save-bundle.js';
import { PhoneControls, PHONE_CONTROL_KEYCODES } from './lib/phone-controls.js';
import { runPresenterDiagnostics, runWebGLDiagnostics } from './lib/webgl-diagnostics.js';
import { canvasViewportVerdict, readViewport } from './lib/canvas-viewport.js';
import { guardPointerLock } from './lib/pointer-lock.js';

// Stamped by scripts/wasm-assemble-artifact.sh from the CMake build (see
// WEB_RENDERER in engine/CMakeLists.txt).  Served straight from web/ during
// development the placeholder survives, which is the WebGL2 case -- the
// software renderer only ever reaches a browser through an assembled artifact.
const BUILD_RENDERER_STAMP = '__HEXENWAIL_RENDERER__';
const ENGINE_RENDERER = BUILD_RENDERER_STAMP === 'software' ? 'software' : 'webgl2';
// What the self-test checks, by build.  Both need WebGL2, but the software build
// asks it only for the palette blit, so its failure names that, not the GL
// renderer it does not use.
const RENDERER_TEST_NAME = ENGINE_RENDERER === 'software' ? 'WebGL2 palette presenter' : 'WebGL2 renderer';

// How long the keyboard/wheel/mouse must be quiet before a touch brings the
// touch controls back (GitHub #152 b).
const TOUCH_REGATE_QUIET_MS = 2000;
const BASE_DIR = '/persistent';
const ENGINE_ARGUMENTS = ['-basedir', BASE_DIR];
const STORAGE_ROOT = 'hexenwail';
const PREFERENCES_KEY = 'hexenwail-pwa-preferences-v1';
const SAVE_SYNC_INTERVAL_MS = 10000;
const MAX_IMPORT_BYTES = 2 * 1024 * 1024 * 1024;
const MAX_RUNTIME_LOG_ENTRIES = 200;
const PHONE_VIEWPORT_QUERY = '(pointer: coarse) and (hover: none) and (max-width: 820px), (pointer: coarse) and (hover: none) and (max-height: 820px)';

const state = {
  storage: null,
  runtimeReady: false,
  runtimeLoaded: false,
  rendererReady: false,
  storageReady: false,
  engineStarted: false,
  syncing: false,
  syncPromise: null,
  applyingSaveImport: false,
  demoInstalling: false,
  autoDemoTried: false,
  demoSupported: true,
  storedPaths: new Set(),
  runtimeSnapshot: new Map(),
  lastStatus: 'Preparing launcher…',
  runtimeExited: false,
  quitInProgress: false,
  serviceWorkerReloading: false,
  serviceWorkerRegistration: null,
  runtimeLogEntries: [],
  phoneControls: null,
  preferences: {
    touchControls: 'auto',
    handedness: 'right',
    lookSensitivity: 1,
    phoneHintSeen: false,
    mod: '',
  },
  modOptionSignature: '',
  touchOnlyEnvironment: false,
  lastHardwareInputAt: 0,
  phoneMode: false,
};

const ui = {};

function getBoot() {
  if (!globalThis.HexenwailBoot) {
    globalThis.HexenwailBoot = {};
  }
  return globalThis.HexenwailBoot;
}

function getModule() {
  if (!globalThis.Module) {
    globalThis.Module = {
      preRun: [],
      postRun: [],
      arguments: [...ENGINE_ARGUMENTS],
      noInitialRun: true,
      locateFile: (path) => new URL(path, document.baseURI).toString(),
    };
  }
  return globalThis.Module;
}

function getFS() {
  return globalThis.FS || getModule().FS;
}

function setStatus(message, kind = 'info') {
  state.lastStatus = message;
  appendRuntimeLog('[status]', message);
  if (ui.statusText) {
    ui.statusText.textContent = message;
  }
  if (ui.statusPanel) {
    ui.statusPanel.dataset.kind = kind;
  }
}

function setEngineState(engineState) {
  document.body.dataset.engineState = engineState;
  if (engineState !== 'running') {
    releasePhoneInputs();
  }
}

// The boot overlay's bar: a fraction 0..1, 'indet' for an unknown total, or
// 'fail'.  The line above it is ui.progressText, which every loading stage
// already writes.
function setBootProgress(value) {
  if (!ui.bootFill) return;
  ui.bootFill.classList.toggle('indet', value === 'indet');
  ui.bootFill.classList.toggle('fail', value === 'fail');
  ui.bootFill.style.width = typeof value === 'number'
    ? `${Math.round(Math.max(0, Math.min(1, value)) * 100)}%` : '';
}

function setOverlayNote(message, kind = 'info') {
  if (!ui.overlayNote) return;
  ui.overlayNote.hidden = !message;
  ui.overlayNote.textContent = message || '';
  ui.overlayNote.dataset.kind = kind;
}

function renderRuntimeLog() {
  if (!ui.runtimeLog) return;
  const followTail = ui.runtimeLog.scrollHeight - ui.runtimeLog.scrollTop - ui.runtimeLog.clientHeight <= 8;
  ui.runtimeLog.textContent = state.runtimeLogEntries.join('\n');
  if (followTail) {
    ui.runtimeLog.scrollTop = ui.runtimeLog.scrollHeight;
  }
}

function appendRuntimeLog(prefix, message) {
  const timestamp = new Date().toISOString().slice(11, 19);
  const lines = String(message ?? '').split(/\r?\n/).filter(Boolean);
  for (const line of lines) {
    state.runtimeLogEntries.push(`${timestamp} ${prefix} ${line}`);
  }
  if (state.runtimeLogEntries.length > MAX_RUNTIME_LOG_ENTRIES) {
    state.runtimeLogEntries.splice(0, state.runtimeLogEntries.length - MAX_RUNTIME_LOG_ENTRIES);
  }
  renderRuntimeLog();
}

function logToConsole(prefix, message, error = false) {
  const text = typeof message === 'string' ? message : String(message ?? '');
  appendRuntimeLog(prefix, text);
  if (error) {
    console.error(prefix, text);
  } else {
    console.log(prefix, text);
  }
}

// The runtime becoming ready does not make the game launchable if the renderer
// self-test failed, and saying "Engine ready" would paper over the real reason
// the launch button is disabled.
function announceEngineReady() {
  if (!state.rendererReady) {
    return;
  }
  if (getBaseAssetStatus([...state.storedPaths]) === 'none') {
    setStatus(state.demoInstalling ? 'fetching the free demo…' : 'no game data yet: “files” to add yours');
    return;
  }
  setStatus('ready — click the view to start');
}

function getDetectedMods() {
  return detectModGamedirs([...state.storedPaths]);
}

// A mod only reaches the engine when the install can actually load one: -game
// on a demo install is a startup fatal ("You must have the full version of
// Hexen II to play modified games"), and passing it there would trade a
// playable demo for an error message.
function modsAreLaunchable() {
  return getBaseAssetStatus([...state.storedPaths]) === 'full';
}

function missionPackInstalled() {
  return hasMissionPack([...state.storedPaths]);
}

const MISSION_PACK_LABEL = 'Portal of Praevus (mission pack)';

// What the dropdown shows: an imported mod stays selected even on an install
// that cannot launch it, so it can still be managed and comes back the moment
// the missing pak1 does.  The mission pack is the same kind of choice
// (GitHub #100): kept while portals/pak3.pak is stored, launched as -portals.
function getSelectedMod() {
  const mod = state.preferences.mod;
  if (mod === MISSION_PACK) {
    return missionPackInstalled() ? MISSION_PACK : '';
  }
  return mod && getDetectedMods().includes(mod) ? mod : '';
}

// A selected mod that is an imported gamedir, i.e. one that can be removed.
function getSelectedImportedMod() {
  const mod = getSelectedMod();
  return mod === MISSION_PACK ? '' : mod;
}

// What the engine is actually launched with.
function getActiveMod() {
  return modsAreLaunchable() ? getSelectedMod() : '';
}

function renderMods() {
  const mods = getDetectedMods();
  const missionPack = missionPackInstalled();
  const selected = getSelectedMod();
  const removable = getSelectedImportedMod();
  const busy = state.engineStarted && !state.runtimeExited;
  if (ui.modSelect) {
    // Rebuilt only when the set changes: this runs from every launch-state
    // refresh, including the ten-second save sync, and replacing the options
    // under an open dropdown would close it mid-selection.
    // '/' cannot occur in a gamedir name, so the two parts cannot run together.
    const signature = `${missionPack ? 'portals' : ''}/${mods.join(' ')}`;
    if (signature !== state.modOptionSignature) {
      state.modOptionSignature = signature;
      ui.modSelect.replaceChildren(
        new Option('None (Hexen II)', ''),
        ...(missionPack ? [new Option(MISSION_PACK_LABEL, MISSION_PACK)] : []),
        ...mods.map((mod) => new Option(mod, mod)),
      );
    }
    ui.modSelect.value = selected;
    ui.modSelect.disabled = !(mods.length || missionPack) || busy;
  }
  if (ui.modRemoveButton) {
    ui.modRemoveButton.disabled = !removable || busy;
    ui.modRemoveButton.textContent = removable ? `Remove “${removable}”` : 'Remove mod';
  }
  if (ui.modImportButton) {
    ui.modImportButton.disabled = !state.storageReady || busy;
  }
  if (ui.modZipButton) {
    ui.modZipButton.disabled = !state.storageReady || busy;
  }
  if (ui.modRequirements) {
    ui.modRequirements.textContent = modPanelNote({
      mods, missionPack, selected, launchable: modsAreLaunchable(),
    });
  }
}

// Hexen II, Portal of Praevus and any imported mod, as buttons on the start
// screen -- only when there is a choice to make and the full game to make it
// with (modsAreLaunchable), and gone once the engine runs.
function renderGamePicker() {
  if (!ui.gamePicker) return;
  const choices = [['', 'Hexen II']];
  if (missionPackInstalled()) choices.push([MISSION_PACK, 'Portal of Praevus']);
  for (const mod of getDetectedMods()) choices.push([mod, mod]);
  const show = choices.length > 1 && modsAreLaunchable() && !state.engineStarted && !state.runtimeExited;
  ui.gamePicker.hidden = !show;
  if (!show) return;
  const selected = getSelectedMod();
  const signature = choices.map(([value]) => value).join('/') + `|${selected}`;
  if (ui.gamePicker.dataset.signature === signature) return;
  ui.gamePicker.dataset.signature = signature;
  ui.gamePicker.replaceChildren(...choices.map(([value, label]) => {
    const button = document.createElement('button');
    button.type = 'button';
    button.className = value === selected ? 'game cur' : 'game';
    button.textContent = label;
    button.addEventListener('click', (event) => {
      event.stopPropagation();
      state.preferences.mod = parseLaunchChoice(value);
      savePreferences();
      updateLaunchState();
    });
    return button;
  }));
}

function updateLaunchState() {
  const assets = getBaseAssetStatus([...state.storedPaths]);
  const ready = assets !== 'none';
  renderMods();
  const activeMod = getActiveMod();
  if (ui.launchButton) {
    // The overlay's start prompt.  Disabled hides it (the boot bar and its
    // line say what is still happening instead).
    ui.launchButton.disabled = !state.rendererReady || !ready || !state.runtimeReady
      || (state.engineStarted && !state.runtimeExited);
    const what = activeMod ? ` ${activeMod === MISSION_PACK ? 'Portal of Praevus' : activeMod}` : '';
    ui.launchButton.textContent = state.runtimeExited
      ? 'stopped — click (or press Enter) to restart'
      : assets === 'pak0-only'
        ? 'click (or press Enter) to play the demo'
        : `click (or press Enter) to play${what}`;
  }
  if (ui.overlay) {
    ui.overlay.dataset.phase = state.runtimeExited ? 'stopped'
      : (!state.rendererReady || ui.launchButton?.disabled) ? 'boot' : 'ready';
  }
  renderGamePicker();
  if (ui.exitButton) {
    ui.exitButton.disabled = !state.engineStarted || state.runtimeExited;
  }
  if (ui.demoButton) {
    // Nothing to offer once pak0.pak is here, whichever edition it came from.
    ui.demoButton.hidden = assets !== 'none';
    ui.demoButton.disabled = state.demoInstalling || !state.demoSupported || !state.storageReady;
    ui.demoButton.textContent = state.demoInstalling ? 'Downloading demo…' : 'Get the free demo (13 MB)';
    ui.demoButton.title = state.demoSupported
      ? 'Downloads the Nov 1997 three-level Hexen II demo from archive.org and verifies it before installing.'
      : 'This browser cannot decompress the demo archive (DecompressionStream is unavailable).';
  }
  if (ui.demoNote) {
    ui.demoNote.hidden = assets !== 'none';
  }
  if (ui.requirementsText) {
    ui.requirementsText.textContent = !state.rendererReady
      ? `${RENDERER_TEST_NAME} self-test failed. See the runtime log.`
      : assets === 'full'
        ? 'Required base game assets detected.'
        : assets === 'pak0-only'
          ? 'data1/pak0.pak detected — enough to play the demo. Import data1/pak1.pak too for the full game.'
          : 'Required: data1/pak0.pak from a legal Hexen II installation. The demo runs on pak0.pak alone; the full game also needs data1/pak1.pak.';
  }
}

function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) {
    return 'unknown';
  }
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let value = bytes;
  let index = 0;
  while (value >= 1024 && index < units.length - 1) {
    value /= 1024;
    index += 1;
  }
  return `${value.toFixed(value >= 10 || index === 0 ? 0 : 1)} ${units[index]}`;
}

function setImportMessage(message, kind = 'info') {
  if (ui.importMessage) {
    ui.importMessage.textContent = message;
    ui.importMessage.dataset.kind = kind;
  }
}

function setModMessage(message, kind = 'info') {
  if (ui.modMessage) {
    ui.modMessage.textContent = message;
    ui.modMessage.dataset.kind = kind;
  }
}

function setSaveMessage(message, kind = 'info') {
  if (ui.saveMessage) {
    ui.saveMessage.textContent = message;
    ui.saveMessage.dataset.kind = kind;
  }
}

async function updateStorageIndicator() {
  if (!navigator.storage || !ui.storageText) {
    return;
  }

  try {
    const [estimate, persisted] = await Promise.all([
      navigator.storage.estimate?.(),
      navigator.storage.persisted?.(),
    ]);
    const usage = estimate?.usage ?? 0;
    const quota = estimate?.quota ?? 0;
    ui.storageText.textContent = `Browser storage: ${formatBytes(usage)} used / ${formatBytes(quota)} quota · persistence ${persisted ? 'granted' : 'best-effort'}`;
  } catch (error) {
    ui.storageText.textContent = 'Browser storage estimate unavailable.';
    console.warn(error);
  }
}

async function requestPersistentStorage() {
  if (!navigator.storage?.persist) {
    return false;
  }
  try {
    return await navigator.storage.persist();
  } catch (error) {
    console.warn('Persistent storage request failed', error);
    return false;
  }
}

async function ensureRuntimeDirectory(path) {
  const FS = getFS();
  const parts = path.split('/').filter(Boolean);
  let current = '';
  for (const part of parts) {
    current += `/${part}`;
    try {
      FS.mkdir(current);
    } catch (error) {
      if (!String(error).includes('File exists')) {
        try {
          FS.lookupPath(current);
        } catch {
          throw error;
        }
      }
    }
  }
}

function relativeFromBase(absolutePath) {
  if (absolutePath === BASE_DIR) {
    return '';
  }
  return absolutePath.startsWith(`${BASE_DIR}/`) ? absolutePath.slice(BASE_DIR.length + 1) : absolutePath;
}

function toMtimeMs(value) {
  if (typeof value === 'number') {
    return value;
  }
  if (value?.getTime) {
    return value.getTime();
  }
  return Date.now();
}

async function writeRuntimeFile(relativePath, bytes) {
  const FS = getFS();
  const absolutePath = `${BASE_DIR}/${relativePath}`;
  const directory = absolutePath.split('/').slice(0, -1).join('/');
  await ensureRuntimeDirectory(directory);
  FS.writeFile(absolutePath, bytes);
  const stat = FS.stat(absolutePath);
  state.runtimeSnapshot.set(relativePath, { size: stat.size, mtimeMs: toMtimeMs(stat.mtime) });
}

function walkRuntimeFiles(path = BASE_DIR, files = []) {
  const FS = getFS();
  for (const name of FS.readdir(path)) {
    if (name === '.' || name === '..') {
      continue;
    }
    const child = `${path}/${name}`;
    const stat = FS.stat(child);
    if (FS.isDir(stat.mode)) {
      walkRuntimeFiles(child, files);
    } else {
      files.push({ absolutePath: child, stat });
    }
  }
  return files;
}

function normalizeStoredMetadata(stat) {
  return {
    size: stat.size,
    mtimeMs: toMtimeMs(stat.mtime),
  };
}

function removeRuntimeTree(path) {
  const FS = getFS();
  for (const name of FS.readdir(path)) {
    if (name === '.' || name === '..') {
      continue;
    }
    const child = `${path}/${name}`;
    const stat = FS.stat(child);
    if (FS.isDir(stat.mode)) {
      removeRuntimeTree(child);
      FS.rmdir(child);
    } else {
      FS.unlink(child);
    }
  }
}

async function syncRuntimeToStorage() {
  if (!state.runtimeReady || !state.storageReady || state.syncing || state.applyingSaveImport) {
    return state.syncPromise;
  }

  state.syncPromise = (async () => {
    state.syncing = true;
    try {
    const FS = getFS();
    const present = new Set();
    const runtimeFiles = walkRuntimeFiles();

    for (const { absolutePath, stat } of runtimeFiles) {
      const relativePath = relativeFromBase(absolutePath);
      present.add(relativePath);
      const meta = normalizeStoredMetadata(stat);
      const previous = state.runtimeSnapshot.get(relativePath);
      if (!previous || previous.size !== meta.size || previous.mtimeMs !== meta.mtimeMs) {
        const bytes = FS.readFile(absolutePath);
        await state.storage.writeFile(relativePath, bytes, meta);
        state.runtimeSnapshot.set(relativePath, meta);
        state.storedPaths.add(relativePath);
      }
    }

    for (const relativePath of [...state.runtimeSnapshot.keys()]) {
      if (!present.has(relativePath)) {
        await state.storage.deleteFile(relativePath);
        state.runtimeSnapshot.delete(relativePath);
        state.storedPaths.delete(relativePath);
      }
    }
    } finally {
      state.syncing = false;
      updateLaunchState();
      updateStorageIndicator();
    }
  })();
  return state.syncPromise;
}

/*
 * Imports before GitHub #100 kept a game root and its paks as the source folder
 * spelled them, so a CD-style DATA1/PAK0.PAK copy was stored under a name the
 * engine never opens -- and re-importing it now would store a second, canonical
 * copy beside the dead one.  Move each such file to its canonical name once,
 * before anything reads the stored list.  A move whose target already exists
 * is skipped (planCanonicalRenames), and a failed one leaves the original in
 * place: nothing here deletes a file it has not first copied.
 */
async function migrateStoredNames() {
  const moves = planCanonicalRenames((await state.storage.listFiles()).map((file) => file.path));
  for (const [from, to] of moves) {
    try {
      const bytes = await state.storage.readFile(from);
      await state.storage.writeFile(to, bytes, { size: bytes.byteLength, mtimeMs: Date.now() });
      await state.storage.deleteFile(from);
      logToConsole('[storage]', `renamed ${from} to ${to}, the name the engine opens`);
    } catch (error) {
      console.warn(`Could not rename ${from} to ${to}`, error);
    }
  }
}

/*
 * Delete the demo's loose files once the full game is stored, each only while
 * it is byte-for-byte the demo's (see demoLeftoverCandidates).  Run after an
 * import and at startup, so an install that was already in this state is
 * repaired too.  Returns the paths removed.  GitHub #101.
 */
async function retireDemoLeftovers() {
  const removed = [];
  for (const [path, digest] of demoLeftoverCandidates([...state.storedPaths])) {
    try {
      if (await sha256Hex(await state.storage.readFile(path)) !== digest) {
        continue;	// edited by the player: theirs, not the demo's
      }
      await state.storage.deleteFile(path);
      state.storedPaths.delete(path);
      await deleteRuntimeFile(path);
      removed.push(path);
    } catch (error) {
      console.warn(`Could not remove the demo's ${path}`, error);
    }
  }
  if (removed.length) {
    logToConsole('[storage]', `removed the demo's ${removed.join(', ')}: the full game is installed`);
  }
  return removed;
}

async function loadStoredFilesIntoRuntime() {
  if (!state.runtimeReady || !state.storageReady) {
    return;
  }

  await migrateStoredNames();
  state.storedPaths = new Set((await state.storage.listFiles()).map((file) => file.path));
  await retireDemoLeftovers();
  const files = await state.storage.listFiles();
  state.storedPaths = new Set(files.map((file) => file.path));
  setStatus(files.length ? 'Restoring imported game data…' : 'Waiting for Hexen II assets…');
  await ensureRuntimeDirectory(BASE_DIR);

  let restoredBytes = 0;
  let index = 0;
  for (const file of files) {
    const bytes = await state.storage.readFile(file.path);
    await writeRuntimeFile(file.path, bytes);
    restoredBytes += bytes.byteLength;
    index += 1;
    if (ui.progressText) {
      ui.progressText.textContent = `Restored ${index}/${files.length} files (${formatBytes(restoredBytes)})`;
    }
  }

  await mountBundledSoundFont();

  updateLaunchState();
  if (!files.length && ui.progressText) {
    ui.progressText.textContent = 'No imported assets yet.';
  }
}

/*
 * The SoundFont the site ships (soundfont.sf2, TimGM6mb), mounted at a path
 * SF_FindSoundFont already searches -- /usr/share/sounds/sf2/TimGM6mb.sf2,
 * after <basedir>/data1/soundfont.sf2 -- so a SoundFont the player imported
 * still wins, and it lives in memory, outside /persistent: the sync never
 * copies 6 MB of shipped data into the player's storage.  Skipped when the
 * player has their own.  Without it MIDI music was silent until an import.
 * GitHub #114.
 */
const BUNDLED_SOUNDFONT_PATH = '/usr/share/sounds/sf2/TimGM6mb.sf2';

async function mountBundledSoundFont() {
  if (state.storedPaths.has('data1/soundfont.sf2')) {
    return;
  }
  const FS = getFS();
  try {
    FS.lookupPath(BUNDLED_SOUNDFONT_PATH);
    return;	// already mounted this session
  } catch {
    // not there yet
  }
  try {
    const response = await fetch('./soundfont.sf2');
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    const bytes = new Uint8Array(await response.arrayBuffer());
    await ensureRuntimeDirectory(BUNDLED_SOUNDFONT_PATH.split('/').slice(0, -1).join('/'));
    FS.writeFile(BUNDLED_SOUNDFONT_PATH, bytes);
    logToConsole('[music]', `bundled SoundFont mounted (${formatBytes(bytes.byteLength)})`);
  } catch (error) {
    // A development build served straight from web/ has none; MIDI is then
    // silent until an import, as it always was.
    logToConsole('[music]', `no bundled SoundFont (${error.message}); MIDI needs an imported .sf2`);
  }
}

function isZipFile(file) {
  return file.name.toLowerCase().endsWith('.zip');
}

function collectLooseFiles(fileList) {
  return Array.from(fileList, (file) => ({
    sourcePath: file.webkitRelativePath || file.name,
    file,
  }));
}

/*
 * The one path by which imported bytes reach persistent storage and the running
 * runtime.  Hand-picked files, ZIP entries and the demo download all come
 * through here so that an install is the same operation whatever produced it.
 */
async function storeImportedFiles(items, onStored) {
  let storedBytes = 0;
  let storedCount = 0;
  for (const item of items) {
    await state.storage.writeFile(item.path, item.bytes, { size: item.bytes.byteLength, mtimeMs: Date.now() });
    state.storedPaths.add(item.path);
    if (state.runtimeReady) {
      await writeRuntimeFile(item.path, item.bytes);
    }
    storedBytes += item.bytes.byteLength;
    storedCount += 1;
    onStored?.({ storedCount, storedBytes, item });
  }
  return storedBytes;
}

async function importFileBatch(entries) {
  let processedBytes = 0;
  const accepted = [];
  const rejected = [];

  for (const entry of entries) {
    const mappedPath = mapImportedPath(entry.sourcePath);
    if (!mappedPath) {
      rejected.push(entry.sourcePath);
      continue;
    }
    const bytes = new Uint8Array(await entry.file.arrayBuffer());
    processedBytes += bytes.byteLength;
    accepted.push({ path: mappedPath, bytes, source: entry.sourcePath });
    if (ui.progressText) {
      ui.progressText.textContent = `Imported ${accepted.length} files (${formatBytes(processedBytes)})`;
    }
  }

  const settled = settleSoundFonts(accepted);
  await storeImportedFiles(settled.items);

  return { accepted: settled.items, rejected, notes: settled.notes, soundFontKept: settled.soundFontKept };
}

async function importZipFile(file) {
  if (file.size > MAX_IMPORT_BYTES) {
    throw new Error(`ZIP file is too large for browser storage (${formatBytes(file.size)}).`);
  }

  const archiveBytes = new Uint8Array(await file.arrayBuffer());
  const extracted = await extractZipEntries(archiveBytes, {
    onProgress: ({ processedBytes, totalBytes, entry }) => {
      if (ui.progressText) {
        ui.progressText.textContent = `Extracting ${entry.rawName} (${formatBytes(processedBytes)} / ${formatBytes(totalBytes)})`;
      }
    },
  });

  const accepted = [];
  const rejected = [];
  for (const entry of extracted) {
    const mappedPath = mapImportedPath(entry.name);
    if (!mappedPath) {
      rejected.push(entry.rawName);
      continue;
    }
    accepted.push({ path: mappedPath, bytes: entry.data, source: entry.rawName });
  }

  const settled = settleSoundFonts(accepted);
  await storeImportedFiles(settled.items, ({ storedBytes }) => {
    if (ui.progressText) {
      ui.progressText.textContent = `Stored ${settled.items.length} extracted files (${formatBytes(storedBytes)})`;
    }
  });

  return { accepted: settled.items, rejected, notes: settled.notes, soundFontKept: settled.soundFontKept };
}

async function handleImportedFiles(fileList) {
  if (!fileList?.length) {
    return;
  }

  setImportMessage('Importing assets…');
  const zipFiles = [];
  const looseFiles = [];
  for (const entry of collectLooseFiles(fileList)) {
    if (isZipFile(entry.file)) {
      zipFiles.push(entry.file);
    } else {
      looseFiles.push(entry);
    }
  }

  const accepted = [];
  const rejected = [];
  const notes = [];
  let soundFontKept = false;
  for (const file of zipFiles) {
    const result = await importZipFile(file);
    accepted.push(...result.accepted.map((item) => item.path));
    rejected.push(...result.rejected);
    notes.push(...result.notes);
    soundFontKept ||= result.soundFontKept;
  }
  if (looseFiles.length) {
    const result = await importFileBatch(looseFiles);
    accepted.push(...result.accepted.map((item) => item.path));
    rejected.push(...result.rejected);
    notes.push(...result.notes);
    soundFontKept ||= result.soundFontKept;
  }

  const retired = await retireDemoLeftovers();
  if (retired.length) {
    notes.push(`Removed the demo's ${retired.map((path) => path.replace(/^data1\//, '')).join(', ')}, which would have overridden the full game${state.engineStarted && !state.runtimeExited ? ' (restart the game to load the full game\'s gamecode)' : ''}.`);
  }

  await updateStorageIndicator();
  updateLaunchState();

  // The MIDI codec initialises once, at engine start, and is not retried, so
  // a SoundFont imported into a running game is heard only after a restart.
  if (soundFontKept && state.engineStarted && !state.runtimeExited) {
    notes.push('MIDI music uses the new SoundFont after the game is restarted.');
  }
  const noteText = notes.length ? ` ${notes.join(' ')}` : '';
  if (accepted.length) {
    setImportMessage(`Imported ${accepted.length} file(s). Existing files were replaced when names matched. Start the game when ready.${noteText}`, 'success');
  } else {
    setImportMessage(`No recognized Hexen II assets were imported.${noteText}`, 'error');
  }
  if (rejected.length && ui.rejectedList) {
    ui.rejectedList.textContent = `Ignored ${rejected.length} item(s): ${rejected.slice(0, 8).join(', ')}${rejected.length > 8 ? '…' : ''}`;
  } else if (ui.rejectedList) {
    ui.rejectedList.textContent = '';
  }
}

/*
 * The launcher's -game: the folder the user picks becomes the gamedir, and its
 * contents are stored under that name with their internal structure intact.
 * Nothing here goes through mapImportedPath -- a mod is rooted at its own
 * directory, and flattening its files into data1/ would destroy exactly the
 * distinction the gamedir exists to make.
 */
async function handleModDirectoryImport(fileList) {
  const entries = collectLooseFiles(fileList ?? []);
  if (!entries.length) {
    return;
  }

  const root = modImportRoot(entries.map((entry) => entry.sourcePath));
  if (!root) {
    setModMessage('Pick a single mod folder — loose files have no folder name to use as the gamedir.', 'error');
    return;
  }
  const gamedir = sanitizeGamedirName(root);
  if (!gamedir) {
    setModMessage(normalizeGamedirName(root)
      ? `“${root}” is reserved for the base game and the mission pack, so it cannot be imported as a mod.`
      : `“${root}” has no usable gamedir name. Rename the folder using letters, digits, “-” or “_”.`, 'error');
    return;
  }

  await installMod(gamedir, root, entries.map((entry) => ({
    sourcePath: entry.sourcePath,
    modPath: entry.sourcePath,
    size: entry.file.size,
    read: async () => new Uint8Array(await entry.file.arrayBuffer()),
  })), 'folder');
}

/*
 * A mod shipped as a .zip (GitHub #143).  planModZipImport finds the mod inside
 * the archive by its anchors (progs.dat, paks, content folders), whatever
 * wraps it, and the files go through the same mapModImportPath filter and
 * installer as a folder import.
 */
async function handleModZipImport(file) {
  if (!file) {
    return;
  }
  // An early refusal must not leave the previous import's lists on screen.
  const refuse = (message) => {
    setModMessage(message, 'error');
    if (ui.modRejectedList) ui.modRejectedList.textContent = '';
    if (ui.progressText) ui.progressText.textContent = '';
  };
  if (file.size > MAX_IMPORT_BYTES) {
    refuse(`Mod import failed: the ZIP is too large for browser storage (${formatBytes(file.size)}).`);
    return;
  }
  setModMessage(`Reading “${file.name}”…`);
  let extracted;
  try {
    extracted = await extractZipEntries(new Uint8Array(await file.arrayBuffer()), {
      onProgress: ({ processedBytes, totalBytes, entry }) => {
        if (ui.progressText) {
          ui.progressText.textContent = `Extracting ${entry.rawName} (${formatBytes(processedBytes)} / ${formatBytes(totalBytes)})`;
        }
      },
    });
  } catch (error) {
    refuse(`Mod import failed: ${error.message}`);
    return;
  }

  const plan = planModZipImport(extracted.map((entry) => entry.name), file.name);
  if (plan.error) {
    const messages = {
      empty: `“${file.name}” has no files in it.`,
      'no-anchor': `“${file.name}” has no progs.dat, pak, pk3 or content folder (maps/, sound/, models/, …), so where the mod starts cannot be told. Extract it and use “Import mod folder”.`,
      'base-game': `“${file.name}” holds a ${plan.base}/ folder, so it is base-game content rather than a mod. Import it with “Choose files” instead.`,
      several: `“${file.name}” holds more than one mod (${plan.names?.join(', ')}). Extract it and import each folder with “Import mod folder”.`,
      reserved: `“${plan.name}” is reserved for the base game and the mission pack, so it cannot be imported as a mod.`,
      unnamed: `“${plan.name}” has no usable gamedir name. Rename the ZIP (or the folder inside it) using letters, digits, “-” or “_”.`,
    };
    refuse(messages[plan.error]);
    return;
  }

  // Files beside the mod -- a README next to its folder -- are reported as
  // ignored along with anything the type filter drops.
  const outside = new Set(plan.outside);

  await installMod(plan.gamedir, file.name, extracted
    .filter((entry) => plan.paths.has(entry.name) || outside.has(entry.name))
    .map((entry) => ({
      sourcePath: entry.rawName,
      // null: outside the mod, so mapModImportPath refuses it into the list
      modPath: plan.paths.get(entry.name) ?? null,
      size: entry.data.byteLength,
      read: async () => entry.data,
    })), 'ZIP');
}

/*
 * Stores a mod's files under its gamedir and selects it.  entries carry the
 * gamedir-rooted modPath (what mapModImportPath filters), the sourcePath to
 * name in the ignored list, and a read() for the bytes.
 */
async function installMod(gamedir, source, entries, kind) {
  setModMessage(`Importing the “${gamedir}” mod…`);
  const accepted = [];
  const rejected = [];
  let processedBytes = 0;
  try {
    for (const entry of entries) {
      const mappedPath = mapModImportPath(gamedir, entry.modPath);
      if (!mappedPath) {
        rejected.push(entry.sourcePath);
        continue;
      }
      if (processedBytes + entry.size > MAX_IMPORT_BYTES) {
        throw new Error(`Mod ${kind} is too large for browser storage (over ${formatBytes(MAX_IMPORT_BYTES)}).`);
      }
      const bytes = await entry.read();
      processedBytes += bytes.byteLength;
      accepted.push({ path: mappedPath, bytes });
      if (ui.progressText) {
        ui.progressText.textContent = `Reading ${gamedir}: ${accepted.length} files (${formatBytes(processedBytes)})`;
      }
    }

    if (!accepted.length) {
      setModMessage(`No mod files were recognized in “${source}”. Mods are imported by file type; see the PWA notes for the accepted list.`, 'error');
      return;
    }

    const storedBytes = await storeImportedFiles(accepted, ({ storedCount }) => {
      if (ui.progressText) {
        ui.progressText.textContent = `Installing ${gamedir}: ${storedCount}/${accepted.length} files`;
      }
    });
    if (ui.progressText) {
      ui.progressText.textContent = `Installed ${accepted.length} files into ${gamedir}/ (${formatBytes(storedBytes)})`;
    }
    logToConsole('[mod]', `imported ${accepted.length} file(s) into ${gamedir}/`);
    // Quake's data, not a mod: the engine's Mods > Quake reads it (#1227).
    if (isQuakeDataDir(gamedir)) {
      setModMessage('Imported Quake\'s id1. In the game, open Mods > Quake to play the Quake modes.', 'success');
      return;
    }
    state.preferences.mod = gamedir;
    savePreferences();
    setModMessage(modsAreLaunchable()
      ? `Imported “${gamedir}” and selected it. Start the game to play with -game ${gamedir}.`
      : `Imported “${gamedir}”. It stays selected but cannot launch until the full game's data1/pak1.pak is imported.`, 'success');
  } catch (error) {
    setModMessage(`Mod import failed: ${error.message}`, 'error');
  } finally {
    await updateStorageIndicator();
    updateLaunchState();
    if (ui.modRejectedList) {
      ui.modRejectedList.textContent = rejected.length
        ? `Ignored ${rejected.length} file(s), outside the mod or of a type the engine does not read: ${rejected.slice(0, 8).join(', ')}${rejected.length > 8 ? '…' : ''}`
        : '';
    }
  }
}

async function removeMod(gamedir) {
  const dir = sanitizeGamedirName(gamedir);
  if (!dir || !getDetectedMods().includes(dir)) {
    return;
  }
  if (!confirm(`Remove the “${dir}” mod and everything stored under ${dir}/, including its save games? This cannot be undone.`)) {
    return;
  }
  try {
    // The runtime tree goes first: the periodic sync copies anything still
    // sitting in it back into storage, so clearing storage alone would put the
    // mod straight back within ten seconds.
    if (state.runtimeReady) {
      const FS = getFS();
      const root = `${BASE_DIR}/${dir}`;
      try {
        removeRuntimeTree(root);
        FS.rmdir(root);
      } catch (error) {
        if (!String(error).includes('No such file')) throw error;
      }
    }
    let removed = 0;
    for (const path of [...state.storedPaths]) {
      if (!modOwnedPath(dir, path)) continue;
      await state.storage.deleteFile(path);
      state.storedPaths.delete(path);
      removed += 1;
    }
    for (const path of [...state.runtimeSnapshot.keys()]) {
      if (modOwnedPath(dir, path)) state.runtimeSnapshot.delete(path);
    }
    if (state.preferences.mod === dir) {
      state.preferences.mod = '';
      savePreferences();
    }
    logToConsole('[mod]', `removed ${removed} file(s) from ${dir}/`);
    setModMessage(`Removed “${dir}” (${removed} file(s)).`, 'success');
  } catch (error) {
    setModMessage(`Could not remove “${dir}”: ${error.message}`, 'error');
  } finally {
    await updateStorageIndicator();
    updateLaunchState();
  }
}

function describeDemoStage(event) {
  if (event.stage === 'downloading') {
    const received = formatBytes(event.receivedBytes ?? 0);
    return event.totalBytes
      ? `Downloading the demo from ${event.source.label}: ${received} / ${formatBytes(event.totalBytes)}`
      : `Downloading the demo from ${event.source.label}: ${received}`;
  }
  if (event.stage === 'extracting') {
    return 'Extracting the demo archive…';
  }
  return 'Verifying the demo files…';
}

async function installDemo() {
  if (state.demoInstalling || getBaseAssetStatus([...state.storedPaths]) !== 'none') {
    return;
  }
  state.demoInstalling = true;
  updateLaunchState();
  setImportMessage('Fetching the Hexen II demo…');
  setStatus('fetching the free demo…');

  try {
    const result = await downloadHexen2Demo({
      onStage: (event) => {
        if (ui.progressText) {
          ui.progressText.textContent = describeDemoStage(event);
        }
        setBootProgress(event.stage === 'downloading' && event.totalBytes
          ? (event.receivedBytes ?? 0) / event.totalBytes : 'indet');
      },
    });
    for (const warning of result.warnings) {
      logToConsole('[demo:warn]', warning, true);
    }
    if (ui.progressText) {
      ui.progressText.textContent = 'Installing the demo…';
    }
    const storedBytes = await storeImportedFiles(result.files, ({ storedCount }) => {
      if (ui.progressText) {
        ui.progressText.textContent = `Installing the demo: ${storedCount}/${result.files.length} files`;
      }
    });
    logToConsole('[demo]', `installed ${result.files.length} verified file(s) from ${result.source.url}`);
    if (ui.progressText) {
      ui.progressText.textContent = `Installed ${result.files.length} demo files (${formatBytes(storedBytes)})`;
    }
    setImportMessage(`Installed the Hexen II demo from ${result.source.label}.`, 'success');
    setBootProgress(1);
    await updateStorageIndicator();
  } catch (error) {
    // Verification failures leave nothing behind: files are only written after
    // every digest in the manifest has matched, so a failed attempt is safe to
    // simply retry.
    logToConsole('[demo:error]', error.message, true);
    if (ui.progressText) {
      ui.progressText.textContent = 'Demo install failed; nothing was written.';
    }
    setImportMessage(`Demo download failed: ${error.message}`, 'error');
    setBootProgress('fail');
    setOverlayNote(`Could not fetch the free demo (${error.message}). Add your own Hexen II files with “files” below, or drop them on this page.`, 'error');
  } finally {
    state.demoInstalling = false;
    updateLaunchState();
  }
}

// First visit with no game data: fetch Raven's free demo straight away, so
// the page opens on something playable instead of an import form.  Once per
// page load, and never over files the player has stored.
async function maybeAutoInstallDemo() {
  if (state.autoDemoTried || !state.storageReady || !state.runtimeReady) return;
  if (getBaseAssetStatus([...state.storedPaths]) !== 'none') return;
  state.autoDemoTried = true;
  if (!state.demoSupported) {
    setBootProgress('fail');
    if (ui.progressText) ui.progressText.textContent = 'no game data yet';
    setOverlayNote('This browser cannot unpack the free demo. Add your own Hexen II files with “files” below, or drop them on this page.', 'error');
    return;
  }
  await installDemo();
  if (getBaseAssetStatus([...state.storedPaths]) !== 'none') {
    announceEngineReady();
  }
  updateLaunchState();
}

async function getInstalledPaks(gameDirectories) {
  const paks = [];
  const normalizedDirs = gameDirectories ? gameDirectories.map(d => d.toLowerCase()) : null;
  for (const entry of await state.storage.listFiles()) {
    if (!isPakCompatibilityPath(entry.path)) continue;
    if (normalizedDirs && !normalizedDirs.includes(entry.path.split('/')[0].toLowerCase())) continue;
    const bytes = await state.storage.readFile(entry.path);
    paks.push({ path: entry.path, size: bytes.byteLength, sha256: await sha256(bytes) });
  }
  return paks;
}

async function exportSaves() {
  try {
    setSaveMessage('Syncing recent saves to local storage…');
    await syncRuntimeToStorage();
    const stored = await state.storage.listFiles();
    const saveEntries = [];
    for (const entry of stored) {
      if (!isSavePath(entry.path)) continue;
      saveEntries.push({ path: entry.path, bytes: await state.storage.readFile(entry.path) });
    }
    if (!saveEntries.length) {
      setSaveMessage('No save files were found. Save a game first, then return to the launcher and export.', 'error');
      return;
    }
    setSaveMessage(`Preparing ${saveEntries.length} save file(s)…`);
    const { bytes } = await createSaveBundle(saveEntries, {
      build: globalThis.HEXENWAIL_BUILD,
      requiredPaks: await getInstalledPaks([...new Set(saveEntries.map((entry) => entry.path.split('/')[0]))]),
    });
    const date = new Date().toISOString().slice(0, 10);
    const filename = `hexenwail-saves-${date}.hexenwail-save.zip`;
    const file = new File([bytes], filename, { type: 'application/zip' });
    if (navigator.share && navigator.canShare?.({ files: [file] })) {
      try {
        await navigator.share({ files: [file], title: 'Hexenwail save bundle' });
        setSaveMessage(`Exported ${saveEntries.length} save file(s), ${formatBytes(bytes.byteLength)}.`, 'success');
        return;
      } catch (error) {
        if (error.name === 'AbortError') {
          setSaveMessage('Save export was cancelled.');
          return;
        }
      }
    }
    const link = document.createElement('a');
    link.href = URL.createObjectURL(file);
    link.download = filename;
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
    setSaveMessage(`Downloaded ${saveEntries.length} save file(s), ${formatBytes(bytes.byteLength)}. Use Files or iCloud Drive to move it.`, 'success');
  } catch (error) {
    setSaveMessage(`Save export failed: ${error.message}`, 'error');
  }
}

async function deleteRuntimeFile(relativePath) {
  if (!state.runtimeReady) return;
  try {
    getFS().unlink(`${BASE_DIR}/${relativePath}`);
  } catch (error) {
    if (!String(error).includes('No such file')) throw error;
  }
  state.runtimeSnapshot.delete(relativePath);
}

async function applySaveImport(bundle, mode) {
  await syncRuntimeToStorage();
  state.applyingSaveImport = true;
  try {
    const existing = (await state.storage.listFiles()).map((entry) => entry.path);
    const { writes, deletes } = planSaveImport(existing, bundle.files, mode);
    const affected = [...new Set([...writes, ...deletes])];
    const before = new Map();
    for (const path of affected) {
      if (existing.includes(path)) before.set(path, await state.storage.readFile(path));
    }
    try {
      for (const file of bundle.files) {
        if (!writes.includes(file.path)) continue;
        await state.storage.writeFile(file.path, file.bytes, { size: file.bytes.byteLength, mtimeMs: Date.now() });
        state.storedPaths.add(file.path);
      }
      for (const path of deletes) {
        await state.storage.deleteFile(path);
        state.storedPaths.delete(path);
      }
    } catch (error) {
      for (const path of affected) {
        if (before.has(path)) {
          const bytes = before.get(path);
          await state.storage.writeFile(path, bytes, { size: bytes.byteLength, mtimeMs: Date.now() }).catch(() => {});
          state.storedPaths.add(path);
        } else {
          await state.storage.deleteFile(path).catch(() => {});
          state.storedPaths.delete(path);
        }
      }
      throw new Error(`Save import could not be committed; prior saves were restored (${error.message})`);
    }
    try {
      for (const file of bundle.files) {
        if (!writes.includes(file.path)) continue;
        await writeRuntimeFile(file.path, file.bytes);
      }
      for (const path of deletes) await deleteRuntimeFile(path);
    } catch (error) {
      console.warn('Imported saves will be loaded after reload', error);
    }
    return { writes, deletes };
  } finally {
    state.applyingSaveImport = false;
  }
}

async function importSaveBundle(file) {
  try {
    if (file.size > 256 * 1024 * 1024) throw new Error('Save bundle is too large.');
    setSaveMessage('Checking save bundle…');
    const bundle = await validateSaveBundle(new Uint8Array(await file.arrayBuffer()));
    const warnings = getPakCompatibilityWarnings(bundle.manifest.requiredPaks, await getInstalledPaks(bundle.manifest.gameDirectories));
    // A bundle can carry saves for a gamedir this browser has never seen; the
    // files import fine, but nothing will load them until the mod is here too.
    const presentDirectories = new Set([...state.storedPaths].map((path) => path.split('/')[0].toLowerCase()));
    for (const dir of bundle.manifest.gameDirectories) {
      if (!presentDirectories.has(dir)) warnings.push(`No “${dir}” game directory is installed here; import that mod to use its saves.`);
    }
    const size = bundle.files.reduce((total, entry) => total + entry.bytes.byteLength, 0);
    const mode = ui.saveImportMode?.value === 'replace' ? 'replace' : 'merge';
    const summary = `Import ${bundle.files.length} save file(s) (${formatBytes(size)}) from ${new Date(bundle.manifest.createdAt).toLocaleString()} for ${bundle.manifest.gameDirectories.join(', ')}?\n\nMode: ${mode === 'replace' ? 'Replace saves (all existing save slots are removed)' : 'Merge (the bundle\'s save slots are added or replace the same slots here; other slots are kept)'}${warnings.length ? `\n\nCompatibility warnings:\n${warnings.join('\n')}` : ''}`;
    setSaveMessage(`Ready to import ${bundle.files.length} save file(s) from ${new Date(bundle.manifest.createdAt).toLocaleString()}.${warnings.length ? ` ${warnings.join(' ')}` : ''}`);
    if (!confirm(summary)) return;
    const result = await applySaveImport(bundle, mode);
    setSaveMessage(`Imported ${result.writes.length} save file(s)${result.deletes.length ? ` and removed ${result.deletes.length} existing save file(s)` : ''}.${state.engineStarted ? ' Restart/reload before loading saves to avoid an active-game race.' : ''}`, 'success');
  } catch (error) {
    setSaveMessage(`Save import failed: ${error.message}`, 'error');
  }
}

function loadPreferences() {
  try {
    const saved = JSON.parse(localStorage.getItem(PREFERENCES_KEY) ?? '{}');
    if (['auto', 'on', 'off'].includes(saved.touchControls)) state.preferences.touchControls = saved.touchControls;
    if (['right', 'left'].includes(saved.handedness)) state.preferences.handedness = saved.handedness;
    const sensitivity = Number(saved.lookSensitivity);
    if (Number.isFinite(sensitivity) && sensitivity >= 0.5 && sensitivity <= 2) state.preferences.lookSensitivity = sensitivity;
    state.preferences.phoneHintSeen = Boolean(saved.phoneHintSeen);
    state.preferences.mod = parseLaunchChoice(saved.mod);
  } catch (error) {
    console.warn('Could not load launcher preferences', error);
  }
}

function savePreferences() {
  try {
    localStorage.setItem(PREFERENCES_KEY, JSON.stringify(state.preferences));
  } catch (error) {
    console.warn('Could not save launcher preferences', error);
  }
}

function applyPreferences() {
  document.body.dataset.touchControls = state.preferences.touchControls;
  document.body.dataset.handedness = state.preferences.handedness;
  document.body.dataset.touchOnly = state.touchOnlyEnvironment ? 'true' : 'false';
  document.body.dataset.phoneMode = state.phoneMode ? 'true' : 'false';
  if (ui.touchControlsSetting) ui.touchControlsSetting.value = state.preferences.touchControls;
  if (ui.handednessSetting) ui.handednessSetting.value = state.preferences.handedness;
  if (ui.lookSensitivitySetting) ui.lookSensitivitySetting.value = String(state.preferences.lookSensitivity);
  if (ui.phoneHint && state.preferences.phoneHintSeen) {
    ui.phoneHint.textContent = 'Phone controls are available during play. Landscape remains recommended.';
  }
  state.phoneControls?.setLookSensitivity(state.preferences.lookSensitivity);
}

function callEngine(name, returnType, args = []) {
  const Module = getModule();
  if (typeof Module.ccall !== 'function') {
    return null;
  }
  try {
    return Module.ccall(name, returnType, args.map(([type]) => type), args.map(([, value]) => value));
  } catch (error) {
    console.warn(`Engine call failed: ${name}`, error);
    return null;
  }
}

function engineKey(key, down) {
  if (state.runtimeReady && !state.runtimeExited) {
    const ok = callEngine('Hexenwail_TouchKey', 'number', [['number', key], ['number', down ? 1 : 0]]);
    if (ok) return;
  }
  const type = down ? 'keydown' : 'keyup';
  const event = new KeyboardEvent(type, { key: String.fromCharCode(key), bubbles: true, cancelable: true });
  ui.canvas?.dispatchEvent(event);
}

function engineLook(dx, dy) {
  if (!state.runtimeReady || state.runtimeExited) return;
  callEngine('Hexenwail_TouchLook', null, [['number', dx], ['number', dy]]);
}

function releasePhoneInputs() {
  state.phoneControls?.releaseAll();
}

function hasConnectedGamepad() {
  try {
    return Boolean(navigator.getGamepads?.().some(Boolean));
  } catch {
    return false;
  }
}

function isLikelyTouchOnlyEnvironment() {
  const phoneSizedTouch = isPhoneModeEnvironment();
  const hasFinePointer = matchMedia('(any-pointer: fine)').matches || matchMedia('(any-hover: hover)').matches;
  return phoneSizedTouch && !hasFinePointer && !hasConnectedGamepad();
}

function isPhoneModeEnvironment() {
  return matchMedia(PHONE_VIEWPORT_QUERY).matches;
}

// Are the touch controls on screen?  The CSS decides the same thing from the
// same three inputs (index.html, .phone-controls display rules).
function touchControlsShown() {
  const pref = state.preferences.touchControls;
  return pref === 'on' || (pref === 'auto' && state.touchOnlyEnvironment);
}

function updateTouchOnlyEnvironment(forceOff = false) {
  // Repeated hardware input extends the quiet period but cannot hide the
  // controls twice. Viewport changes have their own media-query listeners.
  if (forceOff && !state.touchOnlyEnvironment) return;
  const wasShown = touchControlsShown();
  state.phoneMode = isPhoneModeEnvironment();
  state.touchOnlyEnvironment = !forceOff && isLikelyTouchOnlyEnvironment();
  // Release held touch input only when the controls actually go away.  This
  // runs on every touch pointerdown (the two-way gate below), which is
  // dispatched AFTER the pad registered that very touch -- so releasing
  // whenever the environment read "not touch-only" ended every look drag and
  // stick push the moment it began, with "Always show" on, on a tablet with
  // a trackpad, or on any phone whose browser reports a fine pointer.
  if (wasShown && !touchControlsShown()) {
    releasePhoneInputs();
  }
  applyPreferences();
}

function openPhoneOverlay() {
  releasePhoneInputs();
  if (ui.phoneOverlay) ui.phoneOverlay.setAttribute('aria-hidden', 'false');
}

function closePhoneOverlay() {
  if (ui.phoneOverlay) ui.phoneOverlay.setAttribute('aria-hidden', 'true');
  tryCaptureInput();
}

async function returnToLauncher() {
  releasePhoneInputs();
  setStatus('Syncing saves before returning to the launcher…');
  await syncRuntimeToStorage();
  location.reload();
}

function resizeCanvasToViewport() {
  if (!ui.canvas || !ui.viewport) return;
  const rect = ui.viewport.getBoundingClientRect();
  const cssWidth = Math.max(1, Math.floor(rect.width || globalThis.visualViewport?.width || innerWidth || 1));
  const cssHeight = Math.max(1, Math.floor(rect.height || globalThis.visualViewport?.height || innerHeight || 1));
  const dpr = Math.max(1, globalThis.devicePixelRatio || 1);
  const pixelWidth = Math.max(1, Math.round(cssWidth * dpr));
  const pixelHeight = Math.max(1, Math.round(cssHeight * dpr));
  if (ui.canvas.width !== pixelWidth) ui.canvas.width = pixelWidth;
  if (ui.canvas.height !== pixelHeight) ui.canvas.height = pixelHeight;
  ui.canvas.style.width = `${cssWidth}px`;
  ui.canvas.style.height = `${cssHeight}px`;
  if (state.runtimeReady && !state.runtimeExited) {
    callEngine('Hexenwail_ResizeCanvas', null, [['number', cssWidth], ['number', cssHeight]]);
  }
}

function scheduleCanvasResize() {
  requestAnimationFrame(() => {
    resizeCanvasToViewport();
    requestAnimationFrame(resizeCanvasToViewport);
  });
}

// Launch-time layout assertion (GitHub #145).  The WebGL2 self-test renders
// offscreen and cannot see a healthy canvas laid out off the page, which is
// how the o6js bug (721c218b2) went unnoticed.  Runs on the third frame, after
// scheduleCanvasResize's two passes have settled the size, and says what it
// found in the runtime log either way.
//
// In phone mode the runtime log is hidden while the game runs, and the only
// way back is returnToLauncher's reload, which empties the log -- on exactly
// the devices most likely to have the bug.  So the verdict is also kept in
// sessionStorage, which survives that reload, and init() replays it.
const LAYOUT_VERDICT_KEY = 'hexenwail.lastLayoutVerdict';

function scheduleCanvasViewportCheck() {
  requestAnimationFrame(() => requestAnimationFrame(() => requestAnimationFrame(() => {
    if (!ui.canvas) return;
    const verdict = canvasViewportVerdict(ui.canvas.getBoundingClientRect(), readViewport());
    logToConsole('[layout]', verdict.message, !verdict.ok);
    try {
      sessionStorage.setItem(LAYOUT_VERDICT_KEY, JSON.stringify({ ok: verdict.ok, message: verdict.message }));
    } catch {
      // Private mode or blocked storage: the live log line above still stands.
    }
  })));
}

function replayLastLayoutVerdict() {
  try {
    const raw = sessionStorage.getItem(LAYOUT_VERDICT_KEY);
    if (!raw) return;
    sessionStorage.removeItem(LAYOUT_VERDICT_KEY);
    const last = JSON.parse(raw);
    if (typeof last?.message === 'string') {
      logToConsole('[layout]', `previous launch: ${last.message}`, last.ok !== true);
    }
  } catch {
    // Unreadable or blocked storage: nothing to replay.
  }
}

// The engine reports the gamedir it quit in; the in-game MODS menu may have
// moved it since launch (GitHub #171).  Only a clean quit is adopted: a fatal
// may be the switch itself failing, and the choice that launched is the
// safer one to keep.
function adoptQuitGamedir(gamedir) {
  if (!modsAreLaunchable()) return;
  const choice = launchChoiceForGamedir(gamedir, {
    mods: getDetectedMods(), missionPack: missionPackInstalled(),
  });
  if (choice === null || choice === getSelectedMod()) return;
  state.preferences.mod = choice;
  savePreferences();
  logToConsole('[mod]', `the game was switched in-session; the launcher now starts ${choice || 'the base game'}`);
}

async function handleEngineQuit(kind = 'quit', message = '', gamedir = '') {
  if (state.quitInProgress) return;
  state.quitInProgress = true;
  releasePhoneInputs();
  const intentional = kind === 'quit';
  if (intentional) {
    adoptQuitGamedir(gamedir);
  }
  try {
    setStatus(intentional ? 'Hexenwail quit. Syncing saves…' : `Engine stopped unexpectedly. Syncing saves…`, intentional ? 'info' : 'error');
    await syncRuntimeToStorage();
  } catch (error) {
    console.warn('Quit-time save sync failed', error);
  } finally {
    state.engineStarted = false;
    state.runtimeExited = true;
    setEngineState(intentional ? 'stopped' : 'fatal');
    closePhoneOverlay();
    setStatus(intentional
      ? 'Hexenwail stopped. Use Restart game to start a fresh WASM runtime.'
      : `Engine fatal error: ${message || 'unknown error'}. Restart game reloads a clean runtime.`, intentional ? 'info' : 'error');
    updateLaunchState();
    state.quitInProgress = false;
  }
}

async function startEngineFromUserAction() {
  if (state.engineStarted || !state.rendererReady || !state.runtimeReady || !state.storageReady
      || getBaseAssetStatus([...state.storedPaths]) === 'none') {
    return;
  }
  state.engineStarted = true;
  setEngineState('running');
  // callMain enters the engine main loop and may never return, so the launch
  // and exit buttons have to be refreshed before we hand control over.
  updateLaunchState();
  state.preferences.phoneHintSeen = true;
  savePreferences();
  applyPreferences();
  scheduleCanvasResize();
  scheduleCanvasViewportCheck();
  setStatus('Starting Hexenwail…');
  try {
    const Module = getModule();
    if (typeof Module.callMain !== 'function') {
      throw new Error('Engine runtime did not expose callMain.');
    }
    const engineArguments = buildEngineArguments(ENGINE_ARGUMENTS, getActiveMod());
    logToConsole('[launcher]', `engine arguments: ${engineArguments.join(' ')}`);
    const exitStatus = Module.callMain(engineArguments);
    if (state.quitInProgress || state.runtimeExited) return;
    if (typeof exitStatus === 'number' && exitStatus !== 0) {
      throw new Error(`Engine exited during startup with status ${exitStatus}.`);
    }
    scheduleCanvasResize();
    setStatus(state.touchOnlyEnvironment || state.phoneMode ? 'playing — ☰ for the menu' : 'playing — click the view to capture the mouse · Esc for the menu');
  } catch (error) {
    if (state.quitInProgress) return;
    state.engineStarted = false;
    state.runtimeExited = true;
    setEngineState('fatal');
    setStatus(`Engine start failed: ${error.message}`, 'error');
  }
}

async function clearImportedData() {
  if (!confirm('This removes all imported Hexen II assets AND any local save games from this browser. This cannot be undone. Continue?')) {
    return;
  }
  await state.storage.clear();
  state.storedPaths.clear();
  state.runtimeSnapshot.clear();
  if (state.runtimeReady) {
    try {
      const FS = getFS();
      for (const name of FS.readdir(BASE_DIR)) {
        if (name === '.' || name === '..') continue;
        const child = `${BASE_DIR}/${name}`;
        const stat = FS.stat(child);
        if (FS.isDir(stat.mode)) {
          removeRuntimeTree(child);
          FS.rmdir(child);
        } else {
          FS.unlink(child);
        }
      }
    } catch (error) {
      console.warn('Runtime clear failed', error);
    }
  }
  state.engineStarted = false;
  setEngineState(state.runtimeExited ? 'stopped' : 'ready');
  state.preferences.mod = '';
  savePreferences();
  setImportMessage('Imported browser data cleared.', 'success');
  setModMessage('');
  if (ui.modRejectedList) ui.modRejectedList.textContent = '';
  if (ui.rejectedList) ui.rejectedList.textContent = '';
  if (ui.progressText) ui.progressText.textContent = 'No imported assets yet.';
  updateLaunchState();
  updateStorageIndicator();
}

async function requestFullscreenForCanvas() {
  // The stage, not the bare canvas: the chips and the touch controls live in
  // it, and the engine's canvas follows its size (resizeCanvasToViewport).
  const canvas = ui.viewport ?? ui.canvas;
  if (!canvas) return;

  let target = null;
  let method = null;
  if (typeof canvas.requestFullscreen === 'function') {
    target = canvas;
    method = canvas.requestFullscreen;
  } else if (typeof canvas.webkitRequestFullscreen === 'function') {
    target = canvas;
    method = canvas.webkitRequestFullscreen;
  } else if (typeof document.documentElement.requestFullscreen === 'function') {
    target = document.documentElement;
    method = document.documentElement.requestFullscreen;
  }

  if (!method) {
    setImportMessage('Fullscreen is not supported by this browser. Installed iPadOS PWAs already run nearly edge-to-edge.', 'info');
    return;
  }
  try {
    await method.call(target);
  } catch (error) {
    setImportMessage(`Fullscreen request failed: ${error.message}`, 'error');
  }
}

// The engine's own fullscreen toggle (Alt+Enter, the video menu) lands here:
// in the browser the page owns fullscreen, on the stage (gl_vidsdl.c,
// VID_ToggleFullscreen).
function toggleFullscreenFromEngine() {
  const current = document.fullscreenElement ?? document.webkitFullscreenElement;
  if (current) {
    (document.exitFullscreen ?? document.webkitExitFullscreen)?.call(document)?.catch?.(() => {});
  } else {
    requestFullscreenForCanvas();
  }
}

function tryCaptureInput() {
  if (ui.canvas) {
    ui.canvas.focus();
    if (typeof ui.canvas.requestPointerLock === 'function') {
      // Chrome returns a promise and rejects it when the pointer is already
      // locked, or the request comes too soon after an Escape released it;
      // Safari returns nothing.  Unhandled, the rejection reached the global
      // handler and replaced the status line with "Unhandled promise
      // rejection: Pointer is already locked." on every canvas click.  A
      // refused lock is not an error: the next click asks again.  (#150)
      if (document.pointerLockElement === ui.canvas) {
        return;
      }
      const pending = ui.canvas.requestPointerLock();
      pending?.catch?.((error) => console.debug('Pointer lock not granted:', error?.message ?? error));
    } else if (ui.pointerLockHint) {
      ui.pointerLockHint.textContent = 'Pointer Lock is unavailable here (expected on iPadOS Safari). External keyboard/mouse still work without it.';
    }
  }
}

function createOPFSBackend(rootHandle) {
  async function getDirectoryHandle(relativePath, create = false) {
    let handle = rootHandle;
    for (const segment of relativePath.split('/').filter(Boolean)) {
      handle = await handle.getDirectoryHandle(segment, { create });
    }
    return handle;
  }

  async function getFileHandle(relativePath, create = false) {
    const segments = relativePath.split('/').filter(Boolean);
    const fileName = segments.pop();
    const dir = await getDirectoryHandle(segments.join('/'), create);
    return dir.getFileHandle(fileName, { create });
  }

  async function listRecursive(handle, prefix = '') {
    const items = [];
    for await (const entry of handle.values()) {
      const path = prefix ? `${prefix}/${entry.name}` : entry.name;
      if (entry.kind === 'directory') {
        items.push(...await listRecursive(entry, path));
      } else {
        const file = await entry.getFile();
        items.push({ path, size: file.size, mtimeMs: file.lastModified });
      }
    }
    return items;
  }

  return {
    async listFiles() {
      return listRecursive(rootHandle);
    },
    async readFile(relativePath) {
      const file = await (await getFileHandle(relativePath, false)).getFile();
      return new Uint8Array(await file.arrayBuffer());
    },
    async writeFile(relativePath, bytes) {
      const handle = await getFileHandle(relativePath, true);
      const writable = await handle.createWritable();
      await writable.write(bytes);
      await writable.close();
    },
    async deleteFile(relativePath) {
      const segments = relativePath.split('/').filter(Boolean);
      const fileName = segments.pop();
      const dir = await getDirectoryHandle(segments.join('/'), false).catch(() => null);
      if (dir) {
        await dir.removeEntry(fileName).catch(() => {});
      }
    },
    async clear() {
      const rootEntries = [];
      for await (const entry of rootHandle.values()) {
        rootEntries.push(entry.name);
      }
      for (const name of rootEntries) {
        await rootHandle.removeEntry(name, { recursive: true });
      }
    },
  };
}

function createIDBBackend() {
  const DB_NAME = 'hexenwail-pwa';
  const STORE_NAME = 'files';

  const openDatabase = () => new Promise((resolve, reject) => {
    const request = indexedDB.open(DB_NAME, 1);
    request.onupgradeneeded = () => {
      const db = request.result;
      if (!db.objectStoreNames.contains(STORE_NAME)) {
        db.createObjectStore(STORE_NAME, { keyPath: 'path' });
      }
    };
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });

  const run = async (mode, executor) => {
    const db = await openDatabase();
    return new Promise((resolve, reject) => {
      const tx = db.transaction(STORE_NAME, mode);
      const store = tx.objectStore(STORE_NAME);
      executor(store, resolve, reject);
      // The executor's own request handler (onsuccess/onerror) always settles
      // this promise before the transaction completes; oncomplete here is
      // solely responsible for closing this per-call connection.
      tx.oncomplete = () => db.close();
      tx.onerror = () => reject(tx.error);
    });
  };

  return {
    async listFiles() {
      const db = await openDatabase();
      return new Promise((resolve, reject) => {
        const tx = db.transaction(STORE_NAME, 'readonly');
        const request = tx.objectStore(STORE_NAME).getAll();
        request.onsuccess = () => {
          db.close();
          resolve(request.result.map(({ path, size, mtimeMs }) => ({ path, size, mtimeMs })));
        };
        request.onerror = () => reject(request.error);
      });
    },
    async readFile(relativePath) {
      return run('readonly', (store, resolve, reject) => {
        const request = store.get(relativePath);
        request.onsuccess = () => {
          if (!request.result) {
            reject(new Error(`Missing IndexedDB file: ${relativePath}`));
            return;
          }
          resolve(new Uint8Array(request.result.bytes));
        };
        request.onerror = () => reject(request.error);
      });
    },
    async writeFile(relativePath, bytes, meta = {}) {
      return run('readwrite', (store, resolve, reject) => {
        const request = store.put({ path: relativePath, bytes, size: meta.size ?? bytes.byteLength, mtimeMs: meta.mtimeMs ?? Date.now() });
        request.onsuccess = () => resolve();
        request.onerror = () => reject(request.error);
      });
    },
    async deleteFile(relativePath) {
      return run('readwrite', (store, resolve, reject) => {
        const request = store.delete(relativePath);
        request.onsuccess = () => resolve();
        request.onerror = () => reject(request.error);
      });
    },
    async clear() {
      return run('readwrite', (store, resolve, reject) => {
        const request = store.clear();
        request.onsuccess = () => resolve();
        request.onerror = () => reject(request.error);
      });
    },
  };
}

async function initStorageBackend() {
  if (navigator.storage?.getDirectory) {
    const root = await navigator.storage.getDirectory();
    const appRoot = await root.getDirectoryHandle(STORAGE_ROOT, { create: true });
    state.storage = createOPFSBackend(appRoot);
    if (ui.storageBackendText) ui.storageBackendText.textContent = 'Storage backend: OPFS';
    return;
  }

  state.storage = createIDBBackend();
  if (ui.storageBackendText) ui.storageBackendText.textContent = 'Storage backend: IndexedDB fallback';
}

async function registerServiceWorker() {
  if (!('serviceWorker' in navigator) || !ui.offlineText) {
    return;
  }

  try {
    const hadController = Boolean(navigator.serviceWorker.controller);
    navigator.serviceWorker.addEventListener('controllerchange', () => {
      if (!hadController) {
        ui.offlineText.textContent = 'Offline shell ready. Imported game data stays outside the service worker cache.';
        return;
      }
      if (state.engineStarted && !state.runtimeExited) {
        ui.offlineText.textContent = 'Update installed. Exit to the launcher to load it.';
        return;
      }
      if (!state.serviceWorkerReloading) {
        state.serviceWorkerReloading = true;
        location.reload();
      }
    });
    const registration = await navigator.serviceWorker.register('./sw.js', {
      scope: './',
      updateViaCache: 'none',
    });
    state.serviceWorkerRegistration = registration;
    if (navigator.serviceWorker.controller) {
      ui.offlineText.textContent = 'Offline shell ready. Imported game data stays outside the service worker cache.';
    } else if (registration.active || registration.installing || registration.waiting) {
      ui.offlineText.textContent = 'Offline shell installing… reload once to let it take control of this tab.';
    } else {
      ui.offlineText.textContent = 'Installing offline shell… keep this tab open until the status changes.';
    }
  } catch (error) {
    ui.offlineText.textContent = `Offline shell unavailable: ${error.message}`;
  }
}

function checkForServiceWorkerUpdate() {
  state.serviceWorkerRegistration?.update().catch((error) => {
    console.warn('Service worker update check failed', error);
  });
}

async function ensureEngineScriptLoaded() {
  if (state.runtimeLoaded || globalThis.__HEXENWAIL_EMSCRIPTEN_SCRIPT_EMBEDDED) {
    state.runtimeLoaded = true;
    return;
  }

  await new Promise((resolve, reject) => {
    const script = document.createElement('script');
    script.src = './hexenwail.js';
    script.defer = true;
    script.onload = () => {
      state.runtimeLoaded = true;
      resolve();
    };
    script.onerror = () => reject(new Error('Failed to load hexenwail.js. Build the WASM target before serving this directory.'));
    document.head.append(script);
  });
}

function bindUi() {
  Object.assign(ui, {
    canvas: document.getElementById('canvas'),
    statusPanel: document.getElementById('status-panel'),
    statusText: document.getElementById('status-text'),
    progressText: document.getElementById('progress-text'),
    runtimeLog: document.getElementById('runtime-log'),
    importMessage: document.getElementById('import-message'),
    rejectedList: document.getElementById('rejected-list'),
    launchButton: document.getElementById('launch-button'),
    exitButton: document.getElementById('exit-button'),
    importButton: document.getElementById('import-button'),
    demoButton: document.getElementById('demo-button'),
    demoNote: document.getElementById('demo-note'),
    directoryButton: document.getElementById('directory-button'),
    fullscreenButton: document.getElementById('fullscreen-button'),
    clearButton: document.getElementById('clear-button'),
    fileInput: document.getElementById('file-input'),
    saveFileInput: document.getElementById('save-file-input'),
    exportSavesButton: document.getElementById('export-saves-button'),
    importSavesButton: document.getElementById('import-saves-button'),
    saveImportMode: document.getElementById('save-import-mode'),
    saveMessage: document.getElementById('save-message'),
    directoryInput: document.getElementById('directory-input'),
    modSelect: document.getElementById('mod-select'),
    modImportButton: document.getElementById('mod-import-button'),
    modRemoveButton: document.getElementById('mod-remove-button'),
    modInput: document.getElementById('mod-input'),
    modZipButton: document.getElementById('mod-zip-button'),
    modZipInput: document.getElementById('mod-zip-input'),
    modMessage: document.getElementById('mod-message'),
    modRejectedList: document.getElementById('mod-rejected-list'),
    modRequirements: document.getElementById('mod-requirements'),
    viewport: document.querySelector('.viewport'),
    overlay: document.getElementById('overlay'),
    bootFill: document.getElementById('bootFill'),
    overlayNote: document.getElementById('overlay-note'),
    gamePicker: document.getElementById('game-picker'),
    keysButton: document.getElementById('keys-button'),
    drawer: document.getElementById('drawer'),
    filesButton: document.getElementById('files-button'),
    filesMenu: document.getElementById('files-menu'),
    dropHint: document.getElementById('dropHint'),
    storageText: document.getElementById('storage-text'),
    storageBackendText: document.getElementById('storage-backend-text'),
    offlineText: document.getElementById('offline-text'),
    requirementsText: document.getElementById('requirements-text'),
    pointerLockHint: document.getElementById('pointer-lock-hint'),
    touchControlsSetting: document.getElementById('touch-controls-setting'),
    handednessSetting: document.getElementById('handedness-setting'),
    lookSensitivitySetting: document.getElementById('look-sensitivity-setting'),
    phoneHint: document.getElementById('phone-hint'),
    phoneControlsRoot: document.getElementById('phone-controls'),
    phoneMenuButton: document.getElementById('phone-menu-button'),
    phoneOverlay: document.getElementById('phone-overlay'),
    phoneResumeButton: document.getElementById('phone-resume-button'),
    phoneEscapeButton: document.getElementById('phone-escape-button'),
    phoneExitButton: document.getElementById('phone-exit-button'),
  });
  appendRuntimeLog('[launcher]', state.lastStatus);

  state.phoneControls = new PhoneControls(ui.phoneControlsRoot, {
    key: engineKey,
    look: engineLook,
  }, { lookSensitivity: state.preferences.lookSensitivity });
  state.phoneControls.attach();
  // A split-screen launcher can lose focus without becoming hidden.
  addEventListener('blur', releasePhoneInputs);

  state.demoSupported = isDemoDecompressionSupported();
  ui.importButton?.addEventListener('click', () => ui.fileInput?.click());
  ui.demoButton?.addEventListener('click', () => installDemo());
  ui.directoryButton?.addEventListener('click', () => ui.directoryInput?.click());
  ui.fileInput?.addEventListener('change', async (event) => {
    await handleImportedFiles(event.target.files);
    event.target.value = '';
  });
  ui.directoryInput?.addEventListener('change', async (event) => {
    await handleImportedFiles(event.target.files);
    event.target.value = '';
  });
  ui.modImportButton?.addEventListener('click', () => ui.modInput?.click());
  ui.modInput?.addEventListener('change', async (event) => {
    await handleModDirectoryImport(event.target.files);
    event.target.value = '';
  });
  ui.modZipButton?.addEventListener('click', () => ui.modZipInput?.click());
  ui.modZipInput?.addEventListener('change', async (event) => {
    await handleModZipImport(event.target.files?.[0]);
    event.target.value = '';
  });
  ui.modSelect?.addEventListener('change', () => {
    state.preferences.mod = parseLaunchChoice(ui.modSelect.value);
    savePreferences();
    updateLaunchState();
  });
  ui.modRemoveButton?.addEventListener('click', () => {
    const target = getSelectedImportedMod();
    if (target) removeMod(target);
  });
  ui.launchButton?.addEventListener('click', () => {
    if (state.runtimeExited) {
      returnToLauncher().catch((error) => setStatus(`Exit failed: ${error.message}`, 'error'));
    } else {
      startEngineFromUserAction();
    }
  });
  ui.exitButton?.addEventListener('click', () => {
    returnToLauncher().catch((error) => setStatus(`Exit failed: ${error.message}`, 'error'));
  });
  ui.clearButton?.addEventListener('click', () => clearImportedData());
  ui.exportSavesButton?.addEventListener('click', () => exportSaves());
  ui.importSavesButton?.addEventListener('click', () => ui.saveFileInput?.click());
  ui.saveFileInput?.addEventListener('change', async (event) => {
    const [file] = event.target.files;
    if (file) await importSaveBundle(file);
    event.target.value = '';
  });
  ui.fullscreenButton?.addEventListener('click', () => requestFullscreenForCanvas());
  ui.canvas?.addEventListener('click', tryCaptureInput);
  ui.phoneMenuButton?.addEventListener('click', openPhoneOverlay);
  ui.phoneResumeButton?.addEventListener('click', closePhoneOverlay);
  ui.phoneEscapeButton?.addEventListener('click', () => {
    engineKey(PHONE_CONTROL_KEYCODES.menu, true);
    engineKey(PHONE_CONTROL_KEYCODES.menu, false);
    closePhoneOverlay();
  });
  ui.phoneExitButton?.addEventListener('click', () => {
    returnToLauncher().catch((error) => setStatus(`Exit failed: ${error.message}`, 'error'));
  });
  ui.touchControlsSetting?.addEventListener('change', () => {
    const wasShown = touchControlsShown();
    state.preferences.touchControls = ui.touchControlsSetting.value;
    if (wasShown && !touchControlsShown()) releasePhoneInputs();
    savePreferences();
    applyPreferences();
  });
  ui.handednessSetting?.addEventListener('change', () => {
    state.preferences.handedness = ui.handednessSetting.value;
    savePreferences();
    applyPreferences();
  });
  ui.lookSensitivitySetting?.addEventListener('input', () => {
    state.preferences.lookSensitivity = Number(ui.lookSensitivitySetting.value);
    savePreferences();
    applyPreferences();
  });

  for (const query of [
    PHONE_VIEWPORT_QUERY,
    '(any-pointer: fine)',
    '(any-hover: hover)',
  ]) {
    matchMedia(query).addEventListener('change', () => updateTouchOnlyEnvironment());
  }
  addEventListener('gamepadconnected', () => updateTouchOnlyEnvironment(true));
  addEventListener('gamepaddisconnected', () => updateTouchOnlyEnvironment());
  // A keyboard, wheel or mouse hides the touch controls -- and a touch brings
  // them back.  The gate used to be one-way for the session, so detaching a
  // Bluetooth keyboard left them hidden until a reload (GitHub #152 b).  The
  // touch only counts once the hardware has been quiet a moment, so a
  // keyboard player tapping the canvas to focus it does not flicker them.
  const hardwareInput = () => {
    state.lastHardwareInputAt = performance.now();
    updateTouchOnlyEnvironment(true);
  };
  addEventListener('keydown', (event) => {
    if (event.isTrusted !== false) hardwareInput();
  });
  addEventListener('wheel', hardwareInput, { passive: true });
  addEventListener('pointerdown', (event) => {
    if (event.pointerType === 'mouse' || event.pointerType === 'pen') {
      hardwareInput();
    } else if (event.pointerType === 'touch' && !state.touchOnlyEnvironment &&
               performance.now() - state.lastHardwareInputAt > TOUCH_REGATE_QUIET_MS) {
      updateTouchOnlyEnvironment();
    }
  }, { passive: true });

  // The drawer (keys, settings, the log) and the files menu, from the bar.
  const setDrawer = (open) => {
    if (!ui.drawer) return;
    ui.drawer.hidden = !open;
    ui.keysButton?.setAttribute('aria-expanded', String(open));
    if (open) ui.drawer.scrollIntoView({ behavior: 'smooth', block: 'start' });
  };
  ui.keysButton?.addEventListener('click', () => setDrawer(ui.drawer?.hidden ?? false));
  const setFilesMenu = (open) => {
    if (!ui.filesMenu) return;
    ui.filesMenu.hidden = !open;
    ui.filesButton?.setAttribute('aria-expanded', String(open));
  };
  ui.filesButton?.addEventListener('click', (event) => {
    event.stopPropagation();
    setFilesMenu(ui.filesMenu?.hidden ?? false);
  });
  ui.filesMenu?.addEventListener('click', (event) => event.stopPropagation());
  addEventListener('click', () => setFilesMenu(false));

  // The whole overlay is the start button, and so is Enter while it shows:
  // both go through the launch button's own handler, the one place the
  // engine is started from.
  ui.overlay?.addEventListener('click', (event) => {
    if (event.target === ui.launchButton) return;
    if (ui.launchButton && !ui.launchButton.disabled) ui.launchButton.click();
  });
  addEventListener('keydown', (event) => {
    if (event.key !== 'Enter' || state.engineStarted && !state.runtimeExited) return;
    const target = event.target;
    if (target instanceof HTMLElement && target.closest('input, select, textarea, button, a, #drawer, #files-menu')) return;
    if (ui.launchButton && !ui.launchButton.disabled) {
      event.preventDefault();
      ui.launchButton.click();
    }
  });
  document.addEventListener('pointerlockchange', () => {
    document.body.dataset.pointerLocked = document.pointerLockElement ? 'true' : 'false';
  });

  // Files dropped anywhere on the page are imported, as the files menu's
  // "add files" would.
  let dragDepth = 0;
  const showDropHint = (show) => { if (ui.dropHint) ui.dropHint.hidden = !show; };
  const carriesFiles = (event) => [...(event.dataTransfer?.types ?? [])].includes('Files');
  addEventListener('dragenter', (event) => {
    if (!carriesFiles(event)) return;
    event.preventDefault();
    dragDepth += 1;
    showDropHint(true);
  });
  addEventListener('dragover', (event) => {
    if (carriesFiles(event)) event.preventDefault();
  });
  addEventListener('dragleave', (event) => {
    if (!carriesFiles(event)) return;
    dragDepth = Math.max(0, dragDepth - 1);
    if (dragDepth === 0) showDropHint(false);
  });
  addEventListener('drop', async (event) => {
    if (!carriesFiles(event)) return;
    event.preventDefault();
    dragDepth = 0;
    showDropHint(false);
    await handleImportedFiles(event.dataTransfer?.files ?? []);
  });
}

function bindBootCallbacks() {
  const boot = getBoot();
  const Module = getModule();
  const previousOnRuntimeInitialized = Module.onRuntimeInitialized;
  Module.canvas = ui.canvas;
  Module.hexenwailToggleFullscreen = toggleFullscreenFromEngine;
  Module.arguments = [...ENGINE_ARGUMENTS];
  Module.noInitialRun = true;
  Module.locateFile = (path) => new URL(path, document.baseURI).toString();
  Module.print = (text) => {
    logToConsole('[hexenwail]', text, false);
    boot.lastPrint = text;
  };
  Module.printErr = (text) => {
    logToConsole('[hexenwail:error]', text, true);
  };
  for (const entry of boot.earlyLog ?? []) {
    logToConsole(entry.prefix, entry.message, entry.error);
  }
  boot.earlyLog = [];
  Module.setStatus = (text) => {
    if (text) {
      setStatus(text);
    }
  };
  Module.monitorRunDependencies = (left) => {
    if (left > 0) {
      setStatus(`Loading engine runtime… ${left} remaining`);
    }
  };
  Module.onRuntimeInitialized = async () => {
    previousOnRuntimeInitialized?.();
    state.runtimeReady = true;
    boot.runtimeInitialized = true;
    setStatus('Engine runtime ready. Restoring persistent data…');
    await loadStoredFilesIntoRuntime();
    announceEngineReady();
    updateLaunchState();
    await maybeAutoInstallDemo();
  };
  boot.onQuit = (detail) => handleEngineQuit(detail?.kind ?? 'quit', detail?.message ?? '', detail?.gamedir ?? '');

  if (boot.runtimeInitialized) {
    queueMicrotask(async () => {
      state.runtimeReady = true;
      await loadStoredFilesIntoRuntime();
      announceEngineReady();
      updateLaunchState();
      await maybeAutoInstallDemo();
    });
  }
}

async function init() {
  loadPreferences();
  bindUi();
  // Before hexenwail.js loads: SDL asks for the lock too, and drops the promise.
  guardPointerLock(ui.canvas);
  replayLastLayoutVerdict();
  // Before anything expensive: a browser that cannot compile the renderer's
  // shader families or read back an RGBA8 FBO will start the engine and then
  // render a black canvas with no diagnosable symptom.  Refusing to launch and
  // saying why is the only useful outcome, and it costs one throwaway context.
  try {
    // Which self-test runs follows the build stamp, not preference: the
    // software artifact rasterizes on the CPU and asks the GPU only for the
    // palette blit, so gating it on the GL renderer's shader families would
    // refuse to launch on exactly the devices it exists to serve.
    const report = ENGINE_RENDERER === 'software'
      ? runPresenterDiagnostics()
      : runWebGLDiagnostics();
    state.rendererReady = true;
    logToConsole('[renderer]', ENGINE_RENDERER === 'software'
      ? `${report.profile}; GLSL ${report.shadingLanguage}; `
        + `renderer=software rasterizer; `
        + `presenter=palette blit ${report.presenter.width}x${report.presenter.height} pass`
      : `${report.profile}; GLSL ${report.shadingLanguage}; `
        + `shaders=${report.shaders.length}; RGBA8-FBO=${report.framebuffer.width}x${report.framebuffer.height}; `
        + `visible=${(report.framebuffer.nonBlackRatio * 100).toFixed(0)}%; `
        + `postprocess=gamma/palette pass; `
        + `HDR=${report.extensions.colorBufferFloat ? 'available' : 'disabled'}; `
        + `OIT=${report.extensions.indexedBlend ? 'extension present' : 'sorted fallback'}`);
    // Quality warnings, not structural failures -- the renderer works well
    // enough to start.  Surface them so a "the colours look wrong" report
    // arrives with the evidence already in the log, but do not block launch on
    // a driver whose rounding differs by a few levels.
    // Log only, deliberately no setStatus: announceEngineReady overwrites the
    // status line as soon as the runtime finishes loading, so a warning there
    // would flash and vanish.  The runtime log keeps them.
    for (const warning of report.warnings) {
      logToConsole('[renderer:warn]', warning, true);
    }
  } catch (error) {
    state.rendererReady = false;
    setEngineState('fatal');
    logToConsole('[renderer:error]', error.message, true);
    setStatus(`${RENDERER_TEST_NAME} self-test failed: ${error.message}`, 'error');
  }
  updateTouchOnlyEnvironment();
  bindBootCallbacks();
  updateLaunchState();
  setImportMessage('Import files, a directory, or a ZIP archive. All processing stays in your browser.');
  await requestPersistentStorage();
  await initStorageBackend();
  state.storageReady = true;
  // The demo button writes through the storage backend, so it stays disabled
  // until there is one; nothing else refreshes the buttons this early.
  updateLaunchState();
  await updateStorageIndicator();
  await registerServiceWorker();
  if (ui.progressText) ui.progressText.textContent = 'fetching engine…';
  setBootProgress('indet');
  await ensureEngineScriptLoaded();
  // Still restore stored files when the renderer self-test failed: the save
  // panel is driven by that state, and somebody whose browser cannot render
  // should still be able to export their saves.  announceEngineReady is what
  // keeps the status from claiming the engine is ready when it is not.
  if (state.runtimeReady) {
    await loadStoredFilesIntoRuntime();
    announceEngineReady();
    updateLaunchState();
    await maybeAutoInstallDemo();
  }

  setInterval(() => {
    syncRuntimeToStorage().catch((error) => console.warn('Save sync failed', error));
  }, SAVE_SYNC_INTERVAL_MS);
  addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'hidden') {
      releasePhoneInputs();
      syncRuntimeToStorage().catch((error) => console.warn('Save sync failed', error));
    } else {
      checkForServiceWorkerUpdate();
    }
  });
  addEventListener('pageshow', checkForServiceWorkerUpdate);
  addEventListener('orientationchange', () => {
    releasePhoneInputs();
    scheduleCanvasResize();
  });
  addEventListener('resize', scheduleCanvasResize);
  globalThis.visualViewport?.addEventListener('resize', scheduleCanvasResize);
  globalThis.visualViewport?.addEventListener('scroll', scheduleCanvasResize);
  addEventListener('hexenwailquit', (event) => {
    handleEngineQuit(event.detail?.kind ?? 'quit', event.detail?.message ?? '', event.detail?.gamedir ?? '').catch((error) => console.warn(error));
  });
  // 'pagehide' fires on tab close, app switch (iPadOS Safari/PWA backgrounding),
  // and bfcache eviction; 'beforeunload' and 'freeze' are extra safety nets so
  // savegames written just before the runtime is suspended are not lost.
  addEventListener('pagehide', () => {
    syncRuntimeToStorage().catch((error) => console.warn('Save sync failed', error));
  });
  addEventListener('beforeunload', () => {
    syncRuntimeToStorage().catch((error) => console.warn('Save sync failed', error));
  });
  document.addEventListener('freeze', () => {
    syncRuntimeToStorage().catch((error) => console.warn('Save sync failed', error));
  });
}

if (typeof window !== 'undefined') {
  window.addEventListener('error', (event) => {
    setStatus(`Unhandled error: ${event.message}`, 'error');
  });
  window.addEventListener('unhandledrejection', (event) => {
    setStatus(`Unhandled promise rejection: ${event.reason?.message ?? event.reason}`, 'error');
  });
  init().catch((error) => {
    console.error(error);
    setStatus(error.message, 'error');
    setImportMessage(error.message, 'error');
  });
}
