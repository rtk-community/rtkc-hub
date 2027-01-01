#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Interface Vigie du hub C, de bout en bout : le hub C (assainisseurs) sur une base vide jetable,
sur 127.0.0.1 ; rien ne sort de la machine.

GET /vigie/{*name} : chaque fichier de la liste fermée (vigie.mk) est servi octet pour octet, avec
son type, « nosniff » et sa durée de garde (polices : un an ; feuille de style et script : 5 min ;
pages : revalidées à chaque chargement, avec la politique de sécurité des pages Vigie) ; sans compte
(la page de connexion en a besoin) ; tout autre nom, détour ou variante → 404 sans corps ; HEAD et
méthodes d'écriture refusées comme ailleurs. Puis les pages « Accueil » (scripts/test-hub-vigie-accueil.cjs,
avec un faux caster qui dit quelles bases diffusent), du groupe « Réseau » (scripts/test-hub-vigie-reseau.cjs),
la comparaison avec une station EPN dans la fiche d'une base (scripts/test-hub-vigie-base-epn.cjs),
l'accord du propriétaire pour la météo, puis les valeurs d'une base (scripts/test-hub-vigie-base-meteo.cjs, source fictive sur 127.0.0.1)
et les bases couvertes (scripts/test-hub-vigie-meteo-bases.cjs),
l'agitation de l'ionosphère de deux bases simulées (scripts/test-hub-vigie-meteo-iono.cjs),
« Bases », « Rovers », « Alertes », « Rapports », « Assistant IA » et « Statistiques »
(scripts/test-hub-vigie-alertes.cjs), du groupe « Système » (scripts/test-hub-vigie-systeme.cjs, et son
audit scripts/audit-vigie-systeme.cjs), « DNS dynamique » (scripts/test-hub-vigie-dns.cjs), « Météo et ionosphère » (scripts/audit-vigie-meteo.cjs, hub neuf et faux serveur météo sur 127.0.0.1), « Mon compte » (scripts/test-hub-vigie-compte.cjs),
« Comptes NTRIP » et « Accès des Stations » (scripts/test-hub-vigie-comptes-jetons.cjs), « Calculs GNSS »
(scripts/test-hub-vigie-calculs.cjs), « Banc » (scripts/test-hub-vigie-banc.cjs), chaque bouton relié à sa
propre action dans les pages du groupe Système et des appairages, hub muet compris (scripts/test-hub-vigie-boutons.cjs),
les pages publiques (scripts/test-hub-vigie-publiques.cjs : éteintes par défaut, réglage de
l'administrateur journalisé, français et anglais, ordinateur et téléphone ; puis la charge du verrou
par tools/essai_verrou_publiques.py), le mode démonstration (scripts/test-hub-vigie-demo.cjs : seul
groupe où il est allumé ; partout ailleurs MH_MODE_DEMO=0), le grand réseau (mode démonstration à
2 500 bases et 20 000 rovers : scripts/test-hub-vigie-grand-reseau.cjs), le rendu partiel
(scripts/test-hub-vigie-rendu-partiel.cjs : relectures sans nœud touché, un bloc changé à la fois)
et « Connexion » dans Chromium (scripts/test-hub-vigie-connexion.cjs),
politique de sécurité en mode bloquant ; chaque groupe dans son propre hub, sur une base neuve (comme
dans sa branche) ; puis les audits des groupes contre un second hub (Réseau : avec sa collecte et un faux
caster). Avec --maquettes
DOSSIER (maquettes du hub, branche travail/maquettes-complements), la page est aussi comparée à ses
maquettes par scripts/vigie-comparer.cjs (protocole docs/maquettes/PROTOCOLE-COMPARAISON-VIGIE.md ;
version 2 du protocole et champ « ecarts » des jeux par défaut ; --v1 : version 1).
Lancé par « make essai-vigie-ui » (et « make essai-vigie-maquettes[-v1] MAQUETTES=… »).
"""
import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_bases_vigie import FauxCaster  # noqa: E402  (API d'administration du caster, réduite)
import essai_publication as publication  # noqa: E402
import audit_vigie_bases  # noqa: E402  (audit des pages Bases, hub à part)
from essai_journaux_d4 import requete, login  # noqa: E402
import audit_vigie_rovers  # noqa: E402  (audit des pages Rovers, hub à part)
import essai_verrou_publiques  # noqa: E402  (charge : verrou des pages publiques)

ICI = Path(__file__).resolve().parent.parent
RACINE = ICI.parent.parent
ADMIN_MDP = 'MotDePasseAdminFactice-0001'
PROPRIO_MDP = 'MotDePasseProprioFactice-0001'  # propriétaire des bases des pages publiques, factice
JETON_AGENT = 'jeton-agent-serveur-factice-0001'  # agent du serveur (POST /api/v1/host/report), factice
POLITIQUE = ("default-src 'none'; script-src 'self'; script-src-attr 'none'; style-src 'self'; style-src-elem 'self'; "
             "style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; font-src 'self'; "
             "report-uri /api/v1/security/csp-reports; frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
COMMUN = ICI.parent.parent / 'c_port' / 'vigie' / 'polices'
TYPES = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8'}
# Tout le dossier vigie/ (pages revalidées à chaque chargement, scripts et feuilles gardés 5 min),
# la liste des pages écrite à la construction, les polices (gardées un an).
ATTENDUS = [(f.name, TYPES[f.suffix], f, 'no-cache' if f.suffix == '.html' else 'public, max-age=300')
            for f in sorted((ICI / 'vigie').iterdir()) if f.suffix in TYPES] \
  + [('pages.js', 'text/javascript; charset=utf-8', ICI / 'build' / 'gen' / 'vigie' / 'pages.js', 'public, max-age=300')] \
  + [(f'polices/{n}', 'font/ttf', COMMUN / n, 'public, max-age=31536000')
     for n in ('BricolageGrotesque-variable.ttf', 'IBMPlexSans-variable.ttf', 'IBMPlexMono-Regular.ttf',
               'IBMPlexMono-Medium.ttf', 'IBMPlexMono-SemiBold.ttf')] \
  + [(f'polices/{n}', 'text/plain; charset=utf-8', COMMUN / n, 'public, max-age=31536000')
     for n in ('OFL-BricolageGrotesque.txt', 'OFL-IBMPlex.txt')]
ECHECS = []

# Horloge des essais. Les essais de l'accueil et des pages publiques sèment des données datées par
# rapport à l'heure du lancement, puis lisent des textes qui dépendent du jour civil (« pic du jour »,
# « Dernière sauvegarde HH:MM », « en difficulté depuis HH:MM ») ; sans précaution, le résultat
# changeait au passage de minuit. Règles, pour que l'essai donne le même résultat à toute heure :
#   - le hub et le navigateur comptent les jours en UTC (TZ=UTC, ci-dessous) ;
#   - chaque date semée est bornée au début du jour UTC (« greatest(…, JOUR) », JOUR_SQL), et donc
#     reste dans la même journée UTC que le lancement ;
#   - aucun semis ni lecture à moins de GARDE_S de minuit UTC (de 23:45 à 00:15) : l'essai attend alors
#     00:15 UTC (jour_utc_sur) ; un groupe dure bien moins de 15 minutes entre son semis et ses lectures,
#     et une date bornée au début du jour a ainsi au moins 15 minutes (marge de 5 minutes du cumul).
# Horloge simulée (preuve à 23:30, 00:30, 02:59 UTC : libfaketime chargée par LD_PRELOAD, FAKETIME
# décalée) : passée telle quelle au hub, qui part sinon d'un environnement propre.
GARDE_S = 15 * 60
JOUR_SQL = "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')"
HORLOGE = {'TZ': 'UTC', **{k: os.environ[k] for k in ('LD_PRELOAD', 'FAKETIME', 'DONT_FAKE_MONOTONIC') if k in os.environ}}
if 'LD_PRELOAD' in HORLOGE:
    # libfaketime chargée avant l'assainisseur d'adresses : il le refuse sans cette option.
    HORLOGE['ASAN_OPTIONS'] = 'detect_leaks=1:abort_on_error=1:verify_asan_link_order=0'


def jour_utc_sur(quoi):
    """Attend 00:15 UTC si l'heure UTC est à moins de GARDE_S de minuit (voir HORLOGE)."""
    s = time.time() % 86400
    if s < GARDE_S or s >= 86400 - GARDE_S:
        attente = (GARDE_S - s) % 86400
        print(f'{quoi} : {int(s // 3600):02d}:{int(s % 3600 // 60):02d} UTC, trop près de minuit : '
              f'attente de {attente:.0f} s (00:15 UTC)', flush=True)
        time.sleep(attente)
# Alertes de l'essai des pages « Alertes » et « Assistant IA » (scripts/test-hub-vigie-alertes.cjs).
ALERTES_ESSAI = (
    "INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at, notified_at, resolve_notified_at, owner_notified_at) VALUES "
    "('base:silent:ESSA', 'critical', 'watch', 'ESSA', 'depuis 03:12', now() - interval '2 hours', NULL, now(), now(), now()), "
    "('essai:vigie:disque', 'warning', 'server', NULL, 'Disque à 81 %', now() - interval '1 hour', NULL, now(), now(), now()), "
    "('fleet:signal_faible', 'warning', 'agents', NULL, 'mode commun sur le réseau : signal faible sur 3 bases sur 5 ; "
    "cause probable : orage géomagnétique', now() - interval '3 hours', now() - interval '150 minutes', now(), now(), now())")

# Relevés de l'essai de la page « Statistiques » (panneaux de l'ancienne page : trafic par heure,
# points de montage les plus servis, sessions et répartition des rovers, densité, ligne VBS). Tout
# est fictif et reste dans la base jetable ; les positions sont celles d'une seule maille de 0,1°
# vue par 3 sessions (seuil du hub), jamais montrées une à une. Les relevés anciens sont tous à
# -70 minutes, exactement une heure avant celui de -10 minutes : ils tombent toujours dans une autre
# heure (à -69, l'essai échouait quand il tournait à la minute 9 de l'heure, 2,6 et 1,2 Mo réunis).
STATS_ESSAI = (
    "INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max) VALUES "
    "(date_trunc('minute', now()) - interval '70 minutes', 'ESSA', 500000, 2400000, 3), "
    "(date_trunc('minute', now()) - interval '70 minutes', 'ESSB', 400000, 1200000, 2), "
    "(date_trunc('minute', now()) - interval '10 minutes', 'ESSA', 500000, 2600000, 4);"
    "INSERT INTO sessions (id, caster_id, kind, mountpoint, ip, started_at, last_seen_at, ended_at, distance_km) VALUES "
    "(900001, 1, 'client', 'ESSA', '198.51.100.11', now() - interval '3 hours', now() - interval '2 hours', now() - interval '2 hours', 3.2), "
    "(900002, 1, 'client', 'ESSA', '198.51.100.12', now() - interval '3 hours', now() - interval '2 hours', now() - interval '2 hours', 12.5), "
    "(900003, 1, 'client', 'ESSB', '198.51.100.13', now() - interval '3 hours', now() - interval '2 hours', now() - interval '2 hours', 27.0), "
    "(900004, 1, 'client', 'VBS', '198.51.100.14', now() - interval '3 hours', now() - interval '2 hours', now() - interval '2 hours', NULL);"
    "INSERT INTO rover_sessions (session_id, dominant_class, software, ttff_s, time_fix_s, time_float_s, time_single_s, gga_count) VALUES "
    "(900001, 'statique', 'Essai-GNSS 1.0', 24, 3000, 300, 60, 60), (900002, 'statique', 'Essai-GNSS 1.0', 31, 2400, 600, 0, 60), "
    "(900003, 'vehicule', 'Autre-Rover 2', 40, 1800, 900, 300, 60), (900004, 'pieton', NULL, NULL, 0, 0, 600, 10);"
    "INSERT INTO gga_points (session_id, at, lat, lon, mountpoint) VALUES "
    "(900001, now(), 48.112, -1.681, 'ESSA'), (900002, now(), 48.114, -1.684, 'ESSA'), (900003, now(), 48.108, -1.679, 'ESSB')")


