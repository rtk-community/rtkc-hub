// Sous-onglets des pages longues du hub (demande du 11/11/2026 : « trop de défilement ») : chaque page découpée
// déclare ses onglets, chaque bloc marqué appartient à un onglet déclaré et chaque onglet a au moins un bloc ;
// l'onglet est dans l'adresse, l'adresse sans onglet ouvre le premier, et le routeur change d'onglet sans relire la page.
const fs = require('fs'), assert = require('assert'), path = require('path');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');
const fnBody = (name) => {
  const i = source.indexOf(`function ${name}(`);
  assert(i >= 0, 'fonction absente : ' + name);
  const j = source.indexOf('\nfunction ', i + 10), k = source.indexOf('\nasync function ', i + 10);
  return source.slice(i, Math.min(...[j, k].filter((x) => x > 0)));
};
const PAGES = {
  viewStats: ['stats', ['trafic', 'rovers', 'repartition']],
  viewMonitoring: ['monitoring', ['bases', 'ciel', 'flux']],
  viewMoteur: ['moteur', ['ppp', 'ssr', 'ginan', 'sources']],
  viewVbs: ['vbs', ['etat', 'couverture', 'bases', 'coordonnees', 'sondes']],
  viewCaster: ['caster', ['sources', 'virtuels', 'inspecteur', 'details', 'publique']],
  viewServer: ['serveur', ['activite', 'machine', 'maintenance', 'fenetres', 'bascule', 'securite', 'conservation', 'meteo']],
  viewAgentProposals: ['ia', ['propositions', 'agents']],
  viewBasesModeration: ['bases/moderation', ['traiter', 'surveillance', 'lignes']],
  viewTransforms: ['relais', ['liste', 'nouvelle']],
  viewPairing: ['bases/appairages', ['demandes', 'auto', 'invitations']],
};
for (const [fn, [base, ids]] of Object.entries(PAGES)) {
  const body = fnBody(fn);
  assert(body.includes(`pageTabs(view, '${base}'`), fn + ' : pas de sous-onglets');
  // Onglets déclarés (dans l'appel, ou dans une constante pour Signal des bases).
  const decl = fn === 'viewMonitoring' ? source.slice(source.indexOf('const MON_TABS'), source.indexOf('const monTab')) : body.slice(body.indexOf(`pageTabs(view, '${base}'`));
  const declared = [...decl.split('\n')[0].matchAll(/\['([a-z]+)', '/g)].map((m) => m[1]);
  assert.deepEqual(declared, ids, fn + ' : onglets');
  const used = new Set([...body.matchAll(/data-pt="([a-z ]+)"/g)].flatMap((m) => m[1].split(' ')));
  // Calculs d'un bloc rendu ailleurs (Statistiques : rovers ; Caster : détails) : leurs conteneurs sont dans la vue.
  for (const u of used) assert(ids.includes(u), `${fn} : bloc d'un onglet inconnu « ${u} »`);
  for (const id of ids) assert(used.has(id), `${fn} : onglet « ${id} » sans contenu`);
}
// Le composant : tablist, onglet dans l'adresse, un seul arrêt de tabulation, changement sur place par le routeur.
const helper = source.slice(source.indexOf('const pageTabRest'), source.indexOf('async function viewBases('));
assert(/<nav class="tabs ptabs" role="tablist"/.test(helper));
assert(/href="#\/\$\{base\}\/\$\{id\}"/.test(helper));
assert(/a\.tabIndex = on \? 0 : -1/.test(helper));
assert(/if \(routePageTab\(name, args\)\) return;/.test(source), 'le routeur change d’onglet sans relire la page');
assert(/S\.ptab = null;/.test(fnBody('leaveView')), 'onglets oubliés en quittant la page');
// Plus de doublon : le contenu des flux RTCM du réseau n'est que dans Signal des bases.
assert(!fnBody('viewStats').includes('renderRtcmStats'));
assert(fnBody('viewMonitoring').includes('renderRtcmStats'));
// Onglets de classeur, distincts des boutons et des pastilles : ligne de base, onglet ouvert souligné.
assert(/\.tabs, \.subnav \{[^}]*border-bottom: 2px solid var\(--ctl\)/.test(source));
assert(/\.tabs a\[aria-selected=true\], \.subnav a\.on \{[^}]*border-color: var\(--ctl\) var\(--ctl\) var\(--tab-on\)/.test(source));
console.log('PASS: sous-onglets des pages longues (10 pages, blocs rangés, adresse par onglet, flux RTCM sans doublon).');
