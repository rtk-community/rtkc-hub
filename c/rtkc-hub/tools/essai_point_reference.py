#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Point de la position de référence d'une base (repère au sol, ARP, centre de phase), de bout en bout
(docs/hub-c/point-reference.md) : ce que le relais diffuse en 1005, ce que l'adoption PPP accepte, ce que
RINEX et PPK annoncent.

Même montage que tools/essai_adoption_ppp.py (hub, tâches de fond, relais et faux casters sur 127.0.0.1,
base PostgreSQL jetable). Les positions attendues sont calculées ici, sans le code du hub : latitude
géodésique par bissection, puis coordonnées ECEF à la hauteur ellipsoïdale h + hauteur d'antenne.

  tools/base_jetable.sh python3 -I tools/essai_point_reference.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san --transform build/mh-transform-san --faux-caster build/faux-caster \\
      --gnss build/mh-gnss

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec. Rien ne sort de la machine ;
mots de passe factices ; observations simulées.
"""
import argparse
import datetime
import gzip
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import uuid
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_adoption_ppp as ad  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402

MP, CIBLE = ad.MP, ad.CIBLE
verifier, proche, q = ad.verifier, ad.proche, ad.q
A, F = 6378137.0, 1 / 298.257223563
E2 = F * (2 - F)


def ecef(lat, lon, h):
    n = A / math.sqrt(1 - E2 * math.sin(lat) ** 2)
    return ((n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - E2) + h) * math.sin(lat))


def monter(xyz, dh):
    """Le point à `dh` mètres au-dessus de `xyz`, à la verticale de l'ellipsoïde."""
    x, y, z = xyz
    r, bas, haut = math.hypot(x, y), -math.pi / 2, math.pi / 2
    for _ in range(200):
        p = (bas + haut) / 2
        n = A / math.sqrt(1 - E2 * math.sin(p) ** 2)
        if (z + E2 * n * math.sin(p)) * math.cos(p) > r * math.sin(p):
            bas = p
        else:
            haut = p
    h = r * math.cos(p) + z * math.sin(p) - A * math.sqrt(1 - E2 * math.sin(p) ** 2)
    return ecef(p, math.atan2(y, x), h + dh)


def http(port, chemin, jeton, corps=None, entetes=None):
    r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', data=corps,
                               headers={'Authorization': f'Bearer {jeton}', **(entetes or {})})
    try:
        with urllib.request.urlopen(r, timeout=60) as f:
            return f.status, f.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def statut_relais(base_url):
    return q(base_url, 'SELECT COALESCE(status, \'\') FROM transform_rules WHERE id = 1')


def attendre(fct, delai):
    t0 = time.time()
    while time.time() - t0 < delai:
        v = fct()
        if v:
            return v
        time.sleep(0.5)
    return None


def alerte_ouverte(base_url):
    return q(base_url, f"SELECT message FROM alerts WHERE key = 'transform:{CIBLE}' AND resolved_at IS NULL")


