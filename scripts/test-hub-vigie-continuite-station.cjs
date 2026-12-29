// SPDX-License-Identifier: AGPL-3.0-or-later
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const os = require('node:os');
const { execFileSync } = require('node:child_process');
// Le diagnostic vient du hub (src/interne_faits.c, src/interne_causes.c) : le programme d'essai du moteur le calcule ici,
// comme GET /api/v1/ia-interne/causes, et la page n'écrit que les phrases.
const MOTEUR = process.env.MH_INTERNE_ESSAI || path.join(__dirname, '../c/rtkc-hub/build/mh-interne-essai-san');
const window = {};
const src = f => fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie', f), 'utf8');
vm.runInNewContext(src('causes.js'), {window});
vm.runInNewContext(src('continuite-station.js'), {window});
const v = window.VigieContinuite;
const at = delta => new Date(Date.UTC(2026, 11, 24, 0, 0, delta)).toISOString();
const RIEN = Object.fromEntries(['connexions_1h', 'decalage_ms', 'telemetrie_s', 'octet_s', 'sortie', 'marche_s', 'latence_ms', 'latence_24h_ms',
  'crc_pm', 'trous_pm', 'sats', 'sats_24h', 'solutions', 'ecart_h_mm', 'ecart_v_mm', 'part_pm', 'ecart_1005_mm', 'changee_s', 'coupure_debut_s',
  'coupure_fin_s'].map(k => [k, null]));
// Ce que le hub lit dans sa base de données pour cette fiche (src/interne_lecture.c), à l'heure `d.at`.
function moteur(d, source, plus) {
  const il = t => t === undefined ? null : Math.floor((Date.parse(d.at) - Date.parse(t)) / 1000);
  const r = (d.witness || {}).hub, [m, avant] = d.samples || [];
  const mesures = {...RIEN, etat: 'active', vue_s: source ? 0 : d.ever_source === false ? null : 600, source_ouverte: source,
    reception: r ? r.etat : null, reception_s: r ? il(r.at) : null, recues: r ? r.recues : 0, telemetrie_s: m ? il(m.at) : null,
    octet_s: m && m.frame !== undefined ? m.frame : null, sortie: m && m.output !== undefined ? m.output : null, marche_s: m && m.uptime || null,
    etat_s: r && r.depuis ? Math.floor(Date.parse(r.at) / 1000) - r.depuis : null,
    // Une base jamais vue qui diffuse : sa première connexion vient d'être notée (src/poller.c).
    premiere_s: r || !source ? null : d.ever_source === false ? 0 : il(d.first_source), contact_s: il(d.last_use), crc_monte: !!(m && avant && m.crc > avant.crc && m.uptime > avant.uptime), ...plus};
  const cas = {nom: 'fiche', reseau: {bases_suivies: 9}, hub: {demarre_s: d.starting ? 20 : 9e5, qc_s: 1, agent_s: null, horloge_ok: null,
    decalage_commun: !!d.clock_shift, surveillance: true, ssr_suivi: false}, bases: [{groupe: 'a', noms: ['A'], mesures}],
  alertes: source === null && r === undefined ? [{id: 1, cle: 'caster:down', niveau: 'critical', base: null, ouverte_s: -30, fermee_s: null, donnees: null}] : []};
  const f = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'fiche-')), 'cas.json');
  fs.writeFileSync(f, JSON.stringify({cas: [cas]}));
  try { return JSON.parse(execFileSync(MOTEUR, ['--base', f])).fiche[0]; } finally { fs.rmSync(path.dirname(f), {recursive: true}); }
}
const fiche = (options = {}, etat = 'ok', source = true, lg = 'fr', age = 0, plus = {}) => {
  const d = {at: at(0), mountpoint: 'A', ever_source: true,
    witness: etat ? {hub: {etat, at: at(-3), recues: etat === 'ok' ? 100 : 0, depuis: Date.parse(at(-90))/1000}} : {},
    ...options};
  return v.diagnostic(d, moteur(d, source, plus), lg, age);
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
  // La mesure vieillit pendant que la page est ouverte : même réponse, sans attendre la relecture.
  assert.match(fiche({},'ok',true,'fr',22000).message,/contrôle qualité/);
  assert.match(fiche({starting:true},'ok',true,'fr',22000).message,/Première mesure en cours/);
  assert.match(fiche({starting:true},'ok',null,'fr',22000).message,/vient de redémarrer/);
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
  const lu = {at:at(0),witness:{hub:{at:at(-5),etat:'ok',recues:3}}};
  const d = v.diagnostic(lu,moteur(lu,null),'fr');
  assert.match(d.message,/inconnu/);
  assert.equal(d.points[2].etat,'inconnu');
});

