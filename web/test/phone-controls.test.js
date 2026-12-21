import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PhoneControls, PHONE_CONTROL_KEYCODES } from '../lib/phone-controls.js';

function makeElement(action, rect = { left: 0, top: 0, width: 120, height: 120 }) {
  const listeners = new Map();
  const style = new Map();
  return {
    dataset: action ? { phoneAction: action } : {},
    style: { setProperty: (name, value) => style.set(name, value), get: (name) => style.get(name) },
    closest(selector) {
      return selector.includes(this.dataset.phoneAction) || selector === '[data-phone-action]' ? this : null;
    },
    getBoundingClientRect: () => rect,
    addEventListener(name, callback) { listeners.set(name, callback); },
    removeEventListener(name) { listeners.delete(name); },
    setPointerCapture() {},
    releasePointerCapture() {},
    dispatch(name, event) { listeners.get(name)?.(event); },
  };
}

function pointer(target, pointerId, x, y) {
  return {
    target,
    pointerId,
    clientX: x,
    clientY: y,
    preventDefault() { this.defaultPrevented = true; },
    stopPropagation() { this.stopped = true; },
  };
}

test('stick owns one pointer and transitions movement keys without sticking', () => {
  const root = makeElement(null);
  const stick = makeElement('stick');
  const events = [];
  const controls = new PhoneControls(root, { key: (key, down) => events.push([key, down]), look() {} });
  controls.attach();

  root.dispatch('pointerdown', pointer(stick, 1, 60, 60));
  root.dispatch('pointermove', pointer(stick, 1, 60, 0));
  // 12px is 20% of the radius: retain forward, but don't start strafing.
  root.dispatch('pointermove', pointer(stick, 1, 72, 48));
  root.dispatch('pointermove', pointer(stick, 1, 60, 0));
  root.dispatch('pointermove', pointer(stick, 1, 120, 60));
  root.dispatch('pointerup', pointer(stick, 1, 120, 60));

  assert.deepEqual(events, [
    [PHONE_CONTROL_KEYCODES.forward, true],
    [PHONE_CONTROL_KEYCODES.forward, false],
    [PHONE_CONTROL_KEYCODES.right, true],
    [PHONE_CONTROL_KEYCODES.right, false],
  ]);
});

test('an uncaptured stick drag uses the original pad radius over another control', () => {
  const root = makeElement(null);
  const stick = makeElement('stick');
  stick.setPointerCapture = () => { throw new Error('InvalidStateError'); };
  const look = makeElement('look', { left: 70, top: 0, width: 480, height: 480 });
  const keys = [];
  new PhoneControls(root, { key: (k, down) => keys.push([k, down]) }).attach();
  root.dispatch('pointerdown', pointer(stick, 1, 60, 60));
  root.dispatch('pointermove', pointer(look, 1, 80, 60));
  root.dispatch('pointerup', pointer(look, 1, 80, 60));
  assert.deepEqual(keys, [[PHONE_CONTROL_KEYCODES.right, true], [PHONE_CONTROL_KEYCODES.right, false]]);
});

test('multi-touch buttons and look region keep independent pointer ownership', () => {
  const root = makeElement(null);
  const attack = makeElement('attack');
  const look = makeElement('look');
  const keys = [];
  const looks = [];
  const controls = new PhoneControls(root, {
    key: (key, down) => keys.push([key, down]),
    look: (dx, dy) => looks.push([dx, dy]),
  }, { lookSensitivity: 2, maxLookDelta: 10 });
  controls.attach();

  root.dispatch('pointerdown', pointer(attack, 7, 10, 10));
  root.dispatch('pointerdown', pointer(look, 8, 100, 100));
  root.dispatch('pointermove', pointer(look, 8, 140, 90));
  root.dispatch('pointerup', pointer(attack, 7, 10, 10));

  assert.deepEqual(keys, [[PHONE_CONTROL_KEYCODES.attack, true], [PHONE_CONTROL_KEYCODES.attack, false]]);
  assert.deepEqual(looks, [[20, -20]], 'look deltas are clamped before sensitivity scaling');
});

