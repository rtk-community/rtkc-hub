// Onglet Diagnostics, bilan détaillé (diag.js) dans un DOM minimal : volets, gravités, échappement,
// journaux (source, filtres, indisponibilité), rapport. Aucun navigateur ni serveur réel.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../crates/station-core/src/ui/diag.js'), 'utf8');

const DIAG = {
  at_utc: '2026-11-11T10:00:00Z', step_s: 30,
  receivers: [{ id: 'A', label: 'série /dev/ttyACM0 à 115200 bauds', usb: { port: '1-1.2', product: 'Septentrio mosaic-X5' },
    checks: [
      { key: 'donnees', title: 'Données reçues', level: 'critical', detail: 'port ouvert mais rien n\'arrive : port silencieux', since_ms: 1762855200000,
        cause: 'récepteur éteint', check: ['Vérifier l\'alimentation du récepteur (voyant)'] },
      { key: 'antenne', title: 'Antenne (selon le récepteur)', level: 'unknown', detail: 'état non publié <script>' },
    ], events: [{ at_ms: 1762855200000, kind: 'reconnect', text: 'port rouvert (1 fois)' }] }],
  network: { checks: [{ key: 'internet', title: 'Accès à Internet', level: 'ok', detail: 'joignable' }], interfaces: [], probes: [] },
  host: { checks: [
    { key: 'power', title: 'Alimentation', level: 'unknown', detail: 'non mesurable sous ce système' },
    { key: 'ssd_unused:/dev/sda', title: 'Disque supplémentaire non utilisé par la Station', level: 'warning', detail: '/dev/sda détecté et monté sur /mnt/rtkbase-ssd, non utilisé par la Station', check: ['Système › Disques et données › Déplacement SSD'] },
  ], usb: [], disks: [], kernel: [], boots: [] },
};

// Changements d'état, du plus ancien au plus récent : deux coupures de 30 s rétablies seules, puis
// une coupure en cours.
const hub = (at, level, title) => ({ at_utc: at, subject: 'hub', level, title, cause: level === 'good' ? '' : 'réseau ou hub injoignable', todo: level === 'good' ? '' : 'vérifier le réseau', reason: level === 'good' ? '' : 'error sending request' });
const ETATS = [
  hub('2026-11-30T01:30:59Z', 'warn', 'Liaison au hub en cours de rétablissement'), hub('2026-11-30T01:31:29Z', 'good', 'Relié au hub'),
  hub('2026-12-01T01:31:42Z', 'warn', 'Liaison au hub en cours de rétablissement'), hub('2026-12-01T01:32:12Z', 'good', 'Relié au hub'),
  hub('2026-12-01T04:59:00Z', 'warn', 'Liaison au hub en cours de rétablissement'), hub('2026-12-01T05:00:00Z', 'crit', 'Liaison au hub interrompue'),
  // Mode SSR : « prêt » (info) n'est pas un incident et ferme le précédent.
  { at_utc: '2026-12-01T03:00:00Z', subject: 'ssr', level: 'warn', title: 'Mode SSR incomplet', cause: 'antenne', todo: 'déclarer' },
  { at_utc: '2026-12-01T03:10:00Z', subject: 'ssr', level: 'info', title: 'Mode SSR prêt' },
];
// Coupure courte inscrite par la Station à son retour (une seule entrée, avec son début), puis une
// coupure qui a duré : l'incident, inscrit après le délai de grâce, porte son vrai début.
const ETATS_COURTE = [
  { at_utc: '2026-12-02T01:32:22Z', since_utc: '2026-12-02T01:31:42Z', duration_s: 40, subject: 'hub', level: 'good',
    title: 'Coupure courte de la liaison au hub, rétablie seule', reason: 'network : error sending request',
    cause: 'le hub n\'a pas répondu à temps, alors que les flux de la station partent normalement', todo: '' },
  { at_utc: '2026-12-02T06:02:00Z', since_utc: '2026-12-02T06:00:00Z', subject: 'hub', level: 'warn',
    title: 'Liaison au hub en cours de rétablissement', reason: 'network : error sending request',
    cause: 'le réseau de la station semble coupé', todo: 'vérifier le réseau de la station' },
];

