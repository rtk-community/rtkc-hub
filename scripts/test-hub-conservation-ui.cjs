// SPDX-License-Identifier: AGPL-3.0-or-later
// Système › Serveur › Conservation (routes propres au hub C) : un seul choix recommandé (182 jours),
// marqué avec sa raison ; le plancher de 30 jours des alertes non résolues (décision du propriétaire
// du 10/12/2026) est affiché avec sa raison ; le hub Rust (404) renvoie à « Disponible avec le hub C » ;
// l'aide du manuel décrit le plancher.
const fs = require('fs'), assert = require('assert'), path = require('path');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'crates/hub/static/index.html'), 'utf8');
const manuel = fs.readFileSync(path.join(root, 'docs/manuel/fr/manuel.md'), 'utf8');
const manual = fs.readFileSync(path.join(root, 'docs/manuel/en/manual.md'), 'utf8');

const debut = source.indexOf('const RET_CHOICES = ');
assert(debut >= 0, 'RET_CHOICES absent');
const choix = source.slice(debut, source.indexOf('];\n', debut));
const reco = choix.split('],').filter((x) => x.includes("'Recommandé'"));
assert.strictEqual(reco.length, 1, 'un seul choix recommandé');
assert.match(reco[0], /\[182, 'Recommandé', '[^']{20,}'/, '182 jours recommandé, avec sa raison');
assert(!/\[18[3-9]|\[19\d|\[[2-9]\d\d/.test(choix), 'aucun choix au-delà de 182 jours');

const bloc = source.slice(debut, source.indexOf("SUBMIT['ret-days']", debut) + 800);
assert.match(bloc, /\$\{d\.open_alerts_days\} jours/, 'durée des alertes non résolues affichée');
assert.match(bloc, /id="ret-floor"/, 'plancher des alertes affiché');
assert.match(bloc, /\$\{d\.open_alerts_floor_days\} jours au moins/, 'plancher de 30 jours écrit');
assert.match(bloc, /pour qu’une panne qui dure ne relance pas son alerte/, 'raison du plancher affichée');
assert.match(bloc, /id="ret-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /href="\/aide#conservation-des-donnees"/, 'lien vers l’aide');
assert.match(bloc, /days < 1 \|\| days > 182/, 'réglage borné de 1 à 182 dans la page');

assert.match(manuel, /alertes jamais résolues[^\n]*\n?[^\n]*30 jours au moins/i, 'manuel : plancher de 30 jours');
assert.match(manual, /unresolved alerts[^\n]*\n?[^\n]*at least 30 days/i, 'manual: 30-day floor');
console.log('conservation : choix recommandé, plancher des alertes et aide ok');