test('each touch action rejects a second pointer', () => {
  const root = makeElement(null);
  const attack = makeElement('attack');
  const stick = makeElement('stick');
  const events = [];
  const controls = new PhoneControls(root, { key: (key, down) => events.push([key, down]), look() {} });
  controls.attach();

  root.dispatch('pointerdown', pointer(attack, 1, 10, 10));
  root.dispatch('pointerdown', pointer(attack, 2, 10, 10));
  root.dispatch('pointerup', pointer(attack, 1, 10, 10));
  root.dispatch('pointerdown', pointer(stick, 3, 60, 60));
  root.dispatch('pointerdown', pointer(stick, 4, 60, 60));
  root.dispatch('pointermove', pointer(stick, 4, 60, 0));

  assert.deepEqual(events, [
    [PHONE_CONTROL_KEYCODES.attack, true],
    [PHONE_CONTROL_KEYCODES.attack, false],
  ]);
});

test('releaseAll clears button and stick keys after cancellation or backgrounding', () => {
  const root = makeElement(null);
  const stick = makeElement('stick');
  const jump = makeElement('jump');
  const events = [];
  const controls = new PhoneControls(root, { key: (key, down) => events.push([key, down]), look() {} });
  controls.attach();

  root.dispatch('pointerdown', pointer(stick, 1, 60, 60));
  root.dispatch('pointermove', pointer(stick, 1, 60, 0));
  root.dispatch('pointerdown', pointer(jump, 2, 0, 0));
  controls.releaseAll();

  assert.deepEqual(events, [
    [PHONE_CONTROL_KEYCODES.forward, true],
    [PHONE_CONTROL_KEYCODES.jump, true],
    [PHONE_CONTROL_KEYCODES.forward, false],
    [PHONE_CONTROL_KEYCODES.jump, false],
  ]);
});

