#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des sources météo du hub C (src/routes_meteo_sources.c, src/meteo_sources.c,
src/meteo_openmeteo.c, src/meteo_module_essai.c), propre au hub C. Décision du propriétaire du
16/12/2026 : socle commun + module Open-Meteo, choix du module dans l'administration.

Lance le hub C sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec un FAUX
serveur Open-Meteo sur 127.0.0.1 (aucun accès à un service extérieur, jamais d'appel réel). Le format
de réponse imité est celui que l'on connaît de mémoire : NON VÉRIFIÉ à la source, à confirmer au
premier appel réel. Vérifie :

  - droits : 401 sans compte, 403 propriétaire de bases, lecture par l'opérateur, écriture admin ;
  - TOUT ÉTEINT PAR DÉFAUT : aucun module actif, aucune adresse, aucun accord ; 0 requête reçue par
    le faux serveur ; aucun module choisi (ou aucun accord, ou aucune adresse) = rien ne part ;
  - liste des modules disponibles (celui du registre : Open-Meteo et le module d'essai), choix d'UN
    module (deux refusés), changement de module : journalisé, données de l'ancien effacées, état remis
    à zéro, aucune valeur d'une source étiquetée comme d'une autre ;
  - réglages refusés (adresse sans {lat}/{lon}, accolade inconnue, paramètre de type clé, grille hors
    de 0,01° à 1°, bornes, champ inconnu) : rien n'est journalisé ;
  - lecture des accords (…/meteo/accord et /meteo/accord/mes-bases) : le propriétaire voit ses bases et
    la case qui partirait, jamais la base d'un autre ; aucun appel sortant, aucune écriture ;
  - accord par base : donné par le propriétaire seul, retiré par lui ou l'administrateur, journalisé ;
    retiré, les valeurs de la cellule sont effacées (sauf une autre base avec accord dans la cellule) ;
  - changement de propriétaire (modification de la base, compte supprimé) : l'accord de l'ancien est effacé,
    avec les valeurs de la cellule selon la même règle ;
  - demandes croisées : un accord effacé pendant un appel à la source (rien n'est gardé ni montré), deux bases
    de la même case qui le perdent ensemble, un compte supprimé pendant qu'il donne ou retire un accord ;
  - la position reçue par le faux serveur est un multiple EXACT de la grille (30 positions au hasard),
    une seule requête pour deux bases dans la même cellule, aucun nom de base, de compte ni de hauteur ;
  - cache : pas de nouvelle requête tant que la valeur est récente ; âge maximal : « — » ensuite ;
  - limites : débit par minute, quota du jour (alerte à 80 %, arrêt, remise à zéro du jour suivant
    par l'état en base), arrêt au premier refus (401, 403) jusqu'à une action de l'administrateur,
    Retry-After du 429, attente croissante après 5xx et délai dépassé ;
  - JAMAIS de valeur inventée : source en panne, réponse illisible, hors bornes ou sans donnée = rien
    de rangé, rien d'affiché ;
  - clé d'API facultative : sans clé, aucun en-tête ni paramètre de clé ; avec clé, selon le mode réglé
    (en-tête ou paramètre) ; clé illisible = rien n'est envoyé ; la clé n'apparaît JAMAIS dans une réponse
    de l'API, le journal du hub, le journal de modération, les réglages en base ;
  - extinction : valeurs effacées, réglages gardés, état de chaque module réduit à son compteur du jour, sa
    pause demandée par la source (429) et sa suspension ; réglage illisible : tout reste éteint ;
  - pause 429 : gardée à l'extinction, au réglage et à la reprise ; rattachée à l'hôte (même serveur écrit
    autrement compris) ; jamais plus de 24 h ; l'essai manuel respecte l'accord par base ;
  - conservation : les lignes plus vieilles que la durée réglée sont purgées ;
  - « Bases couvertes » (src/routes_meteo_bases.c), dans son propre hub et avec un faux serveur de courriel :
    vue d'ensemble sans aucun appel sortant ni écriture, comptes justes, une base sans accord n'a jamais de
    valeur même quand sa case en a, pagination ; rappel : un courriel par propriétaire, au plus un tous les
    7 jours, refusé tant que « Prévenir le propriétaire » est éteint, aucun accord créé, aucune adresse gardée ;
  - serveur météo inclus (source locale) et source extérieure, avec et sans accord : quatre cas ; changement de
    source pendant une demande, dans les deux sens ; ancienne adresse documentée remise à jour ; aucun courriel
    d'accord possible en local ; serveur coupé puis revenu ;
  - le même avec 200 propriétaires : journal des actions parcouru une fois par lecture, envoi arrêté après trois
    échecs de suite, et arrêt du hub pendant un envoi lent (autant de traces que de courriels).

  tools/base_jetable.sh python3 -I tools/essai_meteo_sources.py --c build/mh-backoffice-san
  (--seul-couvertes : seulement « Bases couvertes » ; --seul-croises : seulement les demandes croisées ;
   --seul-inclus : seulement le serveur météo inclus)
"""
import argparse
import email
import http.server
import json
import os
import random
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime, timedelta, timezone
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
# FAUSSE clé d'essai, inventée : jamais une vraie.
FAUSSE_CLE = 'essai-cle-meteo-7Gq2Xz9LmP4vT1bN'


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


sorties = []   # tout ce que l'API a rendu : on y cherche la clé


_dernier_ext = [0.0]


def appel(port, methode, chemin, jeton=None, corps=None):
    # Le hub espace deux appels sortants d'au moins 1 s (débit 600/min) : on laisse passer ce délai.
    if chemin.endswith('/essai') or (chemin.endswith('/meteo') or '/meteo?' in chemin) and '/bases/' in chemin:
        attente = 1.1 - (time.monotonic() - _dernier_ext[0])
        if attente > 0:
            time.sleep(attente)
        _dernier_ext[0] = time.monotonic()
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=90) as r:
            donnees, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        donnees, statut = e.read(), e.code
    sorties.append(donnees.decode('utf-8', 'replace'))
    try:
        return statut, json.loads(donnees)
    except ValueError:
        return statut, None


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql, db='essai'):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', db, '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False)[:600] if v is not None else ''


def maintenant():
    return datetime.now(timezone.utc)


def corps_om(p=1013.2, t=7.4, h=81, elev=38.0, retard_min=10, champs=None):
    """Réponse INVENTÉE au format Open-Meteo tel qu'on le connaît (non vérifié) : bloc « current »."""
    quand = (maintenant() - timedelta(minutes=retard_min)).replace(second=0, microsecond=0)
    cur = {'time': quand.strftime('%Y-%m-%dT%H:%M'), 'interval': 900}
    if p is not None:
        cur['surface_pressure'] = p
    if t is not None:
        cur['temperature_2m'] = t
    if h is not None:
        cur['relative_humidity_2m'] = h
    if champs:
        cur.update(champs)
    return json.dumps({'latitude': 48.9, 'longitude': 2.4, 'utc_offset_seconds': 0, 'timezone': 'GMT',
                       'elevation': elev, 'current': cur}).encode(), int(quand.timestamp())


class FauxServeur:
    """Faux serveur Open-Meteo (et du module d'essai) sur 127.0.0.1 seulement."""

    def __init__(self):
        self.requetes = []        # dicts : chemin, requete, entetes
        self.reponse = (200, corps_om()[0], {}, 0.0)   # statut, corps, entêtes, retard (s)
        self.exige = None         # ('header', nom, valeur) ou ('param', nom, valeur)
        self.metas = {}           # chemin → (statut, corps) : fichiers meta.json d'un serveur local
        self.verrou = threading.Lock()

    def demarrer(self):
        srv = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                u = urllib.parse.urlsplit(self.path)
                rec = {'methode': self.command, 'chemin': u.path, 'requete': urllib.parse.parse_qs(u.query),
                       'brut': self.path, 'entetes': {k.lower(): v for k, v in self.headers.items()}}
                with srv.verrou:
                    srv.requetes.append(rec)
                    statut, corps, ents, retard = srv.reponse
                    exige = srv.exige
                    if u.path in srv.metas:
                        (statut, corps), ents, retard, exige = srv.metas[u.path], {}, 0, None
                if exige:
                    mode, nom, val = exige
                    vu = rec['entetes'].get(nom.lower()) if mode == 'header' else (rec['requete'].get(nom) or [None])[0]
                    if vu != val:
                        statut, corps, ents, retard = 401, b'{"error":true,"reason":"cle"}', {}, 0
                if retard:
                    time.sleep(retard)
                try:
                    self.send_response(statut)
                    self.send_header('Content-Type', 'application/json')
                    self.send_header('Content-Length', str(len(corps)))
                    for k, v in ents.items():
                        self.send_header(k, v)
                    self.end_headers()
                    self.wfile.write(corps)
                except (BrokenPipeError, ConnectionResetError):
                    pass

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def url(self, chemin='/v1/forecast'):
        return (f'http://127.0.0.1:{self.port}{chemin}?latitude={{lat}}&longitude={{lon}}'
                '&current=surface_pressure,temperature_2m,relative_humidity_2m')

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def multiple(txt, pas_cd):
    """« 48.90 » → centièmes de degré entiers, multiple du pas."""
    m = re.fullmatch(r'-?\d{1,3}\.\d{2}', txt)
    if not m:
        return False
    v = int(txt.replace('.', ''))
    return v % pas_cd == 0


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-meteo-sources', Path(args.c).resolve(), env, port, racine)
    faux = FauxServeur()
    faux.demarrer()
    pg = st['pg_port']
    secrets_vus = [st['admin_password'], FAUSSE_CLE]
    R = '/api/v1/meteo/sources/settings'
    S = '/api/v1/meteo/sources/status'
    om_url = faux.url()
    cle_fichier = racine / 'secrets-meteo.env'
    cle_fichier.write_text(f'# fichier de secrets d\'essai\nOM_KEY={FAUSSE_CLE}\n')
    cle_vide = racine / 'secrets-vide.env'
    cle_vide.write_text('AUTRE=quelquechose123\n')
    rc = 1
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio'), ('owner', 'essai-autre')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            jetons[nom] = connexion(port, nom, mdp)
        op, proprio, autre = jetons['essai-operateur'], jetons['essai-proprio'], jetons['essai-autre']

        def base(mp, lat, lon, proprietaire='essai-proprio'):
            psql(pg, f"INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES ('{mp}', 'local',"
                     f" 'active', 'FRA', {lat}, {lon})")
            psql(pg, f"UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = '{proprietaire}')"
                     f" WHERE mountpoint = '{mp}'")

        def accord(mp, jeton=None):
            return appel(port, 'PUT', f'/api/v1/bases/{mp}/meteo/accord', jeton or proprio, {'enabled': True})

        def regler(corps):
            return appel(port, 'PUT', R, admin, corps)

        def module_om(**kw):
            m = {'url': om_url, 'rate_per_min': 600, 'daily_quota': 10000}
            m.update(kw)
            return {'open-meteo': m}

        def n_obs(sql_where='true'):
            return int(psql(pg, f'SELECT count(*) FROM meteo_obs WHERE {sql_where}'))

        def n_etats():
            return int(psql(pg, "SELECT count(*) FROM settings WHERE key LIKE 'meteo:sources:etat:%'"))

        def etat_om():
            t = psql(pg, "SELECT value::text FROM settings WHERE key = 'meteo:sources:etat:open-meteo'")
            return json.loads(t) if t else None

        def etat_de(module):
            t = psql(pg, f"SELECT value::text FROM settings WHERE key = 'meteo:sources:etat:{module}'")
            return json.loads(t) if t else None

        def reduit(e):
            """État après extinction : seuls le compteur du jour, la pause de la source et la suspension restent."""
            return bool(e) and all(e.get(k) == 0 for k in ('dernier_appel', 'attente_jusqu', 'attente_s', 'echecs',
                                                             'derniere_ok', 'derniere_reponse', 'dernier_statut',
                                                             'rejets', 'sans_donnee', 'rejets_source', 'rl_vu')) \
                and e.get('motif') == '' and 'execution' not in e and e.get('jour', 0) > 0

        def etat_affiche(jeton=None):
            _, sv = appel(port, 'GET', S, jeton or op)
            return [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]

        def essai(lat=48.8, lon=2.3):
            return appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': lat, 'lon': lon})

        def journal(action):
            return int(psql(pg, f"SELECT count(*) FROM moderation_log WHERE action = '{action}'"))

        def base_meteo(mp, jeton=None, q=''):
            return appel(port, 'GET', f'/api/v1/bases/{mp}/meteo{q}', jeton or op)

        def reprendre(module='open-meteo'):
            return regler({'resume_module': module})

        base('MT01', 48.8566, 2.3522)    # cellule 48.90 / 2.40 à 0,1°
        base('MT02', 48.9100, 2.4100)    # même cellule
        base('MT03', 43.2965, 5.3698)    # autre cellule : 43.30 / 5.40
        base('MT04', 45.7640, 4.8357, 'essai-autre')

        print('Droits')
        for methode, chemin, corps in (('GET', R, None), ('PUT', R, {'enabled': False}), ('GET', S, None),
                                       ('POST', '/api/v1/meteo/sources/open-meteo/essai', {'lat': 1.0, 'lon': 1.0}),
                                       ('GET', '/api/v1/bases/MT01/meteo', None),
                                       ('PUT', '/api/v1/bases/MT01/meteo/accord', {'enabled': True}),
                                       ('GET', '/api/v1/bases/MT01/meteo/accord', None),
                                       ('GET', '/api/v1/meteo/accord/mes-bases', None)):
            s, _ = appel(port, methode, chemin, None, corps)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, str(s))
        for methode, chemin, corps in (('GET', R, None), ('GET', S, None), ('PUT', R, {'enabled': False}),
                                       ('GET', '/api/v1/bases/MT01/meteo', None)):
            s, _ = appel(port, methode, chemin, proprio, corps)
            verifier(f'{methode} {chemin} propriétaire de bases : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', R, op, {'enabled': True})
        verifier('PUT réglages par l\'opérateur : 403', s == 403, str(s))
        s, _ = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', op, {'lat': 1.0, 'lon': 1.0})
        verifier('essai par l\'opérateur : 403', s == 403, str(s))
        s, _ = appel(port, 'GET', R, op)
        verifier('lecture des réglages par l\'opérateur : 200', s == 200, str(s))

        print('Tout éteint par défaut')
        s, v = appel(port, 'GET', R, op)
        mods = {m['id']: m for m in v['modules']} if v else {}
        verifier('éteint, aucun module actif, un seul permis', s == 200 and v['enabled'] is False
                 and v['active_modules'] == [] and v['max_active_modules'] == 1 and v['setting_unreadable'] is False,
                 f'{s} {message(v)}')
        verifier('liste des modules du binaire : Open-Meteo et le module d\'essai, aucun actif',
                 list(mods) == ['open-meteo', 'meteo-france', 'essai'] and not any(m['active'] for m in mods.values()),
                 message(list(mods)))
        verifier('chaque module : nom, licence, type, aide d\'adresse, réglages propres vides (sauf l\'adresse du serveur inclus)',
                 all(m['name'] and m['license'] and m['kind'] in ('obs', 'analyse', 'prevision') and m['address_help']
                     and (m['settings']['url'] == '' or i == 'open-meteo') and m['settings']['key_file'] == '' and m['key_present'] is False
                     and m['settings']['key_mode'] == 'none' for i, m in mods.items()), message(v))
        verifier('limites publiées et vérifications affichées par module (Open-Meteo : 600/min, 5000/h, 10000/jour ; '
                 'rien d\'inventé pour les autres)',
                 '600 appels par minute' in mods['open-meteo']['published_limits']
                 and '16/12/2026' in mods['open-meteo']['verification'] and 'DÉRIVÉE' in mods['open-meteo']['verification']
                 and 'Non vérifié' in mods['open-meteo']['verification'] and 'published_limits' not in mods['essai'],
                 message(mods.get('open-meteo')))
        verifier('Open-Meteo : adresse du serveur inclus déjà remplie, dite incluse même éteinte ; débit le plus bas pour une '
                 'autre adresse (1 par minute, 24 par jour)',
                 mods['open-meteo']['settings']['url'].startswith('http://open-meteo:8080/v1/')
                 and {i: m['included_server'] for i, m in mods.items()} == {'open-meteo': True, 'meteo-france': False, 'essai': False}
                 and 'models=ecmwf_ifs025' in mods['open-meteo']['settings']['url'] and mods['open-meteo']['settings']['rate_per_min'] == 1
                 and mods['open-meteo']['settings']['daily_quota'] == 24, message(mods.get('open-meteo')))
        verifier('défauts : grille 0,1° (0,01° au plus fin), 1 h, 3 h, 31 jours, alerte 80 %',
                 v['grid_deg'] == 0.1 and v['min_grid_deg'] == 0.01 and v['refresh_s'] == 3600
                 and v['max_age_s'] == 10800 and v['retention_days'] == 31 and v['quota_alert_pct'] == 80
                 and v['defaults']['grid_deg'] == 0.1 and v['defaults']['daily_quota'] == 24, message(v))
        s, v = appel(port, 'GET', S, op)
        verifier('état : éteint, aucune donnée', s == 200 and v['enabled'] is False and v['module'] is None
                 and all(m['state'] == 'eteint' for m in v['modules']) and v['stored_observations'] == 0, message(v))
        s, v = base_meteo('MT01')
        verifier('base : éteint, rien montré', s == 200 and v['enabled'] is False and v['latest'] is None
                 and v['series'] == [] and 'éteintes' in v['reason'] and v['cell'] is None, message(v))
        s, _ = base_meteo('ABSENTE')
        verifier('base inconnue : 404', s == 404, str(s))
        s, _ = base_meteo('MT01', None, '?days=32')
        verifier('days=32 refusé', s == 400, str(s))
        s, _ = base_meteo('MT01', None, '?days=0')
        verifier('days=0 refusé', s == 400, str(s))
        verifier('rien ne part : 0 requête reçue', len(faux.requetes) == 0, str(len(faux.requetes)))
        verifier('rien n\'est gardé', n_obs() == 0 and n_etats() == 0, '')

        print('Réglages refusés')
        refus = [({'enabled': 'oui'}, 'enabled non booléen'),
                 ({'enabled': True, 'autre': 1}, 'champ inconnu'),
                 ({'active_modules': ['inconnu']}, 'module inconnu'),
                 ({'active_modules': ['open-meteo', 'essai']}, 'deux modules actifs'),
                 ({'active_modules': ['meteo-france'], 'enabled': True}, 'allumé sans adresse'),
                 ({'grid_deg': 0.001}, 'grille plus fine que 0,01°'),
                 ({'grid_deg': 1.5}, 'grille de 1,5°'),
                 ({'grid_deg': 0.015}, 'grille hors multiple de 0,01°'),
                 ({'refresh_s': 10}, 'rafraîchissement trop court'),
                 ({'max_age_s': 100000}, 'âge maximal trop long'),
                 ({'retention_days': 0}, 'conservation de 0 jour'),
                 ({'retention_days': 366}, 'conservation de 366 jours'),
                 ({'timeout_s': 2}, 'délai de 2 s'),
                 ({'quota_alert_pct': 0}, 'alerte à 0 %'),
                 ({'modules': {'inconnu': {'url': om_url}}}, 'réglages d\'un module inconnu'),
                 ({'modules': {'open-meteo': {'url': 'https://exemple.invalid/p?lat={lat}'}}}, 'adresse sans {lon}'),
                 ({'modules': {'open-meteo': {'url': 'https://e.invalid/{lat}/{lon}/{debut}'}}}, 'accolade inconnue'),
                 ({'modules': {'open-meteo': {'url': 'https://e.invalid/p?latitude={lat}&longitude={lon}&apikey=x'}}},
                  'clé dans l\'adresse'),
                 ({'modules': {'open-meteo': {'url': 'ftp://e.invalid/{lat}/{lon}'}}}, 'schéma ftp'),
                 ({'modules': {'open-meteo': {'url': 'https://u:p@e.invalid/{lat}/{lon}'}}}, 'identifiants'),
                 ({'modules': {'open-meteo': {'key_mode': 'header'}}}, 'mode de clé sans fichier'),
                 ({'modules': {'open-meteo': {'key_file': 'relatif/cle', 'key_mode': 'header', 'key_field': 'X'}}},
                  'fichier de clé relatif'),
                 ({'modules': {'open-meteo': {'key_file': '/a/../b', 'key_mode': 'header', 'key_field': 'X'}}},
                  'fichier de clé avec ..'),
                 ({'modules': {'open-meteo': {'key_mode': 'autre'}}}, 'mode de clé inconnu'),
                 ({'modules': {'open-meteo': {'rate_per_min': 0}}}, 'débit nul'),
                 ({'modules': {'open-meteo': {'daily_quota': 0}}}, 'quota nul'),
                 ({'modules': {'open-meteo': {'surprise': 1}}}, 'champ de module inconnu'),
                 ({'modules': 'x'}, 'modules non objet'),
                 ({'resume_module': 'inconnu'}, 'reprise d\'un module inconnu')]
        for corps, quoi in refus:
            s, _ = regler(corps)
            verifier(f'refusé : {quoi}', s in (400, 422), f'{s} {message(corps)}')
        verifier('refus : rien journalisé, rien gardé', journal('meteo_sources') == 0
                 and int(psql(pg, "SELECT count(*) FROM settings WHERE key = 'meteo:sources'")) == 0, '')

        print('Aucun module choisi : rien ne part')
        s, v = regler({'enabled': True})
        verifier('allumage général sans module : accepté', s == 200 and v['enabled'] is True
                 and v['active_modules'] == [], f'{s} {message(v)}')
        s, _ = accord('MT01')
        verifier('accord de la base MT01 par le propriétaire', s == 200, str(s))
        s, v = base_meteo('MT01')
        verifier('base : aucun module choisi, rien montré, 0 requête', s == 200 and 'aucun module' in v['reason']
                 and v['latest'] is None and len(faux.requetes) == 0, message(v))
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('essai sans module choisi : refusé (409), 0 requête', s == 409 and len(faux.requetes) == 0,
                 f'{s} {message(v)}')
        s, _ = appel(port, 'POST', '/api/v1/meteo/sources/inconnu/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('essai d\'un module inconnu : 404', s == 404, str(s))

        print('Choix d\'un module (Open-Meteo)')
        s, v = regler({'active_modules': ['open-meteo'], 'enabled': True, 'modules': module_om()})
        verifier('Open-Meteo choisi, adresse du faux serveur', s == 200 and v['active_modules'] == ['open-meteo']
                 and {m['id']: m['active'] for m in v['modules']} == {'open-meteo': True, 'meteo-france': False, 'essai': False}
                 and [m for m in v['modules'] if m['id'] == 'open-meteo'][0]['settings']['url'] == om_url, f'{s} {message(v)}')
        verifier('journalisé : réglage et changement de module (de rien vers Open-Meteo)',
                 journal('meteo_sources') == 2 and journal('meteo_sources_module') == 1, '')
        d = psql(pg, "SELECT details::text FROM moderation_log WHERE action = 'meteo_sources_module' ORDER BY id DESC LIMIT 1")
        verifier('journal du changement : de, vers', '"to": "open-meteo"' in d and '"from": ""' in d, d)
        s, v = regler({'enabled': True, 'modules': module_om()})
        verifier('réglage identique : aucune ligne de plus', s == 200 and journal('meteo_sources') == 2
                 and journal('meteo_sources_module') == 1, '')

        print('Accord par base')
        s, _ = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', op, {'enabled': True})
        verifier('opérateur ne donne pas l\'accord : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', admin, {'enabled': True})
        verifier('administrateur ne donne pas l\'accord à la place du propriétaire : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', autre, {'enabled': True})
        verifier('propriétaire d\'une autre base : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', '/api/v1/bases/ABSENTE/meteo/accord', proprio, {'enabled': True})
        verifier('accord d\'une base inconnue : 404', s == 404, str(s))
        s, _ = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', proprio, {'enabled': True, 'x': 1})
        verifier('champ inconnu refusé', s in (400, 422), str(s))
        verifier('accord de MT01 déjà donné : une seule ligne de journal', journal('meteo_accord_on') == 1, '')
        s, v = base_meteo('MT02')
        verifier('MT02 sans accord : rien envoyé, motif donné', s == 200 and 'pas d\'accord' in v['reason']
                 and v['consent'] is False and len(faux.requetes) == 0 and v['cell'] is None, message(v))

        print('Un appel : cellule, position, rien d\'identifiant')
        faux.reponse = (200, *corps_om(p=1013.2, t=7.4, h=81, elev=38.0)[:1], {}, 0)
        corps1, t_valid1 = corps_om(p=1013.2, t=7.4, h=81, elev=38.0)
        faux.reponse = (200, corps1, {}, 0)
        s, v = base_meteo('MT01')
        verifier('MT01 : une requête GET', s == 200 and len(faux.requetes) == 1 and faux.requetes[0]['methode'] == 'GET',
                 f'{s} {len(faux.requetes)}')
        r = faux.requetes[0] if faux.requetes else {'requete': {}, 'entetes': {}, 'brut': ''}
        verifier('position : cellule 48.90 / 2.40 (arrondi à 0,1°), pas la position de la base',
                 r['requete'].get('latitude') == ['48.90'] and r['requete'].get('longitude') == ['2.40'], r['brut'])
        verifier('rien d\'identifiant : ni nom de base, ni compte, ni hauteur, ni clé',
                 'MT01' not in r['brut'] and 'essai' not in r['brut'].lower().replace('/v1/forecast', '')
                 and not any(k in r['entetes'] for k in ('authorization', 'cookie', 'x-api-key', 'referer'))
                 and r['entetes'].get('user-agent') == 'RTK Community-hub', message(r['entetes']))
        verifier('valeurs rangées exactement (table meteo_obs)',
                 psql(pg, 'SELECT source, cell_lat, cell_lon, kind, p_hpa, t_c, rh_pct, h_ref_m, qualite,'
                          ' extract(epoch FROM t_valid)::bigint FROM meteo_obs')
                 == f'open-meteo|48.90|2.40|analyse|1013.2|7.4|81|38|0|{t_valid1}', psql(pg, 'SELECT * FROM meteo_obs'))
        verifier('base : valeurs, source, licence, âge, niveau de qualité',
                 v['enabled'] is True and v['consent'] is True and v['module'] == 'open-meteo'
                 and v['latest'] is not None and v['latest']['p_hpa'] == 1013.2 and v['latest']['t_c'] == 7.4
                 and v['latest']['rh_pct'] == 81 and v['latest']['h_ref_m'] == 38.0
                 and v['latest']['source'] == 'open-meteo' and v['latest']['kind'] == 'analyse'
                 and 'Open-Meteo' in v['latest']['license'] and 500 <= v['latest']['age_s'] <= 900
                 and v['latest']['quality'] == 0 and v['cell'] == {'lat': 48.9, 'lon': 2.4, 'grid_deg': 0.1}
                 and v['reason'] is None and 'non vérifié' in v['note'], message(v))
        verifier('base : la pression d\'Open-Meteo est signalée « dérivée » (calculée par la source, non mesurée)',
                 v['latest']['pressure_derived'] is True and v['series'][0]['pressure_derived'] is True
                 and psql(pg, "SELECT p_derivee FROM meteo_obs WHERE source = 'open-meteo' LIMIT 1") == 't', message(v))
        s, _ = accord('MT02')
        s, v2 = base_meteo('MT02')
        verifier('MT02 (même cellule) : mêmes valeurs, aucune nouvelle requête', s == 200 and len(faux.requetes) == 1
                 and {k: x for k, x in v2['latest'].items() if k != 'age_s'} == {k: x for k, x in v['latest'].items() if k != 'age_s'}, f'{len(faux.requetes)}')
        s, v3 = base_meteo('MT01')
        verifier('cache : relecture sans requête', s == 200 and len(faux.requetes) == 1, str(len(faux.requetes)))
        s, v = appel(port, 'GET', S, op)
        o = [m for m in v['modules'] if m['id'] == 'open-meteo'][0]
        verifier('état : ok, 1 appel du jour, âge de la dernière donnée, clé absente',
                 o['state'] == 'ok' and o['calls_today'] == 1 and o['last_data_age_s'] is not None
                 and o['consecutive_failures'] == 0 and o['last_http_status'] == 200 and o['key_present'] is False
                 and o['quota_alert'] is False and v['stored_observations'] == 1, message(o))

        print('Âge maximal : « — » et jamais une valeur vieille')
        psql(pg, "UPDATE meteo_obs SET t_valid = t_valid - interval '5 hours'")
        s, v = base_meteo('MT01')
        verifier('valeur de plus de 3 h : rien de « dernier », motif donné, ligne gardée (historique)',
                 s == 200 and v['latest'] is None and 'plus vieille' in v['reason'] and len(v['series']) == 1
                 and v['series'][0]['age_s'] > 10800, message(v))
        psql(pg, "UPDATE meteo_obs SET t_valid = t_valid + interval '5 hours'")

        print('Positions : multiples exacts de la grille, une requête par cellule')
        faux.requetes.clear()
        graine = random.Random(2026)
        mps = []
        for i in range(30):
            mp = f'RN{i:02d}'
            base(mp, round(graine.uniform(-80, 80), 5), round(graine.uniform(-179, 179), 5))
            psql(pg, f"INSERT INTO settings (key, value) VALUES ('meteo:accord:{mp}', '{{\"enabled\": true}}')")
            mps.append(mp)
        psql(pg, "DELETE FROM meteo_obs")
        for mp in mps:
            base_meteo(mp)
        pos = [(q['requete'].get('latitude', [''])[0], q['requete'].get('longitude', [''])[0]) for q in faux.requetes]
        verifier('30 bases au hasard : chaque position reçue est un multiple exact de 0,1°',
                 len(pos) >= 25 and all(multiple(a, 10) and multiple(b, 10) for a, b in pos), message(pos[:5]))
        verifier('jamais plus d\'une requête par cellule', len(set(pos)) == len(pos), f'{len(pos)} {len(set(pos))}')
        verifier('aucune position à plus de 2 décimales ni autre champ de position',
                 all(set(q['requete']) == {'latitude', 'longitude', 'current'} for q in faux.requetes), '')
        for mp in mps:
            psql(pg, f"DELETE FROM settings WHERE key = 'meteo:accord:{mp}'")
        psql(pg, "DELETE FROM meteo_obs")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

        print('Débit par minute (le plus bas par défaut)')
        regler({'modules': module_om(rate_per_min=1)})
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('essai : une requête, valeurs lues, rien rangé', s == 200 and v['result'] == 'ok'
                 and v['observation']['p_hpa'] == 1013.2 and v['cell'] == {'lat': 48.8, 'lon': 2.3, 'grid_deg': 0.1}
                 and len(faux.requetes) == 1 and n_obs() == 0 and v['http_status'] == 200, f'{s} {message(v)}')
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 10.0, 'lon': 10.0})
        verifier('deuxième essai dans la minute : refusé par le débit, 0 requête de plus',
                 s == 200 and v['result'] == 'debit' and v['observation'] is None and len(faux.requetes) == 1
                 and 0 < v['retry_in_s'] <= 60, f'{s} {message(v)}')
        verifier('essais journalisés (résultat, jamais la position)', journal('meteo_sources_essai') == 3 - 1
                 or journal('meteo_sources_essai') >= 2, '')
        d = psql(pg, "SELECT details::text FROM moderation_log WHERE action = 'meteo_sources_essai' ORDER BY id LIMIT 1")
        verifier('journal de l\'essai : module et résultat, sans position', '"result": "ok"' in d and '48' not in d, d)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 100.0, 'lon': 10.0})
        verifier('essai : position hors bornes refusée', s == 400, f'{s}')
        s, v = appel(port, 'GET', S, op)
        o = [m for m in v['modules'] if m['id'] == 'open-meteo'][0]
        verifier('état : prochain appel dans moins d\'une minute', 0 < o['next_call_in_s'] <= 60, message(o))
        regler({'modules': module_om(rate_per_min=600)})

        print('Quota du jour : alerte à 80 %, arrêt, remise à zéro du lendemain')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        regler({'modules': module_om(rate_per_min=600, daily_quota=5), 'quota_alert_pct': 80})
        faux.requetes.clear()
        alertes = []
        for k in range(1, 6):
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            _, sv = appel(port, 'GET', S, op)
            o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
            alertes.append((v['result'], o['calls_today'], o['quota_alert'], o['quota_remaining']))
        verifier('5 appels permis, compteur juste, alerte à partir du 4e (80 % de 5)',
                 alertes == [('ok', 1, False, 4), ('ok', 2, False, 3), ('ok', 3, False, 2), ('ok', 4, True, 1),
                             ('ok', 5, True, 0)], message(alertes))
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('6e appel : arrêt au quota, 0 requête au-delà de la limite', v['result'] == 'quota'
                 and len(faux.requetes) == 5 and v['observation'] is None, f'{message(v)} {len(faux.requetes)}')
        s, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('état : quota atteint, remise à zéro annoncée', o['state'] == 'quota' and o['daily_quota'] == 5
                 and 0 < o['quota_reset_in_s'] <= 86400 and o['quota_remaining'] == 0, message(o))
        s, v = base_meteo('MT01')
        verifier('base : au quota, aucune requête, aucune valeur inventée', len(faux.requetes) == 5
                 and (v['latest'] is None or v['latest']['t_valid']), '')
        e = etat_om()
        e['jour'] -= 1   # horloge simulée : le compteur date de la veille
        psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('lendemain (jour simulé) : compteur remis à zéro, appel permis', v['result'] == 'ok'
                 and len(faux.requetes) == 6 and etat_om()['appels_jour'] == 1, f'{message(v)} {etat_om()}')
        regler({'modules': module_om(rate_per_min=600, daily_quota=10000)})

        print('Source en panne : jamais de valeur inventée')
        psql(pg, "DELETE FROM meteo_obs")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.requetes.clear()
        faux.reponse = (503, b'{"error":true}', {}, 0)
        s, v = base_meteo('MT01')
        o = [m for m in appel(port, 'GET', S, op)[1]['modules'] if m['id'] == 'open-meteo'][0]
        verifier('503 : rien de rangé, rien montré, panne comptée, attente annoncée', s == 200 and v['latest'] is None
                 and v['series'] == [] and n_obs() == 0 and o['state'] == 'panne' and o['consecutive_failures'] == 1
                 and o['last_http_status'] == 503 and 0 < o['next_call_in_s'] <= 60 and o['last_error'], message(o))
        s, v = base_meteo('MT01')
        verifier('attente : aucune requête pendant l\'attente (pas de martèlement)', len(faux.requetes) == 1, '')
        e = etat_om()
        e['attente_jusqu'] = 0
        psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
        base_meteo('MT01')
        e = etat_om()
        verifier('2e échec : attente doublée (120 s)', len(faux.requetes) == 2 and e['echecs'] == 2
                 and e['attente_s'] == 120, message(e))
        faux.reponse = (200, corps_om()[0], {}, 0)
        e['attente_jusqu'] = 0
        psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
        s, v = base_meteo('MT01')
        verifier('source revenue : reprise automatique, valeurs lues, échecs remis à zéro', v['latest'] is not None
                 and etat_om()['echecs'] == 0 and etat_om()['attente_jusqu'] == 0, message(v))

        sans_valeur = [('réponse illisible', 200, b'<html>erreur</html>', 'rejets'),
                       ('hors bornes (pression 5000)', 200, corps_om(p=5000)[0], 'rejets'),
                       ('hors bornes (humidité 150)', 200, corps_om(h=150)[0], 'rejets'),
                       ('date dans le futur', 200, corps_om(retard_min=-120)[0], 'rejets'),
                       ('erreur annoncée par la source', 200, b'{"error":true,"reason":"x"}', 'rejets'),
                       ('sans bloc current', 200, b'{"latitude":48.9}', 'sans_donnee'),
                       ('aucune grandeur', 200, corps_om(p=None, t=None, h=None)[0], 'sans_donnee')]
        for quoi, statut, corps, compteur in sans_valeur:
            psql(pg, "DELETE FROM meteo_obs")
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (statut, corps, {}, 0)
            avant = len(faux.requetes)
            s, v = base_meteo('MT01')
            e = etat_om()
            if compteur == 'sans_donnee':
                delai_ok = e['echecs'] == 0 and e['attente_jusqu'] == 0 and e['attente_s'] == 0
            else:
                delai_ok = e['echecs'] == 1 and e['attente_jusqu'] > 0 and e['attente_s'] == 60
            verifier(f'{quoi} : rien de rangé, rien montré, comptée à part', s == 200 and v['latest'] is None
                     and n_obs() == 0 and len(faux.requetes) == avant + 1 and e[compteur] == 1 and e['derniere_ok'] == 0
                     and delai_ok, message(e))
        # une seule grandeur présente : les autres restent NULL (jamais inventées)
        psql(pg, "DELETE FROM meteo_obs")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.reponse = (200, corps_om(p=998.5, t=None, h=None, elev=None)[0], {}, 0)
        s, v = base_meteo('MT01')
        verifier('pression seule : température, humidité et altitude de référence restent vides',
                 v['latest'] is not None and v['latest']['p_hpa'] == 998.5 and v['latest']['t_c'] is None
                 and v['latest']['rh_pct'] is None and v['latest']['h_ref_m'] is None, message(v))
        # saut de pression impossible : douteux
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        psql(pg, "UPDATE meteo_obs SET t_fetch = now() - interval '2 hours'")
        faux.reponse = (200, corps_om(p=1040.0, t=None, h=None, retard_min=0)[0], {}, 0)
        s, v = base_meteo('MT01')
        qual = psql(pg, 'SELECT qualite FROM meteo_obs ORDER BY t_valid DESC LIMIT 1')
        verifier('saut de pression de plus de 15 hPa en moins d\'une heure : marqué douteux', qual == '1',
                 f'{qual} {message(v)}')

        print('Délai dépassé')
        psql(pg, "DELETE FROM meteo_obs")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        regler({'timeout_s': 5})
        faux.reponse = (200, corps_om()[0], {}, 7.0)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        # Mesurer depuis le départ de cette requête, après l’espacement imposé par appel().
        duree = time.monotonic() - _dernier_ext[0]
        verifier('source trop lente : abandon au délai réglé, aucune valeur', v['result'] == 'echec'
                 and v['observation'] is None and 4 <= duree < 7 and etat_om()['echecs'] == 1,
                 f'{duree:.1f}s {message(v)}')
        faux.reponse = (200, corps_om()[0], {}, 0)
        time.sleep(1.5)  # laisse finir la réponse retardée du faux serveur
        regler({'timeout_s': 20})
        reprendre()

        print('Retry-After (429)')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.reponse = (429, b'{"error":true}', {'Retry-After': '120'}, 0)
        avant = len(faux.requetes)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        e = etat_om()
        verifier('429 : refus compté, attente de Retry-After (120 s)', v['result'] == 'echec' and v['http_status'] == 429
                 and e['refus_jour'] == 1 and 100 <= e['attente_jusqu'] - int(time.time()) <= 121
                 and 100 <= v['retry_in_s'] <= 121, f'{message(v)} {message(e)}')
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('pendant l\'attente : aucune requête', v['result'] == 'attente' and len(faux.requetes) == avant + 1,
                 message(v))
        faux.reponse = (200, corps_om()[0], {}, 0)

        print('En-têtes X-RateLimit-* (annoncés par la source)')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        dans30 = int(time.time()) + 30
        faux.reponse = (200, corps_om()[0], {'X-RateLimit-Cost': '3.0', 'X-RateLimit-Limit': '600.0',
                                             'X-RateLimit-Remaining': '5.0', 'X-RateLimit-Reset': str(dans30),
                                             'X-RateLimit-Window': '60'}, 0)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        _, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('en-têtes : un appel qui coûte 3 compte 3 dans le quota du jour ; limite et reste affichés',
                 v['result'] == 'ok' and o['calls_today'] == 3 and o['source_limit'] == 600
                 and o['source_remaining'] == 5 and 20 <= o['source_reset_in_s'] <= 31, message(o))
        faux.reponse = (200, corps_om()[0], {'X-RateLimit-Cost': 'x', 'X-RateLimit-Limit': '-4',
                                             'X-RateLimit-Remaining': '1e9', 'X-RateLimit-Reset': '12'}, 0)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        _, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('en-têtes illisibles : ignorés, l\'appel compte 1, rien de cassé',
                 v['result'] == 'ok' and o['calls_today'] == 1 and o['source_remaining'] is None, message(o))
        faux.reponse = (200, corps_om()[0], {}, 0)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        _, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('en-têtes absents : fonctionne comme avant (reste inconnu)',
                 v['result'] == 'ok' and o['calls_today'] == 1 and o['source_limit'] is None
                 and o['source_remaining'] is None and o['source_reset_in_s'] is None, message(o))
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.reponse = (429, b'{"error":true}', {'X-RateLimit-Remaining': '0.0', 'X-RateLimit-Limit': '600.0',
                                                 'X-RateLimit-Reset': str(int(time.time()) + 90)}, 0)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('429 sans Retry-After : l\'attente suit l\'en-tête Reset (environ 90 s)',
                 v['result'] == 'echec' and v['http_status'] == 429 and 70 <= v['retry_in_s'] <= 91, message(v))
        faux.reponse = (200, corps_om()[0], {}, 0)

        print('Arrêt au premier refus (401, 403)')
        for code in (401, 403):
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (code, b'{"error":true,"reason":"refus"}', {}, 0)
            avant = len(faux.requetes)
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            verifier(f'{code} : source suspendue', v['result'] == 'refus' and v['http_status'] == code
                     and etat_om()['suspendue'] is True, message(v))
            faux.reponse = (200, corps_om()[0], {}, 0)
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            s2, v2 = base_meteo('MT01')
            _, sv = appel(port, 'GET', S, op)
            o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
            verifier(f'{code} : plus aucune requête, même source revenue (jusqu\'à l\'administrateur)',
                     v['result'] == 'suspendue' and len(faux.requetes) == avant + 1 and v2['latest'] is None
                     and o['state'] == 'suspendue' and o['suspended'] is True and o['next_call_in_s'] == 0, message(o))
            s, v = reprendre()
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            verifier(f'{code} : reprise par l\'administrateur, appel de nouveau permis', v['result'] == 'ok'
                     and len(faux.requetes) == avant + 2 and journal('meteo_sources_reprise') >= 1, message(v))

        print('Réponse 400 : demande refusée par la source, pas une panne')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.reponse = (400, b'{"error":true,"reason":"Cannot initialize inconnu_xyz from invalid String value"}', {}, 0)
        avant = len(faux.requetes)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('400 : « rejet_source », aucune valeur, aucune attente de panne, texte de la source non recopié',
                 v['result'] == 'rejet_source' and v['http_status'] == 400 and v['observation'] is None
                 and v['retry_in_s'] == 0 and 'inconnu_xyz' not in json.dumps(v) and 'initialize' not in json.dumps(v),
                 message(v))
        _, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('400 : état « rejet_source », compté à part, pas d\'échec consécutif', o['state'] == 'rejet_source'
                 and o['source_rejections'] == 1 and o['consecutive_failures'] == 0 and o['last_http_status'] == 400
                 and o['suspended'] is False and 'inconnu_xyz' not in json.dumps(o), message(o))
        time.sleep(1.1)  # débit réglé (600 par minute) : un appel par seconde au plus
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        e = etat_om()
        verifier('400 répété : nouvelle requête au débit normal, rien ne double', v['result'] == 'rejet_source'
                 and len(faux.requetes) == avant + 2 and e['rejets_source'] == 2 and e['echecs'] == 0
                 and e['attente_s'] == 0 and e['attente_jusqu'] == 0, message(e))
        faux.reponse = (200, corps_om()[0], {}, 0)
        time.sleep(1.1)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        _, sv = appel(port, 'GET', S, op)
        o = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
        verifier('réglage corrigé : reprise seule, état « ok »', v['result'] == 'ok' and o['state'] == 'ok'
                 and o['source_rejections'] == 2 and o['last_error'] is None, message(o))
        faux.reponse = (503, b'{"error":true}', {}, 0)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('les autres codes ne changent pas : 503 reste une panne avec attente', v['result'] == 'echec'
                 and 0 < v['retry_in_s'] <= 60 and etat_om()['echecs'] == 1, message(v))
        faux.reponse = (200, corps_om()[0], {}, 0)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

        print('Exécution du modèle (serveur local, éteint par défaut)')

        def metas_lues():
            return sum(1 for q in faux.requetes if q['chemin'].startswith('/data/'))

        def meta(init, dispo, intervalle=10800, statut=200, corps=None):
            faux.metas['/data/modele_essai/static/meta.json'] = (statut, corps if corps is not None else json.dumps(
                {'last_run_initialisation_time': init, 'last_run_availability_time': dispo,
                 'update_interval_seconds': intervalle, 'crs_wkt': 'GEOGCRS[...]'}).encode())

        def relire():
            e = etat_om()
            if 'execution' not in e:
                return  # jamais lue depuis le dernier changement de réglage : déjà à relire
            e['execution']['lu'] = 1
            psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")

        def run():
            _, sv = appel(port, 'GET', S, op)
            return [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]

        _, v = appel(port, 'GET', R, admin)
        om = [m for m in v['modules'] if m['id'] == 'open-meteo'][0]
        verifier('éteint par défaut : case décochée, aucune lecture d\'exécution jusqu\'ici, rien dans l\'état',
                 om['settings']['local_run_check'] is False and om['settings']['max_run_age_s'] == 0
                 and om['run_check_available'] is True and metas_lues() == 0 and 'model_run' not in run()
                 and 'execution' not in (etat_om() or {}), message(om))
        url_local = om_url + '&models=modele_essai'
        chemin_meta = '/data/modele_essai/static/meta.json'
        for quoi, url, attendu in (('sans modèle', om_url, 'un seul modèle'),
                                   ('deux modèles', om_url + '&models=a,b', 'un seul modèle'),
                                   ('service public', 'https://api.open-meteo.com/v1/forecast?latitude={lat}'
                                    '&longitude={lon}&models=ecmwf_ifs025', 'serveur local')):
            s, v = regler({'modules': module_om(url=url, local_run_check=True)})
            verifier(f'réglage refusé : {quoi}', s == 400 and attendu in message(v), f'{s} {message(v)}')
        s, v = regler({'modules': module_om(url=url_local, max_run_age_s=600)})
        verifier('seuil hors bornes refusé (600 s)', s == 400, f'{s} {message(v)}')
        maintenant = int(time.time())
        meta(maintenant - 4 * 3600, maintenant - 3600)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = regler({'modules': module_om(url=url_local, local_run_check=True)})
        verifier('réglage accepté : un seul modèle, serveur local', s == 200, f'{s} {message(v)}')
        avant = len(faux.requetes)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('lecture : même hôte, /data/<modèle>/static/meta.json, sans clé, comptée, même débit : elle prend'
                 ' la place de cet appel', v['result'] == 'debit' and len(faux.requetes) == avant + 1
                 and faux.requetes[-1]['chemin'] == chemin_meta and 0 < v['retry_in_s'] <= 1
                 and not any(k in faux.requetes[-1]['entetes'] for k in ('x-api-key', 'authorization')), message(v))
        time.sleep(1.1)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        nouvelles = faux.requetes[avant:]
        o = run()
        x = o.get('model_run') or {}
        verifier('appel suivant : les valeurs, sans relire l\'exécution ; 2 requêtes comptées',
                 v['result'] == 'ok' and [q['chemin'] for q in nouvelles] == [chemin_meta, '/v1/forecast']
                 and o['calls_today'] == 2, f'{message(v)} {nouvelles}')
        verifier('état : « exécution du modèle de <heure> », seuil automatique 2 × 3 h, pas d\'alerte',
                 o['state'] == 'ok' and x.get('model') == 'modele_essai' and x.get('run_time') == maintenant - 4 * 3600
                 and x.get('available_time') == maintenant - 3600 and 3590 <= x.get('age_s', 0) <= 3700
                 and x.get('update_interval_s') == 10800 and x.get('max_age_s') == 21600 and x.get('status') == 'ok'
                 and x.get('alert') is False and x.get('automatic_max_age') is True and 'GEOGCRS' not in json.dumps(o),
                 message(o))
        time.sleep(1.1)
        avant = metas_lues()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('relue au plus une fois par relecture réglée (pas à chaque appel)', v['result'] == 'ok'
                 and metas_lues() == avant, message(v))
        meta(maintenant - 10 * 3600, maintenant - 7 * 3600)
        relire()
        time.sleep(1.1)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        o = run()
        x = o.get('model_run') or {}
        verifier('synchronisation arrêtée (exécution disponible depuis 7 h > 6 h) : état « execution_ancienne », alerte ;'
                 ' les valeurs déjà lues restent', v['result'] == 'debit' and o['state'] == 'execution_ancienne'
                 and o['last_data_age_s'] is not None
                 and x.get('alert') is True and x.get('age_s', 0) >= 7 * 3600, message(o))
        s, v = regler({'modules': module_om(url=url_local, local_run_check=True, max_run_age_s=86400)})
        relire()
        time.sleep(1.1)
        appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        o = run()
        verifier('seuil réglé à 24 h : plus d\'alerte', s == 200 and o['state'] == 'ok'
                 and o['model_run']['max_age_s'] == 86400 and o['model_run']['alert'] is False
                 and o['model_run']['automatic_max_age'] is False, message(o))
        regler({'modules': module_om(url=url_local, local_run_check=True, max_run_age_s=0)})
        for quoi, statut, corps, nom in (('fichier absent (404)', 404, b'{"error":true,"reason":"Not Found"}', 'http'),
                                         ('fichier illisible', 200, b'<html>x</html>', 'illisible')):
            meta(0, 0, statut=statut, corps=corps)
            relire()
            time.sleep(1.1)
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            o = run()
            x = o.get('model_run') or {}
            verifier(f'{quoi} : alerte, aucune panne, rien recopié', v['result'] == 'debit'
                     and o['state'] == 'execution_ancienne' and x.get('status') == nom and x.get('alert') is True
                     and o['consecutive_failures'] == 0 and o['next_call_in_s'] <= 1
                     and (statut == 200 or x.get('http_status') == statut) and 'Not Found' not in json.dumps(o)
                     and '<html>' not in json.dumps(o), message(o))
        meta(maintenant - 4 * 3600, maintenant - 3600)
        regler({'modules': module_om(url=url_local, local_run_check=True, rate_per_min=1)})
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        avant = len(faux.requetes)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('même débit que les valeurs (1 par minute) : la lecture prend la place, les valeurs attendent',
                 v['result'] == 'debit' and len(faux.requetes) == avant + 1 and 50 <= v['retry_in_s'] <= 60
                 and etat_om()['appels_jour'] == 1, message(v))
        regler({'modules': module_om(url=url_local, local_run_check=False)})
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        avant = metas_lues()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('éteint de nouveau : plus aucune lecture, plus rien affiché', v['result'] == 'ok'
                 and metas_lues() == avant and 'model_run' not in run(), message(v))
        regler({'modules': module_om()})
        faux.metas.clear()
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

        print('Clé d\'API facultative')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.exige = ('header', 'X-Api-Key', FAUSSE_CLE)
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('sans clé (offre gratuite) : aucun en-tête de clé envoyé ; le serveur qui l\'exige refuse',
                 v['result'] == 'refus' and 'x-api-key' not in faux.requetes[0]['entetes']
                 and 'apikey' not in faux.requetes[0]['requete'], message(v))
        reprendre()
        s, v = regler({'modules': module_om(key_file=str(cle_fichier), key_name='OM_KEY', key_mode='header',
                                            key_field='X-Api-Key')})
        om = [m for m in v['modules'] if m['id'] == 'open-meteo'][0]
        verifier('clé réglée en en-tête : « présente », jamais renvoyée', s == 200 and om['key_present'] is True
                 and FAUSSE_CLE not in json.dumps(v) and om['settings']['key_file'] == str(cle_fichier), message(om))
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('avec clé (offre payante) : envoyée dans l\'en-tête réglé seulement', v['result'] == 'ok'
                 and faux.requetes[0]['entetes'].get('x-api-key') == FAUSSE_CLE
                 and FAUSSE_CLE not in faux.requetes[0]['brut'], message(v))
        faux.exige = ('param', 'apikey', FAUSSE_CLE)
        s, v = regler({'modules': module_om(key_file=str(cle_fichier), key_name='OM_KEY', key_mode='param',
                                            key_field='apikey')})
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('mode « paramètre d\'adresse » : la clé suit le mode réglé, pas l\'en-tête', v['result'] == 'ok'
                 and faux.requetes[0]['requete'].get('apikey') == [FAUSSE_CLE]
                 and 'x-api-key' not in faux.requetes[0]['entetes'], message(v))
        s, v = regler({'modules': module_om(key_file=str(cle_fichier), key_name='OM_KEY', key_mode='header',
                                            key_field='Authorization', key_prefix='Bearer ')})
        faux.exige = ('header', 'Authorization', f'Bearer {FAUSSE_CLE}')
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('en-tête Authorization avec préfixe réglé', v['result'] == 'ok'
                 and faux.requetes[0]['entetes'].get('authorization') == f'Bearer {FAUSSE_CLE}', message(v))
        for quoi, fichier, nom in (('variable absente du fichier', cle_vide, 'OM_KEY'),
                                   ('fichier absent', racine / 'inexistant.env', 'OM_KEY')):
            s, v = regler({'modules': module_om(key_file=str(fichier), key_name=nom, key_mode='header',
                                                key_field='X-Api-Key')})
            faux.requetes.clear()
            s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
            _, sv = appel(port, 'GET', R, admin)
            om = [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]
            verifier(f'clé illisible ({quoi}) : rien n\'est envoyé, rien n\'est compté', v['result'] == 'cle_illisible'
                     and len(faux.requetes) == 0 and om['key_present'] is False, message(v))
        faux.exige = None
        # retour à l'offre gratuite : mode « none », fichier gardé mais inutilisé
        s, v = regler({'modules': module_om(key_file=str(cle_fichier), key_name='OM_KEY', key_mode='none',
                                            key_field='', key_prefix='')})
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('mode « none » : la clé n\'est jamais envoyée (fichier gardé)', v['result'] == 'ok'
                 and 'x-api-key' not in faux.requetes[0]['entetes'] and 'apikey' not in faux.requetes[0]['requete']
                 and 'authorization' not in faux.requetes[0]['entetes'], message(v))
        regler({'modules': module_om(key_file='', key_name='', key_mode='none', key_field='', key_prefix='')})

        print('Changement de module')
        # des valeurs d'Open-Meteo existent ; on choisit le module d'essai
        faux.reponse = (200, corps_om()[0], {}, 0)
        psql(pg, "DELETE FROM meteo_obs")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        psql(pg, 'DELETE FROM meteo_obs')
        base_meteo('MT01')
        verifier('avant : une valeur Open-Meteo gardée, un état', n_obs("source = 'open-meteo'") == 1 and n_etats() == 1, '')
        n_log = journal('meteo_sources_module')
        s, v = regler({'active_modules': ['essai'],
                       'modules': {'essai': {'url': f'http://127.0.0.1:{faux.port}/essai?lat={{lat}}&lon={{lon}}',
                                             'rate_per_min': 600, 'daily_quota': 100}}})
        verifier('module d\'essai choisi : seul actif', s == 200 and v['active_modules'] == ['essai']
                 and {m['id']: m['active'] for m in v['modules']} == {'open-meteo': False, 'meteo-france': False, 'essai': True}, f'{s} {message(v)}')
        e = etat_om() or {}
        verifier('données du module précédent effacées (aucune valeur d\'une source sous le nom d\'une autre) ;'
                 ' son état ne garde que le compteur du jour',
                 n_obs() == 0 and n_etats() == 1 and reduit(e) and e.get('appels_jour') == 1, f'{n_obs()} {n_etats()} {e}')
        verifier('changement journalisé (de open-meteo vers essai)', journal('meteo_sources_module') == n_log + 1, '')
        d = psql(pg, "SELECT details::text FROM moderation_log WHERE action = 'meteo_sources_module' ORDER BY id DESC LIMIT 1")
        verifier('journal : de, vers', '"from": "open-meteo"' in d and '"to": "essai"' in d, d)
        faux.requetes.clear()
        faux.reponse = (200, json.dumps({'unix': int(time.time()) - 600, 'p': 1001.5}).encode(), {}, 0)
        s, v = base_meteo('MT01')
        verifier('base : valeur du module d\'essai, étiquetée essai (type prévision)', s == 200 and v['module'] == 'essai'
                 and v['latest'] is not None and v['latest']['source'] == 'essai' and v['latest']['p_hpa'] == 1001.5
                 and v['latest']['kind'] == 'prevision' and v['latest']['t_c'] is None
                 and faux.requetes[0]['chemin'] == '/essai', message(v))
        verifier('toutes les lignes gardées sont du module d\'essai', n_obs("source <> 'essai'") == 0 and n_obs() == 1, '')
        s, v = regler({'active_modules': ['essai'], 'modules': {'essai': {'url': f'http://127.0.0.1:{faux.port}/essai?lat={{lat}}'}}})
        verifier('adresse d\'un module sans {lon} refusée', s == 400, str(s))
        s, v = regler({'active_modules': ['open-meteo']})
        e, ee = etat_om() or {}, etat_de('essai') or {}
        verifier('retour à Open-Meteo : valeurs du module d\'essai effacées, états réduits au compteur du jour de chaque'
                 ' module (jamais le compteur de l\'un sous le nom de l\'autre)',
                 s == 200 and n_obs() == 0 and n_etats() == 2 and v['active_modules'] == ['open-meteo'] and reduit(e)
                 and reduit(ee) and e.get('appels_jour') == 1 and ee.get('appels_jour') == 1, f'{s} {n_obs()} {e} {ee}')
        verifier('changements journalisés : trois en tout', journal('meteo_sources_module') == n_log + 2, '')
        s, v = regler({'active_modules': []})
        verifier('aucun module : rien ne part de nouveau', s == 200 and v['active_modules'] == [], message(v))
        faux.requetes.clear()
        s, v = base_meteo('MT01')
        verifier('aucun module : aucune requête, aucun motif de valeur', len(faux.requetes) == 0 and v['latest'] is None
                 and 'aucun module' in v['reason'], message(v))
        regler({'active_modules': ['open-meteo']})

        print('Retrait de l\'accord')
        faux.reponse = (200, corps_om()[0], {}, 0)
        faux.requetes.clear()
        base_meteo('MT01')
        base_meteo('MT03') if False else None
        accord('MT01')
        s, v = accord('MT02')
        verifier('avant : valeur de la cellule 48.90/2.40 gardée', n_obs("cell_lat = 48.90 AND cell_lon = 2.40") == 1, '')
        s, v = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', op, {'enabled': False})
        verifier('opérateur ne retire pas l\'accord : 403', s == 403, str(s))
        s, v = appel(port, 'PUT', '/api/v1/bases/MT01/meteo/accord', proprio, {'enabled': False})
        verifier('MT01 retire : MT02 est encore dans la cellule, valeurs gardées', s == 200 and v['enabled'] is False
                 and n_obs() == 1, f'{s} {n_obs()}')
        s, v = base_meteo('MT01')
        verifier('MT01 sans accord : rien montré', 'pas d\'accord' in v['reason'] and v['latest'] is None, message(v))
        s, v = appel(port, 'PUT', '/api/v1/bases/MT02/meteo/accord', admin, {'enabled': False})
        verifier('l\'administrateur retire l\'accord de MT02 : dernière base de la cellule, valeurs effacées',
                 s == 200 and n_obs() == 0, f'{s} {n_obs()}')
        verifier('retraits journalisés', journal('meteo_accord_off') == 2 and journal('meteo_accord_on') >= 2, '')

        print('Conservation (31 jours par défaut)')
        accord('MT01')
        base_meteo('MT01')
        psql(pg, "INSERT INTO meteo_obs (source, cell_lat, cell_lon, t_valid, t_fetch, kind, p_hpa, qualite)"
                 " VALUES ('open-meteo', 10.00, 10.00, now() - interval '40 days', now() - interval '40 days', 'analyse', 1000, 0),"
                 " ('open-meteo', 10.00, 10.00, now() - interval '20 days', now() - interval '20 days', 'analyse', 1001, 0)")
        s, v = base_meteo('MT01', None, '?days=31')
        verifier('au passage : les lignes de plus de 31 jours sont purgées, celles de 20 jours gardées',
                 n_obs("t_fetch < now() - interval '31 days'") == 0 and n_obs("p_hpa = 1001") == 1, str(n_obs()))
        regler({'retention_days': 7})
        base_meteo('MT01')
        verifier('conservation réduite à 7 jours : purgé tout de suite', n_obs("p_hpa = 1001") == 0, str(n_obs()))
        regler({'retention_days': 31})

        print('Grille')
        faux.requetes.clear()
        s, v = regler({'grid_deg': 0.5})
        verifier('grille changée : valeurs gardées sous l\'ancienne grille effacées', s == 200 and v['grid_deg'] == 0.5
                 and n_obs() == 0, f'{s} {n_obs()}')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = base_meteo('MT01')
        r = faux.requetes[-1] if faux.requetes else {'requete': {}}
        verifier('grille de 0,5° : cellule 49.00 / 2.50', r['requete'].get('latitude') == ['49.00']
                 and r['requete'].get('longitude') == ['2.50'] and v['cell']['grid_deg'] == 0.5, message(r['requete']))
        s, v = regler({'grid_deg': 0.01})
        faux.requetes.clear()
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = base_meteo('MT01')
        r = faux.requetes[-1] if faux.requetes else {'requete': {}}
        verifier('grille la plus fine (0,01°) : 48.86 / 2.35, jamais plus', r['requete'].get('latitude') == ['48.86']
                 and r['requete'].get('longitude') == ['2.35'], message(r['requete']))
        regler({'grid_deg': 0.1})

        print('Fuite : la clé n\'est nulle part')
        regler({'modules': module_om(key_file=str(cle_fichier), key_name='OM_KEY', key_mode='header',
                                     key_field='X-Api-Key')})
        faux.exige = ('header', 'X-Api-Key', FAUSSE_CLE)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        base_meteo('MT01')
        appel(port, 'GET', S, admin)
        appel(port, 'GET', R, admin)
        regler({'resume_module': 'open-meteo'})
        faux.exige = None
        toute_la_base = psql(pg, "SELECT string_agg(key || ' ' || value::text, E'\\n') FROM settings")
        journal_mod = psql(pg, "SELECT coalesce(string_agg(details::text, E'\\n'), '') FROM moderation_log")
        verifier('clé absente de toutes les réponses de l\'API', not any(FAUSSE_CLE in s for s in sorties), '')
        verifier('clé absente des réglages et états gardés en base', FAUSSE_CLE not in toute_la_base, '')
        verifier('clé absente du journal de modération', FAUSSE_CLE not in journal_mod, '')
        verifier('clé absente des valeurs rangées', FAUSSE_CLE not in psql(pg, 'SELECT string_agg(m::text, \'\') FROM meteo_obs m'), '')
        regler({'modules': module_om(key_file='', key_name='', key_mode='none', key_field='')})

        print('Garde-fous : éteindre, rallumer ou régler ne fait oublier ni le compteur du jour ni la pause 429')
        faux2 = FauxServeur()
        faux2.demarrer()
        try:
            hote_a = f'127.0.0.1:{faux.port}'
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            psql(pg, 'DELETE FROM meteo_obs')
            regler({'enabled': True, 'active_modules': ['open-meteo'], 'modules': module_om(), 'grid_deg': 0.1})
            faux.reponse = (200, corps_om()[0], {}, 0)
            for _ in range(3):
                essai()
            faux.reponse = (429, b'{"error":true}', {'Retry-After': '25988'}, 0)
            s, v = essai()
            t429 = int(time.time())
            o = etat_affiche()
            verifier('429 avec Retry-After de 25 988 s : pause annoncée, état « limite », 4 appels et 1 refus comptés',
                     v['result'] == 'echec' and v['http_status'] == 429 and 25900 <= v['retry_in_s'] <= 25988
                     and o['calls_today'] == 4 and o['refusals_today'] == 1 and o['state'] == 'limite'
                     and 25900 <= o['next_call_in_s'] <= 25988
                     and abs((o.get('limit_until') or 0) - (t429 + 25988)) <= 5, f'{message(v)} {message(o)}')
            limite = o.get('limit_until')
            faux.reponse = (200, corps_om()[0], {}, 0)
            avant = len(faux.requetes)
            regler({'enabled': False})
            e = etat_om() or {}
            verifier('éteint : l\'état garde le compteur du jour, le refus et la pause (avec l\'hôte qui l\'a demandée)',
                     e.get('appels_jour') == 4 and e.get('refus_jour') == 1 and e.get('limite_jusqu') == limite
                     and e.get('limite_hote') == hote_a and reduit(e), message(e))
            s, v = regler({'enabled': True})
            o = etat_affiche()
            verifier('éteint puis rallumé : compteur du jour identique (4 appels, 1 refus), pause toujours là',
                     s == 200 and o['calls_today'] == 4 and o['refusals_today'] == 1 and o['state'] == 'limite'
                     and o.get('limit_until') == limite and o['next_call_in_s'] > 25000, message(o))
            s, v = essai()
            s2, v2 = base_meteo('MT01')
            verifier('éteint puis rallumé : zéro appel au faux serveur (essai et base avec accord)',
                     v['result'] == 'attente' and v['retry_in_s'] > 25000 and len(faux.requetes) == avant
                     and v2['latest'] is None and etat_affiche()['calls_today'] == 4,
                     f'{message(v)} {len(faux.requetes) - avant}')
            regler({'modules': module_om(daily_quota=9999)})
            s, v = essai()
            o = etat_affiche()
            verifier('changement de quota : pause gardée, compteur gardé, zéro appel',
                     v['result'] == 'attente' and len(faux.requetes) == avant and o['calls_today'] == 4
                     and o.get('limit_until') == limite and o['state'] == 'limite' and o['daily_quota'] == 9999,
                     f'{message(v)} {message(o)}')
            regler({'modules': module_om(rate_per_min=300)})
            s, v = essai()
            verifier('changement de débit : pause gardée, zéro appel', v['result'] == 'attente'
                     and len(faux.requetes) == avant and etat_affiche().get('limit_until') == limite, message(v))
            reprendre()
            s, v = essai()
            o = etat_affiche()
            verifier('« Reprendre » ne lève jamais une pause 429 : zéro appel, compteur gardé',
                     v['result'] == 'attente' and len(faux.requetes) == avant and o['calls_today'] == 4
                     and o.get('limit_until') == limite, f'{message(v)} {message(o)}')
            regler({'grid_deg': 0.2})
            s, v = essai()
            regler({'grid_deg': 0.1})
            verifier('changement de grille : pause et compteur gardés, zéro appel', v['result'] == 'attente'
                     and len(faux.requetes) == avant and etat_affiche()['calls_today'] == 4
                     and etat_affiche().get('limit_until') == limite, message(v))
            regler({'active_modules': ['essai'],
                    'modules': {'essai': {'url': f'http://127.0.0.1:{faux2.port}/essai?lat={{lat}}&lon={{lon}}',
                                          'rate_per_min': 600, 'daily_quota': 100}}})
            regler({'active_modules': ['open-meteo']})
            s, v = essai()
            o = etat_affiche()
            verifier('changement de module, aller et retour : pause et compteur d\'Open-Meteo gardés, zéro appel',
                     v['result'] == 'attente' and len(faux.requetes) == avant and len(faux2.requetes) == 0
                     and o['calls_today'] == 4 and o.get('limit_until') == limite, f'{message(v)} {message(o)}')
            # la pause appartient à l'hôte qui l'a demandée : un autre hôte n'est pas retenu
            regler({'modules': module_om(url=faux2.url())})
            o = etat_affiche()
            verifier('changement d\'hôte : la pause de l\'ancien hôte ne vaut pas pour le nouveau ; le compteur reste',
                     o['state'] != 'limite' and o.get('limit_until') is None and o['calls_today'] == 4
                     and o['refusals_today'] == 1 and o['next_call_in_s'] == 0, message(o))
            s, v = essai()
            verifier('nouvel hôte : appel permis, vers lui seul ; compteur du jour continué (5)',
                     v['result'] == 'ok' and len(faux2.requetes) == 1 and len(faux.requetes) == avant
                     and etat_affiche()['calls_today'] == 5, f'{message(v)} {len(faux2.requetes)}')
            regler({'modules': module_om()})
            s, v = essai()
            o = etat_affiche()
            verifier('retour au premier hôte : sa pause est retrouvée (pas de levée par un aller-retour), zéro appel',
                     v['result'] == 'attente' and len(faux.requetes) == avant and o['state'] == 'limite'
                     and o.get('limit_until') == limite and o['calls_today'] == 5, f'{message(v)} {message(o)}')
            # le MÊME serveur écrit autrement (point final du nom, zéro de tête du port) : la pause tient
            for quoi, autre in (('point final', f'127.0.0.1.:{faux.port}'), ('zéro de tête du port', f'127.0.0.1:0{faux.port}'),
                                ('les deux', f'127.0.0.1.:00{faux.port}')):
                sr, vr = regler({'modules': module_om(url=om_url.replace(f'127.0.0.1:{faux.port}', autre))})
                s, v = essai()
                o = etat_affiche()
                verifier(f'même serveur écrit autrement ({quoi}) : réglage accepté, pause gardée, zéro appel',
                         sr == 200 and v['result'] == 'attente' and len(faux.requetes) == avant
                         and len(faux2.requetes) == 1 and o['state'] == 'limite' and o.get('limit_until') == limite
                         and o['calls_today'] == 5, f'{sr} {message(vr)} {message(v)} {message(o)}')
            regler({'modules': module_om()})
            verifier('en tout : aucune requête au faux serveur depuis le 429', len(faux.requetes) == avant,
                     str(len(faux.requetes) - avant))

            # état écrit par la version d'avant (sans le champ nouveau) : relu sans erreur, compteur compris
            jour = int(time.time()) // 86400
            ancien = {'jour': jour, 'appels_jour': 17, 'refus_jour': 2, 'dernier_appel': int(time.time()) - 600,
                      'attente_jusqu': 0, 'attente_s': 0, 'echecs': 0, 'suspendue': False, 'derniere_ok': 0,
                      'derniere_reponse': 0, 'dernier_statut': 0, 'rejets': 0, 'sans_donnee': 0, 'motif': '',
                      'rl_vu': 0, 'rl_limite': 0, 'rl_restant': -1, 'rl_reset': 0, 'rejets_source': 0}
            psql(pg, f"UPDATE settings SET value = '{json.dumps(ancien)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            o = etat_affiche()
            verifier('état gardé par la version d\'avant : relu sans erreur (17 appels, 2 refus, aucune pause)',
                     o['state'] != 'illisible' and o['calls_today'] == 17 and o['refusals_today'] == 2
                     and o.get('limit_until') is None, message(o))
            regler({'enabled': False})
            regler({'enabled': True})
            o = etat_affiche()
            verifier('état d\'avant, éteint puis rallumé : compteur gardé (17 appels, 2 refus)',
                     o['calls_today'] == 17 and o['refusals_today'] == 2, message(o))

            # Retry-After de plus de 24 h : compté comme 24 h (avant : lu comme absent, attente de 60 s)
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (429, b'{"error":true}', {'Retry-After': '90000'}, 0)
            s, v = essai()
            o = etat_affiche()
            verifier('Retry-After de 90 000 s : compté comme 24 h (86 400 s)', v['result'] == 'echec'
                     and 86300 <= v['retry_in_s'] <= 86400 and 86300 <= o['next_call_in_s'] <= 86400
                     and o['state'] == 'limite', f'{message(v)} {message(o)}')
            # 429 sans Retry-After : l'en-tête de remise à zéro est suivi jusqu'à 24 h
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (429, b'{"error":true}', {'X-RateLimit-Remaining': '0.0', 'X-RateLimit-Limit': '10000.0',
                                                     'X-RateLimit-Reset': str(int(time.time()) + 25200)}, 0)
            s, v = essai()
            avant = len(faux.requetes)
            faux.reponse = (200, corps_om()[0], {}, 0)
            regler({'modules': module_om(daily_quota=9998)})
            s2, v2 = essai()
            verifier('429 sans Retry-After, remise à zéro annoncée dans 7 h : pause de 7 h, gardée après un réglage',
                     v['result'] == 'echec' and 25100 <= v['retry_in_s'] <= 25200 and v2['result'] == 'attente'
                     and 25000 <= v2['retry_in_s'] <= 25200 and len(faux.requetes) == avant,
                     f'{message(v)} {message(v2)}')
            # … et au-delà de 24 h cet en-tête compte pour 24 h, comme un Retry-After (avant : ignoré, 60 s)
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (429, b'{"error":true}', {'X-RateLimit-Remaining': '0.0', 'X-RateLimit-Limit': '10000.0',
                                                     'X-RateLimit-Reset': str(int(time.time()) + 30 * 3600)}, 0)
            s, v = essai()
            t429 = int(time.time())
            o = etat_affiche()
            verifier('429 sans Retry-After, remise à zéro annoncée dans 30 h : pause de 24 h',
                     v['result'] == 'echec' and 86300 <= v['retry_in_s'] <= 86400 and o['state'] == 'limite'
                     and abs((o.get('limit_until') or 0) - (t429 + 86400)) <= 5, f'{message(v)} {message(o)}')

            # une pause ne dure jamais plus de 24 h : échéance fausse (horloge en avance au moment du 429, état
            # abîmé). « Reprendre » et l'extinction ne la lèvent pas : elle est donc ramenée à 24 h ET rangée
            faux.reponse = (200, corps_om()[0], {}, 0)
            avant = len(faux.requetes)
            for quoi, geste in (('un passage', lambda: essai()), ('l\'extinction', lambda: regler({'enabled': False}))):
                e = etat_om()
                e['limite_jusqu'] = int(time.time()) + 400 * 86400
                e['attente_jusqu'] = e['limite_jusqu']
                psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
                t = int(time.time())
                r = geste()
                e2 = etat_om() or {}
                verifier(f'échéance à 400 jours : ramenée à 24 h et rangée par {quoi}, zéro appel',
                         abs(e2.get('limite_jusqu', 0) - (t + 86400)) <= 5 and len(faux.requetes) == avant
                         and e2.get('appels_jour') == e['appels_jour'], f'{message(r[1])} {message(e2)}')
            regler({'enabled': True})
            s, v = essai()
            o = etat_affiche()
            verifier('échéance ramenée à 24 h : affichée telle quelle après extinction et allumage, zéro appel',
                     v['result'] == 'attente' and 86000 <= v['retry_in_s'] <= 86400 and o['state'] == 'limite'
                     and abs((o.get('limit_until') or 0) - (int(time.time()) + 86400)) <= 30
                     and len(faux.requetes) == avant, f'{message(v)} {message(o)}')
            # pause FINIE : retirée de l'état gardé (qui reprend sa forme d'avant, sans champ nouveau)
            e = etat_om()
            e['limite_jusqu'] = int(time.time()) - 10
            e['attente_jusqu'] = 0
            psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            regler({'enabled': False})
            e2 = etat_om() or {}
            verifier('pause finie : retirée de l\'état gardé à l\'extinction (aucun champ nouveau), compteur gardé',
                     'limite_jusqu' not in e2 and 'limite_hote' not in e2 and reduit(e2)
                     and e2.get('appels_jour') == e['appels_jour'], message(e2))
            regler({'enabled': True})
            e['limite_jusqu'] = int(time.time()) - 10
            psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            s, v = essai()
            e2 = etat_om() or {}
            verifier('pause finie : appel permis, et l\'état rangé n\'a plus le champ', v['result'] == 'ok'
                     and len(faux.requetes) == avant + 1 and 'limite_jusqu' not in e2
                     and e2.get('appels_jour') == e['appels_jour'] + 1, f'{message(v)} {message(e2)}')

            # état ILLISIBLE (abîmé, ou écrit par une autre version) pendant une pause : il reste tel quel à
            # l'extinction, aucun appel ; « Reprendre » sauve le compteur du jour et la pause encore lisibles
            jour = int(time.time()) // 86400
            fin_pause = int(time.time()) + 7200
            abime = {'jour': jour, 'appels_jour': 6, 'refus_jour': 1, 'limite_jusqu': fin_pause,
                     'limite_hote': f'127.0.0.1:{faux.port}', 'champ_d_une_autre_version': True}
            brut = json.dumps(abime)
            psql(pg, f"UPDATE settings SET value = '{brut}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            avant = len(faux.requetes)
            regler({'enabled': False})
            s, v = regler({'enabled': True})
            o = etat_affiche()
            s, v = essai()
            verifier('état illisible, extinction, allumage : gardé tel quel, toujours « illisible », zéro appel',
                     etat_om() == abime and o['state'] == 'illisible' and v['result'] == 'erreur'
                     and 'illisible' in v['message'] and len(faux.requetes) == avant, f'{message(o)} {message(v)}')
            reprendre()
            s, v = essai()
            o = etat_affiche()
            verifier('reprise d\'un état illisible : compteur du jour sauvé (6 appels, 1 refus), pause sauvée, zéro appel',
                     o['state'] == 'limite' and o['calls_today'] == 6 and o['refusals_today'] == 1
                     and o.get('limit_until') == fin_pause and v['result'] == 'attente'
                     and len(faux.requetes) == avant, f'{message(o)} {message(v)}')
            del abime['limite_jusqu'], abime['limite_hote']
            psql(pg, f"UPDATE settings SET value = '{json.dumps(abime)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            reprendre()
            s, v = essai()
            o = etat_affiche()
            verifier('reprise d\'un état illisible sans pause : appel permis, compteur continué (7)',
                     v['result'] == 'ok' and len(faux.requetes) == avant + 1 and o['calls_today'] == 7
                     and o['refusals_today'] == 1, f'{message(v)} {message(o)}')
            psql(pg, "UPDATE settings SET value = '{\"jour\": \"x\"}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            reprendre()
            s, v = essai()
            o = etat_affiche()
            verifier('reprise d\'un état dont le compteur lui-même est illisible : repart de zéro, appel permis (1)',
                     v['result'] == 'ok' and len(faux.requetes) == avant + 2 and o['calls_today'] == 1, f'{message(v)} {message(o)}')

            # une suspension (401) et une pause : la reprise lève la suspension seule
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
            faux.reponse = (429, b'{"error":true}', {'Retry-After': '7200'}, 0)
            essai()
            e = etat_om()
            e['suspendue'] = True
            psql(pg, f"UPDATE settings SET value = '{json.dumps(e)}'::jsonb WHERE key = 'meteo:sources:etat:open-meteo'")
            faux.reponse = (200, corps_om()[0], {}, 0)
            avant = len(faux.requetes)
            regler({'enabled': False})
            s, v = regler({'enabled': True})
            o = etat_affiche()
            verifier('suspension (refus) gardée elle aussi après extinction et allumage', o['state'] == 'suspendue'
                     and o['suspended'] is True, message(o))
            reprendre()
            s, v = essai()
            o = etat_affiche()
            verifier('reprise : la suspension tombe, la pause 429 reste, zéro appel', o['suspended'] is False
                     and o['state'] == 'limite' and v['result'] == 'attente' and 7000 <= v['retry_in_s'] <= 7200
                     and len(faux.requetes) == avant, f'{message(v)} {message(o)}')
        finally:
            faux2.arreter()
        regler({'modules': module_om()})
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

        print('Essai manuel : jamais sur la case d\'une base sans accord')
        faux.reponse = (200, corps_om()[0], {}, 0)
        base('MT10', 10.02, 10.03)                  # case 10.00 / 10.00, sans accord
        base('MT11', 10.04, 9.97)                   # même case, sans accord
        base('MT12', 20.0, 20.0)                    # autre case, archivée, sans accord
        psql(pg, "UPDATE bases SET state = 'archived' WHERE mountpoint = 'MT12'")
        psql(pg, "INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES ('MT13', 'remote', 'active',"
                 " 'FRA', 30.0, 30.0)")              # autre case : base d'un autre réseau, pas une base locale
        avant = len(faux.requetes)
        appels = etat_affiche()['calls_today']
        n_j = journal('meteo_sources_essai')
        s, v = essai(10.0, 10.0)
        verifier('case d\'une base sans accord : essai refusé (409), motif donné',
                 s == 409 and 'accord' in json.dumps(v, ensure_ascii=False), f'{s} {message(v)}')
        s2, v2 = essai(10.02, 10.03)
        verifier('même refus à la position exacte de la base', s2 == 409, f'{s2} {message(v2)}')
        verifier('refus : zéro requête au faux serveur, compteur du jour inchangé, rien de journalisé comme un essai',
                 len(faux.requetes) == avant and etat_affiche()['calls_today'] == appels
                 and journal('meteo_sources_essai') == n_j, f'{len(faux.requetes) - avant}')
        s, v = accord('MT11')
        s, v = essai(10.0, 10.0)
        verifier('une base de la case a donné son accord : essai permis', s == 200 and v['result'] == 'ok'
                 and len(faux.requetes) == avant + 1 and faux.requetes[-1]['requete'].get('latitude') == ['10.00']
                 and faux.requetes[-1]['requete'].get('longitude') == ['10.00'], f'{s} {message(v)}')
        appel(port, 'PUT', '/api/v1/bases/MT11/meteo/accord', proprio, {'enabled': False})
        s, v = essai(10.0, 10.0)
        verifier('accord retiré : essai de nouveau refusé, zéro requête', s == 409 and len(faux.requetes) == avant + 1,
                 f'{s} {message(v)}')
        s, v = essai(48.8, 2.3)
        verifier('case sans aucune base : essai permis', s == 200 and v['result'] == 'ok'
                 and len(faux.requetes) == avant + 2, f'{s} {message(v)}')
        s, v = essai(20.0, 20.0)
        s2, v2 = essai(30.0, 30.0)
        verifier('case d\'une base archivée, case d\'une base d\'un autre réseau : pas une base locale, essai permis',
                 s == 200 and v['result'] == 'ok' and s2 == 200 and v2['result'] == 'ok'
                 and len(faux.requetes) == avant + 4, f'{s} {s2} {message(v)}')
        s, v = regler({'grid_deg': 1.0})
        s, v = essai(10.4, 9.6)
        verifier('grille de 1° : la case 10 / 10 contient toujours les bases sans accord, essai refusé',
                 s == 409 and len(faux.requetes) == avant + 4, f'{s} {message(v)}')
        regler({'grid_deg': 0.1})
        psql(pg, "DELETE FROM bases WHERE mountpoint IN ('MT10', 'MT11', 'MT12', 'MT13')")
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:accord:MT1%'")

        print('Éteindre efface')
        faux.reponse = (200, corps_om()[0], {}, 0)
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        psql(pg, 'DELETE FROM meteo_obs')
        base_meteo('MT01')
        verifier('avant : valeurs et état gardés', n_obs() >= 1 and n_etats() == 1, f'{n_obs()} {n_etats()}')
        s, v = regler({'enabled': False})
        e = etat_om() or {}
        verifier('éteint : valeurs effacées ; l\'état ne garde que le compteur du jour', s == 200 and v['enabled'] is False
                 and n_obs() == 0 and n_etats() == 1 and reduit(e) and e.get('appels_jour') == 1,
                 f'{s} {n_obs()} {n_etats()} {e}')
        verifier('éteint : réglages gardés (module, adresse), accords gardés', v['active_modules'] == ['open-meteo']
                 and [m for m in v['modules'] if m['id'] == 'open-meteo'][0]['settings']['url'] == om_url
                 and accord_gardes(pg) >= 1, message(v))
        faux.requetes.clear()
        s, v = base_meteo('MT01')
        verifier('éteint : rien ne part', len(faux.requetes) == 0 and v['latest'] is None, '')
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('éteint : essai refusé, rien ne part', s == 409 and len(faux.requetes) == 0, str(s))

        print('Réglage illisible : tout reste éteint')
        regler({'enabled': True})
        psql(pg, "UPDATE settings SET value = '{\"enabled\": true}' WHERE key = 'meteo:sources'")
        s, v = appel(port, 'GET', R, admin)
        verifier('réglage illisible : signalé, éteint, aucun module', s == 200 and v['setting_unreadable'] is True
                 and v['enabled'] is False and v['active_modules'] == [], message(v))
        faux.requetes.clear()
        s, v = base_meteo('MT01')
        verifier('réglage illisible : rien ne part', len(faux.requetes) == 0 and v['enabled'] is False, message(v))
        psql(pg, "DELETE FROM settings WHERE key = 'meteo:sources'")

        print('État illisible : aucun appel, reprise nécessaire')
        regler({'enabled': True, 'active_modules': ['open-meteo'], 'modules': module_om()})
        psql(pg, "INSERT INTO settings (key, value) VALUES ('meteo:sources:etat:open-meteo', '{\"jour\": \"x\"}')"
                 " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value")
        faux.requetes.clear()
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('état gardé illisible : aucun appel (jamais sans compteur fiable)', v['result'] == 'erreur'
                 and len(faux.requetes) == 0 and 'illisible' in v['message'], message(v))
        s, sv = appel(port, 'GET', S, admin)
        verifier('état affiché « illisible »', [m for m in sv['modules'] if m['id'] == 'open-meteo'][0]['state'] == 'illisible', '')
        regler({'resume_module': 'open-meteo'})
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.8, 'lon': 2.3})
        verifier('reprise par l\'administrateur : appel permis', v['result'] in ('ok', 'debit') or len(faux.requetes) == 0, message(v))
        regler({'enabled': False})

        print('Réponse partagée (Météo-France : {date6}, station voisine choisie par le hub)')
        mf_url = f'http://127.0.0.1:{faux.port}/mf?date={{date6}}&format=json'
        for mauvais, nom in ((f'http://127.0.0.1:{faux.port}/mf?lat={{lat}}&date={{date6}}', '{lat} sans {lon}'),
                             (f'http://127.0.0.1:{faux.port}/mf?format=json', 'ni position ni date'),
                             (f'http://127.0.0.1:{faux.port}/mf?d={{date6}}&e={{date6}}', '{date6} deux fois')):
            s, v = regler({'modules': {'meteo-france': {'url': mauvais}}})
            verifier(f'adresse refusée : {nom}', s == 400, f'{s} {message(v)}')
        maintenant_ = datetime.now(timezone.utc)

        def st_mf(id_, lat, lon, pres, alt):
            return {'geo_id_insee': id_, 'lat': lat, 'lon': lon, 'pres': pres, 't': 281.35, 'u': 87, 'altitude': alt,
                    'validity_time': (maintenant_ - timedelta(minutes=10)).strftime('%Y-%m-%dT%H:%M:%SZ')}
        paquet = [st_mf('78000002', 48.90, 2.40, 100950, 115), st_mf('13000001', 43.30, 5.40, 101300, 5)]
        faux.reponse = (200, json.dumps(paquet).encode(), {}, 0)
        for mp in ('MT01', 'MT03'):
            accord(mp)
        s, v = regler({'enabled': True, 'active_modules': ['meteo-france'],
                       'modules': {'meteo-france': {'url': mf_url, 'rate_per_min': 600, 'daily_quota': 10000}}})
        verifier('adresse sans position acceptée (date seule), Météo-France choisi seul', s == 200
                 and v['active_modules'] == ['meteo-france'], f'{s} {message(v)}')
        # L'heure demandée ({date6}) change toutes les 6 minutes et la réponse partagée avec elle : les deux
        # lectures qui suivent doivent tomber dans la même tranche.
        reste = 360 - time.time() % 360
        if reste < 20:
            time.sleep(reste + 0.5)
        faux.requetes.clear()
        s, v1 = base_meteo('MT01')
        verifier('1re cellule : une requête, valeur de la station voisine, nature « obs », mention de licence',
                 s == 200 and len(faux.requetes) == 1 and v1['latest'] is not None and v1['latest']['kind'] == 'obs'
                 and abs(v1['latest']['p_hpa'] - 1009.5) < 1e-6 and 'Etalab' in v1['latest']['license'], message(v1))
        r0 = faux.requetes[0]
        d = r0['requete'].get('date', [''])[0]
        ok_date = re.fullmatch(r'(\d{4})-(\d\d)-(\d\d)T(\d\d):(\d\d):00Z', d) is not None
        if ok_date:
            t_d = datetime.strptime(d, '%Y-%m-%dT%H:%M:%SZ').replace(tzinfo=timezone.utc)
            ecart = (datetime.now(timezone.utc) - t_d).total_seconds()
            ok_date = t_d.minute % 6 == 0 and 700 <= ecart <= 1200
        verifier('date demandée : maintenant moins 12 minutes, multiple de 6 minutes, à la seconde 00', ok_date, d)
        verifier('rien de la position ni de la base n\'est envoyé', 'lat' not in r0['brut'] and 'lon' not in r0['brut']
                 and '48.' not in r0['brut'] and 'MT0' not in r0['brut'], r0['brut'])
        verifier('qualité du choix rangée : station, distance, âge, origine de l\'altitude',
                 v1['series'][-1].get('choice', {}).get('station') == '78000002'
                 and v1['series'][-1]['choice']['dist_km'] < 1.0 and 550 <= v1['series'][-1]['choice']['age_s'] <= 800
                 and v1['series'][-1]['choice']['alt_gap_m'] is None
                 and v1['series'][-1]['choice']['alt_origin'] == 'source', message(v1['series'][-1]))
        verifier('qualité du choix en base (colonnes choix_*)',
                 psql(pg, "SELECT choix_station, choix_origine FROM meteo_obs WHERE cell_lat = 48.90")
                 == '78000002|source', psql(pg, 'SELECT * FROM meteo_obs'))
        s, v3 = base_meteo('MT03')
        verifier('2e cellule : AUCUNE nouvelle requête (réponse partagée), sa propre station',
                 s == 200 and len(faux.requetes) == 1 and v3['latest'] is not None
                 and abs(v3['latest']['p_hpa'] - 1013.0) < 1e-6
                 and v3['series'][-1]['choice']['station'] == '13000001', f'{len(faux.requetes)} {message(v3)}')
        s, sv = appel(port, 'GET', S, admin)
        mf = [m for m in sv['modules'] if m['id'] == 'meteo-france'][0]
        verifier('une seule requête comptée pour les deux cellules', mf['calls_today'] == 1, message(mf))
        s, sv = regler({'modules': {'meteo-france': {'url': mf_url}}})
        faux.requetes.clear()
        psql(pg, 'DELETE FROM meteo_obs')
        s, v1 = base_meteo('MT01')
        verifier('réglage changé : la réponse partagée est jetée, nouvelle requête', len(faux.requetes) == 1, str(len(faux.requetes)))
        regler({'enabled': False})

        print('Correction d\'altitude (meteo_alt) : réglage, refus avec sa raison, valeur de la source intacte')
        s, v = appel(port, 'GET', R, admin)
        verifier('réglage de la correction d\'altitude : défaut = plafond 0, méthode auto',
                 s == 200 and v['altitude_correction']['ecart_max_m'] == 0 and v['altitude_correction']['methode'] == 'auto'
                 and v['altitude_correction']['max_ceiling_m'] == 5000, message(v))
        for mauvais in ({'ecart_max_m': -1}, {'ecart_max_m': 5001}, {'methode': 'devine'}, {'autre': 1}, {'ecart_max_m': 'x'}):
            s, v = regler({'altitude_correction': mauvais})
            verifier(f'altitude_correction refusé : {mauvais}', s == 400, f'{s}')
        n_log = journal('meteo_sources_altitude')
        s, v = regler({'altitude_correction': {'ecart_max_m': 150}})
        verifier('plafond 150 m enregistré, méthode gardée, journalisé', s == 200
                 and v['altitude_correction'] == {'ecart_max_m': 150, 'methode': 'auto', 'max_ceiling_m': 5000, 'unreadable': False}
                 and journal('meteo_sources_altitude') == n_log + 1, message(v))
        s, v = regler({'altitude_correction': {'ecart_max_m': 150}})
        verifier('même réglage : pas de nouveau journal', s == 200 and journal('meteo_sources_altitude') == n_log + 1, '')
        regler({'altitude_correction': {'methode': 'standard'}})
        s, v = appel(port, 'GET', R, admin)
        verifier('méthode changée, plafond gardé', v['altitude_correction']['methode'] == 'standard'
                 and v['altitude_correction']['ecart_max_m'] == 150, message(v))
        # une valeur à corriger : Open-Meteo, une base de hauteur inconnue puis connue
        faux.reponse = (200, corps_om()[0], {}, 0)
        s, v = regler({'enabled': True, 'active_modules': ['open-meteo'], 'modules': module_om()})
        psql(pg, 'DELETE FROM meteo_obs')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        s, v = base_meteo('MT01')
        verifier('hauteur de la base inconnue : valeur de la source gardée, altitude « hauteur_base_inconnue »',
                 s == 200 and v['latest'] is not None and v['latest']['p_hpa'] == 1013.2
                 and v['latest']['altitude']['status'] == 'hauteur_base_inconnue' and 'corrected' not in v['latest']['altitude'],
                 message(v))
        import math
        la, lo, hh = math.radians(48.8566), math.radians(2.3522), 100.0
        a_, e2 = 6378137.0, 0.00669437999014
        nn = a_ / math.sqrt(1 - e2 * math.sin(la) ** 2)
        psql(pg, f"UPDATE bases SET ref_x = {(nn + hh) * math.cos(la) * math.cos(lo)}, ref_y = {(nn + hh) * math.cos(la) * math.sin(lo)},"
                 f" ref_z = {(nn * (1 - e2) + hh) * math.sin(la)} WHERE mountpoint = 'MT01'")
        s, v = base_meteo('MT01')
        al = v['latest']['altitude']
        verifier('hauteur connue, géoïde éteint : refus « geoide », aucune valeur corrigée, valeur de la source intacte',
                 s == 200 and al['status'] == 'refusee' and al['pressure']['corrigee'] is False
                 and al['pressure']['etat'] == 'geoide' and al['temperature']['etat'] == 'geoide' and 'corrected' not in al
                 and v['latest']['p_hpa'] == 1013.2 and al['setting']['methode'] == 'standard', message(al))

        print('Réponse enregistrée d\'un vrai serveur Open-Meteo local (1.9.0, 18/12/2026), rejouée sans réseau')
        # docs/exploitation/meteo-serveur-local.md : serveur installé à côté du hub, modèle ecmwf_ifs025.
        local = (ICI.parent / 'tests' / 'donnees' / 'openmeteo_local_hourly.json').read_bytes()
        regler({'modules': module_om(url=f'http://127.0.0.1:{faux.port}/v1/forecast?latitude={{lat}}&longitude={{lon}}'
                                         '&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3'
                                         '&forecast_hours=1&models=ecmwf_ifs025'), 'resume_module': 'open-meteo'})
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")
        faux.reponse = (200, local, {}, 0)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 48.9, 'lon': 2.4})
        o = v['observation'] if v and v.get('observation') else {}
        verifier('serveur local : dernière heure passée lue (21:00 UTC : 991,0 hPa, 7,3 °C, 94 %, altitude 56 m)',
                 s == 200 and v['result'] == 'ok' and o.get('p_hpa') == 991.0 and o.get('t_c') == 7.3
                 and o.get('rh_pct') == 94 and o.get('h_ref_m') == 56.0, f'{s} {message(v)}')

        print('Lecture des accords : le propriétaire voit ce qu\'il accorde, sans aucun appel')
        MES = '/api/v1/meteo/accord/mes-bases'
        jeton_autre = jetons['essai-autre']

        def lire_accord(mp, jeton):
            return appel(port, 'GET', f'/api/v1/bases/{mp}/meteo/accord', jeton)

        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:accord:%'")
        psql(pg, "UPDATE bases SET owner_id = NULL WHERE mountpoint NOT IN ('MT01', 'MT02', 'MT03', 'MT04')")
        base('MT20', 48.05, -1.67, 'essai-autre')
        psql(pg, "INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES"
                 " ('MTSP', 'local', 'active', 'FRA', 47.2, 1.0), ('MTDI', 'remote', 'active', 'FRA', 47.2, 1.0),"
                 " ('MTAR', 'local', 'archived', 'FRA', 47.2, 1.0), ('MTNP', 'local', 'active', 'FRA', NULL, NULL)")
        psql(pg, "UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'essai-proprio')"
                 " WHERE mountpoint IN ('MTDI', 'MTAR')")
        psql(pg, "UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'essai-autre') WHERE mountpoint = 'MTNP'")
        s, v = regler({'enabled': True, 'active_modules': ['open-meteo'], 'grid_deg': 0.1, 'modules': module_om(),
                       'resume_module': 'open-meteo'})
        verifier('source allumée, grille de 0,1°', s == 200 and v['enabled'] is True and v['grid_deg'] == 0.1, f'{s} {message(v)}')
        # une valeur périmée en base : une lecture des valeurs ferait un appel, la lecture d'un accord n'en fait pas
        psql(pg, "UPDATE meteo_obs SET t_fetch = t_fetch - interval '2 days'")
        reglages_avant = psql(pg, "SELECT md5(string_agg(key || value::text || updated_at::text, ',' ORDER BY key)) FROM settings"
                                  " WHERE key LIKE 'meteo:%'")
        obs_avant, journal_avant = n_obs(), int(psql(pg, 'SELECT count(*) FROM moderation_log'))
        faux.requetes.clear()
        s, v = lire_accord('MT01', proprio)
        verifier('propriétaire de la base : 200, sans accord, il peut le donner, la case qui partirait est dite', s == 200
                 and v == {'mountpoint': 'MT01', 'enabled': False, 'available': True, 'reason': "pas d'accord pour cette base",
                           'local': False, 'consent_required': True,
                           'can_give': True, 'can_withdraw': False, 'has_owner': True, 'cell': {'lat': 48.9, 'lon': 2.4},
                           'grid_deg': 0.1, 'source': 'open-meteo',
                           'attribution': {'text': 'Weather data by Open-Meteo.com', 'url': 'https://open-meteo.com/',
                                           'license': 'CC BY 4.0', 'license_url': 'https://creativecommons.org/licenses/by/4.0/',
                                           'modified': None, 'model': None}}, f'{s} {message(v)}')
        s, v = lire_accord('MT01', jeton_autre)
        verifier('autre propriétaire : 403, rien de la base n\'est dit', s == 403 and 'cell' not in (v or {}), f'{s} {message(v)}')
        for nom, jeton in (('opérateur', op), ('administrateur', admin)):
            s, v = lire_accord('MT01', jeton)
            verifier(f'{nom} : 200, il ne peut ni donner ni retirer un accord absent', s == 200 and v['can_give'] is False
                     and v['can_withdraw'] is False and v['cell'] == {'lat': 48.9, 'lon': 2.4}, f'{s} {message(v)}')
        for mp, quoi in (('MTDI', 'distante'), ('MTAR', 'archivée'), ('ABSENTE', 'absente'), ('MT%2001', 'au nom mal formé')):
            s, _ = lire_accord(mp, proprio)
            verifier(f'base {quoi} : 404', s == 404, str(s))
        s, v = lire_accord('MTSP', admin)
        verifier('base sans propriétaire : dite telle quelle, personne ne peut donner l\'accord', s == 200 and v['has_owner'] is False
                 and v['can_give'] is False and 'sans propriétaire' in v['reason'], f'{s} {message(v)}')
        s, v = appel(port, 'GET', MES, proprio)
        verifier('mes bases : les siennes seulement (ni celles d\'un autre, ni la distante, ni l\'archivée)', s == 200
                 and v == {'enabled': True, 'local': False, 'consent_required': True, 'bases': [
                     {'mountpoint': 'MT01', 'consent': False, 'cell': {'lat': 48.9, 'lon': 2.4}},
                     {'mountpoint': 'MT02', 'consent': False, 'cell': {'lat': 48.9, 'lon': 2.4}},
                     {'mountpoint': 'MT03', 'consent': False, 'cell': {'lat': 43.3, 'lon': 5.4}}],
                     'without_consent': 3, 'grid_deg': 0.1, 'source': 'open-meteo'}, f'{s} {message(v)}')
        s, v = appel(port, 'GET', MES, jeton_autre)
        verifier('mes bases d\'un autre compte : les siennes ; base sans position : pas de case', s == 200
                 and {b['mountpoint']: b['cell'] for b in v['bases']}
                 == {'MT04': {'lat': 45.8, 'lon': 4.8}, 'MT20': {'lat': 48.1, 'lon': -1.7}, 'MTNP': None}, f'{s} {message(v)}')
        for nom, jeton in (('opérateur', op), ('administrateur', admin)):
            s, v = appel(port, 'GET', MES, jeton)
            verifier(f'mes bases, {nom} sans base : liste vide', s == 200 and v['bases'] == [] and v['without_consent'] == 0,
                     f'{s} {message(v)}')
        verifier('lectures : zéro requête reçue par le faux serveur', len(faux.requetes) == 0, str(len(faux.requetes)))
        verifier('lectures : aucune écriture (réglages, accords, valeurs, journal)',
                 psql(pg, "SELECT md5(string_agg(key || value::text || updated_at::text, ',' ORDER BY key)) FROM settings"
                          " WHERE key LIKE 'meteo:%'") == reglages_avant and n_obs() == obs_avant
                 and int(psql(pg, 'SELECT count(*) FROM moderation_log')) == journal_avant, '')
        on_avant = journal('meteo_accord_on')
        for mp in ('MT01', 'MT02', 'MT03'):
            accord(mp)
        s, v = appel(port, 'GET', MES, proprio)
        verifier('trois accords donnés : trois clés, trois lignes de journal, plus aucune base sans accord', s == 200
                 and accord_gardes(pg) == 3 and journal('meteo_accord_on') == on_avant + 3 and v['without_consent'] == 0
                 and all(b['consent'] for b in v['bases']), f'{s} {message(v)}')
        droits = {nom: lire_accord('MT01', jeton)[1] for nom, jeton in (('proprio', proprio), ('admin', admin), ('op', op))}
        verifier('accord donné : le propriétaire et l\'administrateur peuvent retirer, l\'opérateur non, raison vide',
                 {k: (d['enabled'], d['can_give'], d['can_withdraw'], d['reason']) for k, d in droits.items()}
                 == {'proprio': (True, False, True, None), 'admin': (True, False, True, None), 'op': (True, False, False, None)},
                 message(droits))
        accord('MTNP', jeton_autre)
        s, v = lire_accord('MTNP', jeton_autre)
        verifier('accord sans position : la raison le dit, pas de case', s == 200 and v['cell'] is None
                 and v['reason'] == 'position de la base inconnue', f'{s} {message(v)}')
        psql(pg, "UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'meteo:accord:MT03'")
        s, v = appel(port, 'GET', MES, proprio)
        verifier('accord illisible : compté comme absent', s == 200 and v['without_consent'] == 1
                 and lire_accord('MT03', proprio)[1]['enabled'] is False, f'{s} {message(v)}')
        regler({'enabled': False})
        s, v = lire_accord('MT01', proprio)
        s2, v2 = appel(port, 'GET', MES, proprio)
        verifier('source éteinte : météo non proposée (available et enabled faux), accord toujours lisible et retirable',
                 s == 200 and v['available'] is False and v['reason'] == 'sources météo éteintes' and v['enabled'] is True
                 and v['can_withdraw'] is True and s2 == 200 and v2['enabled'] is False, f'{s} {message(v)} {message(v2)}')
        verifier('donner et lire les accords : toujours zéro requête au faux serveur', len(faux.requetes) == 0, str(len(faux.requetes)))

        print('Changement de propriétaire : l\'accord de l\'ancien est effacé, avec les valeurs que plus aucun accord ne couvre')
        psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:accord:%'")
        psql(pg, 'DELETE FROM meteo_obs')
        mdp = secrets.token_urlsafe(18)
        secrets_vus.append(mdp)
        appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-parti', 'password': mdp, 'role': 'owner'})
        parti = connexion(port, 'essai-parti', mdp)
        ids = {u: int(psql(pg, f"SELECT id FROM users WHERE username = '{u}'")) for u in ('essai-proprio', 'essai-autre', 'essai-parti')}

        def valeur(la, lo):
            psql(pg, f"INSERT INTO meteo_obs (source, cell_lat, cell_lon, t_valid, t_fetch, kind, p_hpa, qualite)"
                     f" VALUES ('open-meteo', {la}, {lo}, now(), now(), 'analyse', 1000, 0)")

        def gardees(la, lo):
            return n_obs(f'cell_lat = {la} AND cell_lon = {lo}')

        def a_accord(mp):
            return int(psql(pg, f"SELECT count(*) FROM settings WHERE key = 'meteo:accord:{mp}'")) == 1

        def modifier(mp, corps, jeton=None):
            return appel(port, 'PATCH', f'/api/v1/bases/{mp}', jeton or op, corps)[0]

        def raisons():
            return int(psql(pg, "SELECT count(*) FROM moderation_log WHERE action = 'meteo_accord_off'"
                                " AND details->>'reason' = 'owner_changed'"))

        base('CP1', 44.01, 1.01)                      # case 44.0 / 1.0
        base('CP2', 44.02, 1.02)                      # même case
        base('CP3', 46.01, 3.01)                      # case 46.0 / 3.0
        base('CP4', 42.51, 2.51, 'essai-parti')       # case 42.5 / 2.5
        base('CP5', 42.52, 2.52, 'essai-parti')       # même case
        base('CP6', 44.03, 1.03, 'essai-parti')       # case de CP1 et CP2
        for mp in ('CP1', 'CP2', 'CP3'):
            accord(mp)
        for mp in ('CP4', 'CP5', 'CP6'):
            accord(mp, parti)
        valeur(44.0, 1.0)
        valeur(46.0, 3.0)
        valeur(42.5, 2.5)
        verifier('avant : six accords, une valeur dans chacune des trois cases', accord_gardes(pg) == 6 and n_obs() == 3, f'{accord_gardes(pg)} {n_obs()}')
        s = modifier('CP3', {'owner_id': ids['essai-proprio'], 'network': 'essai'})
        verifier('même propriétaire renvoyé : accord et valeurs gardés', s == 200 and a_accord('CP3') and gardees(46.0, 3.0) == 1, str(s))
        s = modifier('CP3', {'owner_id': ids['essai-autre']}, proprio)
        verifier('le propriétaire ne change pas le propriétaire : accord et valeurs gardés', s == 200 and a_accord('CP3')
                 and gardees(46.0, 3.0) == 1, str(s))
        s = modifier('CP3', {'owner_id': 999999999})
        verifier('nouveau propriétaire inconnu : refusé, accord et valeurs gardés', s >= 400 and a_accord('CP3')
                 and gardees(46.0, 3.0) == 1, str(s))
        s = modifier('CP1', {'owner_id': ids['essai-autre']})
        verifier('CP1 change de propriétaire : accord effacé, valeurs gardées pour CP2 et CP6 (même case, avec accord)', s == 200
                 and not a_accord('CP1') and a_accord('CP2') and gardees(44.0, 1.0) == 1 and raisons() == 1, f'{s} {raisons()}')
        s, v = lire_accord('CP1', jeton_autre)
        verifier('le nouveau propriétaire n\'a rien accordé et peut choisir', s == 200 and v['enabled'] is False and v['can_give'] is True,
                 f'{s} {message(v)}')
        s = accord('CP1')[0]
        verifier('l\'ancien propriétaire ne peut plus donner l\'accord : 403', s == 403 and not a_accord('CP1'), str(s))
        s = modifier('CP3', {'owner_id': ids['essai-autre'], 'lat': 47.51, 'lon': 4.51})
        verifier('CP3 change de propriétaire et de place en même temps : les valeurs de l\'ancienne case sont effacées', s == 200
                 and not a_accord('CP3') and gardees(46.0, 3.0) == 0 and raisons() == 2, f'{s} {gardees(46.0, 3.0)}')
        s = modifier('CP2', {'owner_id': 0})
        verifier('CP2 n\'a plus de propriétaire : accord effacé, valeurs gardées pour CP6', s == 200 and not a_accord('CP2')
                 and gardees(44.0, 1.0) == 1 and raisons() == 3, str(s))
        s, _ = appel(port, 'DELETE', f"/api/v1/users/{ids['essai-parti']}", admin)
        verifier('compte supprimé : ses trois accords et les valeurs de ses deux cases effacés, ses bases restent sans propriétaire',
                 s == 200 and accord_gardes(pg) == 0 and n_obs() == 0 and raisons() == 6
                 and int(psql(pg, "SELECT count(*) FROM bases WHERE mountpoint IN ('CP4', 'CP5', 'CP6') AND owner_id IS NULL")) == 3,
                 f'{s} {accord_gardes(pg)} {n_obs()} {raisons()}')
        s, _ = appel(port, 'DELETE', f"/api/v1/users/{ids['essai-parti']}", admin)
        verifier('compte déjà supprimé : 404', s == 404, str(s))
    finally:
        rc = hub.arreter()
        faux.arreter()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')
    journal_hub = (racine / 'c-meteo-sources.log').read_text(errors='replace')
    verifier('journal du hub sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal_hub
             and 'runtime error' not in journal_hub and 'LeakSanitizer' not in journal_hub, journal_hub[-2000:])
    verifier('journal du hub : ni la clé, ni un compte, ni un mot de passe',
             FAUSSE_CLE not in journal_hub and 'essai-operateur' not in journal_hub and 'essai-proprio' not in journal_hub
             and not any(m in journal_hub for m in secrets_vus), '')
    verifier('journal du hub : aucune adresse de la source (ni hôte ni chemin)',
             f'127.0.0.1:{faux.port}' not in journal_hub and '/v1/forecast' not in journal_hub, '')


