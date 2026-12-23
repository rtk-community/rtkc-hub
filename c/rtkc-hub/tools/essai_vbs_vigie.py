#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Réglage « Vigie du VBS » (src/routes_vbs_vigie.c, src/vbs_vigie.c, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. On vérifie :

  0. état observé du moteur (GET /api/v1/vbs, clé « runtime », src/vbs_runtime.c), avec un faux vbsd
     écrit ici : sans rapport du moteur, « unknown » ; références publiées avec leurs empreintes
     (reference-manifest.json) ; rapport factice lu, sans position recopiée ; rapport retiré,
     de nouveau « unknown » sans aucune valeur inventée ; base témoin (VBS_WITNESSES) écartée du
     calcul, nom voisin non écarté ;
  1. éteint par défaut : réglage éteint (valeur par défaut) ;
  2. droits : personnel pour lire, administrateur pour régler ; corps refusé, rien d'écrit ;
  3. allumé (journal de modération et journal du hub) ;
  4. éteint à nouveau : journalisé avec le nombre de décisions effacées ; valeur illisible :
     éteint, signalé ;
  5. journal du hub sans rapport d'assainisseur, sans nom de compte ni mot de passe.

  tools/base_jetable.sh python3 -I tools/essai_vbs_vigie.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
ECHECS = []
R = '/api/v1/vbs/vigie/settings'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsv')
    q = lambda sql: socle.psql(base_url, 'essai_vbsv', sql)  # noqa: E731
    moteur = racine / "vbsd"
    moteur.write_text("#!/bin/sh\nexit 2\n")
    moteur.chmod(0o700)
    h = socle.Hub(binaire, base_url, 'essai_vbsv', racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'VBS_ENABLE': '1', 'VBS_ADMIN': '1',
                   'VBS_MOUNTPOINT': 'VBS', 'VBSD_BIN': str(moteur),
                   'VBS_WITNESSES': 'TEM1'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        route = "/api/v1/vbs"
        st, js = requete(h.port, "GET", route)
        verifier(st == 401, "état moteur protégé")
        st, js = requete(h.port, "GET", route, jeton=admin)
        verifier(st == 200 and js["runtime"]["state"] == "unknown", "binaire sans télémétrie")
        st, js = requete(h.port, "POST", route + "/reload", jeton=admin)
        verifier(st == 200, "publication des références", str(js))
        dossier = racine / "hub" / "vbs"
        sha = lambda data: hashlib.sha256(data).hexdigest()
        a, b = [sha((dossier / nom).read_bytes()) for nom in ("base_cache.json", "coordinates.json")]
        generation = sha((a + b).encode())
        manifeste = json.loads((dossier / "reference-manifest.json").read_text())
        verifier(manifeste == dict(schema_version=1, cache_sha256=a, coordinates_sha256=b, generation=generation),
                 "empreintes du cache et des coordonnées")
        modes = dict(synthesizing=0, passthrough=1, degraded=0)
        rapport = dict(schema_version=1, generated_at=time.time(), reference_generation=generation,
                       limits=dict(clients=256, tiles=64, feeds=256), usage=dict(clients=1, tiles=1, feeds=5),
                       modes=modes, clients_by_mode=modes, lat=42, rejected_stale_epochs=3, max_observation_age_s=3,
                       inside_hull_required=True, capabilities=dict(zones=False, live_gnss_age=True, reference_reload=True))
        (racine / "runtime.json").write_text(json.dumps(rapport))
        st, js = requete(h.port, "GET", route, jeton=admin)
        verifier(st == 200 and js["runtime"]["state"] == "passthrough" and "lat" not in js["runtime"],
                 "relais observé sans position")
        (racine / "runtime.json").unlink()
        st, js = requete(h.port, "GET", route, jeton=admin)
        verifier(st == 200 and js["runtime"] == {"state": "unknown", "position_quality": "unverified"},
                 "vbsd sans rapport : état inconnu, rien d'inventé", str(js.get("runtime") if js else js))
        # Base témoin (VBS_WITNESSES) : écartée du calcul avec son motif ; une autre base ne l'est pas.
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES"
          " ('TEM1', 'local', 'active', 'FRA', 44.1, 4.8), ('TEM10', 'local', 'active', 'FRA', 44.2, 4.9)")
        st, js = requete(h.port, "GET", route + "/bases", jeton=admin)
        motifs = {b.get("mountpoint"): b.get("excluded_because") or [] for b in (js if isinstance(js, list) else [])
                  if isinstance(b, dict)}
        temoin = "station témoin exclue du calcul VBS"
        verifier(st == 200 and temoin in motifs.get("TEM1", []) and temoin not in motifs.get("TEM10", [""]),
                 "base témoin écartée, nom voisin non écarté", str(motifs))
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']
        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'cache_entries': 0, 'cache_max': 256,
                                      'cache_ttl_s': 300}, 'réglage : éteint, valeur par défaut', json.dumps(js))

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'autre': 1}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': 'oui'}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vbs:vigie'") == '0', 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_vigie_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_vigie_on'") == '1',
                 'rallumer un réglage allumé : pas de seconde ligne')

        print('== 4. éteint à nouveau')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['cache_entries'] == 0, 'réglage éteint, cache vide',
                 json.dumps(js))
        verifier(q("SELECT details->>'erased_cache_entries' FROM moderation_log WHERE action = 'vbs_vigie_off'") == '0',
                 'extinction journalisée avec le nombre effacé')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'vbs:vigie'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('vigie du VBS : réglage allumé' in texte, 'journal : allumage noté')
    verifier('décisions gardées en mémoire effacées' in texte, 'journal : extinction notée')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-vigie-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_vigie : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