async function main() {
  let init; const timers = []; const handlers = {}; const fetched = []; let etats = ETATS;
  let logsReply = { source: 'station', available: true, lines: [{ at_utc: '2026-11-11T10:00:00Z', level: 'warn', target: 'station_core::output', message: 'ntrip://base:•••@crtk.net <b>' }] };
  const root = { innerHTML: '', firstChild: null, addEventListener: (k, fn) => { handlers[k] = fn; }, querySelector: () => null, contains: () => false };
  const context = vm.createContext({
    document: { readyState: 'loading', activeElement: null, hidden: false,
      getElementById: (id) => id === 'diag' ? root : null, createElement: () => ({}), head: { appendChild() {} },
      addEventListener: (_, fn) => { init = fn; } },
    window: { addEventListener() {} }, location: { hash: '' }, localStorage: { getItem: () => null, setItem() {} },
    setInterval: (fn) => { timers.push(fn); }, setTimeout: (fn) => fn(), clearTimeout() {},
    fetch: async (url) => {
      fetched.push(url);
      if (url === 'api/diagnostics') return { ok: true, status: 200, json: async () => DIAG };
      if (url === 'api/journal/etats') return { ok: true, status: 200, json: async () => ({ entries: etats }) };
      return { ok: true, status: 200, json: async () => logsReply };
    },
  });
  vm.runInContext(source, context);
  init();
  await new Promise(setImmediate);
  const h = root.innerHTML;
  assert.match(h, /href="api\/diagnostics\/report.txt" download/);
  assert.match(h, /data-p="recepteur" aria-selected="true">Récepteur<span class="n error">1<\/span>/);
  assert.match(h, /data-p="machine" aria-selected="false">Micro-ordinateur<span class="n warn">1<\/span>/);
  assert.match(h, /<span class="ico error" aria-hidden="true">✕<\/span><span class="t">Données reçues<\/span><span class="lvl">critique<\/span>/);
  assert.match(h, /depuis le /);
  assert.match(h, /Vérifier l&#39;alimentation du récepteur/);
  assert.match(h, /état non publié &lt;script&gt;/);
  assert.match(h, /USB 1-1.2 \(Septentrio mosaic-X5\)/);
  // Volet Micro-ordinateur : SSD monté mais inutilisé, alimentation non mesurable.
  handlers.click({ target: { closest: () => ({ dataset: { p: 'machine' } }) } });
  assert.match(root.innerHTML, /non utilisé par la Station/);
  assert.match(root.innerHTML, /Déplacement SSD/);
  assert.match(root.innerHTML, /non mesurable sous ce système/);
  // Volet Journaux : lecture, masquage conservé, échappement.
  handlers.click({ target: { closest: () => ({ dataset: { p: 'journaux' } }) } });
  await new Promise(setImmediate);
  assert.ok(fetched.includes('api/diagnostics/logs?source=station&level=info&q=&n=300'), fetched.join(' '));
  assert.match(root.innerHTML, /ntrip:\/\/base:•••@crtk.net &lt;b&gt;/);
  // Incidents : une ligne par coupure rétablie, repliée ; la coupure en cours reste dépliée.
  assert.match(root.innerHTML, /Incidents résolus seuls \(3\)/);
  assert.equal((root.innerHTML.match(/pendant 30 s, rétabli seul/g) || []).length, 2);
  assert.match(root.innerHTML, /Liaison au hub interrompue/);
  assert.equal((root.innerHTML.match(/Cause probable/g) || []).length, 1, 'une seule cause : celle de la coupure en cours');
  assert.match(root.innerHTML, /Mode base SSR<\/span> : mode ssr incomplet pendant 10 min, rétabli seul/);
  assert.doesNotMatch(root.innerHTML, /Mode SSR prêt<\/span>/, '« prêt » n\'est pas un incident en cours');
  // « depuis » : début de l'incident (04:59 UTC), pas son dernier changement d'état.
  assert.match(root.innerHTML, new RegExp('depuis ' + new Date('2026-12-01T04:59:00Z').toLocaleString('fr', { day: '2-digit', month: '2-digit', hour: '2-digit', minute: '2-digit', second: '2-digit' })));
  assert.match(root.innerHTML, /href="api\/diagnostics\/logs.txt\?source=station&amp;level=info&amp;q="/);
  // Coupure courte (retours du propriétaire, point 12) : une seule ligne, « coupée 40 s, rétablie
  // seule », de son début à sa fin, sans « cause probable » ni alerte ; le détail reste replié.
  etats = ETATS_COURTE;
  handlers.click({ target: { closest: () => ({ dataset: { p: 'journaux' } }) } });
  await new Promise(setImmediate);
  const heure = (t) => new Date(t).toLocaleString('fr', { day: '2-digit', month: '2-digit', hour: '2-digit', minute: '2-digit', second: '2-digit' });
  assert.match(root.innerHTML, /Incidents résolus seuls \(1\)/);
  assert.ok(root.innerHTML.includes(`Liaison au hub</span> : coupée 40 s, rétablie seule <span class="since">${heure('2026-12-02T01:31:42Z')} → ${heure('2026-12-02T01:32:22Z').slice(-8)}</span>`), root.innerHTML);
  assert.match(root.innerHTML, /<summary class="mut">détail<\/summary><span class="mut">le hub n&#39;a pas répondu à temps[^<]*<\/span> <code>network : error sending request<\/code>/);
  assert.equal((root.innerHTML.match(/Cause probable/g) || []).length, 1, 'cause probable pour la coupure qui dure seulement');
  const journal = root.innerHTML.slice(root.innerHTML.indexOf('id="dgetats"'), root.innerHTML.indexOf('<div class="ctl">'));
  assert.ok(journal.includes('coupée 40 s'));
  assert.doesNotMatch(journal, /câble|box|Wi-Fi/, 'une coupure courte ne parle plus de câble, de box ni de Wi-Fi');
  // Incident inscrit après le délai de grâce : « depuis » son vrai début (06:00), pas 06:02.
  assert.ok(root.innerHTML.includes('depuis ' + heure('2026-12-02T06:00:00Z')), root.innerHTML);
  etats = ETATS;
  // Noyau, toutes les lignes, journal refusé : la raison est dite.
  logsReply = { source: 'kernel', available: false, reason: 'journal système non lisible par le compte du service', lines: [] };
  handlers.change({ target: { id: 'dgsource', value: 'kernel' } });
  handlers.change({ target: { id: 'dgall', checked: true } });
  handlers.input({ target: { id: 'dgq', value: 'usb disconnect' } });
  await new Promise(setImmediate);
  assert.ok(fetched.includes('api/diagnostics/logs?source=kernel&level=info&q=usb%20disconnect&all=1&n=300'), fetched.join(' '));
  assert.match(root.innerHTML, /Journal non disponible : journal système non lisible/);
  assert.match(root.innerHTML, /toutes les lignes/);
  // Suivre : relu au pas, puis plus quand décoché.
  const before = fetched.length;
  for (const t of timers) await t();
  assert.ok(fetched.length > before + 1);
  handlers.change({ target: { id: 'dgfollow', checked: false } });
  const n = fetched.filter((u) => u.startsWith('api/diagnostics/logs')).length;
  timers[1]();
  assert.equal(fetched.filter((u) => u.startsWith('api/diagnostics/logs')).length, n);
  console.log('PASS : volets et pastilles, gravité en icône et libellé, échappement, SSD inutilisé, journaux (source, filtres, refus), suivi');
  console.log('LIMIT : DOM minimal, pas de qualification visuelle navigateur');
}
main().catch((error) => { console.error(error); process.exitCode = 1; });
