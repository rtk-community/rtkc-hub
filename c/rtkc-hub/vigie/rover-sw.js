// SPDX-License-Identifier: AGPL-3.0-or-later
// Service worker du rover web (page /rover du hub, design Vigie), servi sous /rover-vigie-sw.js
// pour couvrir la portée /rover : l'interface reste disponible hors ligne (réseau d'abord, copie en
// cache sinon). L'API n'est jamais mise en cache, ni aucune position.
const CACHE = "rover-vigie-v1";
const SHELL = [
  "/rover", "/vigie/publiques.css", "/vigie/rover.js", "/vigie/rover-liaisons.js",
  "/rover-vigie.webmanifest", "/rover-vigie-icone.svg",
  "/vigie/polices/BricolageGrotesque-variable.ttf", "/vigie/polices/IBMPlexSans-variable.ttf",
  "/vigie/polices/IBMPlexMono-Regular.ttf", "/vigie/polices/IBMPlexMono-Medium.ttf",
  "/vigie/polices/IBMPlexMono-SemiBold.ttf",
];

self.addEventListener("install", (e) => {
  e.waitUntil(caches.open(CACHE).then((c) => c.addAll(SHELL)).then(() => self.skipWaiting()));
});

self.addEventListener("activate", (e) => {
  e.waitUntil(
    caches.keys()
      .then((keys) => Promise.all(keys.filter((k) => k.startsWith("rover-") && k !== CACHE).map((k) => caches.delete(k))))
      .then(() => self.clients.claim()),
  );
});

self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  if (e.request.method !== "GET" || url.origin !== location.origin || !SHELL.includes(url.pathname)) return;
  e.respondWith(
    fetch(e.request)
      .then((r) => {
        // Page éteinte (404) : la copie gardée est effacée, l'application ne survit pas à l'arrêt.
        if (r.status === 404 && url.pathname === "/rover") {
          caches.delete(CACHE);
          return r;
        }
        if (r.ok) {
          const copy = r.clone();
          caches.open(CACHE).then((c) => c.put(e.request, copy));
        }
        return r;
      })
      .catch(() => caches.match(e.request)),
  );
});
