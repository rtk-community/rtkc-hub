#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai du module Open-Meteo du hub C contre un VRAI serveur Open-Meteo installé à côté du hub
(serveur météo inclus, docs/exploitation/meteo-serveur-local.md). Propre au hub C.

À lancer À LA MAIN seulement : il faut un vrai serveur Open-Meteo réglé comme dans docker-compose.yml
(REMOTE_DATA_DIRECTORY : lecture à la demande, rien à télécharger d'avance) et internet. Il ne fait partie ni de
`make check` ni de la CI (l'essai rejouable sans réseau est dans tests/test_meteo_sources.c, sur
des réponses enregistrées de ce serveur : tests/donnees/openmeteo_local_*.json).

Le hub C tourne sur une base jetable (tools/base_jetable.sh), sur 127.0.0.1. Entre le hub et le
serveur Open-Meteo, un RELAIS sur 127.0.0.1 compte les requêtes, garde la réponse brute du
serveur (pour la comparer à ce que le hub range) et sait ralentir la réponse. Aucun appel au
service public d'Open-Meteo.

Combinaisons essayées :
  1. hub neuf : éteint, le hub n'appelle rien (0 requête au relais) ; allumé d'un geste, sans adresse ni accord, le
     serveur inclus répond ; puis interrupteur éteint, ou adresse extérieure allumée sans accord de base : rien ;
  2. hub réglé sur le serveur local (modèle donné par --modele) : le hub lit, analyse et range ;
     valeurs comparées à la réponse brute (dernière heure passée), altitude de référence ;
  3. serveur local arrêté (port fermé ; et vrai arrêt si --arret/--relance sont donnés) : le hub
     répond vite, rien de rangé, panne comptée, attente annoncée ; reprise une fois revenu ;
  4. serveur lent (relais retardé au-delà du délai réglé) : abandon au délai, rien de rangé ;
  5. modèle inconnu, variable inconnue, position hors de la grille d'un modèle régional (erreur 400 du
     serveur) : « réponse rejetée par la source » (aucune valeur, compteur à part, aucune attente de
     panne, texte du serveur non recopié) ; positions quelconques dans le monde (aucune zone à régler) :
     valeurs lues ; une variable absente de l'adresse : la grandeur reste vide ;
  6. lecture de l'exécution du modèle (réglage « local_run_check ») : meta.json lu sur le même hôte,
     heures identiques au fichier brut, seuil automatique, alerte avec un seuil court, serveur injoignable.

  tools/base_jetable.sh python3 -I tools/essai_meteo_serveur_local.py --c build/mh-backoffice-san \
      --om http://127.0.0.1:8080 [--modele ecmwf_ifs025] [--lat 48.85 --lon 2.35]
      [--lat-hors LAT --lon-hors LON]
      [--arret 'commande qui arrête le serveur' --relance 'commande qui le relance']
