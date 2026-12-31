#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Audit des pages Vigie « Bases » (bases.html, base.html#CODE) : chaque élément affiché ou cliquable
est essayé dans Chromium contre le vrai hub C, et ce qu'il affiche est comparé à la réponse de l'API
(scripts/audit-vigie-bases.cjs ; tableau des résultats : vigie/audit/bases.md).

Hub C (assainisseurs) sur une base jetable, sur 127.0.0.1, avec un faux caster local (API
d'administration : sources vivantes) et un faux serveur de courriel local ; rien ne sort de la
machine. Les bases, comptes, réglages et situations sont créés par l'API du hub ; ce que seuls une
Station ou le caster écrivent (trafic à la minute, contrôle qualité, ciel, version de la Station,
récepteur déclaré, sessions, ordres de mise à jour, versions publiées) est posé dans la base comme
le hub le ferait, pour vérifier que la page l'affiche tel que l'API le rend.

Appelé par tools/essai_vigie_ui.py (« make essai-vigie-ui ») ; les fonctions `verifier` et `node`
de l'appelant sont passées en paramètres.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
import essai_publication as publication  # noqa: E402
from essai_bases_vigie import FauxCaster, FauxSmtp  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
# Position de référence (ECEF, mètres) à Nantes, 52,3 m au-dessus de l'ellipsoïde : hauteur recalculée par le hub.
ECEF = (4338338.954, -117664.788, 4658328.331)


# Mouvement des bases (route /api/v1/bases-motion, protocole docs/hub-c/mouvement-bases-protocole.md) :
# positions du suivi PPP posées dans base_ppp comme le hub les écrit, 14 par jour UTC terminé, avec une
# vitesse CONNUE (plaque eurasienne, ITRF2014-PMM) et un petit bruit déterministe. AUD1 glisse en plus de
# 20 mm/an vers l'est (vue par ses voisines AUD2, AUP01 à AUP03, à moins de 150 km) ; AUD3 est seule
# (Bruxelles : comparée à la plaque) ; AUD4 n'a que 60 jours (historique trop court).
MOUVEMENT = (('AUD1', 47.2184, -1.5536, 180, 20.0), ('AUD2', 48.1173, -1.6778, 180, 0.0), ('AUP01', 47.50, -1.60, 180, 0.0),
             ('AUP02', 47.60, -1.20, 180, 0.0), ('AUP03', 47.30, -1.00, 180, 0.0), ('AUD3', 50.8467, 4.3525, 180, 0.0),
             ('AUD4', 48.8566, 2.3522, 60, 0.0))


def semer_mouvement(q):
    import math
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    mas = math.pi / 180 / 3600 / 1000
    w = (-0.085 * mas, -0.531 * mas, 0.770 * mas)  # EURA, Altamimi et al. 2017, table 1
    for k, (mp, lat, lon, jours, glisse) in enumerate(MOUVEMENT):
        la, lo = math.radians(lat), math.radians(lon)
        n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
        x = (n * math.cos(la) * math.cos(lo), n * math.cos(la) * math.sin(lo), n * (1 - e2) * math.sin(la))
        v = (w[1] * x[2] - w[2] * x[1], w[2] * x[0] - w[0] * x[2], w[0] * x[1] - w[1] * x[0])  # sans ORB
        ue = (-math.sin(lo), math.cos(lo), 0.0)
        un = (-math.sin(la) * math.cos(lo), -math.sin(la) * math.sin(lo), math.cos(la))
        ve = sum(p * r for p, r in zip(v, ue)) + glisse / 1000.0
        vn = sum(p * r for p, r in zip(v, un))
        # e, n (m) au jour d (jours avant aujourd'hui) : vitesse × temps + bruit de ±1,5 mm.
        e = f"({ve!r} * (-d / 365.25) + 0.0015 * sin(d * 1.3 + {k}))"
        nn = f"({vn!r} * (-d / 365.25) + 0.0015 * cos(d * 0.7 + {k}))"
        q("INSERT INTO base_ppp (mountpoint, at, n_sat, fixed, x, y, z)"
          f" SELECT '{mp}', date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - d * interval '1 day' + hh * interval '1 hour', 20, true,"
          + ", ".join(f"{x[i]!r} + {e} * {ue[i]!r} + {nn} * {un[i]!r}" for i in range(3))
          + f" FROM generate_series(1, {jours}) d, generate_series(0, 13) hh")


def semer(h, q, admin, verifier):
    """Comptes, bases et données de l'audit ; rend l'identifiant du propriétaire."""
    for nom, role, courriel in (('proprio', 'owner', 'proprio@exemple.invalid'), ('proprio2', 'owner', 'proprio2@exemple.invalid'),
                                ('sansbase', 'owner', None), ('equipe', 'operator', None), ('lecteur', 'viewer', None)):
        corps = {'username': nom, 'password': MDP, 'role': role}
        if courriel:
            corps['email'] = courriel
        st, _ = requete(h.port, 'POST', '/api/v1/users', corps, jeton=admin)
        verifier(st == 200, f'audit : compte {nom} ({role}) créé par l\'API')
    id_proprio = q("SELECT id FROM users WHERE username = 'proprio'")
    id_proprio2 = q("SELECT id FROM users WHERE username = 'proprio2'")
    verifier(q("SELECT count(*) FROM users WHERE email IS NOT NULL") == '2', 'audit : courriels des propriétaires gardés par l\'API')
    st, _ = requete(h.port, 'POST', '/api/v1/benches', {'name': 'banc-audit', 'description': 'banc de l\'audit'}, jeton=admin)
    verifier(st == 200, f'audit : banc créé par l\'API ({st})')
    bases = [('AUD1', 'local', 'Audit Nantes', 47.2184, -1.5536), ('AUD2', 'local', 'Audit Rennes', 48.1173, -1.6778),
             ('AUD3', 'remote', 'Audit Bruxelles', 50.8467, 4.3525), ('AUD4', 'local', 'Audit Paris', 48.8566, 2.3522),
             ('AUD5', 'local', 'Audit sans position', None, None)]
    # Assez de bases pour une deuxième page de la liste (14 par page) : sans position.
    bases += [(f'AUP{i:02d}', 'local', f'Audit page {i}', None, None) for i in range(1, 11)]
    for mp, origine, nom, lat, lon in bases:
        corps = {'mountpoint': mp, 'origin': origine, 'identifier': nom}
        if lat is not None:
            corps.update(lat=lat, lon=lon)
        if origine == 'remote':
            corps.update(remote_host='caster.exemple.invalid', remote_port=2101)
        st, _ = requete(h.port, 'POST', '/api/v1/bases', corps, jeton=admin)
        verifier(st == 200, f'audit : base {mp} créée par l\'API ({st})')
    for mp, corps in (('AUD1', {'owner_id': int(id_proprio), 'ref_x': ECEF[0], 'ref_y': ECEF[1], 'ref_z': ECEF[2]}),
                      ('AUD2', {'owner_id': int(id_proprio2)})):
        st, _ = requete(h.port, 'PATCH', f'/api/v1/bases/{mp}', corps, jeton=admin)
        verifier(st == 200, f'audit : {mp} réglée par l\'API ({st})')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/AUD4/state', {'state': 'validation'}, jeton=admin)
    verifier(st == 200, f'audit : AUD4 à valider ({st})')
    for mp, sit in (('AUD1', 'roof'), ('AUD4', 'mountain')):
        st, _ = requete(h.port, 'PUT', f'/api/v1/bases/{mp}/situation', {'situation': sit}, jeton=admin)
        verifier(st == 200, f'audit : situation de {mp} saisie par l\'API ({st})')
    # Ce qu'écrivent le caster et la Station (tâches du hub), posé tel quel.
    q("UPDATE bases SET created_at = now() - interval '40 days' WHERE mountpoint = 'AUD1'")
    q("UPDATE bases SET last_seen_at = now() - interval '7 hours' WHERE mountpoint = 'AUD2'")
    # Trafic : 30 jours, un jour incomplet (60 minutes sans données), pic de 4 rovers.
    q("INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)"
      " SELECT m, 'AUD1', 1000, 500, CASE WHEN m::date = (now() - interval '3 days')::date AND extract(hour FROM m) = 10 THEN 4 ELSE 1 END"
      " FROM generate_series(date_trunc('day', now()) - interval '29 days', now() - interval '1 minute', interval '1 minute') m"
      " WHERE NOT (m::date = (now() - interval '5 days')::date AND extract(hour FROM m) = 13)")
    q("INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, msg_counts, sats, bands,"
      " has_1005, has_1033, has_1230, has_eph, pos_dev_m, score) VALUES"
      " ('AUD1', now() - interval '2 days', 60, 1000, 60, 0, 60, 900, '{}', '[]', '[]', true, true, true, true, 0.004, 90),"
      " ('AUD1', now() - interval '1 hour', 60, 1000, 60, 0, 60, 1240, '{}', '[]', '[]', true, true, true, true, 0.012, 96)")
    sats = "'[{\"sys\":\"G\",\"cnr\":{\"L1\":44,\"L2\":40}},{\"sys\":\"E\",\"cnr\":{\"L1\":46}}]'"
    q("INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite) SELECT 'AUD1', now() - (k || ' minutes')::interval, 60, "
      + sats + ", '{}' FROM generate_series(10, 1400, 30) k")
    q("INSERT INTO station_metadata (mountpoint, doc) VALUES ('AUD1', "
      "'{\"receiver\":{\"model\":\"mosaic-X5\",\"firmware\":\"4.14.4\",\"serial\":\"AUD-0001\"}}')")
    q("INSERT INTO station_versions (mountpoint, edition, arch, version, source) VALUES ('AUD1', 'station', 'aarch64-musl', '2.8.3', 'confirmed')")
    publication.contact(h.port, admin, 'AUD1')
    code, rel = publication.deposer(h.port, admin, publication.preuve())
    verifier(code == 200, 'audit : version officielle')
    q(f"UPDATE update_releases SET notes=E'Reprise plus rapide.\\nDeuxième ligne des notes.' WHERE id={rel['id']}")
    q("INSERT INTO update_releases (version, edition, arch, size, sha256, notes, manifest, signature) VALUES"
      " ('2.8.0', 'station', 'aarch64-musl', 1, repeat('1', 64), '', '{}', 'x')")
    q("INSERT INTO receiver_firmwares (brand, product, version, file_name, size, sha256, manifest, signature)"
      " VALUES ('septentrio', 'mosaic-X5', '4.15.0', 'f.suf', 1, repeat('2', 64), '{}', 'x')")
    semer_mouvement(q)
    verifier(q("SELECT count(DISTINCT mountpoint) FROM base_ppp") == str(len(MOUVEMENT)), 'audit : positions PPP de 7 bases posées dans base_ppp')
    q("INSERT INTO receiver_updates (firmware_id, mountpoint, not_before, not_after, state, reason)"
      " SELECT id, 'AUD1', now() + interval '1 day', now() + interval '1 day 4 hours', 'planned', 'essai de l''audit' FROM receiver_firmwares")
    q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at) VALUES"
      " (9001, 'source', 'AUD1', now() - interval '3 hours 20 minutes', now()),"
      " (9002, 'client', 'AUD1', now() - interval '10 minutes', now()),"
      " (9003, 'client', 'AUD1', now() - interval '5 minutes', now())")
    return id_proprio


