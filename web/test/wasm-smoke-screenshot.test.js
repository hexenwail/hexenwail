import test from 'node:test';
import assert from 'node:assert/strict';
import { inspectScreenshot, screenshotPaths } from '../../scripts/wasm-smoke-screenshot.mjs';

const shot = '/persistent/data1/shots/hexen00.pcx';

test('F12 must add a screenshot, not just find an existing PCX or PNG', () => {
  const files = [shot, '/persistent/shots/old.png'];
  const before = screenshotPaths(files);
  files.push('/persistent/save.dat', '/persistent/shots/partial.png.tmp');
  assert.deepEqual([...screenshotPaths(files, before)], []);
  files.push('/shots/hexen01.PCX', '/custom/demo1.png');
  assert.deepEqual([...screenshotPaths(files, before)], ['/shots/hexen01.PCX', '/custom/demo1.png']);
});

function pcx(rows, width = 3, height = 2, stride = 4) {
  const header = Buffer.alloc(128);
  header.set([0x0a, 5, 1, 8]);
  header.writeUInt16LE(width - 1, 8);
  header.writeUInt16LE(height - 1, 10);
  header[65] = 1;
  header.writeUInt16LE(stride, 66);
  const palette = Buffer.alloc(769);
  palette[0] = 0x0c;
  palette.set([0, 0, 17], 1); // index 0 is lit, not black
  palette.set([16, 16, 16], 1 + 255 * 3);
  return Buffer.concat([header, Buffer.from(rows), palette]);
}

test('PCX counts palette colours, escaped high indices and runs, skipping row padding', async () => {
  // First row: two lit, dark, dark pad. Second: dark, two lit, lit pad.
  const bytes = pcx([0, 0, 0xc1, 255, 1, 1, 0xc3, 0]);
  const [ok, why] = await inspectScreenshot(shot, bytes);
  assert.equal(ok, true);
  assert.match(why, /3x2, 66\.7%/);
});

test('same-frame comparison checks every visible colour, not the PCX padding', async () => {
  const bytes = pcx([0xc2, 0, 1, 1, 1, 0xc3, 0]);
  const lit = [0, 0, 17, 255], dark = [0, 0, 0, 255];
  const reference = { width: 3, height: 2, data: [...lit, ...lit, ...dark, ...dark, ...lit, ...lit] };
  assert.equal((await inspectScreenshot(shot, bytes, reference))[0], true);
  await assert.rejects(inspectScreenshot(shot, bytes, { ...reference, width: 4 }), /dimensions/);
  reference.data[22] = 18; // Last visible pixel in a run that also includes the pad.
  await assert.rejects(inspectScreenshot(shot, bytes, reference), /differ at 2,1/);
});

test('PCX requires even scanlines and a zero reserved byte', async () => {
  // Complete, bright rows, but no padding for the odd width.
  await assert.rejects(inspectScreenshot(shot, pcx([0xc3, 0, 0xc3, 0], 3, 2, 3)), /PCX row layout/);

  const even = pcx([0xc1, 0xc0, 0, 0, 0], 4, 1);
  const [ok, why] = await inspectScreenshot(shot, even);
  assert.equal(ok, true);
  assert.match(why, /4x1, 75\.0%/);
  even[64] = 1;
  await assert.rejects(inspectScreenshot(shot, even), /PCX reserved byte/);
});

test('black and exactly half-lit PCX frames fail even with bright padding', async () => {
  const black = pcx([0xc3, 255, 0, 0xc3, 255, 0]);
  const half = pcx([0xc4, 0, 0xc3, 255, 0]);
  assert.equal((await inspectScreenshot(shot, black))[0], false);
  assert.equal((await inspectScreenshot(shot, half))[0], false);
});

test('malformed PCX cannot pass on a bright prefix or read into the palette', async () => {
  const bright = [0xc4, 0];
  const wrongPlane = pcx(bright, 4, 1);
  wrongPlane[65] = 3;
  const badPalette = pcx(bright, 4, 1);
  badPalette[130] = 0;
  for (const bytes of [
    wrongPlane, badPalette, pcx(bright, 4, 1).subarray(0, -1),
    pcx(bright, 5, 1), // stride shorter than width
    pcx([0xc5, 0, 0xc3, 0]), // run across a row boundary
    pcx([...bright, 0xc0, 0, ...bright]), // zero-length run
    pcx([...bright, 0xc4]), // missing run value
    pcx([...bright, 0, 0, 0]), // missing last padding byte
    pcx([...bright, ...bright, 0]), // trailing image data
  ]) {
    await assert.rejects(inspectScreenshot(shot, bytes), /PCX/);
  }
});
