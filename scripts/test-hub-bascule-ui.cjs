// Serveur › Contrôle de bascule (routes propres au hub C, fermées par défaut) : chaque réglage de
// l'outil deploy/bascule/controle-bascule.sh apparaît dans la page, avec son choix recommandé et sa
// raison ; les valeurs recommandées sont celles du hub C (src/bascule.h) et du script ; la page
// n'exécute rien (aucune route d'action) ; le hub Rust (404) et le hub C fermé (403) le disent.
const fs = require('fs'), assert = require('assert'), path = require('path');
const root = path.join(__dirname, '..');
const lire = (f) => fs.readFileSync(path.join(root, f), 'utf8');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');
const manuel = lire('docs/manuel/fr/manuel.md');
const manual = lire('docs/manuel/en/manual.md');
const script = lire('deploy/bascule/controle-bascule.sh');
const entete = lire('c/rtkc-hub/src/bascule.h');
const coeur = lire('c/rtkc-hub/src/bascule.c');

const i = source.indexOf('const BC_NOMBRES = [');
assert(i >= 0, 'constante absente : BC_NOMBRES');
const BC_NOMBRES = eval(source.slice(i + 'const BC_NOMBRES = '.length, source.indexOf('];\n', i) + 1));

// Tous les réglages chiffrés du script sont dans la page, et seulement eux.
const cles = ['facteur_docker', 'facteur_sauvegardes', 'reserve_mo', 'seuil_disque_pct', 'conservation_jours', 'lignes_max_empreinte'];
assert.deepStrictEqual(BC_NOMBRES.map((x) => x[0]), cles);
const duScript = [...script.matchAll(/^R_([a-z_]+)=(.*)$/gm)].map((m) => [m[1], m[2]]);
assert.deepStrictEqual(duScript.map((x) => x[0]).sort(), [...cles, 'actif', 'tables_prevues'].sort(), 'un réglage du script manque dans la page');

// Valeur recommandée de la page = valeur par défaut du script = valeur par défaut du hub C ; bornes
// de la page = bornes du script ; chaque recommandation a sa raison.
for (const [k, label, unit, min, max, reco, why] of BC_NOMBRES) {
  const d = duScript.find((x) => x[0] === k);
  assert.strictEqual(String(reco), d[1], k + ' : valeur recommandée différente de celle du script');
  assert.match(coeur, new RegExp('r->' + k + ' = ' + (k === 'conservation_jours' ? 'MH_BASC_CONSERVATION_MAX' : reco) + ';'), k + ' : valeur par défaut du hub C différente');
  assert(label.length > 5 && unit.length > 0 && why.length > 30, k + ' : libellé, unité ou raison manquants');
  const b = script.match(new RegExp('dans_bornes "\\$val" (\\d+) (\\d+) \\|\\| mourir "\\$f : ' + k + ' hors'));
  assert(b, k + ' : bornes introuvables dans le script');
  assert.deepStrictEqual([Number(b[1]), Number(b[2])], [min, max], k + ' : bornes différentes de celles du script');
}
assert.match(entete, /MH_BASC_CONSERVATION_MAX = 182,/, 'conservation : 6 mois au plus, 182 jours, jamais 183');
assert.strictEqual(BC_NOMBRES.find((x) => x[0] === 'conservation_jours')[4], 182);
assert.strictEqual(BC_NOMBRES.find((x) => x[0] === 'conservation_jours')[5], 182, 'conservation : 182 jours recommandé');
assert(!/183/.test(BC_NOMBRES.find((x) => x[0] === 'conservation_jours')[6]), 'conservation : la raison ne parle plus de 183 jours');
assert.match(source, /recommandé : \$\{def\[k\] \?\? reco\} — \$\{why\}/, 'la raison est affichée à côté du choix recommandé');

// Éteint est le choix recommandé, et le défaut du script.
assert.match(source, /const BC_ACTIF = \[\['non', 'Éteint — recommandé hors bascule : /);
assert.match(script, /^R_actif=non$/m);
assert.match(source, /const BC_TABLES = '_sqlx_migrations';/);
assert.match(script, /^R_tables_prevues=_sqlx_migrations$/m);
assert.match(source, /recommandé : \$\{BC_TABLES\} — \$\{BC_TABLES_RAISON\}/);

// Onglet déclaré, bloc rattaché, repli pour le hub Rust et pour le hub C fermé, lien d'aide.
assert.match(source, /\['bascule', 'Contrôle de bascule'\]/);
assert.match(source, /<div data-pt="bascule"><section class="card" id="hs-bascule">/);
assert.match(source, /api\('\/bascule\/controle', \{ quiet: true \}\)/);
assert.match(source, /id="bc-rust">Disponible avec le hub C/);
assert.match(source, /e\.status === 403 && \/MH_BASCULE_DIR\//);
assert.match(source, /href="\/aide#controle-bascule"/);

// La page règle, elle n'exécute rien : une seule écriture (PUT des réglages), aucune autre route.
const bloc = source.slice(source.indexOf('const BC_ACTIF'), source.indexOf("CHANGE['hs-hours']"));
const appels = [...bloc.matchAll(/api\('([^']+)'(?:, \{ method: '([A-Z]+)')?/g)].map((m) => m[1] + ' ' + (m[2] || 'GET'));
assert.deepStrictEqual(appels.sort(), ['/bascule/controle GET', '/bascule/controle PUT']);
// Les commandes montrées : lecture seule d'abord ; --appliquer nommé comme la seule écriture.
assert.match(bloc, /controle-bascule\.sh --dossier DOSSIER --docker place'/);
assert.match(bloc, /Rien n’est écrit sans <code>--appliquer<\/code>, et jamais dans la base/);
// Aucun secret demandé ni affiché par ce bloc.
assert(!/password|mot de passe" |PGPASSWORD|type="password"/.test(bloc));

// L'aide a sa section en français et en anglais, avec l'ancre visée et les mêmes recommandations.
assert.match(manuel, /<a id="controle-bascule"><\/a>\n## /);
assert.match(manuel, /\]\(#controle-bascule\)/, 'entrée de sommaire');
const aide = manuel.slice(manuel.indexOf('<a id="controle-bascule">'));
for (const [k, , , , , reco] of BC_NOMBRES) assert.match(aide, new RegExp('`' + k + '` \\| ' + String(reco).replace(/\B(?=(\d{3})+$)/g, ' ?')), 'aide : ' + k);
assert.match(aide, /MH_BASCULE_DIR/);
assert.match(aide, /--appliquer/);
assert.match(aide, /recommandé/i);
assert.match(manual, /<a id="cutover-checks"><\/a>\n## /);
assert.match(manual.slice(manual.indexOf('<a id="cutover-checks">')), /MH_BASCULE_DIR[\s\S]*--appliquer/);
console.log('contrôle de bascule : onglet, réglages, choix recommandés et aide ok');
