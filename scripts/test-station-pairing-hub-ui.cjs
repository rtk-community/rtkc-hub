// Réglages › Station › Hub (settings.js + common.js) dans un DOM minimal, sans navigateur :
// - adresse du hub : tout ce qui est naturel est admis (IP, http://, nom, adresse copiée du
//   navigateur), rien de saisi → la page demande l'adresse au lieu d'échouer ;
// - hub trouvé sur le réseau local proposé avec « Relier » ;
// - une seule demande pour tous les récepteurs cochés (un seul code) ;
// - récepteurs débranchés absents de la liste et du choix, sauf « afficher les récepteurs débranchés » ;
// - carte « Relié au hub » : ce que la liaison apporte, mises à jour par le hub refusées par défaut.
// Lancer : node scripts/test-station-pairing-hub-ui.cjs
const fs = require('node:fs'), vm = require('node:vm'), assert = require('node:assert/strict'), path = require('node:path');
const ui = (f) => fs.readFileSync(path.join(__dirname, '../crates/station-core/src/ui', f), 'utf8');

function element(id) {
  const e = { id, innerHTML: '', textContent: '', style: {}, dataset: {}, children: [], hidden: false,
    setAttribute() {}, getAttribute() { return null; }, removeAttribute() {}, appendChild(c) { this.children.push(c); return c; },
    addEventListener() {}, querySelector: () => null, querySelectorAll: () => [], insertAdjacentHTML() {}, remove() {}, focus() {}, scrollIntoView() {},
    classList: { add() {}, remove() {}, toggle() {}, contains: () => false } };
  return e;
}
// Le conteneur des réglages rend des boutons « cliquables » à partir de son HTML.
const settings = element('settings');
const rcvlist = element('rcvlist');
const savelist = element('savelist');
const attrs = (html, name) => [...html.matchAll(new RegExp(`${name}="([^"]*)"`, 'g'))].map((m) => m[1]);
settings.querySelectorAll = (sel) => {
  const m = sel.match(/^\[data-([a-z-]+)\]$/);
  if (!m) return [];
  const key = m[1].replace(/-([a-z])/g, (_, c) => c.toUpperCase());
  return attrs(settings.innerHTML, `data-${m[1]}`).map((v) => ({ dataset: { [key]: v }, set onclick(f) { clicks[`${m[1]}=${v}`] = f; } }));
};
// Zone de l'appairage : chaque écriture de son contenu est comptée (un redessin efface la sélection).
const pairbox = element('pairbox');
let pairWrites = 0, pairHtml = '';
Object.defineProperty(pairbox, 'innerHTML', { get: () => pairHtml, set: (v) => { pairWrites++; pairHtml = v; } });
settings.querySelector = (sel) => (sel === '#pairform' && settings.innerHTML.includes('id="pairform"')
  ? { addEventListener() {}, querySelector: () => null, querySelectorAll: () => [], elements: { url: { value: '' } } }
  : sel === '#pairbox' && settings.innerHTML.includes('id="pairbox"') ? pairbox : null);
