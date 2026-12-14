/* crom is a server-backed app, so the worker deliberately does not cache the
   UI: an upgraded binary should never serve a stale shell. Handling
   navigations is enough for the app to be installable. */
self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', (event) => event.waitUntil(self.clients.claim()));
self.addEventListener('fetch', (event) => {
  if (event.request.mode === 'navigate') {
    event.respondWith(fetch(event.request));
  }
});