def jouer(binaire, base_url, racine, verifier, node, horloge=None):
    """`horloge` : variables de l'heure simulée du hub (essai_vigie_ui.HORLOGE), les mêmes que celles du
    navigateur et de la base."""
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_audit_bases')
    q = lambda sql: socle.psql(base_url, 'essai_audit_bases', sql)  # noqa: E731
    fc = FauxCaster()
    smtp = FauxSmtp()
    fc.docs['livesources'] = {'LOCAL': {'hostname': 'caster', 'livesources': {
        'a': {'mountpoint': 'AUD1', 'state': 'RUNNING', 'type': 'source'},
        'b': {'mountpoint': 'AUD2', 'state': 'INIT'},
        'c': {'mountpoint': 'AUD4', 'state': 'RUNNING'}}},
        'NOEUD2': {'livesources': {'AUD3': {'state': 'RUNNING'}}}}
    h = socle.Hub(binaire, base_url, 'essai_audit_bases', racine / 'audit-bases',
                  {'ADMIN_PASSWORD': ADMIN, 'ESSAI_PUBLICATION': publication.PUBLIQUE, 'MH_CSP_MODE': 'bloquant', 'CASTER_ADM_PORT': str(fc.port),
                   'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>', **(horloge or {})})
    try:
        verifier(h.attendre(), 'audit : le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'audit : connexion de l\'administrateur')
        admin = js['token'] if js else ''
        semer(h, q, admin, verifier)
        # Mouvement : sans compte, refusé ; un propriétaire ne voit que ses bases (AUD1), ses voisines restent
        # comptées sans être nommées.
        st, _ = requete(h.port, 'GET', '/api/v1/bases-motion')
        verifier(st == 401, f'mouvement : sans compte, refusé ({st})')
        st, js = login(h.port, 'proprio', MDP, None)
        st, mv = requete(h.port, 'GET', '/api/v1/bases-motion', jeton=js['token'] if js else '')
        noms = [x['mountpoint'] for x in (mv or {}).get('items', [])]
        verifier(st == 200 and noms == ['AUD1'] and mv['items'][0]['neighbours'] >= 3,
                 f'mouvement : le propriétaire ne voit que AUD1, comparée à ses voisines ({st}, {noms})')
        st, mv = requete(h.port, 'GET', '/api/v1/bases-motion?mountpoint=AUD2', jeton=js['token'] if js else '')
        verifier(st == 200 and mv['items'] == [], f'mouvement : base d\'un autre propriétaire, rien ({st})')
        hub = f'http://127.0.0.1:{h.port}'
        code = node('audit-vigie-bases.cjs', '--hub', hub, '--mdp', ADMIN, '--mdp-comptes', MDP, '--phase', 'caster')
        verifier(code == 0, f'audit des pages Bases, caster joignable (code {code})')
        verifier(len(smtp.recus) == 1 and smtp.recus[0][0] == ['proprio@exemple.invalid']
                 and 'AUD1' in smtp.recus[0][1], f'audit : « Prévenir le propriétaire » : un courriel reçu par le propriétaire ({len(smtp.recus)})')
        fc.en_panne = True
        smtp.refus = True  # le serveur de courriel refuse : « Le courriel n'est pas parti », « Réessayer »
        code = node('audit-vigie-bases.cjs', '--hub', hub, '--mdp', ADMIN, '--mdp-comptes', MDP, '--phase', 'panne')
        verifier(code == 0, f'audit des pages Bases, caster en panne (code {code})')
    finally:
        code = h.arreter()
        fc.arreter()
        smtp.arreter()
    verifier(code == 0, f'audit : le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'audit : journal du hub')
