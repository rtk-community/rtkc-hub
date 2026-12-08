// Serveur › Fenêtres de maintenance (routes propres au hub C, éteintes par défaut) : chaque choix a
// son option recommandée, marquée avec sa raison ; la portée « les deux machines » reste à confirmer
// par les mesures (jamais « même réseau ») et « serveur d’essai seul », « poste d’essai seul » restent proposés ; le hub Rust
// (404) et le hub C éteint (403) renvoient au script deploy/maintenance-fenetre.sh et à l'aide.
const fs = require('fs'), assert = require('assert'), path = require('path');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'crates/hub/static/index.html'), 'utf8');
const manuel = fs.readFileSync(path.join(root, 'docs/manuel/fr/manuel.md'), 'utf8');

const constant = (name) => {
  const i = source.indexOf(`const ${name} = `);
  assert(i >= 0, 'constante absente : ' + name);
  return source.slice(i, source.indexOf(';\n', i));
};
const recommended = (name) => constant(name).split('],').filter((x) => x.includes('recommandé'));

const durations = recommended('MW_DURATIONS');
assert.strictEqual(durations.length, 1, 'une seule durée recommandée');
assert.match(durations[0], /\[30, '30 min — recommandé : une mise à jour UniFi dure 5 à 15 min/);

const scopes = recommended('MW_SCOPES');
assert.strictEqual(scopes.length, 1, 'une seule portée recommandée');
assert.match(scopes[0], /'deux', 'Les deux machines — recommandé, à confirmer par les mesures/);
assert(!/même réseau/.test(constant('MW_SCOPES')), 'la portée ne doit pas invoquer « même réseau »');
assert.match(constant('MW_SCOPES'), /\['\.8', '\.8 seul/);
assert.match(constant('MW_SCOPES'), /\['\.54', '\.54 seul/);

const kinds = recommended('MW_KINDS');
assert.strictEqual(kinds.length, 1, 'un seul type recommandé');
assert.match(kinds[0], /'routeur_unifi', 'Routeur UniFi — recommandé : /);

// Les valeurs par défaut du formulaire sont les choix recommandés.
assert.match(source, /options\(MW_DURATIONS, 30\)/);
assert.match(source, /options\(MW_SCOPES, 'deux'\)/);
assert.match(source, /options\(MW_KINDS, 'routeur_unifi'\)/);

// Onglet déclaré, bloc rattaché, et repli pour le hub Rust ou un hub C éteint.
assert.match(source, /\['fenetres', 'Fenêtres de maintenance'\]/);
assert.match(source, /<div data-pt="fenetres"><section class="card" id="hs-windows">/);
assert.match(source, /api\('\/maintenance\/windows', \{ quiet: true \}\)/);
assert.match(source, /e\.status === 404/);
assert.match(source, /MH_MAINTENANCE_DIR/);
assert.match(constant('MW_SCRIPT'), /sudo \.\/deploy\/maintenance-fenetre\.sh --duree 30 --portee deux --type routeur_unifi/);
assert.match(source, /href="\/aide#fenetres-maintenance"/);

// L'aide a sa section, avec l'ancre que la page vise, et dit les mêmes recommandations.
assert.match(manuel, /<a id="fenetres-maintenance"><\/a>\n## /);
const aide = manuel.slice(manuel.indexOf('<a id="fenetres-maintenance">'));
assert.match(aide, /recommandé/);
assert.match(aide, /à confirmer par les mesures/);
assert(!/même réseau/.test(aide.slice(0, aide.indexOf('\n<a id=', 10) > 0 ? aide.indexOf('\n<a id=', 10) : undefined)));
assert.match(aide, /deploy\/maintenance-fenetre\.sh/);
console.log('fenêtres de maintenance : onglet, choix recommandés et aide ok');
