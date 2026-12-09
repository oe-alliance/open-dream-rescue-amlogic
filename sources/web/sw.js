/* ODR PWA shell: the rescue API is always live, assets are cached for
 * offline reading. Bump VERSION when the shipped shell changes. */
const VERSION = 'odr-v1.2-r2';
const SHELL = ['./', './index.html', './styles.css', './app.mjs', './model.mjs', './progress.mjs', './demo.mjs', './qrcode.mjs', './manifest.webmanifest', './icon.svg', './icon-192.png', './icon-512.png', './OpenSans-Light.ttf', './OpenSans-Regular.ttf', './OpenSans-SemiBold.ttf'];
self.addEventListener('install', event => {
  event.waitUntil(caches.open(VERSION).then(cache => cache.addAll(SHELL)).then(() => self.skipWaiting()));
});
self.addEventListener('activate', event => {
  event.waitUntil(caches.keys().then(keys => Promise.all(keys.filter(key => key !== VERSION).map(key => caches.delete(key)))).then(() => self.clients.claim()));
});
self.addEventListener('fetch', event => {
  const request = event.request;
  if (request.method !== 'GET') return;
  const url = new URL(request.url);
  if (url.origin !== self.location.origin || url.pathname.includes('/cgi-bin/')) return;
  if (request.mode === 'navigate') {
    event.respondWith(fetch(request).then(response => {
      const copy = response.clone();
      caches.open(VERSION).then(cache => cache.put(request, copy)).catch(() => {});
      return response;
    }).catch(() => caches.match(request).then(cached => cached || caches.match('./index.html'))));
    return;
  }
  event.respondWith(caches.match(request).then(cached => {
    const network = fetch(request).then(response => {
      if (response.ok) caches.open(VERSION).then(cache => cache.put(request, response.clone())).catch(() => {});
      return response;
    }).catch(() => cached);
    return cached || network;
  }));
});