test('la page ne calcule plus aucune cause : sans réponse du hub, elle le dit', () => {
  const d = v.diagnostic({at:at(0),mountpoint:'A',samples:[{frame:900,at:at(0)}],last_use:at(-5),clock_shift:true,starting:true},null,'fr');
  assert.match(d.message,/pas pu dire/);
  assert.deepEqual(niveaux(d),['inconnu','inconnu','inconnu','inconnu']);
  assert.equal(d.lignes.length,0);
  assert.doesNotMatch(src('continuite-station.js'),/diagnostic\(d, live|ever_source|clock_shift && x\.etat === "retard" \?.*message/);
});
test('une base muette sans compte rendu : la fiche ne tranche pas, et dit ce qui manque', () => {
  const d=fiche({},null,false);
  assert.match(d.message,/je ne peux pas trancher/);
  assert.match(d.message,/Il manque, pour trancher : le compte rendu de la Station/);
  assert.match(fiche({},null,false,'en').message,/I cannot tell.*Missing, to tell: the Station’s report/);
});
test('une Station qui s’est tue avec ses corrections : la cause, la preuve et le premier geste', () => {
  const d=fiche({samples:[{at:at(-630),frame:1}]},null,false);
  assert.match(d.message,/Cause \(très probable\) : la Station n’a plus de courant, plus d’internet/);
  assert.match(d.message,/se sont arrêtés en même temps, il y a 10\smin/);
  assert.match(d.message,/Premier geste : demandez sur place/);
});
test('« tout va bien » n’est pas dit quand une autre panne est connue sur la base', () => {
  const vu = moteur({at:at(0),witness:{hub:{etat:'ok',at:at(-3),recues:9}}},true);
  vu.causes = [{cause:'position',certitude:'tres_probable',precision:null,preuves:[{code:'position',n:1200,sur:-40}],manque:[]}];
  const d = v.diagnostic({at:at(0),mountpoint:'A'},vu,'fr');
  assert.doesNotMatch(d.message,/Tout va bien/);
  assert.match(d.message,/antenne déplacée.*120\scm.*4\scm en hauteur/);
});
test('la cause générale écrite dans le message d’une alerte n’est pas montrée, le reste du message si', () => {
  const s = window.VigieCauses.sansCause;
  const mc = (nom, cause) => 'mode commun sur le réseau : ' + nom + ' sur 3 bases sur 8 ; cause probable : ' + cause;
  assert.equal(s('station hors ligne depuis 2.1 h : micro-ordinateur, alimentation ou accès internet'),'station hors ligne depuis 2.1 h');
  assert.equal(s('station offline for 2.1 h: single-board computer, power supply or internet access'),'station offline for 2.1 h');
  assert.equal(s(mc('bases muettes','côté hub ou caster (service arrêté) : les stations ne sont pas en cause')),'mode commun sur le réseau : bases muettes sur 3 bases sur 8');
  assert.equal(s('common mode on the network: silent bases on 3 of 8 bases; probable cause: hub'),'common mode on the network: silent bases on 3 of 8 bases');
  for (const m of [mc('chaleur','épisode de forte chaleur'), 'équipement : 3.0 % de trames corrompues (câble ou liaison série du récepteur)', 'antenne déplacée : déplacement de 0.080 m', '']) assert.equal(s(m),m);
  assert.equal(s(null),'');
});