let clicks = {};
const store = new Map();
const listeners = [];
const document = {
  readyState: 'loading', documentElement: element('html'), head: element('head'), body: element('body'), hidden: false,
  getElementById: (id) => (id === 'settings' ? settings : id === 'rcvlist' ? rcvlist : id === 'savelist' ? savelist : null), createElement: (t) => element(t),
  addEventListener: (k, f) => { if (k === 'DOMContentLoaded') listeners.push(f); }, querySelector: () => null, querySelectorAll: () => [],
};
const DATA = {
  edition: 'station', mode: 'simple', max_outputs: 3, station: { name: 'Station du poste d’essai' }, journal: [], ports: [],
  pipelines: [
    { id: 'septentrio-mosaic-x5', outputs: [{ kind: 'ntrip', host: 'caster.centipede.fr', mountpoint: 'STN' }], inputs: [], station: {} },
    { id: 'um980', outputs: [], inputs: [], station: {} },
    { id: 'stn3-um980', outputs: [{ kind: 'ntrip', host: 'caster.centipede.fr', mountpoint: 'STN2' }], inputs: [], station: {} },
    { id: 'x20p', outputs: [], inputs: [], station: {} },
  ],
  pairing_hint: { known: [], last: null },
};
const live = (id) => ({ id, inputs: [{ state: 'ok' }] });
const ST = { now_ms: 1e12, hubs: [], pipelines: [live('septentrio-mosaic-x5'), { id: 'um980', inputs: [{ state: 'absent' }] }, live('stn3-um980'), live('x20p')] };
const calls = [];
let reply = {};
async function fetch(url, opts) {
  const u = String(url);
  calls.push([u, opts && opts.body ? JSON.parse(opts.body) : null]);
  const json = (v, ok = true, status = 200) => ({ ok, status, json: async () => v });
  if (u.startsWith('api/settings')) return json(DATA);
  if (u.startsWith('api/status')) return json(ST);
  if (u.startsWith('api/pairing/discover')) return json({ found: [{ name: 'Hub de RTK Community — le serveur Ntrip de Centipède RTK', host: '192.168.1.7', url: 'https://192.168.1.7:8443' }], known: [], last: null });
  const k = u.replace('api/pairing/', '');
  const r = reply[k] ? reply[k](calls.at(-1)[1]) : { state: 'cancelled' };
  return r.status ? json(r.body, false, r.status) : json(r);
}
const ctx = { document, localStorage: { getItem: (k) => store.get(k) ?? null, setItem: (k, v) => store.set(k, String(v)), removeItem: (k) => store.delete(k) },
  navigator: { language: 'fr' }, console, setTimeout: (f) => { Promise.resolve().then(f); return 0; }, clearTimeout() {}, setInterval: () => 0, clearInterval() {},
  URL, Event: function (t) { this.type = t; }, MutationObserver: function () { this.observe = () => {}; }, location: { hash: '' }, history: { replaceState() {} } };
ctx.window = ctx; ctx.fetch = fetch;
vm.createContext(ctx);
vm.runInContext(ui('common.js'), ctx);
vm.runInContext(ui('settings.js'), ctx);
const UI = ctx.RtkcUI;
const tick = () => new Promise((r) => setImmediate(r));