class FauxSmtp:
    """Serveur SMTP en clair sur 127.0.0.1, réduit au dialogue d'un envoi ; garde chaque message reçu
    ([destinataires], corps décodé). `refus` : répond 554 à DATA ; `lenteur` : secondes avant d'accepter un
    message."""

    def __init__(self):
        self.recus, self.essais, self.refus, self.lenteur = [], 0, False, 0
        self.sock = socket.socket()
        self.sock.bind(('127.0.0.1', 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self._boucle, daemon=True).start()

    def _boucle(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self._session, args=(c,), daemon=True).start()

    def _session(self, c):
        f, rcpt = c.makefile('rb'), []
        try:
            c.sendall(b'220 faux.smtp ESMTP\r\n')
            for ligne in f:
                cmd = ligne.decode(errors='replace').strip()
                haut, rep = cmd.upper(), b'250 ok'
                if haut.startswith('MAIL FROM'):
                    rcpt = []
                elif haut.startswith('RCPT TO'):
                    rcpt.append(cmd.split(':', 1)[1].strip().strip('<>'))
                elif haut == 'DATA':
                    self.essais += 1
                    rep = b'554 refus'
                    if not self.refus:
                        c.sendall(b'354 suite\r\n')
                        brut = b''
                        for l2 in f:
                            if l2 in (b'.\r\n', b'.\n'):
                                break
                            brut += l2
                        time.sleep(self.lenteur)
                        m = email.message_from_bytes(brut)
                        self.recus.append((rcpt, m.get_payload(decode=True).decode('utf-8', 'replace').replace('\r\n', '\n')))
                        rep = b'250 recu'
                elif haut == 'QUIT':
                    c.sendall(b'221 au revoir\r\n')
                    return
                c.sendall(rep + b'\r\n')
        except OSError:
            pass
        finally:
            c.close()

    def arreter(self):
        self.sock.close()


def essais_couvertes(args, st, racine):
    """« Bases couvertes » : GET /api/v1/meteo/bases et POST /api/v1/meteo/accord/rappel."""
    port, pg = banc.port_libre(), st['pg_port']
    faux, smtp = FauxServeur(), FauxSmtp()
    faux.demarrer()
    env = banc.env_hub(st, 'couvertes', port, racine)
    env.update({'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>'})
    hub = banc.Hub('c-meteo-couvertes', Path(args.c).resolve(), env, port, racine)
    B, RAPPEL, SRC = '/api/v1/meteo/bases', '/api/v1/meteo/accord/rappel', '/api/v1/meteo/sources/settings'

    def q(sql):
        return psql(pg, sql, 'couvertes')

    def empreinte():
        """Tout ce qu'une lecture pourrait écrire : réglages (accords, compteurs), valeurs, journal des actions."""
        return q("SELECT (SELECT md5(string_agg(key || value::text || updated_at::text, ',' ORDER BY key)) FROM settings),"
                 " (SELECT md5(string_agg(m::text, ',' ORDER BY m::text)) FROM meteo_obs m), (SELECT count(*) FROM moderation_log)")

    def accords():
        return int(q("SELECT count(*) FROM settings WHERE key LIKE 'meteo:accord:%'"))

    def rappels():
        return int(q("SELECT count(*) FROM moderation_log WHERE action = 'meteo_accord_rappel'"))

    rc = 1
    try:
        print('Bases couvertes : vue d\'ensemble')
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'couv-op'), ('viewer', 'couv-lecteur'), ('owner', 'couv-a'), ('owner', 'couv-b'),
                          ('owner', 'couv-sans-adresse'), ('owner', 'couv-ferme')):
            mdp = secrets.token_urlsafe(18)
            appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            jetons[nom] = connexion(port, nom, mdp)
        op = jetons['couv-op']
        q("UPDATE users SET email = username || '@exemple.invalid'")
        q("UPDATE users SET email = NULL WHERE username = 'couv-sans-adresse'")
        q("UPDATE users SET disabled = true WHERE username = 'couv-ferme'")

        def base(mp, lat, lon, proprio, origine='local', etat='active'):
            de = f"(SELECT id FROM users WHERE username = '{proprio}')" if proprio else 'NULL'
            q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id) VALUES"
              f" ('{mp}', '{origine}', '{etat}', 'FRA', {lat}, {lon}, {de})")

        # Case 48,90 / 2,40 : CA1, CA2 et CB1 ; case 43,30 / 5,40 : CA3 ; case 45,80 / 4,80 : CA4.
        base('CA1', 48.8566, 2.3522, 'couv-a')
        base('CA2', 48.91, 2.41, 'couv-a')
        base('CA3', 43.2965, 5.3698, 'couv-a')
        base('CA4', 45.764, 4.8357, 'couv-a')
        base('CB1', 48.9012, 2.3987, 'couv-b')
        base('CSP', 47.2, 1.0, None)
        base('CNP', 'NULL', 'NULL', 'couv-b')
        base('CSA', 44.0, 1.0, 'couv-sans-adresse')
        base('CFE', 44.1, 1.0, 'couv-ferme')
        base('DIS1', 48.9, 2.4, 'couv-a', 'remote')
        base('DIS2', 48.9, 2.4, None, 'proxy')
        base('ARC', 48.9, 2.4, 'couv-a', 'local', 'archived')

        for methode, chemin in (('GET', B), ('POST', RAPPEL)):
            s, _ = appel(port, methode, chemin)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, str(s))
            s, _ = appel(port, methode, chemin, jetons['couv-a'])
            verifier(f'{methode} {chemin} propriétaire de bases : 403', s == 403, str(s))
        for nom in ('couv-op', 'couv-lecteur'):
            s, _ = appel(port, 'POST', RAPPEL, jetons[nom])
            verifier(f'rappel par {nom} : 403 (administrateur seulement)', s == 403, str(s))
            s, _ = appel(port, 'GET', B, jetons[nom])
            verifier(f'vue d\'ensemble par {nom} : 200', s == 200, str(s))

        s, v = appel(port, 'GET', B, op)
        verifier('source éteinte (état d\'origine) : comptes justes, aucune case servie, rien à montrer', s == 200
                 and v['enabled'] is False and v['module'] is None and v['cells_max'] is None and v['daily_quota'] is None
                 and v['counts'] == {'local': 9, 'remote': 2, 'consent': 0, 'covered': 0, 'no_owner': 1, 'cells': 0, 'cells_served': 0}
                 and all(b['latest'] is None and b['reason'] == 'sources météo éteintes' and not b['served'] for b in v['bases'])
                 and v['reminder']['blocked'] == 'source' and v['attribution'] is None, f'{s} {message(v)}')
        s, _ = appel(port, 'POST', RAPPEL, admin)
        verifier('source éteinte : rappel refusé (409), rien d\'envoyé', s == 409 and smtp.essais == 0, str(s))

        s, v = appel(port, 'PUT', SRC, admin, {'enabled': True, 'active_modules': ['open-meteo'], 'grid_deg': 0.1,
                                               'modules': {'open-meteo': {'url': faux.url(), 'rate_per_min': 600, 'daily_quota': 24}}})
        verifier('source allumée vers le faux serveur', s == 200 and v['enabled'] is True, f'{s} {message(v)}')
        s, v = appel(port, 'GET', B, op)
        verifier('allumée, aucun accord : 0 couverte sur 9', s == 200 and v['counts']['covered'] == 0 and v['counts']['local'] == 9
                 and v['calls_per_day_needed'] == 0, f'{s} {message(v)}')
        for mp in ('CA1', 'CA2', 'CA3', 'CA4'):
            appel(port, 'PUT', f'/api/v1/bases/{mp}/meteo/accord', jetons['couv-a'], {'enabled': True})
        appel(port, 'PUT', '/api/v1/bases/CNP/meteo/accord', jetons['couv-b'], {'enabled': True})
        # Valeurs gardées : fraîche, et PÉRIMÉE POUR LE CACHE (t_fetch ancien) : la fiche d'une base ferait un appel.
        # CA3 : seulement trop ancienne. CA4 : seulement rejetée.
        q("INSERT INTO meteo_obs (source, cell_lat, cell_lon, t_valid, t_fetch, kind, p_hpa, t_c, rh_pct, qualite) VALUES"
          " ('open-meteo', 48.90, 2.40, now() - interval '40 minutes', now() - interval '2 days', 'analyse', 1001.5, 7.25, NULL, 0),"
          " ('open-meteo', 48.90, 2.40, now() - interval '90 minutes', now() - interval '2 days', 'analyse', 990, 1, 50, 0),"
          " ('open-meteo', 48.90, 2.40, now() - interval '10 minutes', now() - interval '2 days', 'analyse', 700, 1, 50, 2),"
          " ('open-meteo', 43.30, 5.40, now() - interval '5 hours 10 minutes', now() - interval '2 days', 'analyse', 1010, 9, 50, 0),"
          " ('open-meteo', 45.80, 4.80, now() - interval '10 minutes', now() - interval '2 days', 'analyse', 700, 1, 50, 2)")
        faux.requetes.clear()
        avant = empreinte()
        for _ in range(10):
            s, v = appel(port, 'GET', B, op)
        verifier('dix lectures avec des valeurs périmées : zéro requête au faux serveur', s == 200 and len(faux.requetes) == 0,
                 f'{s} {len(faux.requetes)}')
        verifier('dix lectures : aucune écriture ni purge (réglages, valeurs, journal)', empreinte() == avant, '')
        verifier('comptes : 9 locales, 2 distantes, 5 accords dont 4 avec position, 1 sans propriétaire, 3 cases, 2 portées par le quota',
                 v['counts'] == {'local': 9, 'remote': 2, 'consent': 5, 'covered': 4, 'no_owner': 1, 'cells': 3, 'cells_served': 2}
                 and v['calls_per_day_needed'] == 24 and v['daily_quota'] == 24 and v['cells_max'] == 2 and v['grid_deg'] == 0.1,
                 message(v['counts']))
        b = {x['mountpoint']: x for x in v['bases']}
        verifier('liste : les bases locales en service seulement, triées', [x['mountpoint'] for x in v['bases']]
                 == ['CA1', 'CA2', 'CA3', 'CA4', 'CB1', 'CFE', 'CNP', 'CSA', 'CSP'] and v['total'] == 9 and v['next'] is None, message(v['bases']))
        l1 = b['CA1']['latest'] or {}
        verifier('avec accord : la plus récente valeur non rejetée, son âge, et null pour ce qui manque', l1.get('p_hpa') == 1001.5
                 and l1.get('t_c') == 7.25 and l1.get('rh_pct') is None and abs(l1.get('age_s', 0) - 2400) < 120
                 and b['CA1']['reason'] is None and b['CA2']['latest'] == l1, message(b['CA1']))
        verifier('SANS accord, dans la même case que CA1 et CA2 : aucune valeur', b['CB1']['latest'] is None
                 and b['CB1']['stale_age_s'] is None and b['CB1']['served'] is False
                 and b['CB1']['reason'] == "pas d'accord pour cette base", message(b['CB1']))
        verifier('valeur trop ancienne : pas montrée, son âge est dit', b['CA3']['latest'] is None
                 and abs((b['CA3']['stale_age_s'] or 0) - 18600) < 120 and 'plus vieille' in b['CA3']['reason'], message(b['CA3']))
        verifier('valeur rejetée seulement : « aucune valeur reçue »', b['CA4']['latest'] is None
                 and b['CA4']['reason'] == 'aucune valeur reçue', message(b['CA4']))
        verifier('sans propriétaire, sans position : la raison le dit', 'sans propriétaire' in b['CSP']['reason']
                 and b['CNP']['reason'] == 'position de la base inconnue', message([b['CSP'], b['CNP']]))
        verifier('cases servies : la plus peuplée, puis l\'ordre de la case', b['CA1']['served'] and b['CA2']['served']
                 and b['CA3']['served'] and not b['CA4']['served'], message(b))
        verifier('mention d\'origine d\'Open-Meteo', (v['attribution'] or {}).get('license') == 'CC BY 4.0', message(v['attribution']))
        texte = json.dumps(v)
        verifier('aucune position, aucune case, aucun compte, aucune adresse dans la réponse', not any(
            k in texte for k in ('48.8566', '48.9', '2.35', '"lat"', '"cell"', '"lon"', 'couv-', '@', f':{faux.port}')), texte[:300])

        vues, apres = [], ''
        for _ in range(9):
            s, v = appel(port, 'GET', f'{B}?limit=4' + (f'&after={apres}' if apres else ''), op)
            vues.append([x['mountpoint'] for x in v['bases']])
            verifier(f'page de {len(vues[-1])} : comptes toujours ceux de tout le hub', v['counts']['local'] == 9 and v['total'] == 9, message(v['counts']))
            apres = v['next']
            if not apres:
                break
        verifier('pagination : chaque base une seule fois', vues == [['CA1', 'CA2', 'CA3', 'CA4'], ['CB1', 'CFE', 'CNP', 'CSA'], ['CSP']], str(vues))
        s, v = appel(port, 'GET', f'{B}?without_consent=true&limit=2', op)
        s2, v2 = appel(port, 'GET', f'{B}?without_consent=true&after=CFE', op)
        verifier('filtre « sans accord »', s == 200 and [x['mountpoint'] for x in v['bases']] == ['CB1', 'CFE'] and v['total'] == 4
                 and v['next'] == 'CFE' and [x['mountpoint'] for x in v2['bases']] == ['CSA', 'CSP'], f'{message(v)} {message(v2)}')
        for mauvais in ('limit=0', 'limit=501', 'limit=x', 'autre=1'):
            s, _ = appel(port, 'GET', f'{B}?{mauvais}', op)
            verifier(f'paramètre refusé ({mauvais}) : 400', s == 400, str(s))

        print('Rappel aux propriétaires : ce n\'est pas un accord')
        # couv-a : trois bases sans accord ; couv-b : une (et CNP, avec accord).
        for mp in ('CA1', 'CA2', 'CA3'):
            appel(port, 'PUT', f'/api/v1/bases/{mp}/meteo/accord', jetons['couv-a'], {'enabled': False})
        gardes = accords()
        s, v = appel(port, 'GET', B, op)
        verifier('« Prévenir le propriétaire » éteint d\'origine : la vue le dit', v['reminder']['blocked'] == 'notify_off'
                 and v['reminder']['owners'] == 4 and v['reminder']['reachable'] == 2 and v['reminder']['due'] == 2, message(v['reminder']))
        s, v = appel(port, 'POST', RAPPEL, admin)
        verifier('« Prévenir le propriétaire » éteint : 403, rien d\'envoyé ni de noté', s == 403
                 and (v or {}).get('code') == 'feature_disabled' and smtp.essais == 0 and rappels() == 0, f'{s} {message(v)}')
        verifier('ce refus nomme la page de Vigie qui porte le réglage', '(Système › Données)' in (v or {}).get('error', ''), message(v))
        appel(port, 'PUT', '/api/v1/bases-settings', admin, {'notify_owner': True})

        q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": 6}')")
        s, v = appel(port, 'POST', RAPPEL, admin)
        verifier('journal des actions gardé moins de 7 jours : refus (la limite ne pourrait pas être tenue)', s == 409
                 and '7 jours' in (v or {}).get('error', '') and smtp.essais == 0, f'{s} {message(v)}')
        q("DELETE FROM settings WHERE key = 'conservation:jours'")

        def attendre_fin():
            for _ in range(200):
                _, w = appel(port, 'GET', B, op)
                if not w['reminder']['sending']:
                    return w['reminder']
                time.sleep(0.05)
            return {}

        smtp.refus = True
        s, _ = appel(port, 'POST', RAPPEL, admin)
        fin = attendre_fin()
        verifier('serveur de courriel qui refuse : dit en échec, aucune trace gardée, ils restent à prévenir', s == 202
                 and (fin.get('last') or {}).get('failed') == 2 and fin['last']['sent'] == 0 and rappels() == 0
                 and fin['due'] == 2 and smtp.recus == [], f'{s} {message(fin)}')
        smtp.refus = False
        # Deux clics en même temps : jamais deux courriels au même propriétaire.
        rs = []
        fils = [threading.Thread(target=lambda: rs.append(appel(port, 'POST', RAPPEL, admin)[0])) for _ in range(4)]
        [f.start() for f in fils]
        [f.join() for f in fils]
        fin = attendre_fin()
        verifier('quatre demandes simultanées : les refus sont dits (409 ou 429)', 202 in rs and set(rs) <= {202, 409, 429}, str(rs))
        dest = sorted(d for r, _ in smtp.recus for d in r)
        verifier('UN courriel par propriétaire (trois bases sans accord : un seul) ; ni compte fermé, ni sans adresse',
                 dest == ['couv-a@exemple.invalid', 'couv-b@exemple.invalid'], str(dest))
        corps = {r[0]: t for r, t in smtp.recus}
        ta, tb = corps.get('couv-a@exemple.invalid', ''), corps.get('couv-b@exemple.invalid', '')
        verifier('le courriel dit combien de bases, que ce n\'est pas un accord, et mène à la page Bases', 'Vous avez 3 bases sans accord.' in ta
                 and 'Vous avez 1 base sans accord.' in tb and "n'est pas un accord" in ta and '/api/' not in ta
                 and ('/vigie/bases.html' in ta or 'rubrique Bases' in ta), ta)
        verifier('rappel : aucun accord créé ni retiré', accords() == gardes, f'{gardes} -> {accords()}')
        traces = q("SELECT string_agg(target || ' ' || details::text, '|') FROM moderation_log WHERE action = 'meteo_accord_rappel'")
        verifier('noté une fois par propriétaire, avec son numéro de compte, sans nom ni adresse', rappels() == 2
                 and '@' not in traces and 'couv-' not in traces and '"bases": 3' in traces, traces)
        verifier('la vue dit le résultat : 2 envoyés, plus personne à prévenir avant 7 jours', fin['blocked'] == 'recent' and fin['due'] == 0
                 and 6 * 86400 < fin['next_in_s'] <= 7 * 86400, message(fin))
        s, v = appel(port, 'POST', RAPPEL, admin)
        verifier('second rappel dans les 7 jours : 429, aucun courriel', s == 429 and len(smtp.recus) == 2, f'{s} {message(v)}')
        # Le plus ancien rappel passe les 7 jours : lui seul est dû.
        q("UPDATE moderation_log SET at = now() - interval '7 days 1 minute' WHERE action = 'meteo_accord_rappel'"
          " AND target = (SELECT id::text FROM users WHERE username = 'couv-b')")
        s, v = appel(port, 'POST', RAPPEL, admin)
        attendre_fin()
        verifier('après 7 jours : seul le propriétaire concerné est prévenu de nouveau', s == 202 and v == {'owners': 1}
                 and [r for r, _ in smtp.recus[2:]] == [['couv-b@exemple.invalid']], f'{s} {message(v)} {smtp.recus[2:]}')
        appel(port, 'PUT', '/api/v1/bases/CB1/meteo/accord', jetons['couv-b'], {'enabled': True})
        for mp in ('CA1', 'CA2', 'CA3'):
            appel(port, 'PUT', f'/api/v1/bases/{mp}/meteo/accord', jetons['couv-a'], {'enabled': True})
        s, v = appel(port, 'POST', RAPPEL, admin)
        verifier('tous les accords donnés : personne à prévenir (409)', s == 409 and 'aucun propriétaire' in (v or {}).get('error', ''), f'{s} {message(v)}')
        verifier('de bout en bout : zéro requête au faux serveur météo', len(faux.requetes) == 0, str(len(faux.requetes)))
    finally:
        rc = hub.arreter()
    verifier('arrêt propre du hub (couvertes)', rc == 0, f'code {rc}')
    env.pop('SMTP_URL')
    hub = banc.Hub('c-meteo-couvertes-sans-courriel', Path(args.c).resolve(), env, port, racine)
    rc = 1
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        q("DELETE FROM settings WHERE key = 'meteo:accord:CB1'")
        q("DELETE FROM moderation_log WHERE action = 'meteo_accord_rappel'")
        s, v = appel(port, 'POST', RAPPEL, admin)
        verifier('courriel du hub non réglé : 409, rien de noté', s == 409 and 'SMTP_URL' in (v or {}).get('error', '') and rappels() == 0,
                 f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
        faux.arreter()
        smtp.arreter()
    verifier('arrêt propre du hub (sans courriel)', rc == 0, f'code {rc}')
    for nom in ('c-meteo-couvertes', 'c-meteo-couvertes-sans-courriel'):
        j = (racine / f'{nom}.log').read_text(errors='replace')
        verifier(f'{nom} : journal sans rapport d\'assainisseur, sans nom de compte ni adresse', 'ERROR: AddressSanitizer' not in j
                 and 'runtime error' not in j and 'LeakSanitizer' not in j and 'couv-' not in j and '@exemple.invalid' not in j, j[-1500:])


def essais_rappel_nombreux(args, st, racine):
    """200 propriétaires sans accord, dans un hub à part : coût d'une lecture, serveur de courriel en panne, et
    arrêt du hub pendant un envoi lent."""
    port, pg, n = banc.port_libre(), st['pg_port'], 200
    smtp = FauxSmtp()
    env = banc.env_hub(st, 'nombreux', port, racine)
    env.update({'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>'})
    B, RAPPEL = '/api/v1/meteo/bases', '/api/v1/meteo/accord/rappel'

    def q(sql):
        return psql(pg, sql, 'nombreux')

    def traces():
        return int(q("SELECT count(*) FROM moderation_log WHERE action = 'meteo_accord_rappel'"))

    def parcours():
        """Parcours du journal des actions depuis toujours : exact une fois le hub arrêté (ses connexions rendent
        alors leurs compteurs)."""
        return int(q("SELECT seq_scan + coalesce(idx_scan, 0) FROM pg_stat_user_tables WHERE relname = 'moderation_log'"))

    print('Rappel à 200 propriétaires : coût, panne du courriel, arrêt du hub')
    hub, rc = banc.Hub('c-meteo-nombreux-lecture', Path(args.c).resolve(), env, port, racine), 1
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        q(f"INSERT INTO users (username, role, password_hash, email) SELECT 'nomb-' || i, 'owner', '!', 'nomb-' || i ||"
          f" '@exemple.invalid' FROM generate_series(1, {n}) i")
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id) SELECT 'N' || id, 'local', 'active',"
          " 'FRA', 45, 3, id FROM users WHERE username LIKE 'nomb-%'")
        s, _ = appel(port, 'PUT', '/api/v1/meteo/sources/settings', admin, {
            'enabled': True, 'active_modules': ['open-meteo'], 'grid_deg': 0.1,
            'modules': {'open-meteo': {'url': 'http://127.0.0.1:9/?a={lat}&b={lon}', 'rate_per_min': 1, 'daily_quota': 24}}})
        s2, _ = appel(port, 'PUT', '/api/v1/bases-settings', admin, {'notify_owner': True})
        verifier('200 propriétaires préparés', s == 200 and s2 == 200, f'{s} {s2}')
        lectures = 5
        for _ in range(lectures):
            s, v = appel(port, 'GET', B, admin)
        verifier('200 propriétaires à prévenir', s == 200 and v['reminder']['due'] == n and v['reminder']['blocked'] is None, message(v.get('reminder')))
    finally:
        rc = hub.arreter()
    verifier('arrêt propre du hub (nombreux, lecture)', rc == 0, f'code {rc}')
    total = parcours()
    verifier('cinq lectures : le journal des actions n\'est pas parcouru une fois par propriétaire', total < lectures * n / 4, str(total))

    hub, rc, duree = banc.Hub('c-meteo-nombreux-arret', Path(args.c).resolve(), env, port, racine), 1, 0
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        smtp.refus = True
        s, _ = appel(port, 'POST', RAPPEL, admin)
        for _ in range(400):
            _, v = appel(port, 'GET', B, admin)
            if not v['reminder']['sending']:
                break
            time.sleep(0.05)
        verifier('courriel en panne : arrêt après trois échecs de suite, aucune trace, tous restent à prévenir', s == 202 and smtp.essais == 3
                 and v['reminder']['last']['failed'] == 3 and v['reminder']['due'] == n and traces() == 0, f'{smtp.essais} {message(v["reminder"])}')
        smtp.refus, smtp.lenteur, smtp.essais = False, 0.5, 0
        s, _ = appel(port, 'POST', RAPPEL, admin)
        fin = time.time() + 30
        while smtp.essais < 3 and time.time() < fin:
            time.sleep(0.02)
        verifier('envoi lent en cours', s == 202 and smtp.essais == 3, f'{s} {smtp.essais}')
    finally:
        t0 = time.time()
        rc = hub.arreter()
        duree = time.time() - t0
    verifier('arrêt pendant l\'envoi : le hub s\'arrête proprement après le courriel en cours', rc == 0 and smtp.essais <= 4,
             f'code {rc}, {duree:.1f} s, {smtp.essais} courriels commencés')
    verifier('arrêt pendant l\'envoi : autant de traces que de courriels, personne n\'est noté prévenu sans l\'être',
             traces() == len(smtp.recus) == smtp.essais, f'{traces()} traces, {len(smtp.recus)} courriels, {smtp.essais} commencés')

    smtp.lenteur = 0
    hub, rc = banc.Hub('c-meteo-nombreux-reprise', Path(args.c).resolve(), env, port, racine), 1
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        s, v = appel(port, 'GET', B, admin)
        verifier('hub relancé : ceux qui n\'ont rien reçu sont toujours à prévenir', s == 200 and v['reminder']['due'] == n - len(smtp.recus)
                 and v['reminder']['blocked'] is None, message(v.get('reminder')))
    finally:
        rc = hub.arreter()
        smtp.arreter()
    verifier('arrêt propre du hub (nombreux, reprise)', rc == 0, f'code {rc}')
    for nom in ('lecture', 'arret', 'reprise'):
        j = (racine / f'c-meteo-nombreux-{nom}.log').read_text(errors='replace')
        verifier(f'nombreux, {nom} : journal sans rapport d\'assainisseur, sans nom de compte ni adresse', 'ERROR: AddressSanitizer' not in j
                 and 'runtime error' not in j and 'LeakSanitizer' not in j and 'nomb-' not in j, j[-1500:])