test('phone mode DOM includes playing layout, touch visibility rules, and quit hook', () => {
  const repoRoot = process.cwd();
  const html = readFileSync(join(repoRoot, 'web/index.html'), 'utf8');
  const app = readFileSync(join(repoRoot, 'web/app.js'), 'utf8');
  assert.match(html, /body\[data-engine-state="running"\]/);
  assert.match(html, /id="phone-controls"/);
  assert.match(html, /id="exit-button"/);
  assert.match(html, /id="phone-exit-button"/);
  assert.match(html, /data-touch-only="true"/);
  assert.match(html, /data-phone-mode="true"/);
  assert.match(html, /@media \(pointer: coarse\) and \(hover: none\) and \(max-width: 820px\), \(pointer: coarse\) and \(hover: none\) and \(max-height: 820px\)/);
  assert.match(app, /isLikelyTouchOnlyEnvironment/);
  assert.match(app, /isPhoneModeEnvironment/);
  assert.match(app, /PHONE_VIEWPORT_QUERY/);
  assert.match(app, /gamepadconnected/);
  assert.match(app, /hexenwailquit/);
  assert.match(app, /Hexenwail_ResizeCanvas/);
  assert.match(app, /const hadController = Boolean\(navigator\.serviceWorker\.controller\)/);
  assert.match(app, /addEventListener\('pageshow', checkForServiceWorkerUpdate\)/);
  assert.equal([...app.matchAll(/startEngineFromUserAction\(/g)].length, 2,
    'engine startup should only be defined and invoked by the launch-button handler');
});

test('every phone button action is a button on the page, and every button maps', async () => {
  // #152: "run" sat in BUTTON_ACTIONS with no data-phone-action="run" button,
  // and "menu" with none either (the Menu button goes through web/app.js).
  const { readFileSync } = await import('node:fs');
  const source = readFileSync(new URL('../lib/phone-controls.js', import.meta.url), 'utf8');
  const html = readFileSync(new URL('../index.html', import.meta.url), 'utf8');
  const listed = JSON.parse(source.match(/const BUTTON_ACTIONS = new Set\((\[[^\]]*\])\)/)[1].replace(/'/g, '"'));
  const onPage = [...html.matchAll(/data-phone-action="([a-zA-Z]+)"/g)].map((m) => m[1])
    .filter((action) => action !== 'stick' && action !== 'look');
  assert.deepEqual([...listed].sort(), [...new Set(onPage)].sort());
  for (const action of listed) {
    assert.equal(typeof PHONE_CONTROL_KEYCODES[action], 'number', `${action} has no keycode`);
  }
});

test('the touch-only gate is two-way: a touch after quiet hardware brings the controls back (#152 b)', () => {
  const app = readFileSync(join(import.meta.dirname, '../app.js'), 'utf8');
  assert.match(app, /const TOUCH_REGATE_QUIET_MS = \d+;/);
  // Hardware input still hides them, and records when.
  assert.match(app, /const hardwareInput = \(\) => \{\s*state\.lastHardwareInputAt = performance\.now\(\);\s*updateTouchOnlyEnvironment\(true\);/);
  // A touch re-evaluates (not forced off) once the hardware has been quiet.
  assert.match(app, /event\.pointerType === 'touch' && !state\.touchOnlyEnvironment &&\s*performance\.now\(\) - state\.lastHardwareInputAt > TOUCH_REGATE_QUIET_MS\) \{\s*updateTouchOnlyEnvironment\(\);/);
});

test('ending an uncaptured attack outside the controls releases it for the next touch', () => {
  const doc = makeElement(null);
  const root = makeElement(null);
  root.ownerDocument = doc;
  const attack = makeElement('attack');
  attack.setPointerCapture = () => { throw new Error('InvalidStateError'); };
  const keys = [];
  new PhoneControls(root, { key: (k, down) => keys.push([k, down]) }).attach();
  for (const [id, end] of [[1, 'pointerup'], [2, 'pointercancel']]) {
    root.dispatch('pointerdown', pointer(attack, id, 0, 0));
    doc.dispatch(end, pointer(doc, id, 300, 300));
  }
  assert.deepEqual(keys, [true, false, true, false].map(down => [PHONE_CONTROL_KEYCODES.attack, down]));
});

test('a refused pointer capture does not end the look drag', () => {
  // Browsers throw InvalidStateError from setPointerCapture for a pointer they
  // no longer count as active; uncaught, it ended the gesture before the pad
  // registered it, and the drag never turned the camera.
  const root = makeElement(null);
  const look = makeElement('look');
  look.setPointerCapture = () => { throw new Error('InvalidStateError'); };
  look.releasePointerCapture = () => { throw new Error('InvalidStateError'); };
  const deltas = [];
  const controls = new PhoneControls(root, { key() {}, look: (dx, dy) => deltas.push([dx, dy]) });
  controls.attach();

  root.dispatch('pointerdown', pointer(look, 4, 100, 100));
  root.dispatch('pointermove', pointer(look, 4, 100, 80));
  root.dispatch('pointermove', pointer(look, 4, 130, 80));
  assert.doesNotThrow(() => root.dispatch('pointerup', pointer(look, 4, 130, 80)));
  assert.deepEqual(deltas, [[0, -20], [30, 0]]);
});

test('held touch input is released only when the controls go away', () => {
  // The re-gate runs on every touch pointerdown, after the pad registered that
  // touch; releasing whenever the environment read "not touch-only" ended
  // every drag at birth with "Always show" on or a fine pointer present.
  const app = readFileSync(join(process.cwd(), 'web/app.js'), 'utf8');
  const fn = app.slice(app.indexOf('function updateTouchOnlyEnvironment('), app.indexOf('function openPhoneOverlay('));
  assert.match(fn, /const wasShown = touchControlsShown\(\);/);
  assert.match(fn, /if \(wasShown && !touchControlsShown\(\)\) \{\s*releasePhoneInputs\(\);/);
  assert.doesNotMatch(fn, /if \(!state\.touchOnlyEnvironment\) \{\s*releasePhoneInputs\(\);/);
});

test('the engine turns touch look into free look at its own rate', () => {
  const c = readFileSync(join(process.cwd(), 'engine/h2shared/in_sdl.c'), 'utf8');
  const fn = c.slice(c.indexOf('static void IN_TouchLook (void)'), c.indexOf('static void IN_DiscardMove (void)'));
  assert.match(fn, /cl\.viewangles\[YAW\] -= touch_lookspeed\.value \* dx;/);
  assert.match(fn, /cl\.viewangles\[PITCH\] \+= \(m_pitch\.value < 0 \? -1\.0f : 1\.0f\) \* touch_lookspeed\.value \* dy;/);
  assert.doesNotMatch(fn, /forwardmove/, 'a vertical drag must never walk the player');
  const move = c.slice(c.indexOf('void IN_Move (usercmd_t *cmd)'), c.indexOf('void IN_Commands (void)'));
  assert.doesNotMatch(move, /x \+= tx;/, 'touch deltas no longer ride the mouse path');
  assert.match(move, /IN_TouchLook \(\);/);
});
