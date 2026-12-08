// SPDX-License-Identifier: AGPL-3.0-or-later
// Système › Serveur › Conservation, carte « Journal de vbsd » (routes propres au hub C) : réglage
// désactivé par défaut, borné de 1 à 182 jours dans la page (7 proposés), case pour désactiver,
// rappel de la politique de confidentialité, corps {enabled, days} envoyé par PUT,
// avertissement quand le conteneur n'applique pas le réglage, inventaire sans contenu du journal,
// et repli « Disponible avec le hub C » sur le hub Rust (404).
const fs = require('fs'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(path.join(__dirname, '..', 'crates/hub/static/index.html'), 'utf8');

assert.match(source, /<div data-pt="conservation"><section class="card" id="hs-vbsj"/, 'carte dans l’onglet Conservation');
assert.match(source, /\n  loadVbsJournal\(g\);\n/, 'carte chargée avec la page Serveur');
const debut = source.indexOf('async function loadVbsJournal(g)');
assert(debut >= 0, 'loadVbsJournal absent');
const bloc = source.slice(debut, source.indexOf('\n};\n', source.indexOf("SUBMIT['vbsj-set']", debut)));
assert.match(bloc, /api\('\/vbs\/journal\/settings', \{ quiet: true \}\)/, 'lecture du réglage');
assert.match(bloc, /id="vbsj-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /name="enabled"/, 'case pour désactiver');
assert.match(bloc, /name="days" min="1" max="\$\{d\.max_days\}"/, 'durée bornée dans le formulaire');
assert.match(bloc, /days < 1 \|\| days > 182/, 'durée bornée de 1 à 182 avant l’envoi');
assert.match(bloc, /method: 'PUT', body: \{ enabled, days \}/, 'corps {enabled, days}');
assert.match(bloc, /d\.conf_in_sync === false/, 'avertissement si le conteneur n’applique pas le réglage');
assert.match(bloc, /can\('admin'\)/, 'réglage réservé à l’administrateur');
assert.match(bloc, /désactivé par défaut/, 'désactivé par défaut, dit dans la carte');
assert.match(bloc, /d\.proposed_days\} proposés/, 'durée proposée (7) quand on l’active');
assert.match(bloc, /politique de confidentialité/, 'rappel de la politique de confidentialité');
assert.match(bloc, /d\.privacy_reminder/, 'rappel donné par le hub quand le journal est gardé');
assert(!/content|lines|ligne\(s\) du journal/.test(bloc), 'jamais le contenu du journal');
console.log('journal de vbsd : carte, bornes, désactivation et repli ok');
