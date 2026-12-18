// F12 capture checks for wasm-boot-smoke.sh, not part of the shipped site.
// SPDX-License-Identifier: GPL-2.0-or-later

export function screenshotPaths(files, before) {
  const shots = new Set();
  for (const path of files) {
    if (/\.(png|pcx)$/i.test(path) && !before?.has(path)) shots.add(path);
  }
  return shots;
}

function nonBlack(bytes, i) {
  return bytes[i] > 16 || bytes[i + 1] > 16 || bytes[i + 2] > 16;
}

// Software screenshots use one 8-bit plane followed by a VGA palette.
// Count visible pixels directly from the runs, without expanding the frame.
function inspectPcx(bytes, reference) {
  const end = bytes.length - 1 - 256 * 3;
  if (end < 128 || bytes[end] !== 0x0c) throw new Error('missing PCX palette');
  if (bytes[0] !== 0x0a || bytes[1] !== 5 || bytes[2] !== 1 || bytes[3] !== 8 || bytes[65] !== 1)
    throw new Error('expected single-plane 8-bit RLE PCX');
  if (bytes[64] !== 0) throw new Error('nonzero PCX reserved byte');

  const header = new DataView(bytes.buffer, bytes.byteOffset, 128);
  const width = header.getUint16(8, true) - header.getUint16(4, true) + 1;
  const height = header.getUint16(10, true) - header.getUint16(6, true) + 1;
  const stride = header.getUint16(66, true);
  if (width <= 0 || height <= 0 || stride < width || stride % 2 !== 0)
    throw new Error('invalid PCX row layout');
  if (reference && (reference.width !== width || reference.height !== height))
    throw new Error('PCX and PNG dimensions differ');

  let pos = 128, lit = 0;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < stride;) {
      if (pos >= end) throw new Error('truncated PCX row');
      let index = bytes[pos++], count = 1;
      if (index >= 0xc0) {
        count = index & 0x3f;
        if (!count || x + count > stride || pos >= end) throw new Error('invalid PCX run');
        index = bytes[pos++];
      }
      // BytesPerLine may include padding, even within the last visible run.
      const visible = Math.min(count, width - x);
      const rgb = end + 1 + index * 3;
      if (visible > 0 && nonBlack(bytes, rgb)) lit += visible;
      if (reference) {
        for (let dx = 0; dx < visible; dx++) {
          const p = 4 * (y * width + x + dx);
          if (bytes[rgb] !== reference.data[p] || bytes[rgb + 1] !== reference.data[p + 1] ||
              bytes[rgb + 2] !== reference.data[p + 2])
            throw new Error(`PCX and PNG differ at ${x + dx},${y}`);
        }
      }
      x += count;
    }
  }
  if (pos !== end) throw new Error('extra PCX data before palette');
  return { width, height, lit };
}

export async function readPng(bytes) {
  const bmp = await createImageBitmap(new Blob([bytes], { type: 'image/png' }));
  const c = document.createElement('canvas');
  c.width = bmp.width; c.height = bmp.height;
  const ctx = c.getContext('2d');
  ctx.drawImage(bmp, 0, 0);
  bmp.close();
  return ctx.getImageData(0, 0, c.width, c.height);
}

async function inspectPng(bytes) {
  const { width, height, data: px } = await readPng(bytes);
  let lit = 0;
  for (let i = 0; i < px.length; i += 4) {
    if (nonBlack(px, i)) lit++;
  }
  return { width, height, lit };
}

export async function inspectScreenshot(path, bytes, reference) {
  const { width, height, lit } = /\.pcx$/i.test(path) ? inspectPcx(bytes, reference) : await inspectPng(bytes);
  const frac = lit / (width * height);
  return [frac > 0.5, `${path} ${width}x${height}, ${(100 * frac).toFixed(1)}% of pixels non-black`];
}
