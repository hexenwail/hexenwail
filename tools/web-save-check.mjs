// web-save-check.mjs -- a save written in the browser build survives a page
// reload and loads again (backlog uhexen2-l55x).
//
//   nix shell nixpkgs#chromium nixpkgs#nodejs --command \
//     node tools/web-save-check.mjs URL OUTDIR
//
// URL is a served PWA artifact (scripts/wasm-assemble-artifact.sh, then e.g.
// `python3 -m http.server`).  One fresh Chromium profile throughout:
//
//   1. First visit: the page fetches and installs the free demo, as for a
//      new player; start the engine.
//   2. Real key events through DevTools, so input reaches SDL the way a
//      keyboard's does: open the console, `map demo1`, `save webcheck`.
//   3. The save (a directory: info.dat plus a .gip per map) is in the
//      engine's filesystem; fire the page's own sync
//      trigger (`freeze`) and wait for it.
//   4. Reload.  Before the engine starts, the save must be back in its
//      filesystem, restored from browser storage.
//   5. Start, `load webcheck`: the engine must load it (its console says
//      "Loading game from" the save's path).
//
// Prints PASS or FAIL per step and exits 1 on the first FAIL.  Screenshots
// and OUTDIR/log.txt (page errors plus the launcher's runtime log) are kept.
// The first visit downloads 13 MB from archive.org.  Unset LD_LIBRARY_PATH on
// this box first, or chromium dies on a glibc mismatch.
import { spawn } from 'node:child_process';
import { writeFileSync, mkdirSync } from 'node:fs';
import { setTimeout as sleep } from 'node:timers/promises';

const [url, out] = process.argv.slice(2);
if (!url || !out) {
  console.error('usage: node tools/web-save-check.mjs URL OUTDIR');
  process.exit(2);
}
const SAVE = 'webcheck';
mkdirSync(out, { recursive: true });
const port = 9300 + Math.floor(Math.random() * 500);
const chrome = spawn('chromium', ['--headless=new', '--no-sandbox', `--remote-debugging-port=${port}`,
  `--user-data-dir=${out}/profile`, '--window-size=1280,800', '--use-gl=angle', '--use-angle=swiftshader',
  '--enable-unsafe-swiftshader', '--autoplay-policy=no-user-gesture-required', 'about:blank'],
  { stdio: ['ignore', 'ignore', 'pipe'] });
