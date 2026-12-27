// SPDX-License-Identifier: AGPL-3.0-or-later
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const window = {};
const src = f => fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie', f), 'utf8');
vm.runInNewContext(src('continuite-station.js'), {window});
const v = window.VigieContinuite;
const at = delta => new Date(Date.UTC(2026, 11, 24, 0, 0, delta)).toISOString();
const fiche = (options = {}, etat = 'ok', source = true, lg = 'fr', age = 0) => {
  const d = {at: at(0), mountpoint: 'A', ever_source: true,
    witness: etat ? {hub: {etat, at: at(-3), recues: etat === 'ok' ? 100 : 0, depuis: Date.parse(at(-90))/1000}} : {},
    ...options};
  return v.diagnostic(d, {caster_up: source !== null, items: [{mountpoint:'A', live:source}]}, lg, age);
};
const niveaux = r => [...r.points.map(p=>p.etat)];
test('la fiche précède les onglets, la démonstration est exclue', () => {
  const js = src('base.js');
  assert.ok(js.indexOf('data-trajet') > 0 && js.indexOf('data-trajet') < js.lastIndexOf('ptabs(t, d)'));
  assert.match(js, /Lecture du trajet/);
});
test('un flux sain sans télémétrie facultative suffit au diagnostic de réception', () => {
  const d=fiche();
  assert.match(d.message,/Tout va bien/);
  assert.doesNotMatch(d.message,/manque|Vérifier/);
  assert.deepEqual(niveaux(d),['inconnu','inconnu','ok','ok']);
});
test('une utilisation récente distingue une Station joignable sans télémétrie', () => {
  const d=fiche({last_use:at(-29)},null,false);
  assert.equal(d.points[1].etat,'ok');
  assert.match(d.message,/sortie NTRIP/);
  assert.equal(fiche({last_use:at(-181)},null,false).points[1].etat,'inconnu');
});
test('la destination exacte ne se déduit pas d’une sortie ouverte', () => {
  const d=fiche({samples:[{at:at(-10),output:true,frame:1}]},null,false);
  assert.match(d.message,/autre serveur/);
  assert.match(d.message,/point de montage A/);
  assert.doesNotMatch(d.message,/alimentation/);
});
test('le récepteur est le seul défaut si la Station signale un câble coupé', () => {
  const d=fiche({samples:[{frame:900,at:at(0)}]},null,false);
  assert.deepEqual(niveaux(d),['arret','inconnu','inconnu','inconnu']);
  assert.match(d.message,/15 min/);
});
test('le démarrage du Hub et une base neuve ne sont pas des pannes', () => {
  for (const [options,texte] of [[{starting:true},/redémarr/],[{ever_source:false},/aucune correction/i]]) {
    const d=fiche(options,null,false);
    assert.match(d.message,texte);
    assert.ok(!niveaux(d).includes('arret'));
  }
});
test('le caster et le lecteur ont des diagnostics distincts', () => {
  const a=fiche({},null,null), b=fiche({},null,true);
  assert.match(a.message,/caster.*répond/);
  assert.equal(a.points[2].etat,'arret');
  assert.match(b.message,/contrôle qualité/);
  assert.ok(a.serveur && b.serveur);
});
test('un décalage collectif prime sur le retard individuel', () => {
  const x=fiche({clock_shift:true},'retard');
  assert.match(x.message,/horloge du Hub/);
  assert.equal(x.points[3].etat,'inconnu');
  assert.match(fiche({},'retard').message,/tard/);
});
test('le diagnostic expire au bout de 25 secondes, y compris le temps de lecture', () => {
  assert.equal(fiche({},'ok',true,'fr',21999).points[3].etat,'ok');
  assert.equal(fiche({},'ok',true,'fr',22000).points[3].etat,'inconnu');
  assert.notEqual(fiche({witness:{hub:{at:at(-1),etat:'ok',recues:0}}}).points[3].etat,'ok');
});
for (const [etat, texte] of Object.entries({fige:/répète/,pertes:/manquent/,invalide:/RTCM/,
  degrade:/défauts/,silence:/Plus aucune/,irregulier:/irréguli/,mesure:/cours/,inconnu:/inconnue/})) {
  test('conseil en français et anglais pour ' + etat, () => {
    const d=fiche({},etat);
    assert.match(d.message,texte);
    assert.notEqual(fiche({},etat,true,'en').message,d.message);
    if (['inconnu','mesure'].includes(etat)) assert.equal(d.points[3].etat,'inconnu');
    if (['fige','pertes','silence'].includes(etat)) assert.match(d.message,/depuis/);
  });
}

test('une base lente et saine reste verte entre deux corrections', () => {
  const hub = duree => ({hub:{etat:'attente',at:at(-3),recues:0,depuis:Date.parse(at(-3-duree))/1000}});
  const d=fiche({witness:hub(80)});
  assert.match(d.message,/Tout va bien depuis/);
  assert.equal(d.points[3].etat,'ok');
  assert.equal(v.reseau({at:at(0),items:[{mp:'A',...hub(80)}]},0).get('A'),'ok');
  // Trop tôt pour conclure, par exemple juste après une correction en retard.
  const tot=fiche({witness:hub(20)});
  assert.match(tot.message,/prochaine/);
  assert.match(fiche({witness:hub(20)},'attente',true,'en').message,/next correction/);
  assert.equal(tot.points[3].etat,'inconnu');
  assert.equal(v.reseau({at:at(0),items:[{mp:'A',...hub(20)}]},0).get('A'),'attente');
});
test('la première mesure en cours n’accuse pas le contrôle qualité', () => {
  for (const options of [{starting:true},{ever_source:false},{first_source:at(-20)}]) {
    const d=fiche(options,null,true);
    assert.equal(d.message,'Première mesure en cours, attendez une minute.');
    assert.equal(d.serveur,false);
    assert.ok(!niveaux(d).includes('arret'));
    assert.match(fiche(options,null,true,'en').message,/one minute/);
  }
  // Toujours rien après trois minutes : le contrôle qualité est bien à vérifier.
  const d=fiche({first_source:at(-200)},null,true);
  assert.match(d.message,/contrôle qualité/);
  assert.ok(d.serveur);
});
test('une réception confirmée prime sur un ancien relevé de la Station', () => {
  const samples=[{frame:40,at:at(-150)}];
  const d=fiche({samples});
  assert.match(d.message,/Tout va bien/);
  assert.deepEqual(niveaux(d),['inconnu','ok','ok','ok']);
  assert.match(fiche({samples},'silence').message,/récepteur n’envoie plus/);
  assert.match(fiche({samples},'ok',false).message,/récepteur n’envoie plus/);
});
test('les erreurs CRC qui augmentent restent visibles malgré la réception', () => {
  const d=fiche({samples:[{frame:1,at:at(0),uptime:100,crc:4},{at:at(-10),uptime:90,crc:1}]});
  assert.equal(d.points[0].etat,'alerte');
  assert.match(d.message,/CRC/);
  assert.doesNotMatch(d.message,/Tout va bien/);
});
test('une réponse absente sur la source ne vaut pas une confirmation', () => {
  const d = v.diagnostic({at:at(0),witness:{hub:{at:at(-5),etat:'ok',recues:3}}},null,'fr');
  assert.match(d.message,/inconnu/);
  assert.equal(d.points[2].etat,'inconnu');
});