"""
import argparse
import http.server
import json
import math
import os
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime, timezone
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
mesures = []   # (combinaison, résultat chiffré) : imprimées à la fin
VARS = 'surface_pressure,temperature_2m,relative_humidity_2m'


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def noter(quoi, valeur):
    mesures.append((quoi, valeur))
    print(f'  mesure : {quoi} = {valeur}')


_dernier = [0.0]
_duree = [0.0]   # durée du dernier appel au hub, sans l'attente d'espacement ci-dessous


def appel(port, methode, chemin, jeton=None, corps=None):
    # Le hub espace deux appels sortants d'au moins 1 s (débit 600/min) : on laisse passer ce délai.
    if chemin.endswith('/essai') or (chemin.endswith('/meteo') and '/bases/' in chemin):
        attente = 1.1 - (time.time() - _dernier[0])
        if attente > 0:
            time.sleep(attente)
        _dernier[0] = time.time()
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            donnees, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        donnees, statut = e.read(), e.code
    _duree[0] = time.time() - t0
    try:
        return statut, json.loads(donnees)
    except ValueError:
        return statut, None


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False)[:600] if v is not None else ''


class Relais:
    """Relais HTTP sur 127.0.0.1 : compte, garde la réponse brute du vrai serveur, sait ralentir."""

    def __init__(self, cible):
        self.cible = cible.rstrip('/')
        self.requetes = []        # (chemin, statut, corps brut)
        self.retard = 0.0
        self.verrou = threading.Lock()

    def demarrer(self):
        rel = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                try:
                    with urllib.request.urlopen(rel.cible + self.path, timeout=60) as r:
                        statut, corps = r.status, r.read()
                except urllib.error.HTTPError as e:
                    statut, corps = e.code, e.read()
                except (urllib.error.URLError, OSError):
                    statut, corps = 502, b'{"error":true,"reason":"relais : serveur injoignable"}'
                with rel.verrou:
                    rel.requetes.append((self.path, statut, corps))
                    retard = rel.retard
                if retard:
                    time.sleep(retard)
                try:
                    self.send_response(statut)
                    self.send_header('Content-Type', 'application/json')
                    self.send_header('Content-Length', str(len(corps)))
                    self.end_headers()
                    self.wfile.write(corps)
                except (BrokenPipeError, ConnectionResetError):
                    pass

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def gabarit(hote_port, modele, variables=VARS, extra=''):
    m = f'&models={modele}' if modele else ''
    return (f'http://{hote_port}/v1/forecast?latitude={{lat}}&longitude={{lon}}&hourly={variables}'
            f'&past_hours=3&forecast_hours=1{m}{extra}')


def derniere_heure_passee(corps, maintenant):
    """Dernière heure passée portant au moins une valeur, lue dans la réponse brute du serveur."""
    j = json.loads(corps)
    h = j['hourly']
    off = j.get('utc_offset_seconds', 0)
    for i in range(len(h['time']) - 1, -1, -1):
        t = int(datetime.strptime(h['time'][i], '%Y-%m-%dT%H:%M').replace(tzinfo=timezone.utc).timestamp()) - off
        if t > maintenant:
            continue
        vals = {k: h.get(k, [None] * len(h['time']))[i] for k in VARS.split(',')}
        if any(v is not None for v in vals.values()):
            return t, vals, j.get('elevation')
    return None, None, None


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    rel = Relais(args.om)
    rel.demarrer()
    env['MH_ESSAI_METEO_LOCAL'] = f'127.0.0.1:{rel.port}'   # à la place de « open-meteo:8080 »
    hub = banc.Hub('c-meteo-local', Path(args.c).resolve(), env, port, racine)
    pg = st['pg_port']
    R = '/api/v1/meteo/sources/settings'
    S = '/api/v1/meteo/sources/status'
    E = '/api/v1/meteo/sources/open-meteo/essai'
    hp_rel = f'127.0.0.1:{rel.port}'
    url_rel = gabarit(hp_rel, args.modele)
    try:
        hub.attendre(120)
        _, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = v['token']
        mdp = secrets.token_urlsafe(18)
        appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-proprio', 'password': mdp, 'role': 'owner'})
        proprio = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'essai-proprio', 'password': mdp})[1]['token']
        psql(pg, f"INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES ('ML01', 'local', 'active',"
                 f" 'FRA', {args.lat}, {args.lon})")
        psql(pg, "UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'essai-proprio')"
                 " WHERE mountpoint = 'ML01'")

        def regler(corps):
            return appel(port, 'PUT', R, admin, corps)

        def module(url, **kw):
            m = {'url': url, 'rate_per_min': 600, 'daily_quota': 10000}
            m.update(kw)
            return {'open-meteo': m}

        def remise():
            psql(pg, 'DELETE FROM meteo_obs')
            psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:sources:etat:%'")

        def etat_om():
            t = psql(pg, "SELECT value::text FROM settings WHERE key = 'meteo:sources:etat:open-meteo'")
            return json.loads(t) if t else {}

        def base():
            s, v = appel(port, 'GET', '/api/v1/bases/ML01/meteo', admin)
            return s, v, _duree[0]

        def essai(lat=None, lon=None):
            corps = {'lat': args.lat if lat is None else lat, 'lon': args.lon if lon is None else lon}
            s, v = appel(port, 'POST', E, admin, corps)
            return s, v, _duree[0]

        print('1. Éteint, le hub n\'appelle rien ; allumé d\'un geste, le serveur inclus répond')
        s, v, _ = base()
        verifier('réglage par défaut : éteint, rien montré, 0 requête', s == 200 and v['enabled'] is False
                 and v['latest'] is None and len(rel.requetes) == 0, message(v))
        regler({'enabled': True, 'active_modules': ['open-meteo']})
        s, v, d = base()
        verifier('allumé d\'un geste, sans adresse ni accord : valeurs du serveur inclus montrées', s == 200 and v['enabled'] is True
                 and v['local'] is True and v['consent'] is False and v['latest'] is not None
                 and v['latest']['p_hpa'] is not None and v['latest']['t_c'] is not None and v['latest']['rh_pct'] is not None
                 and len(rel.requetes) == 1 and 'models=ecmwf_ifs025' in rel.requetes[0][0], message(v))
        noter('serveur inclus : durée de la première réponse (s)', f'{d:.3f}')
        remise()
        rel.requetes.clear()
        s, v = regler({'enabled': False, 'active_modules': ['open-meteo'], 'modules': module(url_rel)})
        verifier('module choisi, adresse du serveur local, interrupteur général éteint', s == 200
                 and v['enabled'] is False and v['active_modules'] == ['open-meteo'], f'{s} {message(v)}')
        appel(port, 'PUT', '/api/v1/bases/ML01/meteo/accord', proprio, {'enabled': True})
        s, v, _ = base()
        verifier('interrupteur éteint (module réglé, accord donné) : 0 requête', s == 200 and v['latest'] is None
                 and len(rel.requetes) == 0, message(v))
        appel(port, 'PUT', '/api/v1/bases/ML01/meteo/accord', admin, {'enabled': False})
        regler({'enabled': True})
        s, v, _ = base()
        verifier('allumé sans accord de la base : 0 requête', s == 200 and v['latest'] is None
                 and len(rel.requetes) == 0 and 'accord' in (v['reason'] or ''), message(v))
        noter('option éteinte : requêtes reçues par le serveur local', len(rel.requetes))
        appel(port, 'PUT', '/api/v1/bases/ML01/meteo/accord', proprio, {'enabled': True})

        print(f'2. Hub réglé sur le serveur local ({args.modele or "best_match"})')
        remise()
        s, v, d = base()
        brut = rel.requetes[-1] if rel.requetes else ('', 0, b'')
        verifier('une requête au serveur local, réponse 200', len(rel.requetes) == 1 and brut[1] == 200,
                 f'{len(rel.requetes)} {brut[:2]}')
        q = urllib.parse.parse_qs(urllib.parse.urlsplit(brut[0]).query)
        verifier('position envoyée : centre de cellule à 0,1° (2 décimales), rien d\'autre sur la base',
                 re.fullmatch(r'-?\d+\.\d0', q.get('latitude', [''])[0] or '') is not None
                 and re.fullmatch(r'-?\d+\.\d0', q.get('longitude', [''])[0] or '') is not None
                 and 'ML01' not in brut[0], brut[0])
        t_att, vals, elev = derniere_heure_passee(brut[2], int(time.time())) if brut[1] == 200 else (None, None, None)
        ligne = psql(pg, 'SELECT p_hpa, t_c, rh_pct, h_ref_m, kind, p_derivee, extract(epoch FROM t_valid)::bigint'
                         ' FROM meteo_obs')
        attendu = (f"{vals['surface_pressure']:g}|{vals['temperature_2m']:g}|{vals['relative_humidity_2m']:g}|"
                   f"{elev:g}|analyse|t|{t_att}") if vals else '?'
        verifier('valeurs rangées = réponse brute du serveur (dernière heure passée), altitude du serveur',
                 ligne == attendu, f'rangé {ligne} ; attendu {attendu}')
        verifier('base : valeurs montrées, source Open-Meteo, « dérivée »', s == 200 and v['latest'] is not None
                 and v['latest']['source'] == 'open-meteo' and v['latest']['pressure_derived'] is True, message(v))
        noter('serveur local : temps de la première lecture par le hub (s)', f'{d:.3f}')
        noter('serveur local : valeurs rangées (p hPa | T °C | HR % | h_ref m | type | dérivée | t)', ligne)
        noter('serveur local : réponse brute (octets)', len(brut[2]))
        s, v, d2 = base()
        verifier('relecture : servie par le cache du hub, aucune requête de plus', len(rel.requetes) == 1, '')
        noter('relecture (cache du hub) (s)', f'{d2:.3f}')
        s, v = appel(port, 'GET', S, admin)
        om = next(m for m in v['modules'] if m['id'] == 'open-meteo')
        noter('état du module : âge de la dernière donnée reçue (s)', om['last_data_age_s'])
        verifier('état : âge de la dernière donnée affiché', om['state'] == 'ok' and om['last_data_age_s'] is not None
                 and om['last_data_age_s'] >= 0, message(om))
        # données du serveur figées (source de données arrêtée) : une valeur plus vieille que l'âge maximal
        # n'est plus montrée comme la dernière, le motif est donné
        psql(pg, "UPDATE meteo_obs SET t_valid = t_valid - interval '5 hours'")
        s, v, _ = base()
        verifier('valeur de plus de 3 h (source de données arrêtée) : rien de « dernier », motif « plus vieille »',
                 s == 200 and v['latest'] is None and 'plus vieille' in (v['reason'] or ''), message(v))
        noter('valeur vieillie de 5 h : motif affiché', v['reason'])
        psql(pg, "UPDATE meteo_obs SET t_valid = t_valid + interval '5 hours'")
        # même chose avec le bloc « current » (interpolé au quart d'heure par le serveur)
        regler({'modules': module(f'http://{hp_rel}/v1/forecast?latitude={{lat}}&longitude={{lon}}&current={VARS}'
                                  + (f'&models={args.modele}' if args.modele else ''))})
        s, v, _ = essai()
        brut = rel.requetes[-1]
        cur = json.loads(brut[2]).get('current', {}) if brut[1] == 200 else {}
        o = v.get('observation') or {}
        verifier('bloc « current » du serveur local : lu, mêmes valeurs que la réponse brute', s == 200
                 and v['result'] == 'ok' and o.get('p_hpa') == cur.get('surface_pressure')
                 and o.get('t_c') == cur.get('temperature_2m') and o.get('rh_pct') == cur.get('relative_humidity_2m'),
                 f'{message(v)} brut {message(cur)}')
        noter('bloc current (heure du serveur, p, T, HR)', f"{cur.get('time')} {cur.get('surface_pressure')} "
              f"{cur.get('temperature_2m')} {cur.get('relative_humidity_2m')}")
        regler({'modules': module(url_rel)})

        print('3. Serveur local arrêté')
        remise()
        ferme = banc.port_libre()
        regler({'modules': module(gabarit(f'127.0.0.1:{ferme}', args.modele))})
        s, v, d = base()
        e = etat_om()
        verifier('port fermé : réponse du hub sans blocage (< 5 s), rien rangé, panne comptée, attente annoncée',
                 s == 200 and d < 5 and v['latest'] is None and e.get('echecs') == 1
                 and e.get('attente_jusqu', 0) > time.time(), f'{d:.2f}s {message(e)}')
        noter('serveur arrêté (port fermé) : durée de la réponse du hub (s)', f'{d:.3f}')
        s, v, d = base()
        verifier('pendant l\'attente : aucune nouvelle tentative, réponse immédiate', d < 2 and etat_om().get('echecs') == 1,
                 f'{d:.2f}s')
        s, v = appel(port, 'GET', S, admin)
        om = [m for m in v['modules'] if m['id'] == 'open-meteo'][0]
        verifier('état affiché : panne, prochain appel annoncé', om['state'] == 'panne' and om['next_call_in_s'] > 0,
                 message(om))
        noter('état affiché (serveur arrêté)', f"state={om['state']} next_call_in_s={om['next_call_in_s']} "
              f"last_error={om.get('last_error')!r}")
        if args.arret and args.relance:
            regler({'modules': module(url_rel)})
            remise()
            subprocess.run(args.arret, shell=True, check=False, timeout=60)
            time.sleep(2)
            avant = len(rel.requetes)
            s, v, d = base()
            verifier('vrai arrêt du serveur : rien rangé, panne comptée, réponse sans blocage (< 5 s)', s == 200
                     and v['latest'] is None and etat_om().get('echecs') == 1 and d < 5, f'{d:.2f}s {message(v)}')
            noter('vrai arrêt : statut vu par le relais, durée de la réponse du hub (s)',
                  f'{rel.requetes[-1][1] if len(rel.requetes) > avant else "-"} {d:.3f}')
            subprocess.Popen(args.relance, shell=True, start_new_session=True, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
            for _ in range(60):
                try:
                    urllib.request.urlopen(args.om.rstrip('/') + '/v1/forecast?latitude=0&longitude=0', timeout=2)
                    break
                except urllib.error.HTTPError:
                    break
                except (urllib.error.URLError, OSError):
                    time.sleep(1)
        regler({'modules': module(url_rel), 'resume_module': 'open-meteo'})
        remise()
        s, v, d = base()
        verifier('serveur revenu : valeurs relues', s == 200 and v['latest'] is not None, message(v))

        print('4. Serveur local lent')
        remise()
        regler({'timeout_s': 5})
        rel.retard = 8.0
        s, v, d = essai()
        verifier('réponse retardée de 8 s, délai réglé 5 s : abandon au délai, aucune valeur', s == 200
                 and v['result'] == 'echec' and v['observation'] is None and 4 <= d < 7, f'{d:.2f}s {message(v)}')
        noter('serveur lent (8 s, délai 5 s) : durée de l\'essai (s)', f'{d:.3f}')
        rel.retard = 0.0
        time.sleep(4)
        regler({'timeout_s': 20, 'resume_module': 'open-meteo'})
        rel.retard = 3.0
        remise()
        s, v, d = essai()
        verifier('réponse retardée de 3 s, délai 20 s : valeurs lues', s == 200 and v['result'] == 'ok', message(v))
        noter('serveur lent (3 s, délai 20 s) : durée de l\'essai (s)', f'{d:.3f}')
        rel.retard = 0.0

        print('5. Modèle ou variable absents')
        # Erreur 400 du serveur (réglage que le serveur refuse) : « rejet_source » (décision du 18/12/2026) :
        # aucune valeur, compteur à part, aucune attente de panne, texte du serveur jamais recopié.
        REJ = 'rejet_source'
        cas = [('modèle inconnu (models=inconnu_xyz)', gabarit(hp_rel, 'inconnu_xyz'), None, 400, REJ, 'rejets_source'),
               ('position hors de la grille d\'un modèle régional (icon_d2, au Cap)', gabarit(hp_rel, 'icon_d2'), (-33.90, 18.40), 400, REJ, 'rejets_source'),
               ('variable inconnue (hourly=…,pression_inconnue)', gabarit(hp_rel, args.modele, VARS + ',pression_inconnue'),
                None, 400, REJ, 'rejets_source'),
               ('position hors de la grille du modèle', url_rel, (args.lat_hors, args.lon_hors), 400, REJ, 'rejets_source')]
        for quoi, url, pos, statut, resultat, compteur in cas:
            if pos and any(math.isnan(x) for x in pos):
                print(f'  (sauté : {quoi}, position non donnée)')
                continue
            remise()
            regler({'modules': module(url), 'resume_module': 'open-meteo'})
            avant = len(rel.requetes)
            s, v, d = essai(*(pos or (None, None)))
            brut = rel.requetes[-1] if len(rel.requetes) > avant else ('', 0, b'')
            e = etat_om()
            verifier(f'{quoi} : serveur {statut}, hub « {resultat} », aucune valeur, compteur {compteur}',
                     s == 200 and brut[1] == statut and v['result'] == resultat and v['observation'] is None
                     and e.get(compteur) == 1 and psql(pg, 'SELECT count(*) FROM meteo_obs') == '0'
                     and (resultat != 'rejet_source' or (v.get('retry_in_s') == 0 and e.get('echecs') == 0
                                                         and 'Cannot' not in json.dumps(v))),
                     f'{message(v)} {message(e)}')
            noter(f'{quoi} : statut du serveur, résultat du hub, durée (s)',
                  f'{brut[1]} {v.get("result")} {d:.3f} ; corps {brut[2][:120]!r}')
        # Aucune zone à régler : des positions quelconques, dans les deux hémisphères et près des bords de la grille.
        for quoi, la, lo in (('Pacifique, près du changement de date', -17.70, 179.90), ('haute latitude nord', 78.20, 15.60),
                             ('hémisphère sud', -33.90, 18.40)):
            remise()
            regler({'modules': module(url_rel), 'resume_module': 'open-meteo'})
            s, v, d = essai(la, lo)
            o = v.get('observation') or {}
            verifier(f'position quelconque ({quoi}) : valeurs lues, sans zone à régler', s == 200 and v['result'] == 'ok'
                     and 500 < (o.get('p_hpa') or 0) < 1090 and o.get('t_c') is not None and o.get('rh_pct') is not None, message(v))
            noter(f'{quoi} : première lecture (s)', f'{d:.3f}')
        remise()
        regler({'modules': module(gabarit(hp_rel, args.modele, 'surface_pressure,temperature_2m')),
                'resume_module': 'open-meteo'})
        s, v, d = essai()
        o = v.get('observation') or {}
        verifier('humidité absente de l\'adresse : pression et température lues, humidité vide', s == 200
                 and v['result'] == 'ok' and o.get('p_hpa') is not None and o.get('t_c') is not None
                 and o.get('rh_pct') is None, message(v))

        if args.modele:
            print('6. Exécution du modèle (meta.json du serveur local)')
            remise()
            chemin = f'/data/{args.modele}/static/meta.json'
            s, v = regler({'modules': module(url_rel, local_run_check=True, max_run_age_s=0), 'resume_module': 'open-meteo'})
            verifier('réglage : lecture de l\'exécution allumée (serveur local, un seul modèle)', s == 200, message(v))
            avant = len(rel.requetes)
            s, v, d = essai()
            lus = [q for q in rel.requetes[avant:] if q[0] == chemin]
            verifier('le hub lit /data/<modèle>/static/meta.json sur le même hôte (200), avant les valeurs',
                     len(lus) == 1 and lus[0][1] == 200 and len(rel.requetes) == avant + 1 and v['result'] == 'debit',
                     f'{rel.requetes[avant:]} {message(v)}')
            brut = json.loads(lus[0][2]) if lus and lus[0][1] == 200 else {}
            time.sleep(1.1)
            s, v, d = essai()
            s2, sv = appel(port, 'GET', S, admin)
            om = next(m for m in sv['modules'] if m['id'] == 'open-meteo')
            x = om.get('model_run') or {}
            maintenant = int(time.time())
            init, dispo = brut.get('last_run_initialisation_time'), brut.get('last_run_availability_time')
            inter = brut.get('update_interval_seconds')
            vieux = dispo is not None and inter is not None and maintenant - dispo > 2 * inter
            verifier('état : exécution lue = fichier brut du serveur, seuil 2 × intervalle publié',
                     v['result'] == 'ok' and x.get('run_time') == init and x.get('available_time') == dispo
                     and x.get('update_interval_s') == inter and x.get('max_age_s') == 2 * (inter or 0)
                     and x.get('status') == 'ok' and x.get('alert') is vieux
                     and om['state'] == ('execution_ancienne' if vieux else 'ok'), message(om))
            if init:
                noter('exécution lue par le hub (initialisation, disponibilité, âge, seuil auto)',
                      f"{datetime.fromtimestamp(init, timezone.utc):%d/%m %H:%M} UTC, "
                      f"{datetime.fromtimestamp(dispo, timezone.utc):%d/%m %H:%M} UTC, {x.get('age_s')} s, "
                      f"{x.get('max_age_s')} s ; alerte {x.get('alert')}")
            s, v = regler({'modules': module(url_rel, local_run_check=True, max_run_age_s=1800)})
            time.sleep(1.1)  # débit de 600 par minute : un appel par seconde au plus
            s, v, d = essai()
            s2, sv = appel(port, 'GET', S, admin)
            om = next(m for m in sv['modules'] if m['id'] == 'open-meteo')
            x = om.get('model_run') or {}
            verifier('seuil réglé à 30 min (exécution plus vieille) : alerte, état « execution_ancienne »',
                     x.get('alert') is True and om['state'] == 'execution_ancienne' and x.get('max_age_s') == 1800
                     and om['consecutive_failures'] == 0, message(om))
            noter('seuil 30 min : état affiché', f"state={om['state']} alerte={x.get('alert')} âge={x.get('age_s')} s")
            remise()
            ferme = banc.port_libre()
            regler({'modules': module(gabarit(f'127.0.0.1:{ferme}', args.modele), local_run_check=True, max_run_age_s=0)})
            s, v, d = essai()
            s2, sv = appel(port, 'GET', S, admin)
            om = next(m for m in sv['modules'] if m['id'] == 'open-meteo')
            x = om.get('model_run') or {}
            verifier('serveur injoignable : exécution « injoignable », alerte, réponse sans blocage', d < 5
                     and x.get('status') == 'injoignable' and x.get('alert') is True and x.get('run_time') is None,
                     f'{d:.2f}s {message(om)}')
            noter('exécution, serveur injoignable : état et durée (s)', f"{x.get('status')} {d:.3f}")
            regler({'modules': module(url_rel, local_run_check=False, max_run_age_s=0), 'resume_module': 'open-meteo'})
        regler({'enabled': False})
    finally:
        rc = hub.arreter()
        rel.arreter()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')
    j = (racine / 'c-meteo-local.log').read_text(errors='replace')
    verifier('journal du hub sans rapport d\'assainisseur', 'AddressSanitizer' not in j and 'runtime error' not in j
             and 'LeakSanitizer' not in j, j[-2000:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--om', required=True, help='adresse du serveur Open-Meteo local, par exemple http://127.0.0.1:8080')
    ap.add_argument('--modele', default='ecmwf_ifs025')
    ap.add_argument('--lat', type=float, default=48.85)
    ap.add_argument('--lon', type=float, default=2.35)
    ap.add_argument('--lat-hors', type=float, default=math.nan,
                    help='position hors de la grille du modèle ; non donnée d\'origine : le modèle d\'origine est '
                         'mondial, il n\'a pas de « hors grille » (cas sauté et dit)')
    ap.add_argument('--lon-hors', type=float, default=math.nan)
    ap.add_argument('--arret', default='', help='commande qui arrête le serveur local (facultatif)')
    ap.add_argument('--relance', default='', help='commande qui le relance (facultatif)')
    args = ap.parse_args()
    for c in (args.arret, args.relance):
        if c:
            shlex.split(c)  # refuse une commande mal formée avant de commencer
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_meteo_serveur_local : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-meteo-local.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        if code and os.environ.get('GARDER'):
            print(f'journaux gardés dans {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print('\nMesures :')
    for quoi, val in mesures:
        print(f'  - {quoi} : {val}')
    print(f'essai_meteo_serveur_local : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
