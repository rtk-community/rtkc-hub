// Onglets de la Station (tabs.js) dans un DOM minimal : ordre des six onglets, anciennes adresses
// (#hub, #recepteur, #machine, #journaux), sous-onglets (#flux/qualite) et règle CSS qui cache les
// autres parties, sous-onglets déclarés par un module (Réglages). Aucun navigateur.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../crates/station-core/src/ui/tabs.js'), 'utf8');

function el(tag) {
  const e = { tag, attrs: {}, children: [], classList: { set: new Set(), toggle(c, on) { on ? this.set.add(c) : this.set.delete(c); }, add(c) { this.set.add(c); }, remove(c) { this.set.delete(c); }, contains(c) { return this.set.has(c); } },
    style: {}, dataset: {}, hidden: false, innerHTML: '', textContent: '', offsetWidth: 1, offsetHeight: 40,
    setAttribute(k, v) { this.attrs[k] = String(v); }, getAttribute(k) { return this.attrs[k]; },
    addEventListener(k, fn) { (this.l = this.l || {})[k] = fn; }, querySelector() { return null; }, querySelectorAll() { return []; },
    after(x) { this.afterEl = x; }, before(x) { this.beforeEl = x; }, focus() {}, nextElementSibling: null };
  return e;
}
const blocks = { etat: [el('div')], reglages: [el('section')], enregistrements: [el('section')], flux: [el('section')], agents: [el('section'), el('section')], systeme: [el('section'), el('section')] };
const head = { appendChild() {} };
let hash = '#recepteur';
const replaced = [];
const events = [];
const styles = [];
const doc = {
  readyState: 'complete', head, body: el('body'),
  querySelector(sel) { return sel === '[data-tab]' ? blocks.etat[0] : sel === 'main > header' ? el('header') : null; },
  querySelectorAll(sel) { const m = sel.match(/data-tab="([a-z]+)"/); return m ? blocks[m[1]] || [] : []; },
  createElement(tag) { const e = el(tag); if (tag === 'style') styles.push(e); return e; },
  dispatchEvent(e) { events.push(e); }, addEventListener() {}, documentElement: el('html'),
};
const ctx = vm.createContext({
  document: doc, window: { addEventListener() {}, dispatchEvent() {}, scrollTo() {} }, localStorage: { getItem: () => null, setItem() {} },
  location: { get hash() { return hash; } }, history: { replaceState(_, __, h) { replaced.push(h); hash = h; } },
  CustomEvent: function (type, init) { this.type = type; this.detail = init && init.detail; }, Event: function (t) { this.type = t; },
  fetch: async () => ({ ok: false }), setTimeout: () => 0, setInterval: () => 0, console,
});
vm.runInContext(source, ctx);
const T = ctx.window.RtkcTabs || ctx.RtkcTabs;
assert.ok(T, 'RtkcTabs exposé');
// Ancienne adresse #recepteur → Système › Récepteur.
assert.equal(replaced[replaced.length - 1], '#systeme/recepteur');
assert.ok(!blocks.systeme[0].classList.contains('tab-off'), 'Système montré');
assert.ok(blocks.etat[0].classList.contains('tab-off'), 'État caché');
const css = () => styles.map((s) => s.textContent).filter(Boolean).pop() || '';
assert.match(css(), /\[data-tab="systeme"\] \[data-sub\]:not\(\[data-sub~="recepteur"\]\)/);
// Les autres anciennes adresses.
for (const [from, to] of [['#hub', '#reglages/station'], ['#machine', '#systeme/machine'], ['#surveillance', '#systeme/machine'], ['#journaux', '#agents/journaux'], ['#diagnostics', '#agents/journaux'], ['#flux/qualite', '#flux/qualite']]) {
  T.go(from.slice(1));
  assert.equal(replaced[replaced.length - 1], to, from);
}
assert.match(css(), /data-tab="flux"\].*data-sub~="qualite"/);
// Sous-onglets déclarés par un module : Réglages, un par récepteur, puis Station et Avancé.
T.go('reglages');
T.setSubs('reglages', [['base', 'Récepteur base'], ['station', 'Station'], ['avance', 'Avancé']], 'base');
assert.equal(T.sub('reglages'), 'station', 'sous-onglet demandé par #hub gardé');
T.go('reglages', 'avance');
assert.equal(replaced[replaced.length - 1], '#reglages/avance');
assert.ok(events.some((e) => e.type === 'rtkc:sub' && e.detail.tab === 'reglages' && e.detail.sub === 'avance'));
// Ordre des six onglets.
const order = source.match(/const TABS = \[([\s\S]*?)\];/)[1].match(/\["([a-z]+)"/g).map((x) => x.slice(2, -1));
assert.deepEqual(order, ['etat', 'reglages', 'enregistrements', 'flux', 'agents', 'systeme']);
console.log('PASS : six onglets dans l\'ordre, anciennes adresses, sous-onglets (adresse, règle CSS, événement), sous-onglets déclarés par Réglages');
