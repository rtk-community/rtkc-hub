// Règle commune hub et Station (11/11) : aucun bouton destructeur en rouge au repos ; le rouge
// seulement dans la confirmation, qui dit ce qui s'arrête. Vérifie, sans navigateur :
// - la charte commune neutralise .btn.danger hors <dialog> et button.danger hors formulaire, en
//   !important (les feuilles propres du hub et de la Station ne peuvent pas la contredire) ;
// - le hub charge la charte et ses propres règles .btn.danger ne sont pas !important ;
// - chaque bouton de danger au repos du hub (data-act ou envoi de formulaire) mène à une confirmation dans une fenêtre
//   <dialog> (confirmBox rouge, ou demande de mot de passe), plus jamais à confirm() du navigateur.
// Le contrôle visuel (couleur calculée) est fait par scripts/pages-check.py sur un hub en marche.
const fs = require('node:fs'), path = require('node:path'), assert = require('node:assert/strict');
const read = (p) => fs.readFileSync(path.join(__dirname, '..', p), 'utf8');
const charte = read('crates/charte/charte.css'), hub = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');
assert.match(charte, /\.btn\.danger:not\(dialog \.btn\),\s*button\.danger:not\(form button\):not\(dialog button\)\s*\{[^}]*color: var\(--ink\) !important;[^}]*background: var\(--surface-2\) !important/);
assert.match(hub, /<link rel="stylesheet" href="\/charte\.css">/);
assert(!/\.btn\.danger[^{]*\{[^}]*!important/.test(hub.slice(0, hub.indexOf('</style>'))), 'le hub ne force pas son rouge');
assert.match(hub, /function confirmBox[\s\S]{0,300}openDialog\(html`<form method="dialog"[\s\S]{0,300}btn \$\{danger \? 'danger'/);
const acts = [...hub.matchAll(/class="btn[^"]*\bdanger\b[^"]*"[^>]*data-act="([^"]+)"/g)].map((m) => m[1]);
const missing = [...new Set(acts)].filter((a) => {
  const i = hub.indexOf(`ACT['${a}']`) >= 0 ? hub.indexOf(`ACT['${a}']`) : hub.indexOf(`ACT["${a}"]`);
  if (i < 0) return true;
  const body = hub.slice(i, i + 1600);
  return !/confirmBox\([\s\S]*?danger: ?(true|a ===)|openDialog\(|askFields\(/.test(body);
});
assert.deepEqual(missing, [], `boutons de danger sans confirmation rouge : ${missing.join(', ')}`);
// Formulaires dont le bouton d'envoi est un bouton de danger : l'envoi demande une confirmation rouge.
// (un formulaire ouvert par openDialog est lui-même la confirmation : il est exclu.)
const forms = [...hub.matchAll(/(openDialog\(html`)?<form[^>]*data-form="([^"]+)"((?:(?!<\/form>)[\s\S])*?)<button class="btn danger"/g)]
  .filter((m) => !m[1]).map((m) => m[2]);
assert(forms.includes('pairing-refuse'), 'Bases › Appairages : « Refuser » est vérifié');
const formsMissing = [...new Set(forms)].filter((f) => {
  const i = hub.indexOf(`SUBMIT['${f}']`);
  return i < 0 || !/confirmBox\([\s\S]*?danger: ?true/.test(hub.slice(i, i + 1600));
});
assert.deepEqual(formsMissing, [], `formulaires de danger sans confirmation rouge : ${formsMissing.join(', ')}`);
console.log(`PASS: aucun bouton de danger en rouge au repos (charte commune) ; ${new Set(acts).size} actions et ${new Set(forms).size} formulaires destructeurs du hub passent par une confirmation rouge.`);
