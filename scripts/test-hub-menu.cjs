// Menu du hub en sept groupes : chaque page (ROUTES) et chaque sous-page reste atteignable par son ancienne
// adresse et tombe dans un groupe ; « Mon compte » est hors menu ; le rôle propriétaire ne voit que ses bases.
const fs = require('fs'), vm = require('vm'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');
const routes = [...source.slice(source.indexOf('const ROUTES = ['), source.indexOf('function parseHash()')).matchAll(/^\s*\['([a-z]+)', '/gm)].map((m) => m[1]);
assert.equal(routes.length, 18);
const ctx = { S: { user: { role: 'admin' } }, routes };
ctx.visibleRoutes = () => ctx.routes.filter((id) => !(ctx.S.user.role === 'owner' && ctx.staff.has(id))).map((id) => [id]);
vm.createContext(ctx);
vm.runInContext(source.slice(source.indexOf('const STAFF_ONLY'), source.indexOf('const visibleRoutes')) + ';globalThis.staff=STAFF_ONLY;' +
  source.slice(source.indexOf('const NAV = ['), source.indexOf('function renderNav()')) + ';globalThis.T={NAV,BASES_SUB,navGroups,navCurrent};', ctx);
const { NAV, BASES_SUB, navGroups, navCurrent } = ctx.T;
assert.deepEqual(NAV.map(([label]) => label), ['Accueil', 'Bases', 'Rovers', 'Alertes', 'Statistiques', 'Réseau', 'Système']);
const groups = navGroups();
const where = (name, sub) => { const [g, it] = navCurrent(groups, name, sub); return g ? g[0] + ' › ' + it[1] : null; };
// Chaque page du routeur est rangée dans un groupe, sauf « Mon compte » (sous le nom de l'utilisateur).
for (const id of routes) if (id === 'connexion') assert.equal(where(id), null); else assert(where(id), 'page hors menu : ' + id);
// Chaque entrée du menu mène à une page existante.
for (const [, items] of NAV) for (const [p] of items) assert(routes.includes(p.split('/')[0]), 'entrée sans page : ' + p);
// Anciennes adresses de sous-pages et de fiches.
assert.equal(where('bases', 'moderation'), 'Bases › Modération');
assert.equal(where('bases', 'appairages'), 'Bases › Appairages');
assert.equal(where('bases', 'decipede'), 'Bases › Decipede');
assert.equal(where('bases', 'maj'), 'Système › Mises à jour');
assert.equal(where('bases', 'recepteurs'), 'Système › Mises à jour');
assert.equal(where('bases', 'STN'), 'Bases › Liste');
assert.equal(where('monitoring', 'STN'), 'Bases › Signal des bases');
assert.equal(where('rovers', '42'), 'Rovers › Connectés');
assert.equal(where('rovers', 'moderation'), 'Rovers › Modération');
assert.equal(where('rovers', 'appareils'), 'Rovers › Appareils et applications');
assert.equal(where('serveur', 'casters'), 'Système › Casters publics');
// L’ancien menu conserve ses libellés. Vigie dirige les mêmes adresses vers les nouveaux blocs.
const vigie = fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie/coquille.js'), 'utf8');
assert(vigie.includes('"serveur/resources": "serveur.html#services"'));
assert(vigie.includes('"serveur/storage": "disques.html"'));
assert(vigie.includes('["pages-publiques.html", "Pages publiques"]'));
assert.equal(where('serveur', 'resources'), 'Système › Ressources');
assert.equal(where('serveur', 'storage'), 'Système › Déplacement SSD');
assert.equal(where('sessions'), 'Réseau › Sessions');
// Les sous-pages de « bases » ne sont pas prises pour un nom de base.
for (const sub of ['moderation', 'maj', 'recepteurs', 'decipede', 'appairages']) assert(BASES_SUB.has(sub));
// Rôle propriétaire : ses bases, les alertes, son compte ; pas de sous-page d'exploitation.
ctx.S.user.role = 'owner';
const own = navGroups().map(([label, items]) => label + ':' + items.map((it) => it[0]).join(','));
assert.deepEqual(own, ['Accueil:apercu', 'Bases:bases,monitoring', 'Alertes:alertes', 'Système:comptes']);
// Plus de défilement latéral caché du menu.
assert(!/\.nav \{[^}]*overflow-x/.test(source) && !/\.nav::-webkit-scrollbar/.test(source));
console.log('PASS: menu en 7 groupes, les 18 pages et leurs sous-pages rangées, anciennes adresses reconnues, rôle propriétaire restreint.');
