// Fiche d'une base du hub : cinq onglets (role=tablist), un seul sélectionné, l'onglet dans l'adresse,
// « Réglages » réservé à l'opérateur, et seules les données de l'onglet ouvert sont lues.
const fs = require('fs'), vm = require('vm'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(path.join(__dirname, '../crates/hub/static/index.html'), 'utf8');
const cut = (from, to) => source.slice(source.indexOf(from), source.indexOf(to));
const calls = [];
const ctx = { I18N: { dict: null }, S: { qcHours: 6 }, operator: true, enc: encodeURIComponent,
  can: () => ctx.operator, qs: () => '', loadPpp: (mp) => { calls.push('ppp:' + mp); return Promise.resolve(null); },
  api: (url) => { calls.push(url); return Promise.resolve(null); } };
vm.createContext(ctx);
vm.runInContext(cut('const ESC_MAP', '/* ---------- Langue') + cut('function html(', 'const attr =') +
  cut('const BASE_TABS', '/** Barre d\'onglets collée') + ';globalThis.T={BASE_TABS,baseTabs,BASE_TAB_DATA,baseTabBar};', ctx);
const { BASE_TABS, baseTabs, BASE_TAB_DATA, baseTabBar } = ctx.T;
assert.deepEqual(BASE_TABS.map(([id]) => id), ['reglages', 'sante', 'position', 'ciel', 'recepteur']);
const bar = String(baseTabBar('SG C/1', 'position'));
assert(/^<nav class="tabs" role="tablist" aria-label="[^"]+">/.test(bar));
const tabs = [...bar.matchAll(/<a role="tab" id="d-tab-([a-z]+)" href="([^"]+)" aria-selected="(true|false)" aria-controls="d-panel" tabindex="(-?\d)">/g)];
assert.equal(tabs.length, 5);
assert.deepEqual(tabs.filter((m) => m[3] === 'true').map((m) => m[1]), ['position'], 'un seul onglet sélectionné');
for (const m of tabs) {
  assert.equal(m[2], '#/bases/SG%20C%2F1/' + m[1], 'onglet dans l’adresse, mountpoint encodé');
  assert.equal(m[4], m[1] === 'position' ? '0' : '-1', 'un seul arrêt de tabulation : l’onglet ouvert');
}
// Lecteur sans droit d'opérateur : pas d'onglet « Réglages », le premier onglet devient « Santé et qualité ».
ctx.operator = false;
assert.deepEqual(baseTabs().map(([id]) => id), ['sante', 'position', 'ciel', 'recepteur']);
assert(!String(baseTabBar('X', 'sante')).includes('d-tab-reglages'));
// Lectures par onglet : rien de plus que la base pour Réglages, Ciel et Récepteur (chargés par leur rubrique).
assert.deepEqual(Object.keys(BASE_TAB_DATA).sort(), ['position', 'sante']);
BASE_TAB_DATA.sante('M', '/bases/M');
assert.deepEqual(calls.splice(0), ['/bases/M/qc', '/rovers/stats']);
BASE_TAB_DATA.position('M', '/bases/M');
assert.deepEqual(calls.splice(0), ['/bases/M/positions', 'ppp:M']);
// Les pastilles de défilement ont disparu, et l'adresse sans onglet reste acceptée (onglet par défaut).
assert(!/class="jump"|drawer-jump/.test(source));
assert(/run\(openBaseDrawer, args\[0\] \|\| null, args\[1\] \|\| ''\)/.test(source));
console.log('PASS: fiche de base en 5 onglets (tablist, un seul sélectionné, adresse par onglet, Réglages réservé à l’opérateur, lectures par onglet).');
