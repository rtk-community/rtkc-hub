// Données d'essai de l'écran VBS (carte de couverture) : réseau fictif dans l'Ouest de la France
// (Bretagne, Pays de la Loire, Normandie). Aucune position réelle de station : les bases sont des
// points ronds inventés, à plus de 250 km de l'Île-de-France. Les décisions des tuiles suivent les
// règles affichées par le hub (R0 à R4), calculées ici à partir des distances, pas par vbsd.
const BASES = [
  ['ESSAI01', 48.40, -4.40, 'MOSAIC'], ['ESSAI02', 48.55, -3.50, 'UM980'], ['ESSAI03', 48.10, -3.00, 'UM980'],
  ['ESSAI04', 47.90, -3.70, 'MOSAIC'], ['ESSAI05', 47.70, -2.80, 'UM980'], ['ESSAI06', 48.10, -1.70, 'UM980'],
  ['ESSAI07', 48.60, -2.10, 'F9P'], ['ESSAI08', 47.25, -1.55, 'UM980'], ['ESSAI09', 47.45, -0.60, 'MOSAIC'],
  ['ESSAI10', 49.15, -0.40, 'UM980'], ['ESSAI11', 48.85, -1.30, 'F9P'], ['ESSAI12', 46.95, -1.75, 'UM980'],
  ['ESSAI13', 48.00, -0.20, 'F9P'], ['ESSAI14', 49.60, -1.60, 'UM980'],
];
const km = (a, b, c, d) => { const x = (d - b) * 111.32 * Math.cos(((a + c) / 2) * Math.PI / 180), y = (c - a) * 111.32; return Math.hypot(x, y); };
function tiles() {
  const r = 15 / Math.SQRT2, dy = 1.5 * r / 111.32, out = [];
  for (let row = 0, lat = 46.6; lat < 50.0; row++, lat += dy) {
    const dx = (Math.sqrt(3) * r) / (111.32 * Math.cos(lat * Math.PI / 180));
    for (let lon = -5.2 + (row % 2 ? dx / 2 : 0); lon < 0.6; lon += dx) {
      const d = BASES.map(([mp, la, lo, fam]) => ({ mp, fam, km: km(lat, lon, la, lo) })).sort((a, b) => a.km - b.km);
      if (d[0].km > 60) continue; // emprise des bases de confiance
      const near = d.filter((x) => x.km <= 110), n = d[0].km;
      const t = { tile: `H${Math.round(lat * 20)}C${Math.round(lon * 20)}`, clat: +lat.toFixed(5), clon: +lon.toFixed(5), h: 80, staid: 1000 + out.length,
        nearest_km: +n.toFixed(1), family: null, master: null, naux: null, longest_km: null, inside_hull: null };
      if (n < 9) Object.assign(t, { served: false, rule: 'R1', reason: `nearest base ${n.toFixed(1)} km, direct RTK is better` });
      else if (near.length < 3) Object.assign(t, { served: false, rule: 'R0', reason: `${near.length} live trusted bases within 110 km, 3 needed` });
      else {
        const fams = new Set(near.slice(0, 3).map((x) => x.fam)), fam = fams.size === 1 ? [...fams][0] : 'MIXED';
        Object.assign(t, { served: true, rule: fams.size === 1 ? (fam === 'F9P' ? 'R3' : 'R2') : 'R4', reason: fams.size === 1 ? `homogeneous ${fam} cluster` : 'mixed cluster',
          family: fam === 'MIXED' ? 'OTHER' : fam, master: near[0].mp, naux: 2, longest_km: +near[2].km.toFixed(1), inside_hull: near[2].km < 80 });
      }
      out.push(t);
    }
  }
  return out;
}
const T = tiles();
const now = '2026-12-02T09:40:00Z';
const PROBES = [
  { id: 1, name: 'SONDE-QUIMPER', lat: 48.0, lon: -4.1, alt: 40, enabled: true, vbs_active: true, served_kind: 'synthesised', state: 'synthesised', tile: 'H960C-82' },
  { id: 2, name: 'SONDE-ANGERS', lat: 47.47, lon: -0.55, alt: 45, enabled: true, vbs_active: false, served_kind: 'passthrough', state: 'nearest', tile: 'H949C-11' },
];
const api = {
  '/me': { id: 1, username: 'essai', role: 'admin', auth: 'off' },
  '/vbs': { enabled: true, mountpoint: 'VBS', tiles: 'hex', frame: 'ETRF2000', live_after_s: 60, decide_available: true,
    files: { dir: '/data/vbsd', base_cache: { present: true, bytes: 18234, modified: now }, coordinates: { present: true, bytes: 6120, modified: now } },
    bases: { total: BASES.length + 2, included: BASES.length, trusted: BASES.length, live: BASES.length - 1, families: { MOSAIC: 3, UM980: 8, F9P: 3 } },
    sessions: { rovers_vbs: 3, rovers_on_mountpoint: 4, vbsd_feeds: 6, vbsd_feed_mounts: ['ESSAI02', 'ESSAI03', 'ESSAI05'], upstreams: 6, vbsd_seen: now },
    coverage: { tiles: T.length, served: T.filter((t) => t.served).length, computed_at: now, by_rule: T.reduce((a, t) => ({ ...a, [t.rule]: (a[t.rule] || 0) + 1 }), {}) },
    probes: { total: 2, enabled: 2, served: 1, synthesised: 1 } },
  '/vbs/coverage': { computed_at: now, tiles: T },
  '/vbs/probes': PROBES,
  '/vbs/bases': BASES.map(([mp, , , fam]) => ({ mountpoint: mp, included: true, trusted: true, live: true, family: fam, receiver: fam === 'MOSAIC' ? 'SEPT MOSAIC-X5' : fam === 'F9P' ? 'U-BLOX ZED-F9P' : 'UNICORE UM980', rec_source: 'rtcm1033', xyz_source: 'document' })),
  '/vbs/coordinates': BASES.map(([mp]) => ({ mountpoint: mp, reference_frame: 'ETRF2000', calculation_quality: 'FINAL', document: 'campagne-essai', imported_at: now })),
  '/vbs/rovers': [],
  // Tuiles par zone (écran VBS, carte suivante) : réponse du hub C au réglage par défaut, jamais
  // réglé (src/routes_vbs_zones.c, bornes de src/vbs_zones.h). Sans elle, la simulation répondait {}
  // et la page s'arrêtait sur d.zones absent : erreur JavaScript relevée par l'essai.
  '/vbs/zones/settings': { enabled: false, origin: 'defaut', default_enabled: false, setting_unreadable: false, zones: [], file: null,
    in_service: { present: null, matches_setting: null, reason: 'VBSD_BIN absent : copie en service inconnue ici' }, restart_needed: null,
    restart_note: "vbsd ne relit pas les zones au rechargement : le réglage s'applique au prochain redémarrage du conteneur de vbsd (les rovers du VBS sont alors coupés), que le hub ne fait pas lui-même",
    limits: { zones_max: 64, area_km2_min: 25, area_km2_max: 2500, polygon_vertices_max: 256, vertices_total_max: 4096 } },
  '/vbs/stats': { sessions: 12, sessions_served: 9, hours: 30.5, hours_vbs: 24.1, days: [] },
  '/rovers/map': { type: 'FeatureCollection', features: BASES.map(([mp, lat, lon]) => ({ type: 'Feature', geometry: { type: 'Point', coordinates: [lon, lat] }, properties: { kind: 'base', mountpoint: mp, state: 'active', origin: 'local', score: 92 } })) },
};
// Garde-fou : rien près de la position du propriétaire (48,6° N 3,0° E).
for (const [, la, lo] of BASES) if (km(la, lo, 48.6, 3.0) < 200) throw new Error('base d\'essai trop près d\'une position privée');
for (const p of PROBES) if (km(p.lat, p.lon, 48.6, 3.0) < 200) throw new Error('sonde d\'essai trop près d\'une position privée');
module.exports = { api, tiles: T, bases: BASES, probes: PROBES };
