// SPDX-License-Identifier: AGPL-3.0-or-later
// Réseau › VBS › Couverture, carte « Tuiles par zone » (routes propres au hub C) : éteint par défaut,
// bornes de la fiche reprises de la réponse (surface, sommets), corps {enabled, zones} envoyé par
// PUT, et surtout aucune prétention d'appliquer : la carte dit que vbsd ne lit les zones qu'à son
// redémarrage, que le hub ne fait pas, et montre l'état dit par le conteneur ; repli « Disponible
// avec le hub C » sur le hub Rust (404).
const fs = require('fs'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(path.join(__dirname, '..', 'crates/hub/static/index.html'), 'utf8');

assert.match(source, /<section class="card" data-pt="couverture" id="vbs-zones"><\/section>/, 'carte dans l’onglet Couverture');
assert.match(source, /\n  loadVbsZones\(g\);\n  await loadVbs\(g\);/, 'carte chargée avec la page VBS');
const debut = source.indexOf('async function loadVbsZones(');
assert(debut >= 0, 'loadVbsZones absent');
const bloc = source.slice(debut, source.indexOf('\n};\n', source.indexOf("SUBMIT['vbsz-set']", debut)));
assert.match(bloc, /api\('\/vbs\/zones\/settings', \{ quiet: true \}\)/, 'lecture du réglage');
assert.match(bloc, /id="vbsz-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /éteint par défaut/, 'éteint par défaut dit');
assert.match(bloc, /min="\$\{L\.area_km2_min\}" max="\$\{L\.area_km2_max\}"/, 'surface bornée par la réponse');
assert.match(bloc, /\$\{L\.polygon_vertices_max\} sommets/, 'sommets bornés par la réponse');
assert.match(bloc, /method: 'PUT', body: enabled \|\| zones\.length \? \{ enabled, zones \} : \{ enabled \}/, 'corps {enabled, zones}');
assert.match(bloc, /d\.restart_needed \?/, 'redémarrage nécessaire affiché');
assert.match(bloc, /Le hub ne le fait pas/, 'le hub ne prétend pas redémarrer vbsd');
assert.match(bloc, /appliqué seulement au prochain redémarrage de vbsd/, 'pas de prétention d’appliquer à l’enregistrement');
assert(!/appliquées? maintenant|appliqué immédiatement|rechargement de vbsd/.test(bloc), 'jamais « appliqué maintenant »');
for (const k of ['applied', 'none', 'refused', 'unsupported', 'unwritable'])
  assert(source.includes(`  ${k}: [`), `état du conteneur « ${k} » traduit`);
assert.match(bloc, /ctn\.vbsd_line/, 'ligne de refus de vbsd montrée telle quelle');
assert.match(bloc, /can\('admin'\)/, 'réglage réservé à l’administrateur');
console.log('zones de vbsd : carte, bornes, redémarrage dit et repli ok');
