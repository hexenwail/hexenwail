const CACHE_PREFIX = 'hexenwail-pwa-';
const CACHE_VERSION = `${CACHE_PREFIX}__HEXENWAIL_BUILD_VERSION__`;
// Every module index.html reaches through static imports must be listed, or the
// offline boot dies on the first uncached import.  web/test/sw-precache.test.js
// walks the import graph and fails when this list falls behind it.
const CORE_ASSETS = [
  './',
  './index.html',
  './app.js',
  './lib/canvas-viewport.js',
  './lib/demo-fetch.js',
  './lib/mods.js',
  './lib/paths.js',
  './lib/phone-controls.js',
  './lib/pointer-lock.js',
  './lib/save-bundle.js',
  './lib/soundfont.js',
  './lib/webgl-diagnostics.js',
  './lib/zip.js',
  './manifest.webmanifest',
  './sw.js',
  './icons/favicon.ico',
  './icons/favicon-16.png',
  './icons/favicon-32.png',
  './icons/icon-maskable-512.png',
  './icons/icon-180.png',
  './icons/icon-192.png',
  './icons/icon-512.png',
  './hexenwail.js',
  './hexenwail.wasm',
  // The bundled General MIDI SoundFont (TimGM6mb, ~6 MB), so MIDI music plays
  // without an import and offline.  scripts/fetch-soundfont.sh puts it in the
  // artifact; soundfont-NOTICE.txt carries its licence.  GitHub #114.
  './soundfont.sf2',
  './soundfont-NOTICE.txt',
];
const CORE_ASSET_URLS = CORE_ASSETS.map((asset) => new URL(asset, self.location).href);
const INDEX_URL = new URL('./index.html', self.location).href;

self.addEventListener('install', (event) => {
  event.waitUntil((async () => {
    const cache = await caches.open(CACHE_VERSION);
    await cache.addAll(CORE_ASSET_URLS.map((url) => new Request(url, { cache: 'reload' })));
    await self.skipWaiting();
  })());
});

self.addEventListener('activate', (event) => {
  event.waitUntil((async () => {
    const keys = await caches.keys();
    await Promise.all(keys
      .filter((key) => key.startsWith(CACHE_PREFIX) && key !== CACHE_VERSION)
      .map((key) => caches.delete(key)));
    await self.clients.claim();
  })());
});

self.addEventListener('fetch', (event) => {
  const request = event.request;
  if (request.method !== 'GET') {
    return;
  }

  const url = new URL(request.url);
  if (request.mode === 'navigate') {
    event.respondWith((async () => {
      try {
        const response = await fetch(request);
        const cache = await caches.open(CACHE_VERSION);
        cache.put(INDEX_URL, response.clone());
        return response;
      } catch {
        const cache = await caches.open(CACHE_VERSION);
        return cache.match(INDEX_URL);
      }
    })());
    return;
  }

  if (url.origin !== self.location.origin) {
    return;
  }
  if (!CORE_ASSET_URLS.includes(request.url)) {
    return;
  }

  event.respondWith((async () => {
    const cached = await caches.match(request);
    if (cached) {
      return cached;
    }

    const response = await fetch(request);
    if (response.ok) {
      const cache = await caches.open(CACHE_VERSION);
      await cache.put(request, response.clone());
    }
    return response;
  })());
});