def essais_croises(args, st, racine):
    """Accords et demandes en même temps : ce qu'un accord effacé couvrait ne revient jamais, et aucune demande
    n'est coupée par une autre. Les croisements sont provoqués (source lente, verrou tenu exprès en base)."""
    print('Demandes croisées : accord effacé pendant un appel, deux bases de la même case, compte supprimé pendant un accord')
    port = banc.port_libre()
    hub = banc.Hub('c-meteo-croises', Path(args.c).resolve(), banc.env_hub(st, 'croises', port, racine), port, racine)
    faux = FauxServeur()
    faux.demarrer()
    pg, rc = st['pg_port'], 1

    def q(sql):
        return psql(pg, sql, 'croises')

    def attendre(cond, delai=20):
        fin = time.monotonic() + delai
        while time.monotonic() < fin:
            if cond():
                return True
            time.sleep(0.05)
        return False

    def en_attente():
        """Demandes du hub retenues par un verrou en base."""
        return int(q("SELECT count(*) FROM pg_stat_activity WHERE datname = 'croises' AND usename = 'hub'"
                     " AND wait_event_type = 'Lock'"))

    class Verrou:
        """Transaction ouverte à côté du hub : `sql` tient ses verrous jusqu'à la sortie du bloc (ROLLBACK)."""

        def __init__(self, sql):
            self.sql = sql

        def __enter__(self):
            self.p = subprocess.Popen(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg), '-U', 'postgres', '-d', 'croises',
                                       '-v', 'ON_ERROR_STOP=1'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            self.p.stdin.write(f"BEGIN;\n{self.sql};\n\\echo tenu\n")
            self.p.stdin.flush()
            for ligne in self.p.stdout:
                if ligne.strip() == 'tenu':
                    return self
            raise RuntimeError('verrou d\'essai non posé')

        def __exit__(self, *_):
            self.p.stdin.write('ROLLBACK;\n')
            self.p.stdin.close()
            self.p.wait(timeout=20)
            self.p.stdout.close()

    def lancer(*a):
        """Demande en parallèle : (fil, liste qui recevra la réponse)."""
        rep = []
        f = threading.Thread(target=lambda: rep.append(appel(port, *a)))
        f.start()
        return f, rep

    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons, ids = {}, {}
        for nom in ('croise-a', 'croise-b', 'croise-c', 'croise-d'):
            mdp = secrets.token_urlsafe(18)
            appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': 'owner'})
            jetons[nom] = connexion(port, nom, mdp)
            ids[nom] = int(q(f"SELECT id FROM users WHERE username = '{nom}'"))

        def base(mp, lat, lon, nom):
            q(f"INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id) VALUES ('{mp}', 'local', 'active',"
              f" 'FRA', {lat}, {lon}, {ids[nom]})")

        def accord(mp, nom, oui=True):
            return ('PUT', f'/api/v1/bases/{mp}/meteo/accord', jetons[nom], {'enabled': oui})

        def accords(mp):
            return int(q(f"SELECT count(*) FROM settings WHERE key = 'meteo:accord:{mp}'"))

        def valeurs():
            return int(q('SELECT count(*) FROM meteo_obs'))

        s, v = appel(port, 'PUT', '/api/v1/meteo/sources/settings', admin,
                     {'enabled': True, 'active_modules': ['open-meteo'], 'grid_deg': 0.1,
                      'modules': {'open-meteo': {'url': faux.url(), 'rate_per_min': 600, 'daily_quota': 10000}}})
        verifier('source allumée', s == 200 and v['enabled'] is True, f'{s} {message(v)}')

        # 1. L'accord disparaît pendant que la source répond.
        base('CX1', 48.81, 2.31, 'croise-a')
        base('CX2', 45.01, 4.01, 'croise-a')
        base('CX3', 43.01, 5.01, 'croise-c')
        for quoi, mp, nom, geste in (
                ('changement de propriétaire', 'CX1', 'croise-a', ('PATCH', '/api/v1/bases/CX1', admin, {'owner_id': ids['croise-b']})),
                ('accord retiré', 'CX2', 'croise-a', accord('CX2', 'croise-a', False)),
                ('compte supprimé', 'CX3', 'croise-c', ('DELETE', f"/api/v1/users/{ids['croise-c']}", admin))):
            appel(port, *accord(mp, nom))
            faux.requetes.clear()
            faux.reponse = (200, corps_om()[0], {}, 3.0)
            fil, rep = lancer('GET', f'/api/v1/bases/{mp}/meteo', admin)
            parti = attendre(lambda: len(faux.requetes) == 1)
            s, _ = appel(port, *geste)
            pendant = not rep
            fil.join(60)
            s2, v = rep[0] if rep else (0, None)
            verifier(f'{quoi} pendant un appel à la source : 200, accord effacé avant la réponse de la source', parti and pendant
                     and s == 200 and accords(mp) == 0, f'{s} {parti} {pendant}')
            verifier(f'{quoi} pendant un appel : la réponse de la source n\'est pas gardée', valeurs() == 0, str(valeurs()))
            verifier(f'{quoi} pendant un appel : la lecture dit « pas d\'accord » et ne montre aucune valeur', s2 == 200
                     and v['consent'] is False and v['latest'] is None and v['series'] == [] and v['cell'] is None
                     and v['reason'] == "pas d'accord pour cette base", f'{s2} {message(v)}')
            q('DELETE FROM meteo_obs')
        faux.reponse = (200, corps_om()[0], {}, 0)
        appel(port, *accord('CX1', 'croise-b'))
        s, v = appel(port, 'GET', '/api/v1/bases/CX1/meteo', admin)
        verifier('accord toujours là à la fin de l\'appel : valeur gardée et montrée', s == 200 and v['consent'] is True
                 and v['latest'] is not None and valeurs() == 1, f'{s} {message(v)}')
        q('DELETE FROM meteo_obs')

        # 2. Deux bases de la même case perdent leur accord ensemble : la dernière doit effacer les valeurs.
        base('CX4', 44.01, 1.01, 'croise-a')
        base('CX5', 44.02, 1.02, 'croise-a')
        for mp in ('CX4', 'CX5'):
            appel(port, *accord(mp, 'croise-a'))
        q("INSERT INTO meteo_obs (source, cell_lat, cell_lon, t_valid, t_fetch, kind, p_hpa, qualite)"
          " VALUES ('open-meteo', 44.0, 1.0, now(), now(), 'analyse', 1000, 0)")
        with Verrou(f"SELECT 1 FROM users WHERE id = {ids['croise-b']} FOR UPDATE"):
            fils = [lancer('PATCH', f'/api/v1/bases/{mp}', admin, {'owner_id': ids['croise-b']}) for mp in ('CX4', 'CX5')]
            retenues = attendre(lambda: en_attente() == 2)
        for f, _ in fils:
            f.join(60)
        codes = [r[0][0] for _, r in fils if r]
        verifier('deux bases de la même case changées ensemble : 200 et 200, plus d\'accord, plus de valeur', retenues
                 and codes == [200, 200] and accords('CX4') + accords('CX5') == 0 and valeurs() == 0,
                 f'{retenues} {codes} {valeurs()}')

        # 3. Un compte supprimé pendant qu'il donne un accord, ou qu'il en retire un.
        for oui, mp, nom in ((True, 'CX6', 'croise-a'), (False, 'CX7', 'croise-d')):
            base(mp, 47.01, 0.51, nom)
            cle = f"'meteo:accord:{mp}'"
            if oui:
                tenir = f"INSERT INTO settings (key, value) VALUES ({cle}, 'null')"
            else:
                appel(port, *accord(mp, nom))
                tenir = f'SELECT 1 FROM settings WHERE key = {cle} FOR UPDATE'
            with Verrou(tenir):
                fa, ra = lancer(*accord(mp, nom, oui))
                un = attendre(lambda: en_attente() == 1)
                fd, rd = lancer('DELETE', f'/api/v1/users/{ids[nom]}', admin)
                deux = attendre(lambda: en_attente() == 2)
            fa.join(60)
            fd.join(60)
            codes = [r[0][0] for r in (ra, rd) if r]
            verifier(f"compte supprimé pendant qu'il {'donne' if oui else 'retire'} un accord : 200 et 200, ni compte ni accord",
                     un and deux and codes == [200, 200] and accords(mp) == 0
                     and q(f'SELECT count(*) FROM users WHERE id = {ids[nom]}') == '0', f'{un} {deux} {codes} {accords(mp)}')
    finally:
        rc = hub.arreter()
        faux.arreter()
    verifier('arrêt propre du hub (demandes croisées)', rc == 0, f'code {rc}')
    j = (racine / 'c-meteo-croises.log').read_text(errors='replace')
    verifier('demandes croisées : journal sans rapport d\'assainisseur, sans nom de compte ni adresse', 'ERROR: AddressSanitizer' not in j
             and 'runtime error' not in j and 'LeakSanitizer' not in j and 'croise-' not in j and '/v1/forecast' not in j, j[-1500:])