(async () => {
  // Adresse : rien de saisi ou identifiants → demandée ; tout le reste part tel quel au serveur.
  assert.match(UI.hubAddress('').err, /Indiquer l'adresse du hub/);
  assert.match(UI.hubAddress('https://moi:secret@192.168.1.7').err, /identifiant/);
  assert.match(UI.hubAddress('moi@192.168.1.7').err, /identifiant/);
  for (const t of ['192.168.1.7', 'http://192.168.1.7', 'hub.exemple.fr', 'http://192.168.1.7/#/bases/appairages', 'https://192.168.1.7:8443'])
    assert.equal(UI.hubAddress(` ${t} `).url, t, t);

  listeners.forEach((f) => f());
  for (let i = 0; i < 5; i++) await tick();
  let html = settings.innerHTML;
  // Récepteur débranché : ni dans la liste du hub, ni « Inclure », mais signalé avec la case.
  const hubPart = html.slice(html.indexOf('id="hubset"'));
  assert(!/<b>um980<\/b>/.test(hubPart), 'um980 débranché masqué');
  assert(!hubPart.includes('data-pair-one="um980"'));
  assert.match(hubPart, /1 récepteur débranché masqué : um980/);
  assert.match(hubPart, /afficher les récepteurs débranchés/);

  // « Relier la station au hub » : formulaire avec recherche du hub, champ libre, sans port à connaître.
  clicks['open=pair']();
  for (let i = 0; i < 5; i++) await tick();
  html = settings.innerHTML;
  assert.match(html, /Adresse du hub/);
  assert.match(html, /placeholder="192\.168\.1\.8 ou hub\.exemple\.fr"/);
  assert.match(html, /Le port est trouvé tout seul/);
  assert(calls.some(([u]) => u === 'api/pairing/discover'), 'recherche lancée');
  // Débranché absent du choix ; les trois branchés cochés.
  assert.deepEqual(attrs(html.slice(html.indexOf('<legend>')), 'value'), ['septentrio-mosaic-x5', 'stn3-um980', 'x20p']);

  // Une seule démarche : start avec les trois récepteurs, un code, puis « done ».
  reply = {
    start: (b) => ({ state: 'pending', code: 'K7Q2-9XMP', url: 'https://192.168.1.7:8443', hub: 'Hub de RTK Community', pipelines: b.pipelines }),
    poll: () => ({ state: 'done', decision: { decided_by: 'admin' } }),
  };
  ctx.localStorage.setItem('rtkc.pairing.queue', JSON.stringify({ url: '192.168.1.7', ids: ['septentrio-mosaic-x5', 'stn3-um980', 'x20p'], i: 0 }));
  // File reprise au chargement (comme après un redémarrage) : une seule requête « start ».
  vm.runInContext(ui('settings.js'), ctx);
  listeners.at(-1)();
  for (let i = 0; i < 60; i++) await tick();
  const starts = calls.filter(([u]) => u === 'api/pairing/start');
  assert.equal(starts.length, 1, 'une seule demande');
  assert.deepEqual(starts[0][1].pipelines, ['septentrio-mosaic-x5', 'stn3-um980', 'x20p']);
  assert.equal(starts[0][1].url, '192.168.1.7', 'adresse tapée envoyée telle quelle, le serveur en déduit le port');
  const q = JSON.parse(ctx.localStorage.getItem('rtkc.pairing.queue'));
  assert(q.done && q.url === 'https://192.168.1.7:8443' && q.decided === 'admin', JSON.stringify(q));

  // Attente de la validation : le hub répond « pending » plusieurs fois avec le même code. La zone
  // du code n'est pas redessinée à chaque interrogation (sinon la sélection du code est effacée) et
  // propose « Copier le code ».
  let polls = 0, seen = '';
  pairWrites = 0; pairbox.dataset = {};
  reply = {
    start: (b) => ({ state: 'pending', code: 'K7Q2-9XMP', url: 'https://192.168.1.7:8443', hub: 'Hub de RTK Community', pipelines: b.pipelines }),
    poll: () => { polls++; if (polls === 4) seen = pairHtml; return polls < 5 ? { state: 'pending', code: 'K7Q2-9XMP' } : { state: 'done', decision: { decided_by: 'admin' } }; },
  };
  ctx.localStorage.setItem('rtkc.pairing.queue', JSON.stringify({ url: '192.168.1.7', ids: ['x20p'], i: 0 }));
  vm.runInContext(ui('settings.js'), ctx);
  listeners.at(-1)();
  for (let i = 0; i < 80; i++) await tick();
  assert.equal(polls, 5, 'cinq interrogations du hub');
  assert.match(seen, /K7Q2-9XMP/);
  assert.match(seen, /data-pair-copy="K7Q2-9XMP"/);
  assert(pairWrites <= 3, `zone du code redessinée ${pairWrites} fois pour 4 réponses « pending » identiques`);

  // File d'avant sans adresse : le formulaire la demande, aucune requête, aucune erreur technique.
  calls.length = 0;
  ctx.localStorage.setItem('rtkc.pairing.queue', JSON.stringify({ url: '', ids: ['x20p'], i: 0 }));
  vm.runInContext(ui('settings.js'), ctx);
  listeners.at(-1)();
  for (let i = 0; i < 20; i++) await tick();
  assert.equal(calls.filter(([u]) => u === 'api/pairing/start').length, 0);
  html = settings.innerHTML;
  assert.match(html, /id="pairform"/);
  assert(!/sans identifiants ni chemin/.test(html));
  assert.match(html, /value="x20p" checked/);

  // Liaison en place : carte « Relié au hub », bases et mises à jour par le hub refusées par défaut.
  for (const p of DATA.pipelines) if (p.id !== 'um980') {
    p.hub_link = { url: 'https://192.168.1.7:8443', telemetry: false, update: false, update_key_pinned: true };
    p.outputs.push({ kind: 'ntrip', host: '192.168.1.7', mountpoint: p.id === 'x20p' ? 'STN4' : p.outputs[0].mountpoint });
  }
  ST.hubs = DATA.pipelines.filter((p) => p.hub_link).map((p) => ({ pipeline: p.id, state: 'ok', resources: { generations: { fetched_ms: 1e12 - 5000, body: { base_state: p.id === 'x20p' ? 'active' : 'validation' } }, position_check: { fetched_ms: 1e12 - 5000, body: { methods: { ppp: null, network: null, rtk_links: [] } } } } }));
  ctx.localStorage.removeItem('rtkc.pairing.queue');
  vm.runInContext(ui('settings.js'), ctx);
  listeners.at(-1)();
  for (let i = 0; i < 10; i++) await tick();
  html = settings.innerHTML;
  assert.match(html, /<b>Relié au hub<\/b>/);
  assert.match(html, /dernière remontée il y a 5 s/);
  // Vérité de l'affichage : état réel de chaque base, pas de coche tant que le hub ne diffuse pas,
  // pas de « position suivie » sans calcul du hub ; aucun bouton « Inclure » par ligne.
  assert.match(html, /Bases sur le hub : <b data-no-i18n>STN \(en validation par le hub\), STN2 \(en validation par le hub\), STN4 \(diffusée\)<\/b>/);
  assert.match(html, /<li class="warn"><span class="lv warn" aria-hidden="true">!<\/span><span>Bases sur le hub/);
  assert.match(html, /<li class=""><span class="lv " aria-hidden="true">○<\/span><span>Position suivie par le hub<\/span><small>pas encore de calcul du hub/);
  assert(!/Inclure/.test(html));
  assert.match(html, /non autorisé par le propriétaire/);
  assert.match(html, /Autoriser le hub à mettre à jour cette Station/);
  // Côté récepteur : seulement ce qui découle de la liaison de la Station.
  assert.match(html, /<span class="lv warn" title="base en validation par le hub">●<\/span> Base <b data-no-i18n>STN<\/b> sur le hub · base en validation par le hub/);
  assert(!/Suivi par le hub https/.test(html));
  // Carte SSR simple (11/11) : titre, pastille, une phrase, un bouton ; les trois vrais prérequis
  // et ce que fait la station dans « Voir le détail ».
  assert.match(html, /<h4>SSR régional <span class="etat incomplet">À compléter<\/span><\/h4>/);
  assert.match(html, /Le hub a besoin du modèle exact de l(?:'|&#39;)antenne de septentrio-mosaic-x5\./);
  assert.match(html, /data-open="antenna:septentrio-mosaic-x5">Indiquer le modèle de l'antenne<\/button>/);
  assert.match(html, /<summary>Voir le détail<\/summary>/);
  assert.match(html, /Ce que la station fait elle-même/);
  assert(!/Centipède refuse l'UM980 dans son VBS[^<]*<\/span><\/p>\s*<details class="ssrdetail"/.test(html));
  assert(!/Vérifier pour Ginan/.test(html));
  assert.match(html, /data-sub="config"><h4>Configuration du site/);
  assert.match(html, /Modèle actuel|Appliqué partiellement/);
  assert.match(html, /connectez-vous pour voir les coordonnées|aucune position déclarée/);
  // Rôles du mode base SSR (règle du propriétaire) : B = mosaic-X5, A = UM982 puis UM980, jamais
  // un UM980 en B, jamais un X20P d'office.
  const R = ctx.RtkcSSR;
  const rx = (id, receiver) => ({ id, station: receiver ? { receiver } : {}, inputs: [] });
  let r = R.ssrRoles([rx('septentrio-mosaic-x5'), rx('stn3-um980'), rx('x20p')]);
  assert.equal(r.a.id, 'stn3-um980'); assert.equal(r.b.id, 'septentrio-mosaic-x5');
  // Après « Mettre en place » : A reçoit le secours de B (« récepteur de la chaîne … ») ; il reste A.
  const withChain = rx('stn3-um980'); withChain.inputs = [{ kind: 'chain', label: 'récepteur de la chaîne septentrio-mosaic-x5' }];
  r = R.ssrRoles([rx('septentrio-mosaic-x5'), withChain, rx('x20p')]);
  assert.equal(r.a.id, 'stn3-um980'); assert.equal(r.b.id, 'septentrio-mosaic-x5');
  r = R.ssrRoles([rx('base1', 'UM980'), rx('base2', 'UM982'), rx('x5', 'mosaic-X5')]);
  assert.equal(r.a.id, 'base2', 'UM982 préféré pour A'); assert.equal(r.b.id, 'x5');
  r = R.ssrRoles([rx('um980-a'), rx('um980-b'), rx('x20p')]);
  assert.equal(r.b, null, 'ni UM980 ni X20P en B'); assert.match(r.why, /défaut P\(Y\)/);
  // Détail : B et A nommés ; la réserve UM980 n'est pas répétée dans la carte au repos.
  assert.match(html, /septentrio-mosaic-x5 \(mosaic-X5\) pour le hub, stn3-um980 \(UM980\) pour Centipède\./);
  const card = html.slice(html.indexOf('<div class="chain ssr">'), html.indexOf('</details></div>', html.indexOf('<div class="chain ssr">')));
  assert(!/Centipède refuse l'UM980/.test(card), 'réserve UM980 seulement dans la confirmation et sur le récepteur');
  assert.match(html, /Centipède refuse l'UM980 dans son VBS/, 'sur le récepteur UM980 dans Réglages');
  // Site avec seulement des UM980 et un X20P : « Pas possible », la raison est dite.
  DATA.pipelines = [{ id: 'um980-a', outputs: [], inputs: [], station: {} }, { id: 'um980-b', outputs: [], inputs: [], station: {} }, { id: 'x20p', outputs: [], inputs: [], station: {} }];
  ST.pipelines = DATA.pipelines.map((p) => live(p.id)); ST.hubs = [];
  vm.runInContext(ui('settings.js'), ctx);
  listeners.at(-1)();
  for (let i = 0; i < 10; i++) await tick();
  html = settings.innerHTML;
  assert.match(html, /<span class="etat impossible">Pas possible<\/span>/);
  assert.match(html, /Aucun récepteur compatible : il faut un mosaic-X5 ou un UM982\./);
  assert(!/class="etat pret"/.test(html));
  // Réglages › Récepteur : que des réglages, sans cadre rouge ni « Retirer » ; la gestion du
  // matériel est dans Système › Récepteurs, derrière « Autres actions… ».
  vm.runInContext(ui('settings.js'), ctx); listeners.at(-1)(); for (let i = 0; i < 10; i++) await tick();
  assert(!/Zone sensible|danger-zone/.test(settings.innerHTML));
  assert(!/receiver_remove/.test(settings.innerHTML), 'pas de « Retirer ce récepteur » dans Réglages');
  assert.match(rcvlist.innerHTML, /<h3>Récepteurs de la station<\/h3>/);
  assert.match(rcvlist.innerHTML, /<summary>Autres actions…<\/summary>/);
  assert.match(rcvlist.innerHTML, /data-open="receiver_remove:x20p"/);
  assert(!/class="danger"/.test(rcvlist.innerHTML), 'pas de bouton rouge au repos');
  // Une page = un sujet : plus d'« Avancé » ; Configuration (secours, complément, SSR, modèles),
  // Système › Récepteurs (matériel), Système › Sauvegardes ; chaque page s'ouvre sur une phrase.
  assert(!/data-sub="avance"/.test(settings.innerHTML));
  assert.match(settings.innerHTML, /data-sub="config"><p class="intro">Comment les récepteurs travaillent ensemble/);
  assert.match(settings.innerHTML, /<h4>Secours et complément des constellations<\/h4>/);
  assert.match(settings.innerHTML, /aucun secours/);
  assert.match(settings.innerHTML, /<p class="intro" data-sub="station">La station elle-même/);
  assert.match(rcvlist.innerHTML, /Appareils branchés/);
  assert.match(savelist.innerHTML, /<h3>Sauvegardes<\/h3>/);
  // Deux ports USB du même mosaic-X5 (même numéro de série) : une seule ligne, une seule phrase.
  const usb = { serial: '3012345', vendor_id: '152a', product_id: '85c0', port: '1-1.2' };
  DATA.devices = { devices: [
    { label: 'if00', tty: '/dev/ttyACM0', usb, model: 'Septentrio mosaic-X5', used_by: [{ pipeline: 'septentrio-mosaic-x5', role: 'input' }] },
    { label: 'if04', tty: '/dev/ttyACM1', usb, model: 'Septentrio mosaic-X5', used_by: [], detection: { state: 'same_device', message: "autre port d'un récepteur déjà en service" } },
  ], missing: [] };
  vm.runInContext(ui('settings.js'), ctx); listeners.at(-1)(); for (let i = 0; i < 10; i++) await tick();
  assert.match(rcvlist.innerHTML, /2 ports : un utilisé, un libre/);
  assert.equal((rcvlist.innerHTML.match(/Septentrio mosaic-X5/g) || []).length, 1);
  assert(!/autre port d'un récepteur/.test(rcvlist.innerHTML));
  console.log('PASS: Station › Hub : adresse libre (jamais le port), hub trouvé proposé, une seule demande pour trois récepteurs, débranchés masqués, carte « Relié au hub », mises à jour par le hub refusées par défaut, mode SSR en états vrais et configuration du site (DOM/API simulés).');
})().catch((e) => { console.error(e); process.exitCode = 1; });