# Audit du groupe « alertes » (scripts/audit-vigie-alertes.cjs, vigie/audit/alertes.md), posé après
# l'essai des pages : ce que le hub calcule à partir de ses relevés et qu'aucune route ne crée (le
# hub n'a pas de route pour créer une alerte, un verdict de surveillance, une télémétrie de Station
# ni un relevé de collecte). Tout est fictif et reste dans la base jetable.
#   - dix alertes ouvertes de plus (filtres affichés au-delà de 10), dont une avec données jointes ;
#   - trois bases (ESSA et ESSB en France, ESSC en Belgique), ESSA et ESSB muettes selon la
#     surveillance (mode commun « bases muettes », 2 sur 3), ESSC avec un diagnostic de sa Station ;
#   - disponibilité par quart d'heure (9 relevés réussis sur 12 : 75 %, France 87,5 %, Belgique 50 %),
#     trois identifiants de rover du jour, messages RTCM de l'heure (1 000 000 octets) ;
#   - un rapport d'erreur d'une Station vieux de 10 jours (hors des 7 jours montrés d'abord).
AUDIT_ESSAI = (
    "INSERT INTO alerts (key, level, source, mountpoint, message, data, opened_at, notified_at, resolve_notified_at, owner_notified_at) "
    "SELECT 'essai:audit:' || i, CASE WHEN i % 3 = 0 THEN 'critical' WHEN i % 3 = 1 THEN 'warning' ELSE 'info' END, 'audit', NULL, "
    "'Audit numéro ' || i, CASE WHEN i = 1 THEN '{\"latence_ms\": 850}'::jsonb END, now() - make_interval(mins => i), now(), now(), now() "
    "FROM generate_series(1, 10) i;"
    "INSERT INTO bases (mountpoint, origin, state, identifier, country) VALUES "
    "('ESSA', 'local', 'active', 'Essai A', 'FRA'), ('ESSB', 'local', 'active', 'Essai B', 'FRA'), "
    "('ESSC', 'local', 'active', 'Essai C', 'BEL');"
    "INSERT INTO base_watch (mountpoint, verdict, summary, updated_at) VALUES "
    "('ESSA', 'silent', 'muette', now()), ('ESSB', 'silent', 'muette', now()), ('ESSC', 'ok', '', now());"
    "INSERT INTO telemetry (mountpoint, at, data) VALUES ('ESSC', now(), "
    "'{\"agents\": {\"diagnoses\": [{\"class\": \"diag.power\", \"family\": \"materiel.power\"}], \"learning_ratio\": 0.42}}');"
    "INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls) VALUES "
    "(date_trunc('hour', now()), 'ESSA', 4, 4), (date_trunc('hour', now()), 'ESSB', 4, 3), (date_trunc('hour', now()), 'ESSC', 4, 2);"
    "INSERT INTO rover_ids_daily (day, mountpoint, ident) VALUES "
    "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC', 'ESSA', 'r1'), "
    "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC', 'ESSA', 'r2'), "
    "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC', 'ESSB', 'r3');"
    "INSERT INTO rtcm_counts (hour, mountpoint, type, n, bytes) VALUES "
    "(date_trunc('hour', now()), 'ESSA', 1077, 3600, 600000), (date_trunc('hour', now()), 'ESSA', 1097, 3600, 300000), "
    "(date_trunc('hour', now()), 'ESSA', 1005, 360, 20000), (date_trunc('hour', now()), 'ESSA', 1019, 10, 6000), "
    "(date_trunc('hour', now()), 'ESSA', 4072, 5, 74000);"
    "INSERT INTO rtcm_observed (hour, mountpoint, seconds, windows) VALUES (date_trunc('hour', now()), 'ESSA', 3600, 1);"
    "INSERT INTO error_reports (origin, reporter, software, version, level, code, message, fingerprint, hour, first_at, last_at) VALUES "
    "('station', 'station:ESSC', 'Station', '2.0', 'warning', 'W7', 'récepteur relancé', 'audit-ancien', "
    "date_trunc('hour', now() - interval '10 days'), now() - interval '10 days', now() - interval '10 days')")

