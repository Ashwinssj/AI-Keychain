// Network-first app shell cache: always fresh when the server is reachable,
// still opens (read-only) when it isn't. API calls are never cached.
//
// The page and the files it names (app.js?v=…, app.css?v=…) belong together: they are kept together, and a page that
// came out of the cache gets its files from there too. A missing file is an error, never the page's own HTML:
// a page whose script is HTML is dead and stays dead.
const CACHE = "aikc-shell-v4";
let pageFromCache = false;

async function keep(res) {
  const html = await res.clone().text();
  const files = [...new Set([...html.matchAll(/(?:href|src)="(\/(?!api\/)[^"]+)"/g)].map((m) => m[1]))];
  const cache = await caches.open(CACHE);
  const old = await cache.match("/");
  const have = await Promise.all(files.map((f) => cache.match(f)));
  if (old && have.every((r, i) => r || !/\.(js|css)\b/.test(files[i])) && (await old.text()) === html) return;
  const got = await Promise.all(files.map((f) => fetch(f, { cache: "no-store" })));
  if (!files.every((f, i) => got[i].ok || !/\.(js|css)\b/.test(f))) throw new Error("incomplete");     // a missing icon is no reason
  await Promise.all(files.map((f, i) => got[i].ok && cache.put(f, got[i])));
  await cache.put("/", res);
  for (const k of await cache.keys()) {                        // files of older versions
    const u = new URL(k.url);
    if (u.pathname !== "/" && !files.includes(u.pathname + u.search)) await cache.delete(k);
  }
}

async function page(e) {
  try {
    const res = await fetch(e.request);
    pageFromCache = false;
    if (res.ok) e.waitUntil(keep(res.clone()).catch(() => {}));
    return res;
  } catch (err) {
    const old = await caches.match("/");
    if (!old) throw err;
    pageFromCache = true;
    return old;
  }
}

async function file(request) {
  const old = await caches.match(request);
  if (old && pageFromCache) return old;
  try {
    return await fetch(request);
  } catch (err) {
    if (old) return old;
    throw err;
  }
}

self.addEventListener("install", (e) => {
  e.waitUntil(fetch("/", { cache: "no-store" }).then(keep).then(() => self.skipWaiting()));
});

self.addEventListener("activate", (e) => {
  e.waitUntil(
    caches.keys()
      .then((keys) => Promise.all(keys.filter((k) => k !== CACHE).map((k) => caches.delete(k))))
      .then(() => self.clients.claim())
  );
});

self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  if (e.request.method !== "GET" || url.origin !== self.location.origin || url.pathname.startsWith("/api/")) return;
  e.respondWith(url.pathname === "/" ? page(e) : file(e.request));
});