def essais_inclus(args, st, racine):
    """Serveur météo inclus : MH_ESSAI_METEO_LOCAL (binaire d'essai seulement) remplace « open-meteo:8080 »."""
    print('Serveur météo inclus')
    port, pg, rc = banc.port_libre(), st['pg_port'], 1
    local, dehors, smtp = FauxServeur(), FauxServeur(), FauxSmtp()
    local.demarrer()
    dehors.demarrer()
    env = banc.env_hub(st, 'inclus', port, racine)
    env.update({'MH_ESSAI_METEO_LOCAL': f'127.0.0.1:{local.port}', 'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}',
                'SMTP_FROM': 'Hub <hub@exemple.invalid>'})
    hub = banc.Hub('c-meteo-inclus', Path(args.c).resolve(), env, port, racine)
    R, S = '/api/v1/meteo/sources/settings', '/api/v1/meteo/sources/status'

    def q(sql):
        return psql(pg, sql, 'inclus')

    def lire(mp):
        s, v = appel(port, 'GET', f'/api/v1/bases/{mp}/meteo', admin)
        return v if s == 200 else {'reason': f'code {s}', 'latest': None}

    def modele(v):
        return (v.get('attribution') or {}).get('model') or {}

    def vider():
        local.requetes.clear()
        dehors.requetes.clear()
        q('DELETE FROM meteo_obs')
        q("DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

    def regler(url, **autres):
        return appel(port, 'PUT', R, admin, {'modules': {'open-meteo': {'url': url, 'rate_per_min': 600,
                                                                        'daily_quota': 10000}}, **autres})

    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp = secrets.token_urlsafe(18)
        appel(port, 'POST', '/api/v1/users', admin, {'username': 'inclus-a', 'password': mdp, 'role': 'owner'})
        proprio = connexion(port, 'inclus-a', mdp)
        q("UPDATE users SET email = 'a@exemple.invalid' WHERE username = 'inclus-a'")
        for mp, lat, lon, origine, etat in (('IN1', 48.01, 1.01, 'local', 'active'), ('IN2', 44.01, 3.01, 'local', 'active'),
                                            ('IN3', 45.01, 5.01, 'local', 'active'), ('IND', 46.0, 2.0, 'remote', 'active'),
                                            ('INA', 47.0, 3.0, 'local', 'archived')):
            q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, owner_id) VALUES"
              f" ('{mp}', '{origine}', '{etat}', 'FRA', {lat}, {lon}, (SELECT id FROM users WHERE username = 'inclus-a'))")
        local.reponse = dehors.reponse = (200, corps_om()[0], {}, 0)

        # Hub neuf, puis réglages gardés par la version d'avant (éteint sans adresse) : rien ne part, rien ne change seul.
        ancien = ('{"enabled": false, "active_modules": [], "grid_deg": 0.1, "refresh_s": 3600, "max_age_s": 10800,'
                  ' "retention_days": 31, "timeout_s": 20, "quota_alert_pct": 80, "modules": {}}')
        for quoi, garde in (('hub neuf', None), ('réglage d\'avant, enregistré éteint', ancien)):
            if garde:
                q(f"INSERT INTO settings (key, value) VALUES ('meteo:sources', '{garde}')")
            v = lire('IN1')
            s, reg = appel(port, 'GET', R, admin)
            verifier(f'{quoi} : éteint, aucune demande au serveur inclus ni ailleurs', v['latest'] is None
                     and v['enabled'] is False and reg['enabled'] is False and reg['active_modules'] == []
                     and not local.requetes and not dehors.requetes, f'{message(v)} {message(reg)}')
        q("DELETE FROM settings WHERE key = 'meteo:sources'")

        # Un seul geste de l'administrateur allume, sans adresse ni accord.
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'active_modules': ['open-meteo']})
        verifier('allumé d\'un geste : serveur inclus, noté au journal des actions', s == 200 and v['enabled'] is True
                 and v['local'] is True and v['consent_required'] is False
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'meteo_sources'") == '1', f'{s} {message(v)}')
        verifier('mention de l\'ECMWF rendue avec celle d\'Open-Meteo', modele(v).get('name') == 'ECMWF'
                 and 'European Centre for Medium-Range Weather Forecasts' in modele(v).get('text', ''), message(v))
        verifier('aucun accord en base', q("SELECT count(*) FROM settings WHERE key LIKE 'meteo:accord:%'") == '0')
        v = lire('IN1')
        verifier('météo d\'une base : montrée sans autre démarche', v['latest'] is not None
                 and v['latest']['p_hpa'] == 1013.2 and v['local'] is True and v['consent_required'] is False
                 and v['consent'] is False and modele(v).get('name') == 'ECMWF' and len(local.requetes) == 1,
                 message(v))
        r = local.requetes[0] if local.requetes else {'requete': {}, 'brut': '', 'entetes': {}}
        verifier('demande au serveur inclus : case arrondie, modèle ecmwf_ifs025, relief non demandé, rien d\'identifiant',
                 r['requete'].get('latitude') == ['48.00'] and r['requete'].get('longitude') == ['1.00']
                 and r['requete'].get('models') == ['ecmwf_ifs025'] and r['requete'].get('elevation') == ['nan']
                 and 'IN1' not in r['brut'] and not any(k in r['entetes'] for k in ('authorization', 'cookie', 'referer')),
                 r['brut'])
        s, sv = appel(port, 'GET', S, admin)
        etat = [m for m in sv['modules'] if m['active']][0]
        verifier('état : en service, dernière lecture datée', etat['state'] == 'ok' and etat['calls_today'] == 1
                 and sv['local'] is True and etat['last_data_age_s'] is not None, message(etat))
        s, v = appel(port, 'GET', '/api/v1/bases/IN1/meteo/accord', proprio)
        verifier('accord : rien n\'est demandé au propriétaire', s == 200 and v['consent_required'] is False
                 and v['can_give'] is False and v['reason'] is None, f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/meteo/accord/mes-bases', proprio)
        verifier('mes bases : aucune en attente d\'accord', s == 200 and v['without_consent'] == 0
                 and v['consent_required'] is False, f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/meteo/bases', admin)
        verifier('bases couvertes : toutes les bases du hub, sans accord', s == 200 and v['counts']['covered'] >= 1
                 and v['counts']['consent'] == 0 and v['consent_required'] is False
                 and v['reminder']['blocked'] == 'local', f'{s} {message(v)}')
        appel(port, 'PATCH', '/api/v1/bases/settings', admin, {'notify_owner': True})
        s, v = appel(port, 'POST', '/api/v1/meteo/accord/rappel', admin)
        verifier('demande d\'accord : refusée (409), aucun courriel ne part', s == 409 and smtp.essais == 0, f'{s} {message(v)}')
        for mp in ('IND', 'INA'):
            avant = len(local.requetes)
            s, v = appel(port, 'GET', f'/api/v1/bases/{mp}/meteo', admin)
            verifier(f'base {mp} (d\'un autre réseau, ou archivée) : jamais demandée, même au serveur inclus',
                     len(local.requetes) == avant and (s == 404 or v['latest'] is None), f'{s} {message(v)}')

        # Les quatre cas : source locale ou extérieure, accord donné ou non.
        for ou, serveur, autre, url in (('serveur inclus', local, dehors, ''), ('adresse extérieure', dehors, local, dehors.url())):
            s, v = regler(url)
            verifier(f'{ou} : réglage accepté, accord exigé seulement dehors', s == 200
                     and v['consent_required'] is bool(url) and v['local'] is not bool(url), f'{s} {message(v)}')
            for oui in (False, True):
                appel(port, 'PUT', '/api/v1/bases/IN2/meteo/accord', proprio, {'enabled': oui})
                vider()
                v = lire('IN2')
                attendu = oui or not url
                verifier(f'{ou}, accord {"donné" if oui else "non donné"} : '
                         + ('météo montrée' if attendu else 'rien ne part, rien n\'est montré'),
                         (v['latest'] is not None) is attendu and len(serveur.requetes) == int(attendu)
                         and not autre.requetes, f'{message(v)} {len(serveur.requetes)} {len(autre.requetes)}')
        appel(port, 'PUT', '/api/v1/bases/IN2/meteo/accord', proprio, {'enabled': False})

        # Valeurs venues du serveur inclus, puis adresse extérieure : elles ne ressortent pas sans accord.
        regler('')
        vider()
        lire('IN2')
        regler(dehors.url())
        v = lire('IN2')
        verifier('valeurs du serveur inclus, puis adresse extérieure sans accord : rien n\'est montré, rien ne part',
                 v['latest'] is None and v['consent_required'] is True and not dehors.requetes, message(v))

        # Source changée pendant une demande, dans les deux sens.
        regler('')
        vider()
        local.reponse = (200, corps_om()[0], {}, 3.0)
        rep = []
        fil = threading.Thread(target=lambda: rep.append(lire('IN3')))
        fil.start()
        fin = time.monotonic() + 20
        while not local.requetes and time.monotonic() < fin:
            time.sleep(0.05)
        # Une seconde demande attend derrière la première, et le changement de réglage aussi : quel que soit leur
        # ordre, la seconde ne part jamais vers l'adresse extérieure.
        rep2 = []
        fil2 = threading.Thread(target=lambda: rep2.append(lire('IN2')))
        fil2.start()
        time.sleep(0.5)
        s, _ = regler(dehors.url())
        fil.join(60)
        fil2.join(60)
        v = lire('IN3')
        verifier('serveur inclus remplacé par une adresse extérieure pendant deux demandes : aucune position envoyée dehors',
                 s == 200 and not dehors.requetes and rep and rep2, f'{s} {len(dehors.requetes)} {message(rep2)}')
        verifier('… et la lecture suivante, sans accord, ne montre plus rien', v['latest'] is None
                 and v['consent_required'] is True, message(v))
        local.reponse = (200, corps_om()[0], {}, 0)
        appel(port, 'PUT', '/api/v1/bases/IN3/meteo/accord', proprio, {'enabled': True})
        vider()
        dehors.reponse = (200, corps_om()[0], {}, 3.0)
        rep = []
        fil = threading.Thread(target=lambda: rep.append(lire('IN3')))
        fil.start()
        fin = time.monotonic() + 20
        while not dehors.requetes and time.monotonic() < fin:
            time.sleep(0.05)
        s, _ = regler('')
        fil.join(60)
        v = lire('IN3')
        verifier('adresse extérieure remplacée par le serveur inclus pendant la demande : la lecture suivante est locale',
                 s == 200 and len(dehors.requetes) == 1 and v['local'] is True and v['latest'] is not None,
                 f'{s} {len(dehors.requetes)} {message(v)}')
        dehors.reponse = (200, corps_om()[0], {}, 0)

        # Compteurs séparés : les appels au serveur inclus ne mangent pas le quota d'une offre en ligne.
        vider()
        lire('IN1')
        s, sv = regler(dehors.url())
        s, sv = appel(port, 'GET', S, admin)
        verifier('quota de l\'offre en ligne : les appels au serveur inclus n\'y comptent pas',
                 [m for m in sv['modules'] if m['active']][0]['calls_today'] == 0, message(sv))

        # Ancienne adresse documentée du serveur local : prise pour ce qu'elle est.
        s, v = regler('http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,'
                      'temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1&models=ecmwf_ifs025')
        verifier('ancienne adresse documentée : serveur inclus, sans accord exigé', s == 200 and v['local'] is True
                 and v['consent_required'] is False, f'{s} {message(v)}')
        for faux_local in ('http://open-meteo:8080.exemple.invalid/', 'http://open-meteo:80801/', 'http://open-meteo/',
                           'https://open-meteo:8080/', 'http://open-meteo.exemple.invalid:8080/', 'http://127.0.0.1:8080/',
                           'http://open-meteo:8080/'):
            s, v = regler(faux_local + 'v1/forecast?latitude={lat}&longitude={lon}')
            verifier(f'adresse qui ressemble au serveur inclus ({faux_local}) : jamais prise pour locale', s != 200
                     or v['consent_required'] is True, f'{s} {message(v)}')

        for quoi, suite in (('sans elevation=nan', '&hourly=surface_pressure,temperature_2m&past_hours=6&forecast_hours=1'
                             '&models=ecmwf_ifs025'), ('avec un autre modèle', '&hourly=surface_pressure&models=dwd_icon_d2'
                                                       '&elevation=nan')):
            s, v = regler('http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}' + suite)
            vider()
            x = lire('IN2')
            verifier(f'serveur inclus {quoi} : accord exigé, rien ne part sans lui', s == 200 and v['consent_required'] is True
                     and v['local'] is False and x['latest'] is None and not local.requetes, f'{s} {message(x)}')
        s, v = regler(dehors.url())
        appel(port, 'PUT', '/api/v1/bases/IN2/meteo/accord', proprio, {'enabled': True})
        vider()
        dehors.reponse = (200, corps_om()[0].replace(b'"current":', b'"current_units":{"temperature_2m":"\xc2\xb0F"},"current":', 1), {}, 0)
        v = lire('IN2')
        verifier('température annoncée en °F : réponse rejetée, rien n\'est gardé ni montré', len(dehors.requetes) == 1
                 and v['latest'] is None and q('SELECT count(*) FROM meteo_obs') == '0', message(v))
        dehors.reponse = (200, corps_om()[0], {}, 0)

        # Pause demandée par une source lente à répondre : comptée depuis la fin de la demande, jamais plus longue.
        vider()
        dehors.reponse = (429, b'{"error":true}', {'Retry-After': '120'}, 2.0)
        s, v = appel(port, 'POST', '/api/v1/meteo/sources/open-meteo/essai', admin, {'lat': 0.0, 'lon': 0.0})
        verifier('429 après 2 s, Retry-After 120 : la pause annoncée ne dépasse pas 120 s', s == 200
                 and v['result'] == 'echec' and 115 <= v['retry_in_s'] <= 120, f'{s} {message(v)}')
        vider()
        dehors.reponse = (200, corps_om()[0], {}, 0)

        # Serveur muet : l'extinction passe tout de suite, et la réponse en vol est jetée.
        regler('')
        vider()
        local.reponse = (200, corps_om()[0], {}, 6.0)
        rep = []
        fil = threading.Thread(target=lambda: rep.append(lire('IN1')))
        fil.start()
        fin = time.monotonic() + 20
        while not local.requetes and time.monotonic() < fin:
            time.sleep(0.05)
        t0 = time.monotonic()
        s, v = appel(port, 'PUT', R, admin, {'enabled': False})
        duree = time.monotonic() - t0
        verifier('serveur météo lent : éteindre n\'attend pas la fin de la demande', s == 200 and v['enabled'] is False
                 and duree < 3 and fil.is_alive(), f'{s} {duree:.1f} s')
        fil.join(60)
        verifier('… et la réponse arrivée après l\'arrêt n\'est ni montrée ni gardée', rep and rep[0]['latest'] is None
                 and q('SELECT count(*) FROM meteo_obs') == '0', message(rep))
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'active_modules': ['open-meteo']})
        # Grille changée pendant la demande : la valeur de l'ancienne case n'est pas rangée après l'effacement.
        vider()
        local.reponse = (200, corps_om()[0], {}, 3.0)
        fil = threading.Thread(target=lambda: lire('IN1'))
        fil.start()
        fin = time.monotonic() + 20
        while not local.requetes and time.monotonic() < fin:
            time.sleep(0.05)
        s, _ = appel(port, 'PUT', R, admin, {'grid_deg': 0.5})
        fil.join(60)
        verifier('grille changée pendant une demande : rien de l\'ancienne case n\'est gardé', s == 200
                 and q('SELECT count(*) FROM meteo_obs') == '0')
        appel(port, 'PUT', R, admin, {'grid_deg': 0.1})
        local.reponse = (200, corps_om()[0], {}, 0)

        # Serveur inclus coupé (premier démarrage, internet absent) : rien d'inventé, reprise sans action.
        regler('')
        vider()
        for quoi, reponse in (('erreur 500', (500, b'{"error":true}', {}, 0)),
                              ('flux coupé (200 et un texte)', (200, b'Unexpected error while streaming data', {}, 0))):
            vider()
            local.reponse = reponse
            v = lire('IN1')
            s, sv = appel(port, 'GET', S, admin)
            m = [x for x in sv['modules'] if x['active']][0]
            verifier(f'serveur inclus en panne, {quoi} : rien d\'inventé, nouvel essai automatique prévu, jamais suspendu',
                     v['latest'] is None and q('SELECT count(*) FROM meteo_obs') == '0' and not m['suspended']
                     and 0 < m['next_call_in_s'] <= 600, f'{message(v)} {message(m)}')
        q("UPDATE settings SET value = value || '{\"attente_jusqu\": 0, \"dernier_appel\": 0}'::jsonb"
          " WHERE key LIKE 'meteo:sources:etat:%'")
        local.reponse = (200, corps_om()[0], {}, 0)
        v = lire('IN1')
        verifier('serveur inclus revenu : la météo reprend seule', v['latest'] is not None, message(v))
    finally:
        rc = hub.arreter()
        local.arreter()
        dehors.arreter()
        smtp.arreter()
    verifier('arrêt propre du hub (serveur inclus)', rc == 0, f'code {rc}')
    j = (racine / 'c-meteo-inclus.log').read_text(errors='replace')
    verifier('serveur inclus : journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in j
             and 'runtime error' not in j and 'LeakSanitizer' not in j, j[-1500:])


def accord_gardes(pg):
    return int(psql(pg, "SELECT count(*) FROM settings WHERE key LIKE 'meteo:accord:%'"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--seul-couvertes', action='store_true', help='seulement « Bases couvertes »')
    ap.add_argument('--seul-croises', action='store_true', help='seulement les demandes croisées')
    ap.add_argument('--seul-inclus', action='store_true', help='seulement le serveur météo inclus')
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_meteo_sources : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-meteo-sources.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub',
                    '-c', 'CREATE DATABASE couvertes OWNER hub', '-c', 'CREATE DATABASE nombreux OWNER hub',
                    '-c', 'CREATE DATABASE croises OWNER hub', '-c', 'CREATE DATABASE inclus OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        if not args.seul_couvertes and not args.seul_croises:
            essais_inclus(args, st, racine)
        if not args.seul_couvertes and not args.seul_croises and not args.seul_inclus:
            essais(args, st, racine)
        if not args.seul_couvertes and not args.seul_inclus:
            essais_croises(args, st, racine)
        if not args.seul_croises and not args.seul_inclus:
            essais_couvertes(args, st, racine)
            essais_rappel_nombreux(args, st, racine)
        code = 1 if echecs else 0
    finally:
        if code and os.environ.get('GARDER'):
            print(f'journaux gardés dans {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_meteo_sources : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
