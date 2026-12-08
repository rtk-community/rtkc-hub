// SPDX-License-Identifier: AGPL-3.0-or-later
// Système › Serveur › Conservation : réglage « Hauteur des rovers au-dessus du sol » (carte SRTM,
// routes propres au hub C). Case à cocher pour l'administrateur, état seul pour les autres, mention
// des sources des tuiles, repli « Disponible avec le hub C » pour le hub Rust (404) ; le corps envoyé
// ne porte que `enabled` (le dossier des tuiles se règle sur la machine, MH_SRTM_DIR).
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'crates/hub/static/index.html'), 'utf8');

const debut = source.indexOf('async function loadAglSetting(g)');
assert(debut >= 0, 'loadAglSetting absent');
const fin = source.indexOf('async function loadRetention(g)', debut);
const bloc = source.slice(debut, fin);
assert(source.includes('id="hs-agl"'), 'emplacement de la carte dans l’onglet Conservation');
assert(/loadRmvSetting\(g\);\n\s*loadAglSetting\(g\);/.test(source), 'carte chargée avec l’onglet');
assert.match(bloc, /api\('\/rovers\/agl\/settings', \{ quiet: true \}\)/, 'lecture du réglage');
assert.match(bloc, /id="agl-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /can\('admin'\)/, 'case réservée à l’administrateur');
assert.match(bloc, /éteint par défaut/, 'éteint par défaut écrit');
assert.match(bloc, /\$\{d\.credit\}/, 'sources des tuiles affichées');
assert.match(bloc, /body: \{ enabled \}/, 'corps : enabled seul');
assert(!/body: \{[^}]*dir/.test(bloc), 'le dossier ne se règle pas dans la page');
// Le bloc se compile (syntaxe) une fois les gabarits remplacés par des fonctions vides.
new vm.Script(`(function(){const html=()=>'';${bloc}})`);
// Carte voisine « Deviner le type des rovers » : un libellé lisible, jamais l'adresse brute de l'API.
const dRmv = source.indexOf('async function loadRmvSetting(g)');
assert(dRmv >= 0, 'loadRmvSetting absent');
const blocRmv = source.slice(dRmv, source.indexOf("SUBMIT['rmv-set']", dRmv));
assert(!/\/api\/v1\//.test(blocRmv), 'type des rovers : pas d’adresse d’API affichée');
assert.match(blocRmv, /règles du type deviné \(8 par défaut, 16 au plus\)/, 'type des rovers : règles décrites en clair');
console.log('hauteur au-dessus du sol : réglage, repli et sources ok');
