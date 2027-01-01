#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Position calculée par la Station (contrat docs/contrat-api/24-position-calculee.md), PROPRE AU
HUB C, de bout en bout : hub C (assainisseurs) sur une base jetable, 127.0.0.1 seulement, jetons de
station émis par le hub. Les lignes de base avec les voisines sont écrites dans la base d'essai
(vecteurs exacts). Les cas sont ceux du contrat ; le dixième de cas attend le contrôle (10 minutes)
en reculant la date de réception.

Lancé par « make essai-position-calculee » sous tools/base_jetable.sh.
"""
import argparse
import http.server
import json
import os
import subprocess
import sys
import time
import tempfile
import threading
import uuid
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
URL = '/api/v1/station/computed-position'
ECHECS = []
# Position fictive et deux voisines à quelques kilomètres (ECEF, mètres).
ICI = (4231162.779, -332746.923, 4745130.681)
VOISINES = {'PCN': (4228162.779, -332000.0, 4747830.0), 'PCS': (4234162.779, -333500.0, 4742400.0)}


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def corps(mp, calcul, **plus):
    c = {'mountpoint': mp, 'kind': 'applied', 'computation_id': calcul, 'applied_at_utc': '2026-12-28T09:00:00Z',
         'retained': True, 'point': 'arp', 'ref_frame': 'ITRF2020', 'ecef_m': list(ICI), 'epoch_year': 2026.99,
         'observed_day': '2026-12-26', 'duration_h': 24.0, 'sigma_enu_m': [0.002, 0.002, 0.005],
         'products': 'rapid', 'verdict': 'ok', 'reasons': [],
         'pride': {'status': 'agreed', 'reason': None, 'horizontal_m': 0.003, 'up_m': 0.004},
         'antenna': {'igs_type': 'TRM57971.00', 'radome': 'NONE', 'arp_height_m': 2.043},
         'from_broadcast': None, 'series': None, 'software_version': '1.0.0'}
    c.update(plus)
    return c


def surveillance(mp, calcul, etat, **plus):
    return corps(mp, calcul, kind='monitoring', applied_at_utc=None,
                 from_broadcast={'horizontal_m': 0.02, 'up_m': 0.0}, series={'days': 7, 'state': etat}, **plus)


SANS_AVIS = {'status': 'not_checked', 'reason': 'threshold_unproven', 'horizontal_m': 0.003, 'up_m': 0.004}


def tour_equitable(h, q, poller, racine, n=60):
    """Des envois plus anciens qui attendent leurs mesures ne bloquent pas les suivants (tâche de la minute)."""
    for mp in ('ATTE', 'TOUR'):
        q("INSERT INTO bases (mountpoint, origin, state, ref_x, ref_y, ref_z, ref_frame) VALUES"
          f" ('{mp}', 'local', 'active', {ICI[0]}, {ICI[1]}, {ICI[2]}, 'ITRF2020')")
        q(f"INSERT INTO base_rtk_links (mountpoint, reference, baseline_km, status) VALUES ('{mp}', 'PCN', 4.2, 'ok')")
    p = VOISINES['PCN']
    for _ in range(3):
        q("INSERT INTO base_rtk (mountpoint, reference, fixed, sigma_u, x, y, z, ref_x, ref_y, ref_z, at) VALUES"
          f" ('TOUR', 'PCN', true, 0.005, {ICI[0]}, {ICI[1]}, {ICI[2]}, {p[0]}, {p[1]}, {p[2]}, now() + interval '3 minutes')")
    insertion = ("INSERT INTO station_computed_positions (mountpoint, idem_key, body_sha256, computation_id, kind, data,"
                 " check_state, received_at) SELECT '{mp}', 'k' || i, 'x', 'c' || i, 'applied', '{data}'::jsonb, 'pending',"
                 " now() - interval '{age} minutes' FROM generate_series(1, {n}) i")
    q(insertion.format(mp='ATTE', data=json.dumps(corps('ATTE', 'c')), age=60, n=n))
    q(insertion.format(mp='TOUR', data=json.dumps(corps('TOUR', 'c')), age=11, n=1))
    journal = (racine / 'poller.log').open('wb')
    p = subprocess.Popen([str(poller)], env=h.env_hubctl, cwd=racine, stdout=journal, stderr=subprocess.STDOUT)
    try:
        fin = time.time() + 200
        etat = ''
        while time.time() < fin and p.poll() is None:
            etat = q("SELECT check_state FROM station_computed_positions WHERE mountpoint = 'TOUR'")
            if etat != 'pending':
                break
            time.sleep(1)
        verifier(etat not in ('', 'pending'), f'tour équitable : le dernier envoi est contrôlé ({etat})')
    finally:
        p.terminate()
        p.wait(timeout=30)
        journal.close()
    texte = (racine / 'poller.log').read_text(errors='replace')
    verifier('runtime error:' not in texte and 'AddressSanitizer' not in texte, 'mh-poller : aucun rapport')


def alerte_et_surveillance(h, q, poller, racine, admin):
    """L'alerte ouverte par un calcul de la Station reste ouverte quand la surveillance passe sans rien voir ;
    la surveillance la reprend si elle juge elle-même la base déplacée ; le propriétaire la reçoit une fois,
    et seulement si « notify_owner » est allumé."""
    recus = []

    class Crochet(http.server.BaseHTTPRequestHandler):
        def do_POST(self):  # noqa: N802
            recus.append(json.loads(self.rfile.read(int(self.headers.get('Content-Length') or 0))).get('text', ''))
            self.send_response(200)
            self.send_header('Content-Length', '0')
            self.end_headers()

        def log_message(self, *a):
            pass

    serveur = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Crochet)
    threading.Thread(target=serveur.serve_forever, daemon=True).start()
    q("INSERT INTO users (username, password_hash, role, webhook_url) VALUES"
      f" ('proprio.position', 'x', 'owner', 'http://127.0.0.1:{serveur.server_address[1]}/proprietaire')")
    q("UPDATE watch_config SET enabled = true, notify_owner = true WHERE id = 1")
    jetons = {}
    for mp in ('OWNA', 'OWNB'):
        q("INSERT INTO bases (mountpoint, origin, state, ref_x, ref_y, ref_z, ref_frame, last_seen_at, owner_id) VALUES"
          f" ('{mp}', 'local', 'active', {ICI[0]}, {ICI[1]}, {ICI[2]}, 'ITRF2020', now(),"
          " (SELECT id FROM users WHERE username = 'proprio.position'))")
        for v, p in VOISINES.items():
            q(f"INSERT INTO base_rtk_links (mountpoint, reference, baseline_km, status) VALUES ('{mp}', '{v}', 4.2, 'ok')")
            for _ in range(3):
                q("INSERT INTO base_rtk (mountpoint, reference, fixed, sigma_u, x, y, z, ref_x, ref_y, ref_z, at) VALUES"
                  f" ('{mp}', '{v}', true, 0.005, {ICI[0]}, {ICI[1]}, {ICI[2]}, {p[0]}, {p[1]}, {p[2]},"
                  " now() + interval '20 minutes')")
        st, js = requete(h.port, 'POST', f'/api/v1/bases/{mp}/station-tokens',
                         {'scopes': ['status:read', 'reference:declare']}, jeton=admin)
        jetons[mp] = (js or {}).get('token', '')

    def envoyer(mp, calcul, ecart):
        st, js = requete(h.port, 'POST', URL, corps(mp, calcul, ecef_m=[ICI[0] + ecart, ICI[1], ICI[2]]),
                         jeton=jetons[mp], entetes={'Idempotency-Key': str(uuid.uuid4())})
        verifier(st == 201, f'envoi accepté ({mp}, {calcul}, {st})')
        q(f"UPDATE station_computed_positions SET received_at = now() - interval '11 minutes'"
          f" WHERE mountpoint = '{mp}' AND computation_id = '{calcul}'")

    ouverte = lambda mp: q(  # noqa: E731
        f"SELECT COALESCE(data->>'origine', 'surveillance') FROM alerts WHERE key = 'watch:moved:{mp}' AND resolved_at IS NULL")

    def attendre(cond, delai=200):
        fin = time.time() + delai
        while time.time() < fin and not cond():
            q("UPDATE bases SET last_seen_at = now() WHERE mountpoint IN ('OWNA', 'OWNB')")
            time.sleep(2)
        return cond()

    def passage(mp):
        """Attend un passage de la surveillance fait après maintenant sur cette base."""
        depuis = q('SELECT now()')
        return attendre(lambda: q(f"SELECT count(*) FROM base_watch WHERE mountpoint = '{mp}' AND updated_at > '{depuis}'") == '1')

    envoyer('OWNA', 'faux', 0.10)
    journal = (racine / 'poller-surveillance.log').open('wb')
    p = subprocess.Popen([str(poller)], env=dict(h.env_hubctl, ALERT_WEBHOOK_PRIVE='1'), cwd=racine,
                         stdout=journal, stderr=subprocess.STDOUT)
    try:
        verifier(attendre(lambda: ouverte('OWNA') == 'station'), 'écart du calcul : alerte ouverte pour la Station')
        verifier(passage('OWNA'), 'la surveillance est passée')
        verdict = q("SELECT verdict FROM base_watch WHERE mountpoint = 'OWNA'")
        verifier(verdict not in ('moved', 'uncertain') and ouverte('OWNA') == 'station',
                 f'surveillance sans déplacement vu ({verdict}) : alerte de la Station toujours ouverte')
        verifier(attendre(lambda: any('OWNA' in t for t in recus), 60), 'propriétaire prévenu (notify_owner allumé)')
        time.sleep(25)
        verifier(sum('OWNA' in t for t in recus) == 1, f'prévenu une seule fois ({len(recus)})')
        q('UPDATE watch_config SET notify_owner = false WHERE id = 1')
        envoyer('OWNB', 'faux', 0.10)
        verifier(attendre(lambda: ouverte('OWNB') == 'station'), 'seconde base : alerte ouverte')
        time.sleep(25)
        verifier(not any('OWNB' in t for t in recus), 'notify_owner éteint : rien au propriétaire')
        envoyer('OWNB', 'juste', 0.0)
        requete(h.port, 'GET', URL, jeton=jetons['OWNB'])
        verifier(ouverte('OWNB') == '', 'position en accord : alerte de la Station fermée')
        q("INSERT INTO base_network (mountpoint, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs,"
          f" component_size, identifiable) VALUES ('OWNA', 'moved', 0.2, 0, 0, {ICI[0] + 0.2}, {ICI[1]}, {ICI[2]},"
          " 0.1, 3, 50, 4, true)")
        verifier(attendre(lambda: ouverte('OWNA') == 'surveillance'), 'la surveillance reprend l\'alerte')
        envoyer('OWNA', 'juste', 0.0)
        requete(h.port, 'GET', URL, jeton=jetons['OWNA'])
        verifier(q("SELECT check_state FROM station_computed_positions WHERE mountpoint = 'OWNA' AND computation_id = 'juste'")
                 != 'pending' and ouverte('OWNA') == 'surveillance', 'reprise : la Station ne la ferme plus')
    finally:
        p.terminate()
        p.wait(timeout=30)
        journal.close()
        serveur.shutdown()


def jouer(binaire, base_url, racine, eprouve, poller):
    nom = 'essai_position_' + ('eprouve' if eprouve else 'sans_fichier')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {nom}')
    q = lambda sql: socle.psql(base_url, nom, sql)  # noqa: E731
    extra = {'ADMIN_PASSWORD': ADMIN}
    if eprouve:
        seuils = racine / 'seuils.json'
        seuils.write_text(json.dumps({'version': 1, 'eprouve': True, 'mouvement_eprouve': True,
                                      'voisines': {'jusqu_a_km': 30, 'mm': [10, 20], 'voisines_min': 2}}))
        extra['MH_SEUILS_SURVEILLANCE'] = str(seuils)
    h = socle.Hub(binaire, base_url, nom, racine / nom, extra)
    try:
        verifier(h.attendre(), 'le hub démarre (%s)' % nom)
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = (js or {}).get('token', '')
        tous = ['QVNT', 'SEUL', 'DOUT', 'MMAT'] + list(VOISINES)
        for mp in tous:
            p = VOISINES.get(mp, ICI)
            q("INSERT INTO bases (mountpoint, origin, state, ref_x, ref_y, ref_z, ref_frame) VALUES"
              f" ('{mp}', 'local', 'active', {p[0]}, {p[1]}, {p[2]}, 'ITRF2020')")

        def lignes(base, voisine, sens):
            p = VOISINES[voisine]
            mobile, ref = (base, voisine) if sens else (voisine, base)
            x, r = (ICI, p) if sens else (p, ICI)
            q("INSERT INTO base_rtk_links (mountpoint, reference, baseline_km, status) VALUES"
              f" ('{mobile}', '{ref}', 4.2, 'ok')")
            for _ in range(3):
                q("INSERT INTO base_rtk (mountpoint, reference, fixed, sigma_u, x, y, z, ref_x, ref_y, ref_z) VALUES"
                  f" ('{mobile}', '{ref}', true, 0.005, {x[0]}, {x[1]}, {x[2]}, {r[0]}, {r[1]}, {r[2]})")

        # Les deux sens d'une ligne de base : la base en mobile, puis en référence.
        for base in ('QVNT', 'MMAT'):
            lignes(base, 'PCN', True)
            lignes(base, 'PCS', False)
        lignes('DOUT', 'PCN', True)

        def jeton(mp, portees):
            st, js = requete(h.port, 'POST', f'/api/v1/bases/{mp}/station-tokens', {'scopes': portees}, jeton=admin)
            verifier(st == 200, f'jeton de {mp} ({st})')
            return (js or {}).get('token', '')

        t = {mp: jeton(mp, ['status:read', 'reference:declare']) for mp in ('QVNT', 'SEUL', 'DOUT', 'MMAT')}
        lecture = jeton('QVNT', ['status:read'])

        def envoyer(mp, c, cle=None, j=None):
            return requete(h.port, 'POST', URL, c, jeton=j or t[mp],
                           entetes={'Idempotency-Key': cle or str(uuid.uuid4())})

        def controle(mp):
            q(f"UPDATE station_computed_positions SET received_at = now() - interval '11 minutes'"
              f" WHERE mountpoint = '{mp}' AND check_state = 'pending'")
            st, js = requete(h.port, 'GET', URL, jeton=t[mp])
            verifier(st == 200, f'contrôle lu ({mp}, {st})')
            return js or {}

        alerte = lambda mp: q(  # noqa: E731
            f"SELECT count(*) FROM alerts WHERE key = 'watch:moved:{mp}' AND resolved_at IS NULL AND level = 'warning'")
        reference = lambda: q("SELECT ref_x, ref_y, ref_z, state FROM bases WHERE mountpoint = 'QVNT'")  # noqa: E731
        avant = reference()

        st, js = requete(h.port, 'GET', URL, jeton=t['QVNT'])
        verifier(st == 200 and js.get('check', 1) is None, f'rien envoyé : check nul ({st} {js})')
        # 1 et 2 : envoi, rejeu, même clé avec un autre contenu.
        cle = str(uuid.uuid4())
        st, js = envoyer('QVNT', corps('QVNT', 'calc-1'), cle)
        verifier(st == 201 and js.get('accepted') is True and js.get('check') == 'pending', f'envoi accepté ({st} {js})')
        st, _ = envoyer('QVNT', corps('QVNT', 'calc-1'), cle)
        verifier(st == 201 and q('SELECT count(*) FROM station_computed_positions') == '1', 'rejeu : une seule ligne')
        st, js = envoyer('QVNT', corps('QVNT', 'calc-1', ecef_m=[ICI[0] + 1, ICI[1], ICI[2]]), cle)
        verifier(st == 422 and js.get('code') == 'idempotency_key_reused', f'clé réutilisée ({st} {js})')
        # 3 et 4 : refus, rien de noté.
        for c, quoi in ((dict(corps('QVNT', 'x'), extra=1), 'champ en trop'), (corps('QVNT', 'x', duration_h=11), '11 h'),
                        (corps('QVNT', 'x', kind='autre'), 'kind inconnu'),
                        (corps('QVNT', 'x', retained=False, ecef_m=None, sigma_enu_m=None), 'applied non retenu')):
            st, js = envoyer('QVNT', c)
            verifier(st == 422, f'refusé : {quoi} ({st} {js})')
        st, js = envoyer('QVNT', corps('QVNT', 'x'), j=lecture)
        verifier(st == 403 and js.get('code') == 'scope_missing', f'portée absente ({st})')
        st, js = envoyer('QVNT', corps('SEUL', 'x'))
        verifier(st == 403 and js.get('code') == 'payload_identity', f'autre montage ({st})')
        verifier(q('SELECT count(*) FROM station_computed_positions') == '1', 'les refus ne notent rien')
        st, js = requete(h.port, 'GET', URL, jeton=t['QVNT'])
        verifier(js.get('check') == 'pending', f'en attente avant dix minutes ({js})')
        # 5 : deux voisines sûres.
        js = controle('QVNT')
        attendu = 'agrees' if eprouve else 'measured'
        verifier(js.get('check') == attendu and js.get('neighbours_used') == 2 and js.get('horizontal_m', 1) < 0.002
                 and abs(js.get('up_m', 1)) < 0.002 and 'ecef_m' not in js, f'position juste : {attendu} ({js})')
        st, _ = envoyer('QVNT', corps('QVNT', 'calc-2', ecef_m=[ICI[0] + 0.07, ICI[1], ICI[2] + 0.07]))
        js = controle('QVNT')
        attendu = 'disagrees' if eprouve else 'measured'
        verifier(js.get('check') == attendu and js.get('horizontal_m', 0) + abs(js.get('up_m', 0)) > 0.08,
                 f'position fausse de 10 cm : {attendu} ({js})')
        verifier(alerte('QVNT') == ('1' if eprouve else '0'), 'alerte orange seulement si le seuil est éprouvé')
        verifier(reference() == avant, 'aucune référence ni aucun état changé')
        # Une seule alerte : la Station signale ensuite un déplacement sur la même base.
        st, _ = envoyer('QVNT', surveillance('QVNT', 'jour-1', 'moved_suspected'))
        verifier(st == 201 and alerte('QVNT') == ('1' if eprouve else '0'), 'une seule alerte pour un même mouvement')
        st, _ = envoyer('MMAT', surveillance('MMAT', 'jour-1', 'moved_suspected'))
        verifier(alerte('MMAT') == ('1' if eprouve else '0'), 'surveillance : alerte selon le seuil éprouvé')
        verifier(q("SELECT state FROM bases WHERE mountpoint = 'MMAT'") == 'active', 'ni quarantaine ni retrait')
        st, _ = envoyer('MMAT', surveillance('MMAT', 'jour-2', 'stable'))
        verifier(alerte('MMAT') == '0', 'suite redevenue stable : alerte de la Station close')
        # 6 : sans voisine, voisine douteuse.
        envoyer('SEUL', corps('SEUL', 'calc-1'))
        js = controle('SEUL')
        verifier(js.get('check') == 'not_checkable' and js.get('reason') == 'no_neighbour', f'sans voisine ({js})')
        q("UPDATE bases SET state = 'degraded' WHERE mountpoint = 'PCN'")
        envoyer('DOUT', corps('DOUT', 'calc-1'))
        js = controle('DOUT')
        verifier(js.get('check') == 'not_checkable' and js.get('reason') == 'neighbour_unverified', f'voisine douteuse ({js})')
        q("UPDATE bases SET state = 'active' WHERE mountpoint = 'PCN'")
        # 7 : la base diffuse autre chose que ce qui a été envoyé.
        q("INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES"
          f" ('MMAT', 'rtcm1005', {ICI[0] + 0.05}, {ICI[1]}, {ICI[2]})")
        envoyer('MMAT', corps('MMAT', 'calc-1'))
        js = controle('MMAT')
        verifier(js.get('check') == 'reference_mismatch', f'1005 différente ({js})')
        # 8 : non retenu, aucune coordonnée.
        st, js = envoyer('SEUL', surveillance('SEUL', 'jour-1', 'not_enough', retained=False, ecef_m=list(ICI),
                                              sigma_enu_m=None))
        verifier(st == 422, f'non retenu avec coordonnées refusé ({st})')
        st, _ = envoyer('SEUL', surveillance('SEUL', 'jour-1', 'not_enough', retained=False, ecef_m=None,
                                             sigma_enu_m=None))
        verifier(st == 201 and q("SELECT data->'ecef_m' FROM station_computed_positions WHERE mountpoint = 'SEUL'"
                                 " AND computation_id = 'jour-1'") == 'null', 'non retenu : aucune coordonnée gardée')
        # Même calcul renvoyé : 201, sans doublon.
        n = q('SELECT count(*) FROM station_computed_positions')
        st, _ = envoyer('SEUL', corps('SEUL', 'calc-1'))
        verifier(st == 201 and q('SELECT count(*) FROM station_computed_positions') == n, 'calcul connu : sans doublon')
        # 10 : septième envoi du jour.
        for i in range(10):
            st, js = envoyer('DOUT', corps('DOUT', f'suite-{i}'))
            if st != 201:
                break
        verifier(st == 429 and js.get('code') == 'rate_limited' and js.get('retry_after_s', 0) > 0
                 and q("SELECT count(*) FROM station_computed_positions WHERE mountpoint = 'DOUT'") == '6',
                 f'septième envoi : 429 ({st} {js})')
        # Équipe : sans coordonnée.
        st, js = requete(h.port, 'GET', '/api/v1/bases/QVNT/computed-positions', jeton=admin)
        verifier(st == 200 and len(js.get('items', [])) == 3 and 'ecef' not in json.dumps(js), f'liste de l\'équipe ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/computed-positions')
        verifier(st == 401, f'liste sans compte refusée ({st})')
        # Point de référence autre que l'ARP : la mesure n'est pas comparable.
        q("UPDATE bases SET ref_point = 'apc_l1' WHERE mountpoint = 'QVNT'")
        envoyer('QVNT', corps('QVNT', 'calc-apc'))
        js = controle('QVNT')
        verifier(js.get('check') == 'not_checkable' and js.get('reason') == 'frame_unsupported', f'point autre que l\'ARP ({js})')
        q("UPDATE bases SET ref_point = NULL WHERE mountpoint = 'QVNT'")
        # Second calcul sans avis : statut, motif et écarts rendus à l'équipe ; la carte ne dit ni accord ni vérifié.
        q("UPDATE bases SET antenna_real = NULL WHERE mountpoint = 'MMAT'")
        q("DELETE FROM base_positions WHERE mountpoint = 'MMAT'")
        q("DELETE FROM station_computed_positions WHERE mountpoint = 'MMAT'")
        envoyer('MMAT', corps('MMAT', 'avis', pride=SANS_AVIS))
        controle('MMAT')
        st, js = requete(h.port, 'GET', '/api/v1/bases/MMAT/computed-positions', jeton=admin)
        x = (js.get('items') or [{}])[0]
        verifier(x.get('pride') == 'not_checked' and x.get('pride_reason') == 'threshold_unproven'
                 and x.get('pride_horizontal_m') == 0.003 and x.get('pride_up_m') == 0.004, f'second calcul sans avis ({x})')
        if not eprouve:
            envoyer('MMAT', surveillance('MMAT', 'suivi', 'stable'))
            r = subprocess.run(['node', str(socle.DEPOT / 'scripts' / 'test-hub-vigie-position-calculee.cjs'),
                                f'http://127.0.0.1:{h.port}', ADMIN, 'MMAT'], cwd=socle.DEPOT, timeout=300)
            verifier(r.returncode == 0, 'carte de Vigie dans Chromium')
            tour_equitable(h, q, poller, racine)
        if eprouve:
            alerte_et_surveillance(h, q, poller, racine, admin)
        # Effacé avec la base.
        q("DELETE FROM bases WHERE mountpoint = 'SEUL'")
        verifier(q("SELECT count(*) FROM station_computed_positions WHERE mountpoint = 'SEUL'") == '0',
                 'effacé avec la base')
    finally:
        h.arreter()
        journal = h.texte()
        for mot in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            verifier(mot not in journal, f'journal du hub : aucun rapport « {mot} »')


def main():
    a = argparse.ArgumentParser()
    a.add_argument('--c', required=True)
    a.add_argument('--poller', required=True)
    args = a.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    for eprouve in (True, False):
        with tempfile.TemporaryDirectory(prefix='essai-position-') as d:
            jouer(Path(args.c).resolve(), base_url, Path(d), eprouve, Path(args.poller).resolve())
    print(f'essai_position_calculee : {len(ECHECS)} échec(s)')
    sys.exit(bool(ECHECS))


if __name__ == '__main__':
    main()
