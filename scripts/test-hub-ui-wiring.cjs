// Câblage de l'interface du hub : chaque attribut data-act / data-form / data-change /
// data-input d'un gabarit a son action (ACT, SUBMIT, CHANGE, INPUT), et aucune action n'est
// orpheline. Un formulaire mal étiqueté (« data-submit ») n'est pas pris par la délégation
// d'événements : le navigateur recharge alors la page (bouton « Préparer » des données RINEX).
const fs = require('fs'), path = require('path'), assert = require('assert');
const source = fs.readFileSync(path.join(__dirname, '../crates/hub/static/index.html'), 'utf8');
const names = (re) => new Set([...source.matchAll(re)].map((m) => m[1]));
const KINDS = [['ACT', 'data-act'], ['SUBMIT', 'data-form'], ['CHANGE', 'data-change'], ['INPUT', 'data-input']];
let total = 0;
for (const [table, attribute] of KINDS) {
  const used = names(new RegExp(attribute + '="([A-Za-z0-9_-]+)"', 'g'));
  for (const n of names(new RegExp('\\[' + attribute + '=([A-Za-z0-9_-]+)\\]', 'g'))) used.add(n);
  const defined = names(new RegExp('\\b' + table + "\\['([A-Za-z0-9_-]+)'\\]\\s*=", 'g'));
  for (const n of names(new RegExp('\\b' + table + '\\.([A-Za-z0-9_]+)\\s*=(?!=)', 'g'))) defined.add(n);
  const missing = [...used].filter((n) => !defined.has(n)), orphan = [...defined].filter((n) => !used.has(n));
  assert.deepEqual(missing, [], `${attribute} sans action ${table}`);
  assert.deepEqual(orphan, [], `action ${table} sans ${attribute}`);
  assert(used.size > 0, `aucun ${attribute} trouvé`);
  total += used.size;
}
// Tout formulaire passe par la délégation : sans data-form, son envoi rechargerait la page.
const forms = [...source.matchAll(/<form\b[^>]*>/g)].map((m) => m[0]);
assert(forms.length > 0, 'aucun formulaire trouvé');
assert.deepEqual(forms.filter((f) => !/\bdata-form="/.test(f) && !/\bmethod="dialog"/.test(f)), [], 'formulaire sans data-form (hors fenêtres <dialog>)');
assert(/<form data-form="rinex-prep"/.test(source), 'formulaire RINEX relié à SUBMIT[rinex-prep]');
console.log(`PASS: ${total} actions du hub reliées (data-act, data-form, data-change, data-input), aucune orpheline, tout formulaire relié.`);
