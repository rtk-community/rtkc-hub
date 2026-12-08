#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Zones de vbsd (src/routes_vbs_zones.c, src/vbs_zones.c, propre au hub C), de bout en bout.

Écrit en salle blanche : le faux vbsd ci-dessous imite seulement ce que la fiche d'interface
décrit de `vbsd --decide` avec et sans --zones (§ 2 D et § 3 bis : suffixe « zone NOM FORME
SURFACE km2 » de la première ligne pour une tuile de zone), jamais le vrai programme. Le hub C
(assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. On vérifie :

  1. désactivé par défaut : aucune zone, aucun fichier, rien à redémarrer ;
  2. droits et refus : personnel pour lire, administrateur pour régler ; zones hors des règles de
     la fiche refusées avec leur raison ; rien d'écrit (réglage, fichier, journal de modération) ;
  3. allumé : zones.txt écrit au format exact de la fiche, journalisé (modération avec le compte,
     journal du hub sans compte), « redémarrage nécessaire » tant que le conteneur de vbsd n'a pas
     la même copie en service, plus ensuite ; l'écran ne prétend pas l'appliquer ;
  4. --zones passé à `vbsd --decide` dès qu'une copie en service existe (et seulement alors), noms
     de tuiles de zone lus par la vigie (zone, forme, surface) ;
  5. état dit par le conteneur : appliqué, refusé avec la ligne de vbsd, vbsd sans --zones ;
  6. éteint : zones.txt effacé, zones gardées pour plus tard, redémarrage nécessaire tant que la
     copie en service reste ;
  7. démarrage du hub : zones.txt remis d'accord avec le réglage ; valeur illisible : éteint, dit ;
  8. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_vbs_zones.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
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
MDP = 'MotDePasseFactice-0007'
ECHECS = []
R = '/api/v1/vbs/zones/settings'

# Faux vbsd : chaque appel est écrit (arguments) dans « appels » à côté de lui. Avec --zones, une
# position de latitude 45.* tombe dans la zone « alpes » (hexagones de 100 km²).
FAUX_VBSD = r'''#!/bin/sh
ici=$(dirname "$0")
echo "$*" >> "$ici/appels"
z=; la=; lo=; prev=; d=0
for a in "$@"; do
  case "$prev" in --zones) z=$a ;; esac
  if [ "$d" = 1 ] && [ -z "$la" ]; then la=$a; elif [ "$d" = 1 ] && [ -z "$lo" ]; then lo=$a; fi
  [ "$a" = "--decide" ] && d=1
  prev=$a
done
case "$z:$la" in
  ?*:45.*)
    echo "tile alpes-H100-1615C1364 staid 12 centre 45.01000 5.99000 h 812.0 m zone alpes hex 100 km2"
    echo "R2 SERVE: homogeneous UM980 at 6.1 km (2 + 1 backup) (nearest base 4.0 km)"
    exit 0 ;;
  *)
    echo "tile H0100C0200 staid 1234 centre 45.10000 6.10000 h 52.3 m"
    echo "R2 SERVE: homogeneous UM980 at 18.4 km (2 + 1 backup) (nearest base 9.1 km)"
    exit 0 ;;
esac
'''

ZONES = [
    {'name': 'alpes', 'shape': 'hex', 'area_km2': 100, 'polygon': [[44.0, 5.5], [46.5, 5.5], [46.5, 8.0], [44.0, 8.0]]},
    {'name': 'ouest', 'shape': 'square', 'area_km2': 625, 'box': [46.0, -5.0, 49.0, -1.0]},
]
TEXTE = ('zone alpes hex 100 polygon 44.0000000 5.5000000 46.5000000 5.5000000 46.5000000 8.0000000 '
         '44.0000000 8.0000000\n'
         'zone ouest square 625 box 46.0000000 -5.0000000 49.0000000 -1.0000000\n')


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsz')
    q = lambda sql: socle.psql(base_url, 'essai_vbsz', sql)  # noqa: E731
    outils = racine / 'outils'
    outils.mkdir(parents=True)
    faux = outils / 'vbsd'
    faux.write_text(FAUX_VBSD)
    faux.chmod(0o755)
    appels = outils / 'appels'
    serv = outils / 'zones-en-service.txt'
    etat_c = outils / 'zones-etat.txt'
    vbsdir = racine / 'hub' / 'vbs'
    vbsdir.mkdir(parents=True)
    zfile = vbsdir / 'zones.txt'

    def fichiers():
        for nom in ('base_cache.json', 'coordinates.json'):
            (vbsdir / nom).write_text('{}\n')
    fichiers()
    env = {'ADMIN_PASSWORD': ADMIN, 'VBS_ENABLE': '1', 'VBSD_BIN': str(faux), 'VBS_MOUNTPOINT': 'VBS'}
    h = socle.Hub(binaire, base_url, 'essai_vbsz', racine / 'hub', env)
    textes = []
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']

        print('== 1. désactivé par défaut')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js and js['enabled'] is False and js['origin'] == 'defaut' and js['zones'] == []
                 and js['default_enabled'] is False and js['file'] == {'present': False, 'matches_setting': True}
                 and js['in_service']['present'] is False and js['restart_needed'] is False
                 and 'redémarrage' in js['restart_note'], 'éteint, aucun fichier, rien à redémarrer', json.dumps(js))
        verifier(js and js['limits'] == {'zones_max': 64, 'area_km2_min': 25, 'area_km2_max': 2500,
                                         'polygon_vertices_max': 256, 'vertices_total_max': 4096},
                 'bornes de la fiche données', json.dumps(js and js['limits']))

        print('== 2. droits et refus')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'zones': ZONES}, jeton=op)
        verifier(st == 403, 'opérateur : refusé (403)', f'{st}')
        mauvais = [
            ({'enabled': True}, 'au moins une zone'),
            ({'enabled': True, 'zones': []}, 'au moins une zone'),
            ({'enabled': True, 'zones': [dict(ZONES[1], area_km2=24)]}, 'area_km2'),
            ({'enabled': True, 'zones': [dict(ZONES[1], name='a-b')]}, 'name'),
            ({'enabled': True, 'zones': [dict(ZONES[1], shape='triangle')]}, 'shape'),
            ({'enabled': True, 'zones': [dict(ZONES[1], box=[49, -5, 46, -1])]}, 'LAT_S < LAT_N'),
            ({'enabled': True, 'zones': [{'name': 'p', 'shape': 'hex', 'area_km2': 100,
                                          'polygon': [[0, 0], [1, 1], [1, 0], [0, 1]]}]}, 'se croise'),
            ({'enabled': True, 'zones': [ZONES[1], dict(ZONES[1], name='OUEST')]}, 'zone 2 : '),
            ({'enabled': True, 'zones': ZONES, 'autre': 1}, None),
            ({'enabled': True, 'zones': {'a': 1}}, 'tableau'),
        ]
        for corps, motif in mauvais:
            st, js = requete(h.port, 'PUT', R, corps, jeton=admin)
            msg = (js or {}).get('error', '') if isinstance(js, dict) else ''
            verifier(st == 400 and (motif is None or motif in json.dumps(js, ensure_ascii=False)),
                     f'refusé (400) : {motif or "champ inconnu"}', f'{st} {js}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vbs:zones'") == '0' and not zfile.exists()
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_zones_settings'") == '0',
                 'refus : ni réglage, ni fichier, ni journal de modération')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R, {'enabled': True, 'zones': ZONES}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage' and js['zones'] == ZONES,
                 'réglage allumé, zones relues à l\'identique', json.dumps(js))
        verifier(zfile.exists() and zfile.read_text() == TEXTE and (zfile.stat().st_mode & 0o777) == 0o644,
                 'zones.txt au format exact de la fiche, 0644', zfile.read_text() if zfile.exists() else 'absent')
        verifier(js and js['file'] == {'present': True, 'matches_setting': True} and js['in_service']['present'] is False
                 and js['restart_needed'] is True, 'pas encore en service : redémarrage nécessaire', json.dumps(js))
        lignes = q("SELECT a.username || '|' || m.details::text FROM moderation_log m JOIN users a ON a.id = m.actor "
                   "WHERE m.action = 'vbs_zones_settings'").splitlines()
        verifier(len(lignes) == 1 and lignes[0].startswith('admin|')
                 and json.loads(lignes[0].split('|', 1)[1]) == {'enabled': True, 'previous_enabled': False, 'zones': 2,
                                                                'names': ['alpes', 'ouest']},
                 'journalisé (modération, avec le compte)', str(lignes))
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js['zones'] == ZONES and zfile.read_text() == TEXTE
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_zones_settings'") == '1',
                 'même réglage sans zones : zones gardées, rien de journalisé', json.dumps(js))

        print('== 4. --zones passé à --decide, noms de tuiles lus')
        st, _ = requete(h.port, 'PUT', '/api/v1/vbs/vigie/settings', {'enabled': True}, jeton=admin)
        q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, lat, lon, vbs_active) VALUES"
          " (9401, 'client', 'VBS', now() - interval '5 minutes', now(), 45.012345, 5.991234, true)")
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/cells', jeton=lect)
        cells = {c['tile']: c for c in (js or {}).get('cells', [])}
        verifier(st == 200 and set(cells) == {'H0100C0200'} and cells['H0100C0200']['zone'] is None,
                 'sans copie en service : grille par défaut, pas de --zones', json.dumps(js))
        verifier(appels.exists() and '--zones' not in appels.read_text(), 'aucun --zones passé à vbsd')
        # Le conteneur de vbsd redémarre : il dépose la copie en service et son état.
        shutil.copyfile(zfile, serv)
        etat_c.write_text('applied\n')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js['in_service'] == {'present': True, 'matches_setting': True,
                                                     'container': {'state': 'applied', 'vbsd_line': None}}
                 and js['restart_needed'] is False, 'copie en service identique : plus rien à redémarrer',
                 json.dumps(js))
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/cells', jeton=lect)
        cells = {c['tile']: c for c in (js or {}).get('cells', [])}
        c = cells.get('alpes-H100-1615C1364', {})
        verifier(st == 200 and c.get('zone') == {'name': 'alpes', 'shape': 'hex', 'area_km2': 100}
                 and c.get('staid') == 12 and c.get('rovers_served') == 1,
                 'copie en service : tuile de zone, zone lue dans son nom (décisions refaites)', json.dumps(js))
        dernier = appels.read_text().splitlines()[-1]
        verifier(f'--zones {serv} --decide 45.012345 5.991234' in dernier, '--zones (copie en service) passé à --decide',
                 dernier)
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=lect)
        rv = {r['caster_id']: r for r in (js or {}).get('rovers', [])}
        verifier(rv.get(9401, {}).get('zone') == {'name': 'alpes', 'shape': 'hex', 'area_km2': 100}
                 and rv[9401].get('tile') == 'alpes-H100-1615C1364', 'rover : tuile et zone', json.dumps(js))

        print('== 5. état dit par le conteneur')
        etat_c.write_text('refused vbsd: --zones /var/lib/vbs/bin/.zones.tmp: line 2: the area must be 25 to 2500\n')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(js['in_service']['container'] == {'state': 'refused', 'vbsd_line':
                                                   'vbsd: --zones /var/lib/vbs/bin/.zones.tmp: line 2: the area must be 25 to 2500'},
                 'refusé : ligne de vbsd telle quelle', json.dumps(js['in_service']))
        etat_c.write_text('unsupported\n')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(js['in_service']['container']['state'] == 'unsupported', 'vbsd sans --zones : dit')
        etat_c.write_text('applied\n')

        print('== 6. éteint')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['zones'] == ZONES and not zfile.exists()
                 and js['file'] == {'present': False, 'matches_setting': True},
                 'éteint : zones.txt effacé, zones gardées', json.dumps(js))
        verifier(js['in_service']['matches_setting'] is False and js['restart_needed'] is True,
                 'copie en service encore là : redémarrage nécessaire', json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_zones_settings'") == '2',
                 'extinction journalisée')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    textes.append(h.texte())

    print('== 7. démarrage du hub')
    q("UPDATE settings SET value = jsonb_set(value, '{enabled}', 'true') WHERE key = 'vbs:zones'")
    h2 = socle.Hub(binaire, base_url, 'essai_vbsz', racine / 'hub', env)
    try:
        verifier(h2.attendre(), 'le hub redémarre')
        verifier(zfile.exists() and zfile.read_text() == TEXTE, 'zones.txt absent : réécrit au démarrage')
        st, js = requete(h2.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        q("UPDATE settings SET value = '{\"enabled\": true, \"zones\": [{\"name\": \"x\"}]}' WHERE key = 'vbs:zones'")
        st, js = requete(h2.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True and js['zones'] == [],
                 'valeur illisible : éteint, signalé', json.dumps(js))
    finally:
        rc = h2.arreter()
    verifier(rc == 0, 'arrêt propre (2)', f'code {rc}')
    textes.append(h2.texte())

    print('== 8. journal du hub')
    texte = '\n'.join(textes)
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('zones de vbsd : réglage allumé dans le back-office (2 zone(s)) ; appliqué au prochain redémarrage de vbsd'
             in texte, 'journal : allumage noté')
    verifier('zones de vbsd : réglage éteint' in texte, 'journal : extinction notée')
    verifier('non écrit' not in texte, 'journal : aucun échec d\'écriture')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte and '45.012345' not in texte,
             'journal : ni nom de compte, ni mot de passe, ni position de rover')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-zones-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_zones : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    time.tzset()
    sys.exit(main())