def main():
    ap = argparse.ArgumentParser()
    for o in ('--c', '--poller', '--transform', '--faux-caster', '--gnss'):
        ap.add_argument(o, required=True)
    a = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-point-ref-'))
    print(f'dossier de l\'essai : {racine}')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE adopt')
    fc, mapi_port = ad.demarrer_faux_mapi(Path(a.faux_caster).resolve(), racine / 'mapi', racine / 'mapi.log')
    ntrip = ad.FauxNtrip(ad.R0)
    (racine / 'caster').mkdir()
    extra = {'ADMIN_PASSWORD': ad.ADMIN, 'CASTER_ADM_PORT': str(mapi_port), 'CASTER_PORT': str(ntrip.port),
             'CASTER_CONFIG_DIR': str(racine / 'caster'), 'MAPI_PASSWORD': 'mapi-factice', 'MH_LOG': 'info',
             'HUB_ARCHIVE_DAYS': '30'}
    pile = ad.Pile(a, base_url, socle.url_pour(base_url, 'adopt'), racine, extra, 'hub')
    verifier(pile.demarrer(), 'le hub démarre')
    port = pile.h.port
    jeton = ad.connexion(port)
    verifier(bool(jeton), 'connexion de l\'administrateur')

    # --- P1 : repère au sol sans hauteur : le relais refuse, le dit, et ne publie rien.
    print('== P1 : référence au repère au sol, hauteur d\'antenne inconnue')
    ad.preparer_base(base_url)
    q(base_url, f"UPDATE bases SET ref_point = 'marker', arp_height_m = NULL WHERE mountpoint = '{MP}'")
    q(base_url, "INSERT INTO transform_rules (id, name, source_mount, target_mount, rules, enabled, target_password) "
                f"VALUES (1, 'essai', '{MP}', '{CIBLE}', '{{\"position_from_reference\": true}}', true, 'mdp-cible')")
    pile.lancer_transform()
    st = attendre(lambda: 'repère au sol' in statut_relais(base_url) and statut_relais(base_url), 40)
    verifier(bool(st) and st.startswith('en attente') and "hauteur d'antenne inconnue" in st,
             f'P1 : le statut du relais dit le refus ({st or statut_relais(base_url)})')
    time.sleep(5)
    d = ntrip.derniere_1005()
    verifier(d is None and not ntrip.publications(), f'P1 : aucune 1005 publiée (dernière : {d and d[1]})')
    verifier('repère au sol' in alerte_ouverte(base_url), 'P1 : alerte ouverte sur le relais')

    # --- P2 : hauteur donnée par l'API : 1005 à l'ARP, alerte close.
    print('== P2 : hauteur de l\'ARP renseignée (1,50 m)')
    s, _ = requete(port, 'PATCH', f'/api/v1/bases/{MP}', {'arp_height_m': 1.5}, jeton=jeton)
    arp = monter(ad.R0, 1.5)
    t = ad.attendre_relais_a(ntrip, arp, 60)
    verifier(s == 200 and t is not None, f'P2 : 1005 publiée = ARP, 1,50 m au-dessus du repère ({t} s, '
             f'{(ntrip.derniere_1005() or [0, None])[1]})')
    verifier(attendre(lambda: not alerte_ouverte(base_url), 15) is True, 'P2 : alerte close')

    # --- P3 : hauteur retirée pendant que le relais tourne : la dernière position valable reste.
    print('== P3 : hauteur retirée, puis changée, relais en marche')
    pubs = len(ntrip.publications())
    q(base_url, f"UPDATE bases SET arp_height_m = NULL WHERE mountpoint = '{MP}'")
    st = attendre(lambda: 'dernière position valable' in statut_relais(base_url) and statut_relais(base_url), 20)
    verifier(bool(st) and "hauteur d'antenne inconnue" in st, f'P3 : statut honnête ({st or statut_relais(base_url)})')
    t0 = time.time()
    time.sleep(8)
    d = ntrip.derniere_1005(apres=t0)
    verifier(d and proche(d[1], arp), f'P3 : l\'ARP déjà diffusé reste diffusé ({d and d[1]})')
    verifier('repère au sol' in alerte_ouverte(base_url), 'P3 : alerte ouverte')
    q(base_url, f"UPDATE bases SET arp_height_m = 2.0 WHERE mountpoint = '{MP}'")
    t = ad.attendre_relais_a(ntrip, monter(ad.R0, 2.0), 30)
    verifier(t is not None and len(ntrip.publications()) == pubs, f'P3 : hauteur 2,00 m prise sans coupure ({t} s)')
    verifier(attendre(lambda: not alerte_ouverte(base_url), 15) is True, 'P3 : alerte close')

    # --- P4 : adoption PPP. Moyenne à l'antenne, référence au repère au sol : refusée.
    print('== P4 : adoption de la moyenne PPP, référence au repère au sol')
    sans = ("antenne sans modèle ANTEX : solutions au centre de phase, référence au repère au sol (écart vertical de "
            "quelques cm possible)")
    q(base_url, f"UPDATE base_ppp_state SET feed = jsonb_build_object('point', '{sans}') WHERE mountpoint = '{MP}'")
    e0 = ad.etat(base_url)
    r = ad.adopter(port, jeton, cle='point-p4')
    msg = str((r.get('corps') or {}).get('error'))
    verifier(r['statut'] == 409 and "hauteur d'antenne" in msg, f'P4 : refusée ({r["statut"]} : {msg})')
    verifier(ad.etat(base_url) == e0, 'P4 : rien de changé')
    q(base_url, "UPDATE base_ppp_state SET feed = jsonb_build_object('point', "
                f"'solutions exprimées au repère au sol de la référence') WHERE mountpoint = '{MP}'")
    r = ad.adopter(port, jeton, cle='point-p4b')
    f = (r.get('corps') or {}).get('adoption') or {}
    verifier(r['statut'] == 200 and f.get('point') == 'marker', f'P4 : moyenne au repère au sol adoptée ({r["statut"]})')
    dt, fv = ad.attendre_etat(port, jeton, f.get('id'), 'diffusee_verifiee', 90)
    lu = ((fv or {}).get('relais') or [{}])[0].get('lu')
    verifier(dt is not None and proche(lu, monter(ad.R1, 2.0)),
             f'P4 : diffusée et vérifiée à l\'ARP, 2,00 m au-dessus du repère adopté ({dt} s, {lu})')
    q(base_url, f"UPDATE bases SET arp_height_m = NULL, ref_x = ref_x + 0.01 WHERE mountpoint = '{MP}'")
    r = ad.adopter(port, jeton, cle='point-p4c')
    f = (r.get('corps') or {}).get('adoption') or {}
    fa = attendre(lambda: (ad.fiche_par_id(port, jeton, f.get('id')) or {}).get('detail'), 60)
    verifier(r['statut'] == 200 and fa and "hauteur d'antenne inconnue" in fa,
             f'P4 : sans hauteur, l\'adoption reste en attente avec sa cause ({fa})')

    # --- P4b : correction automatique de la surveillance : même règle.
    print('== P4b : correction automatique d\'une base déplacée, référence au repère au sol')
    q(base_url, 'UPDATE watch_config SET enabled = true, auto_correct = true, correct_after_h = 1 WHERE id = 1')
    # Des bases saines autour : deux bases déplacées sur trois seraient un mode commun, jamais corrigé.
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon) SELECT 'SAINE' || g, 'local', 'active', 43.6, 1.48 "
                "FROM generate_series(1, 20) g")
    for mp, point in (('SURV1', sans), ('SURV2', 'solutions exprimées au repère au sol de la référence')):
        q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point) "
                    f"VALUES ('{mp}', 'local', 'active', 43.6, 1.48, {ad.R0[0]}, {ad.R0[1]}, {ad.R0[2]}, 'levé', 'ETRF2000', 'marker')")
        q(base_url, f"UPDATE bases SET state = 'degraded' WHERE mountpoint = '{mp}'")
        q(base_url, "INSERT INTO base_ppp_state (mountpoint, status, at, mean_x, mean_y, mean_z, mean_n, feed) VALUES "
                    f"('{mp}', 'fixed', now(), {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, 100, jsonb_build_object('point', '{point}'))")
        q(base_url, "INSERT INTO base_ppp (mountpoint, at, x, y, z, fixed, de, dn, du, sigma_u, n_sat) SELECT "
                    f"'{mp}', now() - make_interval(secs => g), {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, true, 0.3, 0, 0, 0.01, 20 "
                    "FROM generate_series(1, 20) g")
        q(base_url, "INSERT INTO base_watch (mountpoint, verdict, confidence, summary, evidence, since, last_action, action_at, prior_state) "
                    f"VALUES ('{mp}', 'moved', 0.95, '', '{{}}', now() - interval '10 hours', 'degraded', now() - interval '10 hours', "
                    "'active') ON CONFLICT (mountpoint) DO UPDATE SET verdict = 'moved', since = now() - interval '10 hours', "
                    "last_action = 'degraded', prior_state = 'active'")
    src = lambda mp: q(base_url, f"SELECT ref_source FROM bases WHERE mountpoint = '{mp}'")  # noqa: E731
    ok = attendre(lambda: src('SURV2') == 'auto-PPP', 150)
    verifier(ok, f'P4b : témoin corrigé, moyenne et référence au repère au sol ({src("SURV2")})')
    verifier(src('SURV1') == 'levé', f'P4b : position de l\'antenne non enregistrée comme repère au sol ({src("SURV1")})')

    # --- P5 : retour à la position de la 1005 : ce n'est plus le repère au sol.
    print('== P5 : référence remise à la 1005 de la base')
    q(base_url, f"DELETE FROM base_positions WHERE mountpoint = '{MP}' AND source = 'rtcm1005'")
    q(base_url, "INSERT INTO base_positions (mountpoint, source, x, y, z, lat, lon, h) VALUES "
                f"('{MP}', 'rtcm1005', {ad.R0[0]}, {ad.R0[1]}, {ad.R0[2]}, 43.6, 1.48, 100)")
    q(base_url, f"UPDATE bases SET arp_height_m = 2.0 WHERE mountpoint = '{MP}'")
    s, _ = requete(port, 'PATCH', f'/api/v1/bases/{MP}', {'reset_reference': True}, jeton=jeton)
    p = q(base_url, f"SELECT COALESCE(ref_point, 'NULL') FROM bases WHERE mountpoint = '{MP}'")
    t = ad.attendre_relais_a(ntrip, ad.R0, 30)
    verifier(s == 200 and p == 'NULL' and t is not None, f'P5 : 1005 = position de la base, hauteur non ajoutée ({p}, {t} s)')
    rc = pile.arreter_transform()
    verifier(rc == 0, f'relais arrêté proprement ({rc})')

    # --- P6 : RINEX et PPK.
    print('== P6 : RINEX et PPK (observations simulées)')
    vrai = (4511611.51887119, 236443.54069182766, 4487560.540900275)
    repere = monter(vrai, -1.5)
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point, "
                f"arp_height_m) VALUES ('CT01', 'local', 'active', 45.0, 3.0, {repere[0]!r}, {repere[1]!r}, {repere[2]!r}, "
                "'levé', 'ITRF2020', 'marker', 1.5)")
    t0 = (int(time.time()) // 3600 - 3) * 3600
    ref_sim = str((int(time.time()) // 86400 - 1) * 86400)
    gnss = str(Path(a.gnss).resolve())
    env = {'ASAN_OPTIONS': 'detect_leaks=1'}
    subprocess.run([gnss, 'archive', str(racine / 'hub' / 'archive'), 'CT01', str(t0), '1800', '1', '7', '1', '45.0', '3.0',
                    '300.0', '0', ref_sim], check=True, timeout=600, env=env)
    subprocess.run([gnss, 'rover', str(racine / 'rover.rtcm3'), str(t0 + 600), '60', '1', '7', '9', '45.0005', '3.0', '302.0',
                    '0', '0', ref_sim], check=True, timeout=600, env=env)
    iso = lambda s: datetime.datetime.fromtimestamp(s, datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')  # noqa: E731
    periode = 60

    def rinex(quoi):
        nonlocal periode
        periode += 60  # autre période : le produit précédent est gardé en mémoire par le hub
        ch = f'/api/v1/bases/CT01/rinex?from_utc={iso(t0 + 60)}&to_utc={iso(t0 + 60 + periode)}&interval_s=30'
        _, recu = http(port, ch, jeton)
        _, obs = http(port, ch + '&kind=obs', jeton)
        ref = (json.loads(recu) or {}).get('reference') or {}
        texte = gzip.decompress(obs).decode() if obs[:2] == b'\x1f\x8b' else obs.decode(errors='replace')
        approx = [l for l in texte.splitlines()[:60] if 'APPROX POSITION' in l]
        print(f'  {quoi} : {json.dumps(ref, ensure_ascii=False)} | {approx}')
        return ref, ([float(v) for v in approx[0][:42].split()] if approx else None)

    ref, approx = rinex('repère au sol, 1,50 m')
    xyz = [ref.get(k) for k in ('x_m', 'y_m', 'z_m')]
    verifier(ref.get('point') == 'ARP' and None not in xyz and proche(xyz, vrai, 1e-4),
             'P6 : RINEX, repère au sol ramené à l\'ARP dans le reçu')
    verifier(approx and proche(approx, vrai, 1e-3), 'P6 : RINEX, APPROX POSITION à l\'ARP')
    s, js = requete(port, 'POST', '/api/v1/rover/devices', {'name': 'essai'}, jeton=jeton)
    rv = (js or {}).get('token', '')
    verifier(s == 201 and bool(rv), 'P6 : appareil d\'essai')

    def ppk():
        _, b = http(port, '/api/v1/rover/ppk?mountpoint=CT01', rv, (racine / 'rover.rtcm3').read_bytes(),
                    {'Content-Type': 'application/octet-stream', 'Idempotency-Key': str(uuid.uuid4())})
        ident = (json.loads(b) or {}).get('job_id')
        return attendre(lambda: (lambda l: l if l and l.split('|', 1)[0] in ('done', 'partial', 'failed') else None)(
            q(base_url, "SELECT state || '|' || COALESCE(error, '') || '|' || COALESCE(summary->>'reference', '{}') "
                        f"FROM ppk_jobs WHERE id = '{ident}'")), 120) or '||{}'

    etat_, err, rj = ppk().split('|', 2)
    ref = json.loads(rj)
    verifier(etat_ in ('done', 'partial') and ref.get('point') == 'ARP'
             and proche([ref.get(k, 0) for k in ('x_m', 'y_m', 'z_m')], vrai, 1e-4),
             f'P6 : PPK calculé avec la base à l\'ARP ({etat_} {err} {rj})')
    q(base_url, "UPDATE bases SET arp_height_m = NULL WHERE mountpoint = 'CT01'")
    ref, approx = rinex('repère au sol, hauteur inconnue')
    verifier(ref.get('point') == 'marker' and ref.get('x_m', 0) is None and "hauteur d'antenne inconnue" in str(ref.get('note'))
             and (not approx or approx == [0.0, 0.0, 0.0]),
             'P6 : RINEX, sans hauteur : aucune coordonnée, raison dans la note')
    etat_, err, _ = ppk().split('|', 2)
    verifier(etat_ == 'failed' and "hauteur d'antenne inconnue" in err, f'P6 : PPK refusé sans hauteur ({etat_} {err})')
    q(base_url, f"UPDATE bases SET ref_x = {vrai[0]!r}, ref_y = {vrai[1]!r}, ref_z = {vrai[2]!r}, ref_point = 'apc_l1' "
                "WHERE mountpoint = 'CT01'")
    ref, _ = rinex('centre de phase L1')
    verifier(ref.get('point') == 'apc_l1' and 'centre de phase L1' in str(ref.get('note')), 'P6 : RINEX annonce le centre de phase')
    etat_, err, rj = ppk().split('|', 2)
    verifier(etat_ in ('done', 'partial') and json.loads(rj).get('point') == 'apc_l1', f'P6 : PPK annonce le centre de phase ({etat_} {err})')

    rcs = pile.arreter()
    fc.terminate()
    fc.wait(timeout=10)
    ntrip.fermer()
    verifier(rcs.get('hub') == 0 and rcs.get('poller') == 0, f'arrêt propre ({rcs})')
    tout = ''.join(p.read_text(errors='replace') for p in sorted(racine.glob('**/*.log')) if p.name != 'mapi.log')
    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
        verifier(m not in tout, f'aucun rapport « {m} » dans les journaux')
    print(f'{len(ad.ECHECS)} échec(s)')
    if not ad.ECHECS:
        shutil.rmtree(racine, ignore_errors=True)  # gardé en cas d'échec, pour les journaux
    return 1 if ad.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
