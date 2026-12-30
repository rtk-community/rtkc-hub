// Décision du propriétaire (10/11/2026) : les pages du hub ne chargent rien depuis un CDN.
// Vérifie index.html, rover.html et les scripts de l'application rover : aucune feuille de style,
// aucun script, aucune police, aucun module pris sur un autre serveur ; et la bibliothèque de carte
// embarquée (Leaflet) est bien celle de la version annoncée, avec sa licence.
require('child_process').execFileSync(require('path').join(__dirname, '../tiers/bibliotheques.sh'), ['leaflet', 'echarts'], { stdio: 'inherit' });
const fs = require('fs'), path = require('path'), assert = require('assert'), crypto = require('crypto');
const dir = require('./hub-statique.cjs')();
const read = (f) => fs.readFileSync(path.join(dir, f), 'utf8');
const CDN = /unpkg\.com|jsdelivr\.net|cdnjs\.|cloudflare\.com|googleapis\.com|gstatic\.com|bootstrapcdn|jquery\.com|esm\.sh|skypack\.dev|cdn\.[a-z0-9-]+\.[a-z]+/i;
const LOADS = [
  /<script\b[^>]*\bsrc\s*=\s*["']?(?:https?:)?\/\//i, // <script src="https://…">
  /<link\b[^>]*\bhref\s*=\s*["']?(?:https?:)?\/\//i, // <link href="https://…"> (styles, polices)
  /@import\s+(?:url\()?\s*["']?(?:https?:)?\/\//i, // @import d'une feuille de style
  /url\(\s*["']?(?:https?:)?\/\/[^)]*\.(?:woff2?|ttf|otf|css)/i, // polices en CSS
  /\bimport\s*(?:\(|[^;]*\bfrom\s*)["'](?:https?:)?\/\//, // modules JavaScript
  /importScripts\(\s*["'](?:https?:)?\/\//,
  /\b(?:src|href|js|css)\s*[:=]\s*["'`](?:https?:)?\/\/[^"'`]*\.(?:m?js|css)\b/i, // chargement à la demande
];
for (const f of ['index.html', 'rover.html', 'rover-app.js', 'rover-links.js', 'rover-sw.js']) {
  const text = read(f);
  text.split('\n').forEach((line, i) => {
    assert.ok(!CDN.test(line), `${f}:${i + 1} nomme un CDN : ${line.trim().slice(0, 120)}`);
    for (const re of LOADS) assert.ok(!re.test(line), `${f}:${i + 1} charge un fichier depuis un autre serveur : ${line.trim().slice(0, 120)}`);
  });
}
// Le garde-fou voit bien l'ancienne écriture (chargement depuis unpkg) et un <script> extérieur.
assert.ok(CDN.test("js: 'https://unpkg.com/leaflet@1.9.4/dist/leaflet.js'"));
assert.ok(LOADS.some((re) => re.test('<script src="https://exemple.org/a.js"></script>')));
assert.ok(LOADS.some((re) => re.test("css: 'https://exemple.org/a.css', cssSri: 'x'")));

// Leaflet embarqué : version annoncée = version du fichier ; empreintes = celles de la page ; licence gardée.
const index = read('index.html');
const m = index.match(/const LEAFLET = \{ version: '([0-9][0-9.]*)'/);
assert.ok(m, 'version de Leaflet introuvable dans index.html');
const js = fs.readFileSync(path.join(dir, 'vendor/leaflet/leaflet.js'));
assert.ok(js.toString('utf8', 0, 300).includes(`Leaflet ${m[1]}`), 'vendor/leaflet/leaflet.js n\'est pas la version annoncée');
const sri = (buf) => 'sha256-' + crypto.createHash('sha256').update(buf).digest('base64');
assert.ok(index.includes(`jsSri: '${sri(js)}'`), 'empreinte de leaflet.js différente de celle de la page');
assert.ok(index.includes(`cssSri: '${sri(fs.readFileSync(path.join(dir, 'vendor/leaflet/leaflet.css')))}'`), 'empreinte de leaflet.css différente de celle de la page');
assert.ok(index.includes(`vendor/leaflet/leaflet.js?v=${m[1]}`) && index.includes(`vendor/leaflet/leaflet.css?v=${m[1]}`));
assert.ok(/BSD 2-Clause License/.test(read('vendor/leaflet/LICENSE')), 'licence de Leaflet absente');
for (const img of ['layers.png', 'layers-2x.png', 'marker-icon.png', 'marker-icon-2x.png', 'marker-shadow.png']) assert.ok(fs.existsSync(path.join(dir, 'vendor/leaflet/images', img)), img);
// Chaque fichier embarqué est servi par le hub.
const core = fs.readFileSync(path.join(__dirname, '../crates/hub/src/api/core.rs'), 'utf8');
for (const f of ['leaflet.js', 'leaflet.css', 'LICENSE', 'images/layers.png', 'images/marker-icon.png']) assert.ok(core.includes(`static/vendor/leaflet/${f}`), `${f} non servi`);
// ECharts embarqué (carte de couverture VBS) : version annoncée = version du fichier ; empreinte = celle de la page ; licences gardées.
const e = index.match(/const ECHARTS = \{ version: '([0-9][0-9.]*)', js: 'vendor\/echarts\/echarts\.min\.js\?v=([0-9.]+)', jsSri: '([^']+)' \};/);
assert.ok(e && e[1] === e[2], 'ligne ECHARTS introuvable ou versions différentes dans index.html');
const ejs = fs.readFileSync(path.join(dir, 'vendor/echarts/echarts.min.js'));
assert.ok(ejs.toString('latin1').includes(`version:"${e[1]}"`), 'vendor/echarts/echarts.min.js n\'est pas la version annoncée');
assert.equal(e[3], sri(ejs), 'empreinte de echarts.min.js différente de celle de la page');
assert.ok(/Apache License\s+Version 2\.0/.test(read('vendor/echarts/LICENSE')) && /Apache ECharts/.test(read('vendor/echarts/NOTICE')), 'licence d\'ECharts absente');
assert.ok(/BSD 3-Clause/.test(read('vendor/echarts/LICENSE-zrender')) && /Mike Bostock/.test(read('vendor/echarts/LICENSE-d3')), 'licences de ZRender ou de d3 absentes');
// Fonds de carte : l'index a l'empreinte annoncée par la page, chaque fichier celle de l'index, rien d'autre dans le dossier.
const g = index.match(/const GEO = \{ version: '([0-9a-f]{12})', index: 'geo\/index\.json\?v=([0-9a-f]{12})', indexSri: '([^']+)' \};/);
assert.ok(g && g[1] === g[2], 'ligne GEO introuvable dans index.html');
const gidx = fs.readFileSync(path.join(dir, 'geo/index.json'));
assert.equal(g[3], sri(gidx), 'empreinte de geo/index.json différente de celle de la page (relancer tools/fonds_carte.sh)');
assert.equal(g[1], crypto.createHash('sha256').update(gidx).digest('hex').slice(0, 12));
const gfiles = JSON.parse(gidx).files, onDisk = [];
const walk = (d) => { for (const x of fs.readdirSync(path.join(dir, 'geo', d), { withFileTypes: true })) { const r = d ? d + '/' + x.name : x.name; if (x.isDirectory()) walk(r); else if (r.endsWith('.json') && r !== 'index.json') onDisk.push(r); } };
walk('');
assert.deepEqual(onDisk.sort(), Object.keys(gfiles).sort(), 'fichiers de geo/ et index différents');
for (const [rel, f] of Object.entries(gfiles)) {
  const b = fs.readFileSync(path.join(dir, 'geo', rel));
  assert.equal(b.length, f.bytes, rel);
  assert.equal(crypto.createHash('sha256').update(b).digest('base64'), f.sha256, rel);
  assert.ok(b.length < 400000, rel + ' : fichier trop gros pour un chargement à la demande');
}
assert.ok(Object.keys(gfiles).includes('monde.json') && Object.keys(gfiles).includes('pays/FRA.json') && Object.keys(gfiles).some((k) => k.startsWith('fr/')));
console.log('PASS: aucune page du hub ne charge de fichier depuis un CDN ; Leaflet ' + m[1] + ' et ECharts ' + e[1] + ' embarqués, empreintes et licences vérifiées ; ' + Object.keys(gfiles).length + ' fonds de carte conformes à leur index.');