const log = [];
const say = (m) => { log.push(m); console.log(m); };
let wsUrl;
for (let i = 0; i < 60 && !wsUrl; i++) {
  await sleep(250);
  try {
    const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    wsUrl = list.find((t) => t.type === 'page')?.webSocketDebuggerUrl;
  } catch {}
}
if (!wsUrl) { console.error('FAIL: chromium did not come up'); chrome.kill(); process.exit(1); }
const ws = new WebSocket(wsUrl);
await new Promise((r) => ws.addEventListener('open', r));
let id = 0; const pending = new Map();
ws.addEventListener('message', (e) => {
  const msg = JSON.parse(e.data);
  if (msg.id && pending.has(msg.id)) { pending.get(msg.id)(msg); pending.delete(msg.id); }
  if (msg.method === 'Runtime.exceptionThrown') log.push(`[exception] ${msg.params.exceptionDetails.exception?.description ?? msg.params.exceptionDetails.text}`);
});
const send = (method, params = {}) => new Promise((r) => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
const evaluate = async (expr) => (await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true })).result?.result?.value;
const shot = async (name) => {
  const r = await send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${out}/${name}.png`, Buffer.from(r.result.data, 'base64'));
};
const waitFor = async (expr, ms) => {
  const t0 = Date.now();
  while (Date.now() - t0 < ms) { if (await evaluate(expr)) return true; await sleep(250); }
  return false;
};
const runtimeLog = () => evaluate("document.getElementById('runtime-log')?.textContent ?? ''");
const finish = async (code) => {
  writeFileSync(`${out}/log.txt`, log.join('\n') + '\n--- runtime log ---\n' + (await runtimeLog()));
  ws.close(); chrome.kill(); process.exit(code);
};
const check = async (ok, what) => {
  say(`${ok ? 'PASS' : 'FAIL'}: ${what}`);
  if (!ok) { await shot('fail'); await finish(1); }
};
// A Hexen II save is a directory, not one file: data1/<name>/ holding
// info.dat and a .gip per visited map.  Its fingerprint is every file in it,
// path and size, sorted; empty when the directory does not exist.
const findSave = `(() => {
  const FS = globalThis.FS || globalThis.Module?.FS; if (!FS) return ['no FS'];
  const root = '/persistent/data1/${SAVE}', out = [];
  const walk = (dir) => { for (const n of FS.readdir(dir)) { if (n === '.' || n === '..') continue;
    const p = dir + '/' + n; const st = FS.stat(p);
    if (FS.isDir(st.mode)) walk(p); else out.push(p.slice(root.length + 1) + ':' + st.size); } };
  try { if (!FS.isDir(FS.stat(root).mode)) return []; walk(root); } catch (e) { return []; }
  return out.sort(); })()`;
// One key through DevTools: keyDown carrying the text, then keyUp.
const key = async (k, code, vk, text) => {
  await send('Input.dispatchKeyEvent', { type: 'keyDown', key: k, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, text });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk });
  await sleep(40);
};
const typeLine = async (line) => {
  for (const ch of line) {
    if (ch === ' ') await key(' ', 'Space', 32, ' ');
    else if (/[a-z]/.test(ch)) await key(ch, 'Key' + ch.toUpperCase(), ch.toUpperCase().charCodeAt(0), ch);
    else if (/[0-9]/.test(ch)) await key(ch, 'Digit' + ch, ch.charCodeAt(0), ch);
    else throw new Error(`typeLine: no key for ${JSON.stringify(ch)}`);
  }
  await key('Enter', 'Enter', 13, '\r');
};
const consoleCmd = async (line) => {
  await key('`', 'Backquote', 192, '`');
  await sleep(400);
  await typeLine(line);
  await sleep(300);
  await key('`', 'Backquote', 192, '`');
};
const start = async () => {
  const box = await evaluate("(() => { const r = document.getElementById('overlay').getBoundingClientRect(); return [r.x + r.width/2, r.y + r.height/2]; })()");
  for (const type of ['mousePressed', 'mouseReleased'])
    await send('Input.dispatchMouseEvent', { type, x: box[0], y: box[1], button: 'left', clickCount: 1 });
  return waitFor("document.body.dataset.engineState === 'running'", 30000);
};

await send('Runtime.enable'); await send('Page.enable');
await send('Page.navigate', { url });

// 1. first visit: the demo installs, the engine starts
await check(await waitFor("document.getElementById('overlay')?.dataset.phase === 'ready'", 480000),
  'first visit reaches the start prompt (free demo installed)');
await check((await evaluate(findSave)).length === 0, `no ${SAVE} save before the test`);
await check(await start(), 'the engine starts');
await sleep(8000);

// 2. into a map, and save
await consoleCmd('map demo1');
await check(await waitFor(`document.getElementById('runtime-log')?.textContent.includes('player entered the game')`, 60000),
  'map demo1 loads (player entered the game)');
await sleep(4000);
await consoleCmd(`save ${SAVE}`);
await sleep(2000);
await shot('01-saved');

// 3. the save is in the engine's filesystem; sync it to browser storage
const saved = await evaluate(findSave);
await check(saved.some((f) => f.startsWith('info.dat:')), `save ${SAVE} wrote ${saved.join(', ') || 'nothing'}`);
await evaluate("document.dispatchEvent(new Event('freeze'))");
await sleep(12000);   // past one SAVE_SYNC_INTERVAL_MS too, in case freeze raced a sync

// 4. reload: the save comes back from storage before the engine starts
await send('Page.reload', { ignoreCache: false });
await check(await waitFor("document.getElementById('overlay')?.dataset.phase === 'ready'", 120000),
  'reload reaches the start prompt');
const restored = await evaluate(findSave);
await check(restored.length > 0 && JSON.stringify(restored) === JSON.stringify(saved),
  `after reload the save is restored, file for file and byte count for byte count, before the engine starts: ${restored.join(', ') || 'missing'}`);

// 5. start again and load it
await check(await start(), 'the engine starts again');
await sleep(8000);
await consoleCmd(`load ${SAVE}`);
await check(await waitFor(`/Loading game from .*${SAVE}/i.test(document.getElementById('runtime-log')?.textContent ?? '')`, 60000),
  `load ${SAVE} loads it`);
await sleep(4000);
await shot('02-loaded');
say('PASS: a save survives a reload and loads');
await finish(0);