class DocsFichier(dict):
    """Réponses du faux caster lues dans un dossier à chaque requête (<nom>.json, écrit par l'essai
    Node) : l'essai de l'accueil choisit quelles bases diffusent."""

    def __init__(self, dossier):
        super().__init__()
        self.dossier = dossier

    def __contains__(self, nom):
        return (self.dossier / f'{nom}.json').is_file()

    def __getitem__(self, nom):
        return json.loads((self.dossier / f'{nom}.json').read_text(encoding='utf-8'))


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def brut(port, methode, chemin, jeton=None):
    """Requête HTTP/1.1 brute : (statut, en-têtes en minuscules, corps). Corps décodé s'il est en
    morceaux (chunked)."""
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        auth = f'Authorization: Bearer {jeton}\r\n' if jeton else ''
        s.sendall(f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\n{auth}Connection: close\r\n\r\n'.encode())
        recu = b''
        while True:
            c = s.recv(1 << 20)
            if not c:
                break
            recu += c
    tete, _, corps = recu.partition(b'\r\n\r\n')
    lignes = tete.decode('latin-1').split('\r\n')
    statut = int(lignes[0].split()[1]) if lignes and len(lignes[0].split()) > 1 else 0
    ent = {}
    for l in lignes[1:]:
        k, _, v = l.partition(':')
        ent[k.strip().lower()] = v.strip()
    if ent.get('transfer-encoding', '').lower() == 'chunked':
        out, reste = b'', corps
        while reste:
            taille, _, reste = reste.partition(b'\r\n')
            n = int(taille.split(b';')[0], 16)
            if n == 0:
                break
            out, reste = out + reste[:n], reste[n + 2:]
        corps = out
    return statut, ent, corps


def node(script, *args):
    """Lance un essai Node (Playwright) ; rend son code de sortie, sa sortie affichée telle quelle."""
    if not shutil.which('node'):
        verifier(False, f'{script} : node absent')
        return 1
    r = subprocess.run(['node', str(RACINE / 'scripts' / script), *args], cwd=RACINE, timeout=1800,
                       env={**os.environ, 'TZ': 'UTC'})
    return r.returncode


def trame_1005():
    """Trame RTCM 3 de type 1005 (station 7, X Y Z factices), CRC-24Q compris, en hexadécimal."""
    champs = [(1005, 12), (7, 12), (0, 6), (1, 1), (0, 1), (1, 1), (0, 1), (43_000_000_000, 38), (0, 1), (0, 1),
              (-1_200_000_000 & ((1 << 38) - 1), 38), (0, 2), (46_000_000_000, 38)]
    v, nb = 0, 0
    for x, t in champs:
        v, nb = (v << t) | x, nb + t
    charge = v.to_bytes(nb // 8, 'big')
    t = bytes([0xD3, len(charge) >> 8, len(charge) & 0xFF]) + charge
    crc = 0
    for o in t:
        crc ^= o << 16
        for _ in range(8):
            crc = (crc << 1) ^ (0x1864CFB if crc & 0x800000 else 0)
    return (t + (crc & 0xFFFFFF).to_bytes(3, 'big')).hex()


def audit_reseau(binaire, base_url, racine):
    """Audit du groupe « Réseau » (vigie/audit/reseau.md) : le hub C avec sa collecte (mh-poller) et
    un faux caster (API d'administration et NTRIP), puis scripts/audit-vigie-reseau.cjs."""
    poller, faux = binaire.parent / 'mh-poller-san', binaire.parent / 'faux-caster'
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vigie_audit_reseau')
    dossier = racine / 'caster-faux'
    dossier.mkdir()
    net = {'41': {'id': 41, 'type': 'client', 'mountpoint': 'AUD_A', 'ip': '192.0.2.10', 'user_agent': 'NTRIP essai-rover/2.0',
                  'received_bytes': 900, 'sent_bytes': 4_100_000, 'start': '2026-12-16T06:00:00Z'},
           '42': {'id': 42, 'type': 'source', 'mountpoint': 'AUD_A', 'ip': '192.0.2.20', 'user_agent': 'NTRIP essai-base',
                  'received_bytes': 1_400_000, 'sent_bytes': 0, 'start': '2026-12-16T05:00:00Z'},
           '43': {'id': 43, 'type': 'client', 'mountpoint': 'AUD_A', 'ip': '127.0.0.1', 'user_agent': 'NTRIP RtkcHub-internal/gnss-qc',
                  'received_bytes': 0, 'sent_bytes': 1500, 'start': '2026-12-16T06:30:00Z'}}
    fichiers = {
        'net': json.dumps(net), 'mem': json.dumps({'heap': 1}), 'drop.post': '{"result":1}', 'reload.post': '{"result":1}',
        'nodes': json.dumps({'noeud-1': {'status': 'up', 'last_update': '2026-12-16T06:00:00Z', 'endpoints': ['127.0.0.1:2101']}}),
        'livesources': json.dumps({'LOCAL': {'livesources': {'AUD_A': {'mountpoint': 'AUD_A', 'state': 'RUNNING', 'type': 'direct',
                                                                        'nsubscribers': 2, 'npackets': 5120}}},
                                   'amont': {'hostname': 'caster-amont.example', 'livesources': {'AMT1': {'mountpoint': 'AMT1'}}}}),
        'metrics': '# TYPE caster_clients gauge\ncaster_clients 2\n',
        'virtual': json.dumps({
            'mountpoints': [{'name': 'NEAR', 'type': 'near', 'in_sourcetable': True, 'rtcm_filter': None, 'rovers': 2},
                            {'name': 'NEAR4', 'type': 'near', 'in_sourcetable': True,
                             'rtcm_filter': {'pass': [1005, 1006], 'convert': [{'types': [1077, 1087], 'conversion': 'msm7_4'}]}, 'rovers': 1},
                            {'name': 'VBS', 'type': 'vbs', 'in_sourcetable': False, 'rtcm_filter': None, 'rovers': 1}],
            'mountpoints_total': 3,
            'rovers': [{'id': 16, 'mountpoint': 'NEAR', 'served_by': 'base', 'base': 'BASE2', 'distance_km': 392.1,
                        'choice_time': '2026-12-02T16:40:12.338Z', 'switches': 1, 'last_reason': 'base_ecartee', 'user': None},
                       {'id': 20, 'mountpoint': 'NEAR', 'served_by': 'none', 'base': None, 'distance_km': None,
                        'choice_time': None, 'switches': 0, 'last_reason': None, 'user': None}],
            'rovers_total': 2, 'bases': [], 'bases_total': 0, 'truncated': False}),
        'ntrip_AUD_A.tete': 'HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n', 'ntrip_AUD_A.donnees': trame_1005() * 3,
        'ntrip_AUD_A.fin': 'garder'}
    for nom, texte in fichiers.items():
        (dossier / nom).write_text(texte)
    port, port_ntrip = socle.port_libre(), socle.port_libre()
    journal = racine / 'faux-caster.journal'
    log = (racine / 'faux-caster.log').open('wb')
    fc = subprocess.Popen([str(faux), str(port), str(dossier), str(journal), str(port_ntrip)],
                          env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin'}, stdout=log, stderr=subprocess.STDOUT)
    h = socle.Hub(binaire, base_url, 'essai_vigie_audit_reseau', racine / 'audit',
                  {'ADMIN_PASSWORD': ADMIN_MDP, 'MH_CSP_MODE': 'bloquant', 'MH_POLLER': str(poller),
                   'CASTER_ADM_PORT': str(port), 'CASTER_PORT': str(port_ntrip), **HORLOGE})
    try:
        verifier(h.attendre(), 'audit Réseau : le hub démarre (collecte et faux caster)')
        code = node('audit-vigie-reseau.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--caster', str(dossier), '--journal', str(journal), '--config', str(racine / 'audit' / 'caster'))
        verifier(code == 0, f'audit du groupe « Réseau » dans Chromium, avec collecte et faux caster (code {code})')
    finally:
        code = h.arreter()
        fc.terminate()
        fc.wait(10)
        log.close()
    verifier(code == 0, f'audit Réseau : le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub (audit Réseau)')


def groupe_hub_vide(binaire, base_url, racine):
    """Hub neuf, mode démonstration éteint, sans base ni rover : le hub C avec sa collecte (mh-poller) et un
    faux caster qui ne sert rien. Toutes les pages du menu sont parcourues (scripts/test-hub-vigie-hub-vide.cjs) ;
    rien n'est semé : ce que la page montre vient d'un hub qu'on vient d'installer."""
    poller, faux = binaire.parent / 'mh-poller-san', binaire.parent / 'faux-caster'
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vigie_hub_vide')
    dossier = racine / 'caster-vide'
    dossier.mkdir()
    fichiers = {'net': '{}', 'mem': json.dumps({'heap': 1}), 'reload.post': '{"result":1}',
                'bans': json.dumps({'total': 0, 'bans': []}), 'nodes': '{}', 'livesources': json.dumps({'LOCAL': {'livesources': {}}}),
                'metrics': '# TYPE caster_clients gauge\ncaster_clients 0\n',
                'sourcetables': json.dumps([{'host': 'local', 'port': 2101, 'mountpoints': {}}]),
                'virtual': json.dumps({
                    'mountpoints': [{'name': 'NEAR', 'type': 'near', 'in_sourcetable': True, 'rtcm_filter': None, 'rovers': 0}],
                    'mountpoints_total': 1, 'rovers': [], 'rovers_total': 0, 'bases': [], 'bases_total': 0, 'truncated': False})}
    for nom, texte in fichiers.items():
        (dossier / nom).write_text(texte)
    port, port_ntrip = socle.port_libre(), socle.port_libre()
    log = (racine / 'caster-vide.log').open('wb')
    fc = subprocess.Popen([str(faux), str(port), str(dossier), str(racine / 'caster-vide.journal'), str(port_ntrip)],
                          env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin'}, stdout=log, stderr=subprocess.STDOUT)
    h = socle.Hub(binaire, base_url, 'essai_vigie_hub_vide', racine / 'vide',
                  {'ADMIN_PASSWORD': ADMIN_MDP, 'MH_CSP_MODE': 'bloquant', 'MH_POLLER': str(poller),
                   'CASTER_ADM_PORT': str(port), 'CASTER_PORT': str(port_ntrip), **HORLOGE})
    try:
        verifier(h.attendre(), 'hub vide : le hub démarre (collecte, faux caster sans aucun flux)')
        code = node('test-hub-vigie-hub-vide.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'hub vide : toutes les pages du menu dans Chromium (code {code})')
    finally:
        code = h.arreter()
        fc.terminate()
        fc.wait(10)
        log.close()
    verifier(code == 0, f'hub vide : le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub (hub vide)')


def apercu_non_acquittees(h, base_url, base='essai_vigie_ui'):
    """GET /api/v1/overview?unacked=true (propre au hub C, compteur « en cours » de l'en-tête Vigie) :
    alerts_unacked ne compte que les alertes ouvertes non acquittées ; sans le paramètre, pas de champ
    en plus (réponse du hub Rust). Un propriétaire n'y compte que les alertes de ses bases."""
    import http.client
    socle.psql(base_url, base,
               "INSERT INTO alerts (key, level, source, message) VALUES ('essai:a', 'warning', 'essai', 'a');"
               "INSERT INTO alerts (key, level, source, message, acked_at, acked_by) VALUES ('essai:b', 'warning', 'essai', 'b', now(), 'admin');"
               "INSERT INTO alerts (key, level, source, message, resolved_at) VALUES ('essai:c', 'critical', 'essai', 'c', now())")
    cx = http.client.HTTPConnection('127.0.0.1', h.port, timeout=30)
    cx.request('POST', '/api/v1/auth/login', json.dumps({'username': 'admin', 'password': ADMIN_MDP}), {'content-type': 'application/json'})
    r = cx.getresponse(); r.read()
    temoin = '; '.join(c.split(';')[0] for c in r.headers.get_all('set-cookie') or [])
    verifier(r.status == 200 and temoin, f'connexion de l\'administrateur pour l\'aperçu ({r.status})')
    def lire(chemin):
        cx.request('GET', chemin, headers={'cookie': temoin})
        rr = cx.getresponse()
        return rr.status, json.loads(rr.read() or b'null')
    st, avec = lire('/api/v1/overview?unacked=true')
    verifier(st == 200 and avec.get('alerts_unacked') == {'warning': 1} and avec.get('alerts_open') == {'warning': 2},
             f'aperçu ?unacked=true : 1 non acquittée sur 2 ouvertes ({st}, {avec.get("alerts_unacked")}, {avec.get("alerts_open")})')
    st, sans = lire('/api/v1/overview')
    verifier(st == 200 and 'alerts_unacked' not in sans, f'aperçu sans paramètre : réponse du hub Rust, sans alerts_unacked ({st})')
    # Propriétaire de MIENNE : le compteur de l'en-tête dit ce que montre sa liste d'alertes, pas celles du hub.
    socle.psql(base_url, base,
               "INSERT INTO users (username, password_hash, role) SELECT 'essai-proprio', password_hash, 'owner' FROM users WHERE username = 'admin';"
               "INSERT INTO bases (mountpoint, identifier, origin, owner_id) SELECT 'MIENNE', 'Essai', 'local', id FROM users WHERE username = 'essai-proprio';"
               "INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:d', 'critical', 'essai', 'MIENNE', 'd')")
    cx.request('POST', '/api/v1/auth/login', json.dumps({'username': 'essai-proprio', 'password': ADMIN_MDP}), {'content-type': 'application/json'})
    r = cx.getresponse(); r.read()
    temoin = '; '.join(c.split(';')[0] for c in r.headers.get_all('set-cookie') or [])
    st, avec = lire('/api/v1/overview?unacked=true')
    _, liste = lire('/api/v1/alerts?open=true&limit=200')
    verifier(st == 200 and avec.get('alerts_unacked') == {'critical': 1} and [x['key'] for x in liste] == ['essai:d'],
             f'aperçu ?unacked=true, propriétaire : ses alertes seulement ({st}, {avec.get("alerts_unacked")}, {len(liste)} dans la liste)')
    socle.psql(base_url, base, "DELETE FROM alerts WHERE key LIKE 'essai:%'; DELETE FROM bases WHERE mountpoint = 'MIENNE';"
                               " DELETE FROM users WHERE username = 'essai-proprio'")
    cx.close()


def hub_groupe(binaire, base_url, racine, nom, env, etapes):
    """Un groupe de pages dans son propre hub C, sur une base neuve : chaque essai retrouve le hub de sa
    branche (données, nom du hub, comptes), sans ce que les autres groupes ont semé ou changé. `etapes`
    reçoit le hub et le nom de sa base."""
    base = f'essai_vigie_g_{nom}'
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {base}')
    h = socle.Hub(binaire, base_url, base, racine / f'hub-{nom}', {'ADMIN_PASSWORD': ADMIN_MDP, 'MH_CSP_MODE': 'bloquant', **HORLOGE, **env})
    try:
        verifier(h.attendre(), f'groupe « {nom} » : le hub démarre')
        etapes(h, base)
    finally:
        code = h.arreter()
    verifier(code == 0, f'groupe « {nom} » : le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), f'journal du hub (groupe « {nom} »)')


def groupe_accueil(binaire, base_url, racine):
    """Accueil et son audit : faux caster (quelles bases diffusent), agent de la machine, fenêtres de
    maintenance."""
    fc = FauxCaster()
    caster = racine / 'caster'
    caster.mkdir()
    fc.docs = DocsFichier(caster)
    # Fenêtres de maintenance : un dossier jetable (aucun agent ne le lit ici), pour l'audit de l'accueil.
    (racine / 'maintenance-accueil').mkdir()

    def etapes(h, base):
        # Les demandes d'appairage n'ont pas de route d'écriture sans HTTPS des Stations, elles sont
        # écrites ici ; le reste est créé par l'essai, par l'API du hub.
        socle.psql(base_url, base,
                   "INSERT INTO pairing_requests (id, state, station_pub, commitment, hub_nonce, ca_fp, peer_ip, expires_at,"
                   " reveal_before, name, proposed, receivers) VALUES"
                   " ('pr-essai-1', 'pending', 'pub', 'c', 'n', 'fp', '192.0.2.1', now() + interval '1 hour', now() + interval '1 hour',"
                   " 'Station d''essai Nord', '{ESS7}', '{\"Unicore UM980\"}'),"
                   " ('pr-essai-2', 'pending', 'pub', 'c', 'n', 'fp', '192.0.2.2', now() + interval '1 hour', now() + interval '1 hour',"
                   " 'Station d''essai Sud', '{ESS8}', '{}')")
        code = node('test-hub-vigie-accueil.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--caster', str(caster), '--jeton-agent', JETON_AGENT)
        verifier(code == 0, f'page « Accueil » dans Chromium (code {code})')
        # Audit de l'accueil (vigie/audit/accueil.md) : chaque chiffre, lien et bouton relu contre le hub ;
        # écrit par psql ce que seul mh-poller écrit (sessions, trafic, disponibilité, mesure en direct).
        u = urllib.parse.urlsplit(base_url)
        code = node('audit-vigie-accueil.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--psql', str(socle.pg_bin() / 'psql'), '--pg-hote', u.hostname, '--pg-port', str(u.port),
                    '--pg-user', u.username, '--pg-base', base)
        verifier(code == 0, f'audit de la page « Accueil » dans Chromium (code {code})')
    try:
        jour_utc_sur('groupe « accueil »')
        hub_groupe(binaire, base_url, racine, 'accueil', {'CASTER_ADM_PORT': str(fc.port), 'HOST_AGENT_TOKEN': JETON_AGENT,
                                                          'MH_MAINTENANCE_DIR': str(racine / 'maintenance-accueil')}, etapes)
    finally:
        fc.arreter()


def groupe_reseau(h, base):
    code = node('test-hub-vigie-reseau.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
    verifier(code == 0, f'pages du groupe « Réseau » dans Chromium (code {code})')


def groupe_bases(base_url):
    def etapes(h, base):
        base_offre(h, base_url, base)
        # Fiche de la base, comparaison avec une station EPN : avant l'essai des pages « Bases », sur le hub
        # neuf (comparaison éteinte). L'essai n'écrit rien dans le hub : il tient lui-même les trois routes
        # EPN une fois le premier état lu, et aucun fichier n'est téléchargé.
        code = node('test-hub-vigie-base-epn.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP, '--base', 'OFFR')
        verifier(code == 0, f'fiche d\'une base, comparaison avec une station EPN, dans Chromium (code {code})')
        doc = publication.preuve(fichier=bytes([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1, 0]))
        code = node('test-hub-vigie-bases.cjs', '--preuve', publication.b64(json.dumps(doc).encode()), '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'pages « Bases » et fiche d\'une base dans Chromium (code {code})')
    return etapes


def groupe_rovers(base_url):
    def etapes(h, base):
        semer_rovers(base_url, base)
        code = node('test-hub-vigie-rovers.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'onglet « Rovers » dans Chromium (code {code})')
    return etapes


def groupe_demo(binaire, base_url, racine):
    """Mode démonstration (décision du propriétaire du 21/12/2026) : seul groupe où il est allumé
    (MH_MODE_DEMO=1 ; les autres l'éteignent, socle.Hub). Hub neuf, sans base ni caster public :
    bandeau, objets fictifs marqués, tri des rovers, rien de fictif dans les fichiers du caster,
    « Éteindre » journalisé, disparition à la première vraie base (scripts/test-hub-vigie-demo.cjs).
    Puis, dans la base : rien de fictif n'y a été écrit, et l'extinction est au journal de modération."""
    caster = racine / 'hub-demo' / 'caster'

    def etapes(h, base):
        code = node('test-hub-vigie-demo.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP, '--caster', str(caster))
        verifier(code == 0, f'mode démonstration dans Chromium (code {code})')
        lignes = socle.psql(base_url, base, "SELECT details->>'enabled', details->>'previous_enabled' FROM moderation_log"
                                            " WHERE action = 'demo_mode_settings' AND target = 'demo:mode' ORDER BY id")
        verifier(lignes.split('\n') == ['false|true', 'true|false'],
                 f'journal de modération : « Éteindre » puis le rallumage, une ligne chacun ({lignes!r})')
        n = socle.psql(base_url, base, "SELECT (SELECT count(*) FROM bases WHERE mountpoint LIKE 'DEMO%')"
                                       " + (SELECT count(*) FROM sessions WHERE caster_id >= 9000000000000000"
                                       "    OR user_agent LIKE '%Démo%')")
        verifier(n == '0', f'aucune base ni session fictive écrite en base ({n})')
    hub_groupe(binaire, base_url, racine, 'demo', {'MH_MODE_DEMO': '1', 'VBS_ADMIN': '1'}, etapes)


def groupe_grand_reseau(binaire, base_url, racine):
    """Grand réseau (docs/hub-c/banc-demo-charge.md) : mode démonstration à 2 500 bases et 20 000 rovers,
    au-delà du seuil de 2 000 où Vigie lit les vues du hub (GET /rovers/browse, GET /bases-compact) ;
    comptes exacts, pages, pastilles, cartes bornées (scripts/test-hub-vigie-grand-reseau.cjs)."""
    def etapes(h, base):
        code = node('test-hub-vigie-grand-reseau.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'grand réseau dans Chromium (code {code})')
    hub_groupe(binaire, base_url, racine, 'grand_reseau', {'MH_MODE_DEMO': '1', 'MH_MODE_DEMO_TAILLE': '2500,20000'}, etapes)


def groupe_rendu_partiel(binaire, base_url, racine):
    """Rendu partiel (docs/hub-c/rendu-partiel.md) : mode démonstration à la taille normale ; une relecture
    sans changement ne touche aucun nœud, un changement ne remplace que son bloc, défilement, focus, saisie
    et volets gardés, volets des Statistiques écrits à l'ouverture (scripts/test-hub-vigie-rendu-partiel.cjs)."""
    def etapes(h, base):
        code = node('test-hub-vigie-rendu-partiel.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'rendu partiel dans Chromium (code {code})')
    hub_groupe(binaire, base_url, racine, 'rendu_partiel', {'MH_MODE_DEMO': '1'}, etapes)


def groupe_alertes(base_url):
    def etapes(h, base):
        # Le hub n'a pas de route pour créer une alerte : elles sont posées dans la base, déjà notifiées
        # (rien n'est envoyé).
        socle.psql(base_url, base, ALERTES_ESSAI)
        socle.psql(base_url, base, STATS_ESSAI)
        # « Prévenu par » : envois notés par le hub C (alertes_envois.h) ; seulement le nom du canal.
        socle.psql(base_url, base,
                   "INSERT INTO alert_deliveries (alert_id, channel, owner, ok) SELECT id, c, o, k FROM alerts,"
                   " (VALUES ('email', true, true), ('webhook', false, false)) v(c, o, k) WHERE key = 'base:silent:ESSA'")
        code = node('test-hub-vigie-alertes.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'pages « Alertes », « Rapports », « Assistant IA », « Statistiques » dans Chromium (code {code})')
        # Audit du groupe : chaque élément des quatre pages, avec les relevés que seul le hub calcule.
        socle.psql(base_url, base, AUDIT_ESSAI)
        code = node('audit-vigie-alertes.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'audit des pages « Alertes », « Rapports », « Assistant IA », « Statistiques » (code {code})')
    return etapes


def groupe_systeme(binaire, base_url, racine):
    # Jeton de l'agent de la machine (relevé factice envoyé par l'essai du groupe Système) ; dossiers
    # des fenêtres de maintenance et du contrôle de bascule, jetables comme la base.
    (racine / 'maintenance').mkdir()
    (racine / 'bascule').mkdir()
    # Essais de bascule tels que les enregistre le contrôleur (deploy/failover) : fichier écrit par
    # l'audit du groupe Système (FAILOVER_TRANSITIONS_FILE, dossier privé).
    (racine / 'essais-bascule').mkdir(mode=0o700)
    essais_bascule = racine / 'essais-bascule' / 'transitions.json'

    def etapes(h, base):
        doc = publication.preuve('0.0.1', 'x86_64-gnu', fichier=Path('/bin/true').read_bytes())
        code = node('test-hub-vigie-systeme.cjs', '--preuve', publication.b64(json.dumps(doc).encode()), '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP, '--jeton-agent', JETON_AGENT)
        verifier(code == 0, f'groupe « Système » (Serveur, Comptes et droits, Données) dans Chromium (code {code})')
        # Audit du groupe Système (vigie/audit/systeme.md) : chaque élément pas encore essayé ci-dessus.
        code = node('audit-vigie-systeme.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP, '--jeton-agent', JETON_AGENT,
                    '--essais-bascule', str(essais_bascule))
        verifier(code == 0, f'audit du groupe « Système » dans Chromium (code {code})')
    hub_groupe(binaire, base_url, racine, 'systeme', {'ESSAI_PUBLICATION': publication.PUBLIQUE, 'HOST_AGENT_TOKEN': JETON_AGENT, 'MH_MAINTENANCE_DIR': str(racine / 'maintenance'),
                                                      'MH_BASCULE_DIR': str(racine / 'bascule'),
                                                      'FAILOVER_TRANSITIONS_FILE': str(essais_bascule)}, etapes)


def groupe_dns(base_url):
    # Page « DNS dynamique » (Système › DNS dynamique) : réglages, choix liste simple / partage pondéré,
    # groupes, cycle à blanc, journal. Mode « à blanc » seulement : aucun fournisseur n'est contacté.
    def etapes(h, base):
        # Les rovers de contrôle d'un groupe doivent exister (un serveur nomme sa sonde).
        for i, nom in enumerate(('rover-a', 'rover-b')):
            socle.psql(base_url, base, f"INSERT INTO service_probes (name, mountpoint, state, state_since, last_at, interval_s)"
                                      f" VALUES ('{nom}', 'MP{i}', 'ok', now(), now(), 60)")
        code = node('test-hub-vigie-dns.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « DNS dynamique » dans Chromium (code {code})')
    return etapes


# Signal des bases : ce que seul mh-qc écrit (ciel par minute, messages RTCM par type) et le trafic à la
# minute de mh-poller, pour les bases SIG1 (pertes de verrouillage, un satellite sans position, flux
# sans éphémérides) et SIG2 (dernière analyse il y a 3 h : muette).
SIGNAL_ESSAI = """
INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite) VALUES
 ('SIG1', now() - interval '30 seconds', 60,
  '[{"sat": "G01", "sys": "G", "az": 40, "el": 60, "cnr": {"1C": 45, "2W": 41}, "n": 60, "slips": 0},
    {"sat": "G02", "sys": "G", "az": 250, "el": 20, "cnr": {"1C": 31}, "n": 60, "slips": 2},
    {"sat": "E05", "sys": "E", "az": 120, "el": 40, "cnr": {"1C": 42}, "n": 60, "slips": 0},
    {"sat": "R07", "sys": "R", "az": null, "el": null, "cnr": {"1C": 38}, "n": 60, "slips": 0},
    {"sat": "C10", "sys": "C", "az": 300, "el": 70, "cnr": {}, "n": 60, "slips": 0}]',
  '{"pattern": "1005 1077", "pattern_share": 0.95, "bursts": 60, "cadence_s": 1.0, "jitter_s": 0.02,
    "types": {"1005": {"n": 6, "interval_s": 10.0}, "1077": {"n": 60, "interval_s": 1.0}}}'),
 ('SIG1', now() - interval '2 hours', 60, '[{"sat": "G01", "sys": "G", "az": 40, "el": 60, "cnr": {"1C": 44}, "n": 60, "slips": 1}]',
  '{"pattern": "1005 1077", "pattern_share": 1.0, "bursts": 60, "cadence_s": 1.0, "jitter_s": 0.01}'),
 ('SIG1', now() - interval '5 hours', 60, '[{"sat": "G01", "sys": "G", "az": 40, "el": 60, "cnr": {"1C": 43}, "n": 60, "slips": 0}]',
  '{"pattern": "1005 1077", "pattern_share": 1.0, "bursts": 60, "cadence_s": 1.0, "jitter_s": 0.01}'),
 ('SIG2', now() - interval '3 hours', 60, '[{"sat": "G03", "sys": "G", "az": 10, "el": 50, "cnr": {"1C": 44}, "n": 60, "slips": 0}]',
  '{"pattern": "1005 1077 1019", "pattern_share": 1.0, "bursts": 60, "cadence_s": 1.0, "jitter_s": 0.01, "types": {"1019": {"n": 1}}}');
INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max) VALUES
 (date_trunc('minute', now()) - interval '5 minutes', 'SIG1', 3600000, 0, 0);
INSERT INTO rtcm_counts (hour, mountpoint, type, n, bytes) VALUES (date_trunc('hour', now()), 'SIG1', 1077, 1234, 123400);
INSERT INTO rtcm_observed (hour, mountpoint, seconds, windows) VALUES (date_trunc('hour', now()), 'SIG1', 600, 60);
"""


def groupe_signal(base_url):
    def etapes(h, base):
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        jeton = (js or {}).get('token', '')
        for corps in ({'mountpoint': 'SIG1', 'origin': 'local', 'identifier': 'Essai signal un'},
                      {'mountpoint': 'SIG2', 'origin': 'local', 'identifier': 'Essai signal deux'},
                      {'mountpoint': 'SIG3', 'origin': 'remote', 'identifier': 'Essai signal trois',
                       'remote_host': '127.0.0.1', 'remote_port': 9, 'qc_enabled': False}):
            st, _ = requete(h.port, 'POST', '/api/v1/bases', corps, jeton=jeton)
            verifier(st == 200, f'base {corps["mountpoint"]} créée par l\'API ({st})')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/rtcm', {'enabled': True}, jeton=jeton)
        verifier(st == 200, f'collecte « rtcm » allumée par l\'API ({st})')
        socle.psql(base_url, base, SIGNAL_ESSAI)
        # Série ancienne avec une heure de pertes. La vue sur 24 heures reste inchangée.
        socle.psql(base_url, base, """
            INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)
            SELECT 'SIG1', max(instant), 3600, '[]',
                   jsonb_build_object('resume_horaire_hub', jsonb_agg(jsonb_build_object(
                     'at', instant, 'n_sats', 12 + h % 5,
                     'cnr_avg', CASE WHEN h BETWEEN 68 AND 75 THEN 36 ELSE 41 END,
                     'slips', CASE WHEN h = 72 THEN 1 ELSE 0 END, 'window_s', 60) ORDER BY instant))
            FROM generate_series(49, 143) AS heures(h)
            CROSS JOIN LATERAL generate_series(date_trunc('hour', now()) - h * interval '1 hour',
                 date_trunc('hour', now()) - h * interval '1 hour' + interval '59 minutes', interval '1 minute') instant
            GROUP BY h
        """)
        socle.psql(base_url, base, """
            INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, msg_counts,
                                   sats, bands, has_1005, has_1033, has_1230, has_eph, pos_dev_m, score)
            SELECT 'SIG1', date_trunc('minute', now()) - i * interval '1 minute', 60, 1024, 60, 0,
                   CASE WHEN i < 3 THEN 10 ELSE 60 END, '{}', '{}',
                   CASE WHEN i < 3 THEN '{"G":["L1"]}' ELSE '{"G":["L1","L2"]}' END::jsonb,
                   true, true, true, true, 0.01, 90 FROM generate_series(0, 11) AS i;
        """)
        code = node('test-hub-vigie-signal.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « Signal des bases » dans Chromium (code {code})')
    return etapes


# Demandes d'appairage telles que les pose le hub quand une Station les ouvre puis révèle son code
# (HTTPS, requêtes signées : une vraie Station, jamais simulée ici) ; la quatrième a été validée
# automatiquement il y a 10 min.
APPAIRAGES_ESSAI = """
INSERT INTO pairing_requests (id, state, station_pub, commitment, hub_nonce, ca_fp, code, name, edition, version, proposed, peer_ip,
  expires_at, reveal_before, lat, lon, receivers, pipelines, auto_checks, decided_how, decided_at, mountpoint, created_base, updated_at) VALUES
 ('pr1.essaiA', 'pending', 'ed25519:essai-a', 'essai', 'essai', 'essai', 'K7Q2-9XMP', 'Station essai A', 'station', '2.8.3', '{ESSA1}',
  '203.0.113.24', now() + interval '15 min', now() + interval '5 min', 48.11, -1.68, '{UM980}', '{}',
  '{"accepted": false, "reasons": ["validation automatique désactivée"]}', NULL, NULL, NULL, false, now()),
 ('pr1.essaiB', 'pending', 'ed25519:essai-b', 'essai', 'essai', 'essai', 'P0QZ-6MKA', 'Station essai B', 'station', '2.8.3', '{ESSB1,ESSB2}',
  '198.51.100.7', now() + interval '15 min', now() + interval '5 min', NULL, NULL, '{F9P,UM980}', '{r1,r2}', NULL, NULL, NULL, NULL, false, now()),
 ('pr1.essaiC', 'pending', 'ed25519:essai-c', 'essai', 'essai', 'essai', '3HWD-T81C', 'Station essai C', 'station', '2.8.1', '{ESSC1}',
  '198.51.100.41', now() + interval '15 min', now() + interval '5 min', NULL, NULL, '{}', '{}', NULL, NULL, NULL, NULL, false, now()),
 ('pr1.essaiE', 'pending', 'ed25519:essai-e', 'essai', 'essai', 'essai', 'EEEE-1111', 'Station essai E', 'station', '2.8.3', '{ESSE1,esse2}',
  '198.51.100.52', now() + interval '15 min', now() + interval '5 min', NULL, NULL, '{}', '{r1,r2}', NULL, NULL, NULL, NULL, false, now()),
 ('pr1.essaiF', 'pending', 'ed25519:essai-f', 'essai', 'essai', 'essai', 'FFFF-1111', 'Station essai F', 'station', '2.8.3', '{ESSE1,ESSF2}',
  '198.51.100.63', now() + interval '15 min', now() + interval '5 min', NULL, NULL, '{}', '{r1,r2}', NULL, NULL, NULL, NULL, false, now()),
 ('pr1.essaiD', 'done', 'ed25519:essai-d', 'essai', 'essai', 'essai', 'TTTT-UUUU', 'Station essai D', 'station', '2.8.3', '{ESSD1}',
  '198.51.100.99', now() + interval '5 min', now() - interval '5 min', NULL, NULL, '{}', '{}', '{"accepted": true}', 'auto',
  now() - interval '10 min', 'ESSD1', false, now() - interval '10 min');
-- La liste trie par date décroissante. Les demandes ne doivent pas être ex æquo.
UPDATE pairing_requests SET attente_longue = id IN ('pr1.essaiA', 'pr1.essaiB', 'pr1.essaiE', 'pr1.essaiF'),
    created_at = now() - CASE id WHEN 'pr1.essaiA' THEN interval '1 minute'
                                 WHEN 'pr1.essaiB' THEN interval '2 minutes'
                                 WHEN 'pr1.essaiC' THEN interval '3 minutes'
                                 WHEN 'pr1.essaiE' THEN interval '4 minutes'
                                 WHEN 'pr1.essaiF' THEN interval '5 minutes'
                                 ELSE interval '11 minutes' END
WHERE id LIKE 'pr1.essai_';
"""


def groupe_appairages(base_url):
    def etapes(h, base):
        socle.psql(base_url, base, APPAIRAGES_ESSAI)
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        for mp in ('ESSC1', 'ESSE1', 'ESSE2'):
            st, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': mp, 'origin': 'local', 'identifier': 'Essai Vigie appairage'},
                            jeton=(js or {}).get('token', ''))
            verifier(st == 200, f'base {mp} créée par l\'API ({st})')
        code = node('test-hub-vigie-appairages.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « Appairages » dans Chromium (code {code})')
    return etapes


def groupe_meteo(h, base):
    """Réseau › Météo et ionosphère sur un hub neuf : tout est éteint, chaque interrupteur allume sa partie
    (relue dans le hub), le bandeau compte juste, l'interrupteur d'ensemble allume puis éteint tout ce qui
    est prêt. La source est un faux serveur lancé par l'essai sur
    127.0.0.1 : aucun service météo n'est contacté."""
    code = node('audit-vigie-meteo.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
    verifier(code == 0, f'page « Météo et ionosphère » dans Chromium, hub neuf et faux serveur météo (code {code})')


def groupe_iono(base_url):
    """Ionosphère visible, dans son propre hub : mesure allumée par l'API, un bloc ROTI récent posé pour deux
    bases (comme mh-qc les range). Panneau « Ionosphère » : médiane et base la plus agitée ; puis sa fiche."""
    def etapes(h, base):
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        st, js = requete(h.port, 'PUT', '/api/v1/meteo/iono/settings', {'enabled': True}, jeton=(js or {}).get('token', ''))
        verifier(st == 200 and (js or {}).get('enabled') is True, f'mesure de l\'ionosphère allumée ({st})')
        for mp, mediane in (('ION1', 0.2), ('ION2', 0.6)):
            socle.psql(base_url, base, f"INSERT INTO bases (mountpoint, origin, state, country) VALUES ('{mp}', 'local', 'active', 'FRA')")
            socle.psql(base_url, base, f"INSERT INTO settings (key, value, updated_at) VALUES ('meteo:roti:{mp}', jsonb_build_array(jsonb_build_object("
                       "'t', to_char((now() - interval '6 min') AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
                       f" 'n', 9, 'median', {mediane}, 'max', {mediane} + 0.3, 'max_sat', 'G07', 'sats', '{{}}'::jsonb)), now())")
        code = node('test-hub-vigie-meteo-iono.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'ionosphère visible dans Chromium, deux bases simulées (code {code})')
    return etapes


class SourceMeteoFictive:
    """Fausse source Open-Meteo sur 127.0.0.1 : compte les requêtes, répond 503 tant que `valeurs` est faux.
    Lire ou donner un accord ne doit jamais l'appeler."""

    def __init__(self):
        self.requetes = requetes = []
        self.valeurs = False
        source = self

        class H(BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                requetes.append(self.path)
                corps = json.dumps({'utc_offset_seconds': 0, 'elevation': 56.0, 'current': {
                    'time': int(time.time()) - 600, 'surface_pressure': 991.0, 'temperature_2m': 7.3,
                    'relative_humidity_2m': 94}}).encode() if source.valeurs else b''
                self.send_response(200 if source.valeurs else 503)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                self.wfile.write(corps)

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(('127.0.0.1', 0), H)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def groupe_accord_meteo(base_url):
    """Accord du propriétaire pour la météo, dans son propre hub : source allumée vers un faux serveur, un
    propriétaire de trois bases, une quatrième base à un autre compte. Page « Bases », « Voir et décider »,
    « Donner l'accord pour mes 3 bases » : trois clés, trois lignes de journal, aucun appel sortant. Puis la
    fiche, onglet « Qualité », pour l'équipe : une base avec accord (un seul appel sortant, sur le centre de sa
    case), et sa voisine de la même case sans accord (aucun chiffre, aucun appel). Enfin « Bases couvertes » : le
    compteur du bandeau, puis dix relectures de la page sans aucune requête à la source."""
    def etapes(h, base):
        source = SourceMeteoFictive()
        try:
            st, js = login(h.port, 'admin', ADMIN_MDP, None)
            jeton = (js or {}).get('token', '')
            for nom in ('proprio-meteo', 'autre-meteo'):
                st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': PROPRIO_MDP, 'role': 'owner'}, jeton=jeton)
                verifier(st in (200, 201), f'compte {nom} créé ({st})')
            for mp, lat, lon, nom in (('MET1', 48.8566, 2.3522, 'proprio-meteo'), ('MET2', 43.2965, 5.3698, 'proprio-meteo'),
                                      ('MET3', 45.0, -0.31, 'proprio-meteo'), ('MET4', 50.1, 3.1, 'autre-meteo')):
                socle.psql(base_url, base, "INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id)"
                           f" SELECT '{mp}', 'local', 'active', 'FRA', {lat}, {lon}, id FROM users WHERE username = '{nom}'")
            url = (f'http://127.0.0.1:{source.srv.server_address[1]}/v1/forecast?latitude={{lat}}&longitude={{lon}}'
                   '&current=surface_pressure,temperature_2m,relative_humidity_2m')
            st, js = requete(h.port, 'PUT', '/api/v1/meteo/sources/settings',
                             {'enabled': True, 'active_modules': ['open-meteo'], 'grid_deg': 0.1,
                              'modules': {'open-meteo': {'url': url, 'rate_per_min': 600, 'daily_quota': 10000}}}, jeton=jeton)
            verifier(st == 200 and (js or {}).get('enabled') is True, f'source météo allumée vers le faux serveur ({st})')
            code = node('test-hub-vigie-base-meteo.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--utilisateur', 'proprio-meteo',
                        '--mdp', PROPRIO_MDP, '--bases', 'MET1,MET2,MET3')
            verifier(code == 0, f'accord du propriétaire pour la météo dans Chromium (code {code})')
            cles = socle.psql(base_url, base, "SELECT string_agg(key || '=' || (value->>'enabled'), ' ' ORDER BY key) FROM settings"
                                              " WHERE key LIKE 'meteo:accord:%'")
            verifier(cles == 'meteo:accord:MET1=true meteo:accord:MET2=true meteo:accord:MET3=true',
                     f'trois accords en base, aucun pour la base d\'un autre compte ({cles!r})')
            # Trois accords groupés, puis un retrait et un nouvel accord depuis la fiche de MET1.
            lignes = socle.psql(base_url, base, "SELECT string_agg(action, ' ' ORDER BY id) FROM moderation_log WHERE action LIKE 'meteo_accord%'")
            verifier(lignes == 'meteo_accord_on meteo_accord_on meteo_accord_on meteo_accord_off meteo_accord_on',
                     f'journal : une ligne par accord et par retrait ({lignes!r})')
            verifier(source.requetes == [], f'voir et donner l\'accord : aucune requête à la source ({len(source.requetes)})')
            source.valeurs = True
            socle.psql(base_url, base, "INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id)"
                       " SELECT 'MET5', 'local', 'active', 'FRA', 48.8571, 2.3530, id FROM users WHERE username = 'autre-meteo'")
            code = node('test-hub-vigie-base-meteo.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--utilisateur', 'admin',
                        '--mdp', ADMIN_MDP, '--bases', 'MET1,MET5', '--valeurs', 'oui')
            verifier(code == 0, f'valeurs météo d\'une base dans Chromium (code {code})')
            verifier(len(source.requetes) == 1 and 'latitude=48.90&' in source.requetes[0] and 'longitude=2.40&' in source.requetes[0],
                     f'ouvrir les deux fiches : un seul appel, sur le centre de la case ({source.requetes!r})')
            code = node('test-hub-vigie-meteo-bases.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                        '--couvertes', '3', '--locales', '5')
            verifier(code == 0, f'bases couvertes dans Chromium (code {code})')
            verifier(len(source.requetes) == 1, f'dix relectures de « Bases couvertes » : aucune requête à la source ({len(source.requetes) - 1})')
        finally:
            source.arreter()
    return etapes


def groupe_boutons(binaire, base_url, racine, sauvegarde_seule=False):
    """Chaque bouton des pages reliées par systeme-commun.js (S.relier) déclenche SA propre action
    (scripts/test-hub-vigie-boutons.cjs) : demandes d'appairage en attente, casters publics et accès
    DNS, comptes, demande à l'agent de la machine en attente, collectes, hub muet (bandeau
    « Réessayer »). Les écritures de la page sont interceptées et notées (jamais envoyées au hub)."""
    for nom in ('maintenance-boutons', 'bascule-boutons', 'decipede-boutons', 'host-boutons'):
        (racine / nom).mkdir()
    (racine / 'updates-boutons' / '.sauvegarde').mkdir(parents=True)
    (racine / 'decipede-boutons' / 'firmware.json').write_text('{"version": "0.0.0-essai", "files": []}\n', encoding='utf-8')

    def etapes(h, base):
        socle.psql(base_url, base, APPAIRAGES_ESSAI)
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        for mp in ('ESSC1', 'DCB1'):
            st, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': mp, 'origin': 'local', 'identifier': 'Essai Vigie boutons'},
                            jeton=(js or {}).get('token', ''))
            verifier(st == 200, f'base {mp} créée par l\'API ({st})')
        socle.psql(base_url, base, "INSERT INTO decipede_seen (hardware_id, first_seen_at, last_seen_at, last_ip, hits) VALUES"
                                   " ('a1b2c3d4e5f60708', now() - interval '3 h', now() - interval '2 min', '198.51.100.88', 14)")
        # Simuler uniquement le relevé de l'agent. Aucun fichier de sauvegarde ni service de machine.
        st, compte = requete(h.port, 'GET', '/api/v1/me', jeton=(js or {}).get('token', ''))
        verifier(st == 200 and compte.get('id'), 'compte de la demande de restauration')
        maintenant = int(time.time())
        date = '2026-11-18T03:15:00Z'
        # L'horloge de Chromium avance de 601 s à chaque clic en mode muet, y compris sur
        # les autres pages. L'aperçu fictif reste valable pendant toute cette journée simulée.
        releve = {
            'at': maintenant, 'free': 8_000_000_000, 'needed': 2_000_000_000,
            'nightly': [{'id': '20261118-0315', 'date': date, 'size': 2_000_000, 'kind': 'nightly'}],
            'task': {'action': 'preview', 'state': 'done', 'step': 'ready', 'percent': 100, 'id': 'f' * 32,
                     'actor': compte['id'], 'expires': maintenant + 24 * 3600,
                     'metadata': {'date': date, 'version': 'v1.7.3', 'bases': 17, 'comptes': 23}}
        }
        (racine / 'host-boutons' / 'sauvegarde.json').write_text(json.dumps(releve), encoding='utf-8')
        code = node('test-hub-vigie-boutons.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP, '--jeton-agent', JETON_AGENT,
                    *(['--sauvegarde-seule', '1'] if sauvegarde_seule else []),
                    *(['--explorer', '1'] if os.environ.get('VIGIE_BOUTONS_EXPLORER') else []))
        verifier(code == 0, f'chaque bouton relié à sa propre action (S.relier) dans Chromium (code {code})')
    hub_groupe(binaire, base_url, racine, 'boutons', {'HOST_AGENT_TOKEN': JETON_AGENT, 'MH_MAINTENANCE_DIR': str(racine / 'maintenance-boutons'),
                                                      'MH_BASCULE_DIR': str(racine / 'bascule-boutons'),
                                                      'HUB_DECIPEDE': 'on', 'HUB_DECIPEDE_DIR': str(racine / 'decipede-boutons'),
                                                      'HUB_HOST_DIR': str(racine / 'host-boutons'),
                                                      'HUB_UPDATES_DIR': str(racine / 'updates-boutons'),
                                                      'HUB_PUBLIC_CASTER_HOST': 'caster.essai.invalid', 'HUB_PUBLIC_CASTER_PORT': '2101'}, etapes)


def groupe_decipede(binaire, base_url, racine):
    """Decipede : deux bases locales créées par l'API ; deux stations vues et une configuration servie,
    posées en base comme le fait le hub quand une vraie station Decipede se présente en HTTPS avec le
    jeton de réseau (jamais simulée ici). Dossier du firmware jetable avec un manifeste ; caster
    annoncé fictif (rien ne s'y connecte)."""
    dossier = racine / 'decipede'
    dossier.mkdir()
    (dossier / 'firmware.json').write_text('{"version": "0.0.0-essai", "files": []}\n', encoding='utf-8')

    def etapes(h, base):
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        for mp in ('DCB1', 'DCB2'):
            st, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': mp, 'origin': 'local', 'identifier': 'Essai Vigie Decipede'},
                            jeton=(js or {}).get('token', ''))
            verifier(st == 200, f'base {mp} créée par l\'API ({st})')
        socle.psql(base_url, base, """
INSERT INTO decipede_seen (hardware_id, first_seen_at, last_seen_at, last_ip, hits) VALUES
 ('a1b2c3d4e5f60708', now() - interval '3 h', now() - interval '2 min', '198.51.100.88', 14),
 ('0011223344556677', now() - interval '2 day', now() - interval '1 day', '203.0.113.9', 2);
INSERT INTO decipede_served (mountpoint, hardware_id, served_at, reference_generation, base_mode, etag)
 VALUES ('DCB2', 'ffeeddccbbaa9988', now() - interval '4 h', 7, 'fixed', 'essai');
""")
        code = node('test-hub-vigie-decipede.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « Decipede » dans Chromium (code {code})')
    hub_groupe(binaire, base_url, racine, 'decipede', {'HUB_DECIPEDE': 'on', 'HUB_DECIPEDE_DIR': str(dossier), 'HUB_PUBLIC_CASTER_HOST': 'caster.essai.invalid',
                                                       'HUB_PUBLIC_CASTER_PORT': '2101'}, etapes)


def groupe_calculs(base_url):
    """Calculs GNSS (ssr.html, ginan.html) : sources créées par la page et par l'API ; ce qu'écrivent gnss-ssr et la
    collecte « ssr_ecarts » posé par psql (scripts/test-hub-vigie-calculs.cjs) ; un faux caster SSR local
    pour la sourcetable. Compte « partage » réservé à une autre machine (SSR_RESERVED_ACCOUNTS)."""
    def etapes(h, base):
        u = urllib.parse.urlsplit(base_url)
        code = node('test-hub-vigie-calculs.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--psql', str(socle.pg_bin() / 'psql'), '--pg-hote', u.hostname, '--pg-port', str(u.port),
                    '--pg-user', u.username, '--pg-base', base, '--jeton-agent', JETON_AGENT)
        verifier(code == 0, f'pages « Calculs GNSS » dans Chromium (code {code})')
    return etapes


def groupe_banc(base_url):
    """Page « Bases › Banc » (scripts/test-hub-vigie-banc.cjs, preuves de vigie/audit/banc.md) : bases et
    banc créés par l'API et par la page ; ce que seul gnss-qc écrit (comparaison, ciel, contrôle qualité)
    est écrit par psql dans la base du groupe."""
    def etapes(h, base):
        u = urllib.parse.urlsplit(base_url)
        code = node('test-hub-vigie-banc.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--psql', str(socle.pg_bin() / 'psql'), '--pg-hote', u.hostname, '--pg-port', str(u.port),
                    '--pg-user', u.username, '--pg-base', base)
        verifier(code == 0, f'page « Banc » dans Chromium (code {code})')
    return etapes


# Modération des bases : ce que seuls mh-poller (surveillance, règle « muette », ajustement réseau, positions
# du jour) et l'appairage écrivent, posé en base ; aucun poller ne tourne dans ce hub, rien ne bouge seul.
# Les changements d'état passent par le déclencheur de la table bases (acteur et raison comme le poller).
def moderation_essai():
    import math

    def ecef(lat, lon, h):
        a, f = 6378137.0, 1 / 298.257223563
        e2 = f * (2 - f)
        la, lo = math.radians(lat), math.radians(lon)
        n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
        return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la))
    ax, ay, az = ecef(45.1, 6.0, 1560.0)
    hx, hy, hz = ecef(45.5, 3.1, 400.0)
    qx, qy, qz = ecef(45.2, 3.1, 300.0)
    return f"""
INSERT INTO bases (mountpoint, origin, state, country, lat, lon, identifier, last_seen_at, ref_x, ref_y, ref_z) VALUES
 ('BMQ1', 'local', 'active', 'FRA', 45.2, 3.1, 'Essai déplacée', now(), {qx}, {qy}, {qz}),
 ('BMM1', 'local', 'active', 'FRA', 47.3, -1.5, 'Essai muette', now() - interval '7 hours', NULL, NULL, NULL),
 ('BMV1', 'local', 'validation', 'FRA', 43.2, 4.0, 'Essai en mer', NULL, NULL, NULL, NULL),
 ('BMA1', 'local', 'validation', 'FRA', 45.1, 6.0, 'Essai altitude', now(), {ax}, {ay}, {az}),
 ('BMH1', 'local', 'active', 'FRA', 45.5, 3.1, 'Essai hors plaque', now(), NULL, NULL, NULL),
 ('BMR1', 'local', 'active', 'FRA', 48.1, -1.7, 'Essai réseau', now(), NULL, NULL, NULL),
 ('BMOK', 'local', 'active', 'FRA', 48.8, 2.3, 'Essai sans souci', now(), NULL, NULL, NULL),
 ('BMAR', 'local', 'archived', 'FRA', 44.0, 1.0, 'Essai archivée', NULL, NULL, NULL, NULL);
SELECT set_config('hub.actor', 'watch', false), set_config('hub.reason', 'moved', false);
UPDATE bases SET state = 'quarantine' WHERE mountpoint = 'BMQ1';
SELECT set_config('hub.actor', 'regles', false), set_config('hub.reason', 'silent', false);
UPDATE bases SET state = 'degraded' WHERE mountpoint = 'BMM1';
INSERT INTO base_rule_actions (mountpoint, code, prior_state) VALUES ('BMM1', 'muette', 'active');
INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, notified_at, resolve_notified_at, owner_notified_at) VALUES
 ('regle:muette:BMM1', 'warning', 'watch', 'BMM1', 'muette depuis plus de 30 min', now() - interval '6 hours', now(), now(), now()),
 ('essai:bmok', 'warning', 'watch', 'BMOK', 'Essai : 2 reconnexions en 1 h', now() - interval '1 hour', now(), now(), now());
INSERT INTO base_watch (mountpoint, verdict, confidence, summary, evidence, since, last_action, action_at) VALUES
 ('BMQ1', 'moved', 0.9, 'antenne déplacée (PPP)', '{{"ppp_n": 40, "ppp_dh_med": 0.41, "ppp_du_med": 0.02, "pos_source": "ppp"}}',
  now() - interval '2 days', 'quarantine', now() - interval '2 days'),
 ('BMA1', 'ok', 0.8, 'conforme', '{{"ppp_n": 40, "ppp_du_med": -1404.0, "pos_source": "ppp"}}', now() - interval '1 day', NULL, NULL),
 ('BMR1', 'network', 0.7, 'accès internet instable', '{{"reconnects_1h": 14, "latency_ms": 850}}', now() - interval '3 hours', NULL, NULL),
 ('BMOK', 'ok', 0.9, 'conforme', '{{}}', now() - interval '3 hours', NULL, NULL);
INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs, component_size, identifiable)
 VALUES ('BMQ1', now(), 'moved', 0.33, 0.24, 0.02, {qx} + 0.2, {qy} + 0.2, {qz}, 0.01, 3, 50, 4, true),
        ('BMOK', now(), 'stable', 0.001, 0.002, 0.0, 0, 0, 0, 1.0, 3, 50, 4, true);
INSERT INTO base_position_daily (mountpoint, day, rows, x, y, z) SELECT 'BMH1', current_date - d, 100,
 {hx} + 0.0004 * ((d * 7) % 5 - 2), {hy} + 0.0003 * ((d * 3) % 5 - 2), {hz} FROM generate_series(1, 200) d;
"""


def groupe_bases_moderation(base_url):
    def etapes(h, base):
        socle.psql(base_url, base, moderation_essai())
        st, js = login(h.port, 'admin', ADMIN_MDP, None)
        jeton = (js or {}).get('token', '')
        # Règles automatiques éteintes par défaut (migration 0164) : l'administrateur allume les six par
        # l'API, comme dans tools/essai_bases_regles.py ; la page les montre allumées et ce qu'elles retiennent.
        for code in ('muette', 'deplacee', 'hors_plaque', 'altitude', 'mobile', 'mer'):
            st, js = requete(h.port, 'PUT', f'/api/v1/moderation/base-rules/{code}', {'enabled': True}, jeton=jeton)
            verifier(st == 200 and js == {'code': code, 'enabled': True}, f'règle « {code} » allumée par l\'API ({st})')
        for mp, sit in (('BMQ1', 'mountain'), ('BMM1', 'ground_mast'), ('BMA1', 'roof'), ('BMH1', 'mountain'), ('BMR1', 'coast')):
            st, _ = requete(h.port, 'PUT', f'/api/v1/bases/{mp}/situation', {'situation': sit}, jeton=jeton)
            verifier(st == 200, f'situation de {mp} déclarée par l\'API ({st})')
        code = node('test-hub-vigie-bases-moderation.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « Modération des bases » dans Chromium (code {code})')
    return etapes


def groupe_comptes_jetons(base_url):
    """Pages remises le 20/12/2026 (fonctions de l'ancienne interface perdues par Vigie) : « Rovers ›
    Comptes NTRIP » et « Bases › Accès des Stations » (scripts/test-hub-vigie-comptes-jetons.cjs). HTTPS
    des Stations ouvert sur 127.0.0.1 (HUB_TLS_BIND) pour que le hub crée son AC (hub-ca.pem) ; une
    connexion d'un compte est écrite par psql (seul le relevé du caster l'écrit)."""
    def etapes(h, base):
        u = urllib.parse.urlsplit(base_url)
        code = node('test-hub-vigie-comptes-jetons.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--psql', str(socle.pg_bin() / 'psql'), '--pg-hote', u.hostname, '--pg-port', str(u.port),
                    '--pg-user', u.username, '--pg-base', base, *(['--captures', CAPTURES] if CAPTURES else []))
        verifier(code == 0, f'pages « Comptes NTRIP » et « Accès des Stations » dans Chromium (code {code})')
    return etapes


def env_comptes_jetons():
    return {'HUB_TLS_BIND': f'127.0.0.1:{socle.port_libre()}'}


# Captures des pages remises (développement : --captures DOSSIER), sinon aucune.
CAPTURES = None


def groupe_compte(h, base):
    code = node('test-hub-vigie-compte.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
    verifier(code == 0, f'page « Mon compte » dans Chromium (code {code})')


def semer_etat(h, base_url, base):
    """Page État : trois bases créées par l'API (en ligne, hors ligne depuis une heure, depuis deux
    jours), un rover de contrôle et une sonde VBS créés par l'API, puis leur dernier état écrit en
    base comme le ferait gnss-qc (qui n'est pas lancé ici), et trois envois de courriel d'une alerte
    (deux réussis, un en échec) comme les écrit l'envoi des alertes. Aucune donnée personnelle."""
    st, js = login(h.port, 'admin', ADMIN_MDP, None)
    jeton = (js or {}).get('token', '')
    # Page Couverture : un propriétaire, ses quatre bases (positions exactes au 1/10 000 de degré) ;
    # il donne son accord pour PUBA, PUBB et PUBD (sans position), pas pour PUBC.
    st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'proprio-public', 'password': PROPRIO_MDP, 'role': 'owner'},
                    jeton=jeton)
    verifier(st == 200, f'compte propriétaire créé par l\'API ({st})')
    id_proprio = int(socle.psql(base_url, base, "SELECT id FROM users WHERE username = 'proprio-public'"))
    for mp, la, lo in (('PUBA', 47.2184, -1.5536), ('PUBB', 48.1173, -1.6778), ('PUBC', 46.6698, -1.4268), ('PUBD', None, None)):
        corps = {'mountpoint': mp, 'origin': 'local', 'identifier': f'Essai public {mp}', 'owner_id': id_proprio}
        if la is not None:
            corps.update({'lat': la, 'lon': lo})
        st, _ = requete(h.port, 'POST', '/api/v1/bases', corps, jeton=jeton)
        verifier(st == 200, f'base {mp} créée par l\'API ({st})')
    st, js = login(h.port, 'proprio-public', PROPRIO_MDP, None)
    proprio = (js or {}).get('token', '')
    for mp in ('PUBA', 'PUBB', 'PUBD'):
        st, _ = requete(h.port, 'PUT', '/api/v1/public-status/consent', {'mountpoint': mp, 'enabled': True}, jeton=proprio)
        verifier(st == 200, f'accord du propriétaire pour {mp}, donné par l\'API ({st})')
    st, _ = requete(h.port, 'POST', '/api/v1/service-probes', {'name': 'controle-public', 'mountpoint': 'PUBA', 'interval_s': 60},
                    jeton=jeton)
    verifier(st == 200, f'rover de contrôle créé par l\'API ({st})')
    st, _ = requete(h.port, 'POST', '/api/v1/vbs/probes', {'name': 'sonde-publique', 'lat': 47.2, 'lon': -1.5}, jeton=jeton)
    verifier(st == 200, f'sonde VBS créée par l\'API ({st})')
    # Dates bornées au début du jour UTC (voir HORLOGE) : la remarque « depuis HH:MM » de /etat et le
    # cumul de l'année du bilan restent ceux de la journée du lancement.
    socle.psql(base_url, base, """
UPDATE bases SET last_seen_at = now() WHERE mountpoint = 'PUBA';
UPDATE bases SET last_seen_at = now() - interval '1 hour' WHERE mountpoint = 'PUBB';
UPDATE bases SET last_seen_at = now() - interval '2 days' WHERE mountpoint = 'PUBC';
UPDATE service_probes SET state = 'degraded', state_since = greatest(now() - interval '30 minutes', JOUR), last_at = now()
 WHERE name = 'controle-public';
UPDATE vbs_probes SET served_kind = 'synthesised', last_qc_at = now(), since = now() - interval '3 hours'
 WHERE name = 'sonde-publique';
INSERT INTO alerts (key, level, source, message, resolved_at)
 VALUES ('essai:publiques', 'warning', 'essai', 'Essai des pages publiques', now());
INSERT INTO alert_deliveries (alert_id, channel, ok, at)
 SELECT id, 'email', o, now() - interval '1 hour' FROM alerts, unnest(ARRAY[true, true, false]) o WHERE key = 'essai:publiques';
-- Bilan : ce que mh-poller et mh-qc écrivent (trafic servi, cycles du rover de contrôle), assez vieux
-- pour passer la marge de 5 minutes du cumul.
INSERT INTO traffic (minute, mountpoint, tx_bytes)
 VALUES (date_trunc('minute', greatest(now() - interval '3 hours', JOUR)), 'PUBA', 1234567890);
INSERT INTO service_probe_results (probe_id, at, ok, state, public_path)
 SELECT id, greatest(now() - interval '2 hours', JOUR + interval '5 minutes') - make_interval(mins => k::int), e = 'ok', e, false
 FROM service_probes, unnest(ARRAY['ok', 'ok', 'ok', 'degraded']) WITH ORDINALITY AS t(e, k)
 WHERE name = 'controle-public';
""".replace('JOUR', JOUR_SQL))


def groupe_publiques(base_url):
    def etapes(h, base):
        jour_utc_sur('pages publiques')
        semer_etat(h, base_url, base)
        code = node('test-hub-vigie-publiques.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP,
                    '--proprio', PROPRIO_MDP)
        verifier(code == 0, f'pages publiques dans Chromium (code {code})')
        # Charge : /etat lue en boucle pendant que sa lecture en base est bloquée ; l'API répond.
        essai_verrou_publiques.essayer(h.port, base_url, base, ADMIN_MDP, verifier)
    return etapes


class CasterDemo:
    """Caster NTRIP de démonstration, sur 127.0.0.1 : à chaque client, « ICY 200 OK » puis une trame
    RTCM 3 (type 1005, CRC juste) toutes les 200 ms ; garde ce que les clients lui envoient (GGA) pour
    l'essai."""

    def __init__(self):
        self.ecoute = socket.socket()
        self.ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ecoute.bind(('127.0.0.1', 0))
        self.ecoute.listen(8)
        self.port = self.ecoute.getsockname()[1]
        self.recu = bytearray()
        self.demandes = []
        self.fin = False
        charge = bytes([0x3E, 0xD0]) + bytes(17)  # 1005 : base 0, position nulle (pas une vraie base)
        t = bytes([0xD3, 0, len(charge)]) + charge
        crc = 0
        for b in t:
            crc ^= b << 16
            for _ in range(8):
                crc <<= 1
                if crc & 0x1000000:
                    crc ^= 0x1864CFB
        self.trame = t + (crc & 0xFFFFFF).to_bytes(3, 'big')
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin:
            try:
                s, _ = self.ecoute.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(s,), daemon=True).start()

    def _servir(self, s):
        try:
            s.settimeout(0.2)
            tete = b''
            while b'\r\n\r\n' not in tete:
                try:
                    x = s.recv(4096)
                except socket.timeout:
                    continue
                if not x:
                    return
                tete += x
            self.demandes.append(tete.split(b'\r\n', 1)[0].decode(errors='replace'))
            self.recu += tete.split(b'\r\n\r\n', 1)[1]
            s.sendall(b'ICY 200 OK\r\n')
            while not self.fin:
                s.sendall(self.trame * 4)
                try:
                    x = s.recv(4096)
                    if not x:
                        return
                    self.recu += x
                except socket.timeout:
                    pass
        except OSError:
            pass
        finally:
            s.close()

    def arreter(self):
        self.fin = True
        self.ecoute.close()


# Une fraction de seconde peut contenir exactement les chiffres d'une longitude.
# Ne remplacer que le séparateur des secondes, dans le champ complet de pg_dump
# ou l'horodatage UTC en tête du journal. Les contenus restent contrôlés en entier.
_DATE = r'\d{4}-\d{2}-\d{2}'
_HEURE = r'(?:[01]\d|2[0-3]):[0-5]\d:[0-5]\d'
_DATE_BASE = re.compile(r'(?m)(?<![^\t\n])(' + _DATE + ' ' + _HEURE + r')\.(?=\d{1,6}\+00(?:\t|$))')
_DATE_LOG = re.compile(r'(?m)^(' + _DATE + 'T' + _HEURE + r')\.(?=\d{1,6}Z )')


def texte_positions(texte, format_date):
    return format_date.sub(r'\1|', texte)


def groupe_rover(binaire, base_url, racine):
    """Page publique /rover (application web des rovers) : son propre hub, relié à un caster de
    démonstration local ; puis la recherche de la position précise du faux récepteur dans toute la
    base et dans le journal du hub (RGPD : elle reste dans le navigateur ; le hub la fait seulement
    passer au caster, pendant les corrections)."""
    cd = CasterDemo()

    def etapes(h, base):
        code = node('test-hub-vigie-publiques-rover.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page publique /rover dans Chromium (code {code})')
        verifier(any('/DEMO ' in d or '/NEAR ' in d for d in cd.demandes),
                 f'caster de démonstration : corrections demandées par la passerelle du hub ({cd.demandes})')
        verifier(b'4707.40736,N,00133.25890,W' in cd.recu, 'caster de démonstration : GGA du récepteur reçue, telle quelle')
        u = urllib.parse.urlsplit(base_url)
        r = subprocess.run([str(socle.pg_bin() / 'pg_dump'), '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                            '--data-only', base], capture_output=True, timeout=120)
        verifier(r.returncode == 0, f'base du hub relue en entier (pg_dump, code {r.returncode})')
        dump = texte_positions(r.stdout.decode(errors='replace'), _DATE_BASE)
        journal = texte_positions(h.texte(), _DATE_LOG)
        for date, forme in (("x\t2026-01-01 10:11:31.554352+00\t", _DATE_BASE),
                            ("2026-01-01T10:11:31.554336Z INFO ", _DATE_LOG)):
            verifier('1.5543' not in texte_positions(date, forme), "horodatage distinct d'une longitude")
            verifier('1.5543' in texte_positions(date + "-1.554315", forme),
                     "longitude précise repérée sur la même ligne que l'horodatage")
        for motif in ('47.1234', '47,1234', '4707.407', '1.5543', '1,5543', '00133.258', '47.1235'):
            verifier(motif not in dump, f'RGPD : position précise du récepteur absente de la base (« {motif} »)')
            verifier(motif not in journal, f'RGPD : position précise du récepteur absente du journal du hub (« {motif} »)')
    try:
        hub_groupe(binaire, base_url, racine, 'rover', {'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(cd.port)}, etapes)
    finally:
        cd.arreter()


def env_publiques(racine):
    """Le hub des pages publiques offre la station virtuelle (configuration écrite dans le dossier
    de l'essai), des courriels (serveur qui n'écoute pas : rien n'est envoyé) et l'adresse publique
    de son caster (nom réservé aux essais, .test), citée par la page Aide."""
    return {'VBS_ENABLE': '1', 'VBS_ADMIN': '1', 'VBS_CONFIG_DIR': str(racine / 'vbs-publiques'), 'SMTP_URL': 'smtp://127.0.0.1:9',
            'SMTP_FROM': 'Hub <hub@exemple.invalid>', 'HUB_PUBLIC_CASTER_HOST': 'caster.essai-public.test',
            'HUB_PUBLIC_CASTER_PORT': '2101'}


def publiques_seules(binaire, base_url, racine, maquettes, seul):
    def etapes(h, base):
        if maquettes:
            comparer_publiques(h.port, Path(maquettes), racine, seul)
        if seul != 'rover':
            groupe_publiques(base_url)(h, base)
    hub_groupe(binaire, base_url, racine, 'publiques', env_publiques(racine), etapes)
    if seul in (None, 'rover'):
        groupe_rover(binaire, base_url, racine)


def groupe_fichiers_connexion(binaire, base_url, racine, maquettes, v2):
    # Premier hub : fichiers servis, aperçu, comparaison aux maquettes (réponses du jeu à la place du
    # hub), page « Connexion » (qui change le nom du hub et pose la double authentification).
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vigie_ui')
    h = socle.Hub(binaire, base_url, 'essai_vigie_ui', racine / 'a', {'ADMIN_PASSWORD': ADMIN_MDP, 'MH_CSP_MODE': 'bloquant', **HORLOGE})
    try:
        verifier(h.attendre(), 'le hub démarre')
        for nom, mime, src, garde in ATTENDUS:
            st, ent, corps = brut(h.port, 'GET', f'/vigie/{nom}')
            if nom == 'sauvegarde.html':
                # Le HTML public laisse la coquille demander la connexion. L'API reste privée.
                code, _, _ = brut(h.port, 'GET', '/api/v1/host/backups')
                verifier(code == 401, f'GET /api/v1/host/backups sans session : connexion obligatoire ({code})')
            verifier(st == 200 and corps == src.read_bytes(), f'GET /vigie/{nom} : fichier source octet pour octet ({st}, {len(corps)} octets)')
            verifier(ent.get('content-type') == mime, f'GET /vigie/{nom} : type {mime} ({ent.get("content-type")})')
            verifier(ent.get('cache-control') == garde, f'GET /vigie/{nom} : garde « {garde} » ({ent.get("cache-control")})')
            verifier(ent.get('x-content-type-options') == 'nosniff', f'GET /vigie/{nom} : nosniff')
            verifier('set-cookie' not in ent, f'GET /vigie/{nom} : aucun témoin posé')
            if mime.startswith('text/html'):
                verifier(ent.get('content-security-policy') == POLITIQUE,
                         f'GET /vigie/{nom} : politique des pages Vigie, bloquante ({ent.get("content-security-policy")})')
            else:
                verifier(ent.get('content-security-policy') == "default-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'",
                         f'GET /vigie/{nom} : rien permis hors des pages ({ent.get("content-security-policy")})')
        for autre in ('/vigie/', '/vigie', '/vigie/Hub.css', '/vigie/hub.css/', '/vigie/hub.css.map', '/vigie/../charte.css',
                      '/vigie/..%2Fcharte.css', '/vigie/polices/', '/vigie/polices/README.md', '/vigie/vigie/hub.css',
                      '/vigie/polices/IBMPlexSans-variable.woff2', '/vigie//hub.css',
                      '/vigie/polices/../hub.css'):
            st, _, corps = brut(h.port, 'GET', autre)
            verifier(st == 404 and corps == b'', f'GET {autre} : 404 sans corps ({st})')
        # Adresse encodée (%68 = « h ») : décodée comme toute adresse, c'est le même fichier.
        st, _, corps = brut(h.port, 'GET', '/vigie/%68ub.css')
        verifier(st == 200 and corps == (ICI / 'vigie' / 'hub.css').read_bytes(), f'GET /vigie/%68ub.css : décodée, même fichier ({st})')
        for m in ('POST', 'PUT', 'DELETE'):
            st, _, _ = brut(h.port, m, '/vigie/hub.css')
            verifier(st == 405, f'{m} /vigie/hub.css : refusé ({st})')
        apercu_non_acquittees(h, base_url)
        if maquettes:
            # Avant l'essai de connexion, qui change le nom du hub : nom par défaut, sous-titre de la maquette.
            comparer(h.port, Path(maquettes), racine, v2)
            if v2:
                comparer_publiques(h.port, Path(maquettes), racine)
        code = node('test-hub-vigie-connexion.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN_MDP)
        verifier(code == 0, f'page « Connexion » dans Chromium (code {code})')
    finally:
        code = h.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def jouer(binaire, base_url, racine, maquettes, v2=True):
    groupe_fichiers_connexion(binaire, base_url, racine, maquettes, v2)
    # Puis chaque groupe de pages dans son propre hub, sur une base neuve (comme dans sa branche).
    groupe_accueil(binaire, base_url, racine)
    hub_groupe(binaire, base_url, racine, 'reseau', {}, groupe_reseau)
    hub_groupe(binaire, base_url, racine, 'bases', {'ESSAI_PUBLICATION': publication.PUBLIQUE}, groupe_bases(base_url))
    hub_groupe(binaire, base_url, racine, 'signal', {}, groupe_signal(base_url))
    hub_groupe(binaire, base_url, racine, 'moderation_bases', {}, groupe_bases_moderation(base_url))
    hub_groupe(binaire, base_url, racine, 'rovers', {}, groupe_rovers(base_url))
    groupe_demo(binaire, base_url, racine)
    groupe_grand_reseau(binaire, base_url, racine)
    groupe_rendu_partiel(binaire, base_url, racine)
    hub_groupe(binaire, base_url, racine, 'alertes', {}, groupe_alertes(base_url))
    groupe_systeme(binaire, base_url, racine)
    hub_groupe(binaire, base_url, racine, 'dns', {}, groupe_dns(base_url))
    hub_groupe(binaire, base_url, racine, 'compte', {}, groupe_compte)
    hub_groupe(binaire, base_url, racine, 'meteo', {}, groupe_meteo)
    hub_groupe(binaire, base_url, racine, 'accord_meteo', {}, groupe_accord_meteo(base_url))
    hub_groupe(binaire, base_url, racine, 'iono', {}, groupe_iono(base_url))
    hub_groupe(binaire, base_url, racine, 'comptes_jetons', env_comptes_jetons(), groupe_comptes_jetons(base_url))
    hub_groupe(binaire, base_url, racine, 'appairages', {}, groupe_appairages(base_url))
    groupe_decipede(binaire, base_url, racine)
    groupe_boutons(binaire, base_url, racine)
    hub_groupe(binaire, base_url, racine, 'calculs', {'SSR_RESERVED_ACCOUNTS': 'partage', 'HOST_AGENT_TOKEN': JETON_AGENT}, groupe_calculs(base_url))
    hub_groupe(binaire, base_url, racine, 'banc', {}, groupe_banc(base_url))
    hub_groupe(binaire, base_url, racine, 'publiques', env_publiques(racine), groupe_publiques(base_url))
    groupe_rover(binaire, base_url, racine)
    audit_reseau(binaire, base_url, racine)
    groupe_hub_vide(binaire, base_url, racine)


def base_offre(h, base_url, base):
    """Base OFFR pour « Proposer au propriétaire » (essai Chromium des bases) : créée par l'API du
    hub ; seule la version de sa Station est posée en base, car le hub ne l'apprend que d'une vraie
    Station (rapport signé, jamais simulé ici)."""
    st, js = login(h.port, 'admin', ADMIN_MDP, None)
    jeton = (js or {}).get('token', '')
    st, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': 'OFFR', 'origin': 'local', 'identifier': 'Essai Vigie proposition'},
                    jeton=jeton)
    verifier(st == 200, f'base OFFR créée par l\'API ({st})')
    st, js = requete(h.port, 'GET', '/api/v1/bases/OFFR', jeton=jeton)
    if (js or {}).get('state') == 'validation':
        st, _ = requete(h.port, 'POST', '/api/v1/bases/OFFR/state', {'state': 'active'}, jeton=jeton)
        verifier(st == 200, f'base OFFR validée par l\'API ({st})')
    publication.contact(h.port, jeton, 'OFFR')
    socle.psql(base_url, base, "INSERT INTO station_versions (mountpoint, edition, arch, version)"
               " VALUES ('OFFR', 'station', 'aarch64-musl', '2.8.3')")


def semer_rovers(base_url, base):
    """Trois sessions de rovers en cours (dont une en mer, au large d'Ouessant) (positions arrondies comme le hub les garde), leur résumé,
    une courte trace et un signalement, écrits en base comme le ferait le relevé du caster : le
    caster n'est pas lancé par cet essai."""
    socle.psql(base_url, base, """
INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, lat, lon, distance_km) VALUES
 (9001, 'client', 'ESSAI', '198.51.100.21', 'rover-essai-a', now() - interval '20 min', now(), 48.111, -1.678, 3.2),
 (9002, 'client', 'ESSAI', '203.0.113.40', 'rover-essai-b', now() - interval '5 min', now(), 47.218, -1.554, 12.0),
 (9003, 'client', 'ESSAI', '203.0.113.41', 'rover-essai-mer', now() - interval '9 min', now(), 48.5, -5.5, 30.0);
INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_nsats, last_alt, speed_ms, gga_count, ttff_s)
 SELECT id, 'pieton', 'pieton', 4, 17, 35, 1.2, 30, 41 FROM sessions WHERE user_agent = 'rover-essai-a';
INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_nsats, last_alt, speed_ms, gga_count, ttff_s)
 SELECT id, 'vehicule', 'vehicule', 5, 14, 20, 15, 12, 55 FROM sessions WHERE user_agent = 'rover-essai-b';
INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_nsats, last_alt, speed_ms, gga_count, ttff_s)
 SELECT id, 'statique', 'statique', 5, 12, 2, 4, 12, 60 FROM sessions WHERE user_agent = 'rover-essai-mer';
INSERT INTO gga_points (session_id, lat, lon, mountpoint, alt, quality, nsats, hdop, diff_age, speed_ms)
 SELECT id, 48.1105 + g * 0.0002, -1.6785 + g * 0.0001, 'ESSAI', 35, 4, 17, 0.8, 1, 1.2 FROM sessions, generate_series(0, 4) g
  WHERE user_agent = 'rover-essai-a';
INSERT INTO rover_flags (session_id, ip, code, level, message)
 SELECT id, ip, 'position_fixe', 'info', 'GGA figée ou position saisie : le rover ne transmet pas sa position réelle'
   FROM sessions WHERE user_agent = 'rover-essai-a';
""")


# Pages comparées à leurs maquettes : un fichier par comparaison dans tests/vigie/ :
# {"page": "connexion.html", "maquette": "connexion.html", "telephone": "telephone-connexion.html",
#  "api": {chemin: réponse}, "noms_propres": {texte de la maquette: valeur}, "ecarts": [écarts listés,
# version 2 seulement]} ; « api » est donné à la page à la place du hub (protocole : mêmes données que
# la maquette).
JEUX = ICI / 'tests' / 'vigie'
BANC = ICI / 'build' / 'pub-banc'  # construit avec essai-vigie-ui (mk/publiques.mk)


def comparer(port, maquettes, racine, v2=True):
    for fj in sorted(JEUX.glob('*.json')):
        j = json.loads(fj.read_text(encoding='utf-8'))
        if j.get('publiques'):
            continue  # pages publiques : comparer_publiques (huitième amendement)
        page, maq, tel = j['page'], j['maquette'], j['telephone']
        f = racine / f'jeu-{fj.stem}.json'
        jeu = {'api': j.get('api', {}), 'noms_propres': j.get('noms_propres', {})}
        if v2 and 'ecarts' in j:
            jeu['ecarts'] = j['ecarts']
        f.write_text(json.dumps(jeu, ensure_ascii=False))
        rapport = racine / f'rapport-{fj.stem}.json'
        code = node('vigie-comparer.cjs', *(['--maquettes', str(maquettes)] if v2 else ['--v1']),
                    '--maquette', str(maquettes / maq), '--telephone', str(maquettes / tel),
                    '--page', f'http://127.0.0.1:{port}/vigie/{page}', '--donnees', str(f), '--sortie', str(rapport))
        verifier(code == 0, f'{page} conforme à ses maquettes {maq} et {tel}{" (version 2)" if v2 else ""} (16 combinaisons, code {code})')


# Pages publiques (huitième amendement) : jeu {"publiques": true, "page": "etat", "chemin": "/etat",
#  "maquette": "etat.html", "donnees": {…}, "noms_propres": {…}, "ecarts": […]} ; la page est écrite
# par le MÊME code C que le hub (build/pub-banc, mh_pub_rendre) à partir des « donnees » (les valeurs de
# la maquette, à la place de la base), servie sur 127.0.0.1 avec la feuille et les polices lues sur le
# vrai hub, puis comparée à <page>.html et <page>.en.html du dossier des maquettes publiques
# (MAQUETTES/../publiques).
def servir_publiques(port_hub, dossier, chemin, page):
    """Petit serveur sur 127.0.0.1 : `chemin`?lang=fr|en → la page écrite par pub-banc ; /vigie/… →
    lu sur le vrai hub (même octets, même type) ; tout le reste → 404."""
    pages = {code: (dossier / f'{page}.{code}.html').read_bytes() for code in ('fr', 'en')}

    class Gestion(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            u = urllib.parse.urlsplit(self.path)
            if u.path == chemin:
                lang = urllib.parse.parse_qs(u.query).get('lang', ['fr'])[0]
                corps, st, ent = pages.get(lang, pages['fr']), 200, {'content-type': 'text/html; charset=utf-8',
                                                                    'content-security-policy': POLITIQUE}
            elif u.path.startswith('/vigie/'):
                st, ent, corps = brut(port_hub, 'GET', u.path)
            else:
                st, ent, corps = 404, {}, b''
            self.send_response(st)
            for k in ('content-type', 'content-security-policy'):
                if ent.get(k):
                    self.send_header(k, ent[k])
            self.send_header('content-length', str(len(corps)))
            self.end_headers()
            self.wfile.write(corps)

    srv = ThreadingHTTPServer(('127.0.0.1', 0), Gestion)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def comparer_publiques(port, maquettes, racine, seul=None):
    banc = BANC
    pub = (maquettes / '..' / 'publiques').resolve()
    for fj in sorted(JEUX.glob('publiques-*.json')):
        j = json.loads(fj.read_text(encoding='utf-8'))
        if not j.get('publiques') or (seul and j['page'] != seul):
            continue
        dossier = racine / f'pub-{fj.stem}'
        dossier.mkdir()
        code = subprocess.run([str(banc), str(fj), str(dossier)], check=False).returncode
        verifier(code == 0, f'{fj.name} : page écrite par le code du hub (pub-banc, code {code})')
        if code != 0:
            continue
        f = racine / f'jeu-{fj.stem}.json'
        f.write_text(json.dumps({'noms_propres': j.get('noms_propres', {}), 'ecarts': j.get('ecarts', [])}, ensure_ascii=False))
        srv = servir_publiques(port, dossier, j['chemin'], j['page'])
        try:
            code = node('vigie-comparer.cjs', '--publiques', '--maquettes', str(pub), '--maquette', str(pub / j['maquette']),
                        '--page', f'http://127.0.0.1:{srv.server_address[1]}{j["chemin"]}', '--donnees', str(f),
                        '--sortie', str(racine / f'rapport-{fj.stem}.json'))
        finally:
            srv.shutdown()
            srv.server_close()
        verifier(code == 0, f'{j["chemin"]} conforme à ses maquettes {j["maquette"]} (fr et en, 1440 et 360 px, clair et sombre : '
                            f'8 combinaisons, version 2, code {code})')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--maquettes', help='dossier des maquettes du hub (comparaison des pages)')
    ap.add_argument('--v1', action='store_true', help='comparaison selon la version 1 du protocole (la version 2 est le défaut)')
    ap.add_argument('--seul-publiques', metavar='PAGE', nargs='?', const='*',
                    help='développement : seulement les pages publiques (essai Chromium et, avec --maquettes, la '
                         'comparaison de PAGE ou de toutes) ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-accueil', action='store_true',
                    help='développement : seulement le groupe « accueil » (preuve de l\'horloge, voir HORLOGE) ; '
                         'jamais à la place de l\'essai complet')
    ap.add_argument('--seul-comptes-jetons', action='store_true',
                    help='développement : seulement les pages « Comptes NTRIP » et « Accès des Stations » ; '
                         'jamais à la place de l\'essai complet')
    ap.add_argument('--seul-compte', action='store_true',
                    help='développement : seulement la page « Mon compte » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-demo', action='store_true',
                    help='développement : seulement le groupe « mode démonstration » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-grand-reseau', action='store_true',
                    help='développement : seulement le groupe « grand réseau » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-rendu-partiel', action='store_true',
                    help='développement : seulement le groupe « rendu partiel » ; jamais à la place de l\'essai complet')
    ap.add_argument('--captures', help='développement : dossier des captures des pages remises')
    ap.add_argument('--seul-meteo', action='store_true',
                    help='développement : seulement la page « Météo et ionosphère » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-accord-meteo', action='store_true',
                    help='développement : seulement l\'accord du propriétaire pour la météo ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-iono', action='store_true',
                    help='développement : seulement l\'ionosphère visible ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-boutons-sauvegarde', action='store_true',
                    help="développement : seulement les boutons de Sauvegarde, avec et sans réponse du hub")
    ap.add_argument('--seul-boutons', action='store_true',
                    help='développement : seulement l\'essai des boutons reliés (S.relier) ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-alertes', action='store_true',
                    help='développement : seulement le groupe « Alertes » et son audit ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-hub-vide', action='store_true',
                    help='développement : seulement le hub neuf sans base ni rover ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-calculs', action='store_true',
                    help='développement : seulement les pages « Calculs GNSS » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-appairages', action='store_true',
                    help='développement : seulement la page « Appairages » ; jamais à la place de l\'essai complet')
    ap.add_argument('--seul-reseau', action='store_true',
                    help='développement : seulement le groupe « Réseau » et son audit ; jamais à la place de l\'essai complet')
    a = ap.parse_args()
    global CAPTURES
    CAPTURES = a.captures
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-vigie-ui-') as d:
        if a.seul_accueil:
            groupe_accueil(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'groupe « accueil » seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_alertes:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'alertes', {}, groupe_alertes(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'groupe « Alertes » et son audit seuls : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_hub_vide:
            groupe_hub_vide(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'hub vide seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_calculs:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'calculs',
                       {'SSR_RESERVED_ACCOUNTS': 'partage', 'HOST_AGENT_TOKEN': JETON_AGENT}, groupe_calculs(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'pages « Calculs GNSS » seules : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_appairages:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'appairages', {}, groupe_appairages(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'page « Appairages » seule : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_reseau:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'reseau', {}, groupe_reseau)
            audit_reseau(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'groupe « Réseau » et son audit seuls : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_comptes_jetons:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'comptes_jetons', env_comptes_jetons(), groupe_comptes_jetons(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'pages « Comptes NTRIP » et « Accès des Stations » seules : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_compte:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'compte', {}, groupe_compte)
            echecs = ECHECS + socle.ECHECS
            print(f'page « Mon compte » seule : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_demo:
            groupe_demo(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'mode démonstration seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_grand_reseau:
            groupe_grand_reseau(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'grand réseau seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_rendu_partiel:
            groupe_rendu_partiel(Path(a.c).resolve(), base_url, Path(d))
            echecs = ECHECS + socle.ECHECS
            print(f'rendu partiel seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_meteo:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'meteo', {}, groupe_meteo)
            echecs = ECHECS + socle.ECHECS
            print(f'page « Météo et ionosphère » seule : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_accord_meteo:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'accord_meteo', {}, groupe_accord_meteo(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'accord du propriétaire pour la météo seul : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_iono:
            hub_groupe(Path(a.c).resolve(), base_url, Path(d), 'iono', {}, groupe_iono(base_url))
            echecs = ECHECS + socle.ECHECS
            print(f'ionosphère visible seule : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_boutons or a.seul_boutons_sauvegarde:
            groupe_boutons(Path(a.c).resolve(), base_url, Path(d), sauvegarde_seule=a.seul_boutons_sauvegarde)
            echecs = ECHECS + socle.ECHECS
            print(f'boutons reliés seuls : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        if a.seul_publiques:
            publiques_seules(Path(a.c).resolve(), base_url, Path(d), a.maquettes, None if a.seul_publiques == '*' else a.seul_publiques)
            echecs = ECHECS + socle.ECHECS
            print(f'pages publiques seules : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
            return 1 if echecs else 0
        jouer(Path(a.c).resolve(), base_url, Path(d), a.maquettes, not a.v1)
        audit_vigie_bases.jouer(Path(a.c).resolve(), base_url, Path(d), verifier, node, HORLOGE)
        audit_vigie_rovers.jouer(Path(a.c).resolve(), base_url, Path(d), verifier, node, HORLOGE)
    echecs = ECHECS + socle.ECHECS
    print(f'essai de l\'interface Vigie : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
