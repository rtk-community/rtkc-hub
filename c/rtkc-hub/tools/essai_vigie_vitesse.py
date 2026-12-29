#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Garde-fou de la vitesse des pages de Vigie (docs/hub-c/vigie-vitesse-criteres.md) : AUCUN seuil de
temps (la machine des essais varie), seulement ce qui ne dépend pas d'elle.

Même jeu de données que le banc (tools/base_vigie_vitesse.sql : 50 bases actives, 1 500 archivées,
200 rovers connectés, 30 jours de trafic), hub aux assainisseurs sur 127.0.0.1, mode démonstration
éteint. Vérifie :

  1. chaque page (même parcours que le banc, scripts/banc-vigie-vitesse.cjs, un tour, sans
     ralentissement) : nombre de requêtes au serveur et octets reçus au plus ceux de
     tests/vigie-vitesse/plafonds.json (relevés sur la mesure « après », avec une marge pour les
     octets) ; les requêtes en série, qui dépendent de la charge de la machine, ne sont pas
     plafonnées ; la page Bases est aussi ouverte par un propriétaire de bases, qui lit en plus ses
     accords pour la météo (plafonds à part, « pages_proprietaire ») ; le suivi d'une mise à jour,
     relu toutes les 30 s, tombe sur une page ou une autre selon la vitesse de la machine : il est
     compté à part, requête et octets, au plus une fois par 30 s de parcours ;
  2. réponses JSON de l'API compressées (gzip) quand le client l'accepte, identiques une fois
     décompressées à une réponse sans gzip prise juste avant ou juste après (certaines valeurs
     suivent l'horloge), et telles quelles sinon ;
  3. GET /api/v1/bases-compact sous le seuil (réponse courte, sans lire la liste) : même total que
     le chemin complet (seuil=0, une ligne par base), pour l'administrateur et pour un propriétaire.

Lancé par « make essai-vigie-vitesse » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import gzip
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
import base_densite  # noqa: E402
from essai_journaux_d4 import login  # noqa: E402

ICI = Path(__file__).resolve().parent.parent
RACINE = ICI.parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_vigie_vitesse'
PLAFONDS = ICI / 'tests' / 'vigie-vitesse' / 'plafonds.json'
# Relue toutes les 30 s par l'administrateur, quelle que soit la page ouverte : comptée à part, en
# nombre et en octets (368 octets mesurés).
SUIVI, SUIVI_S, SUIVI_OCTETS = '/api/v1/host/update-progress', 30, 400
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def brut(port, chemin, jeton, gz):
    """GET : statut, en-têtes (minuscules) et corps tels que reçus."""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=120)
    t = {'authorization': f'Bearer {jeton}', 'accept': 'application/json'}
    if gz:
        t['accept-encoding'] = 'gzip, deflate, br'
    c.request('GET', chemin, headers=t)
    r = c.getresponse()
    corps = r.read()
    entetes = {k.lower(): v for k, v in r.getheaders()}
    c.close()
    return r.status, entetes, corps


def compression(port, jeton):
    for chemin in ['/api/v1/bases?limit=2000', '/api/v1/stats/network?hours=720', '/api/v1/alerts?limit=500']:
        # Certaines valeurs suivent l'horloge (silence_s de /bases avance d'une seconde entre deux
        # requêtes) : la réponse gzip est encadrée par deux réponses sans gzip et doit être, une fois
        # décompressée, exactement égale à l'une d'elles (prise dans la même seconde ; le jeu de
        # données pose last_seen_at à la seconde près, toutes les bases changent donc ensemble).
        # Sinon, la seconde a tourné pendant les deux : on recommence, au plus 20 fois.
        for essai in range(1, 21):
            s1, e1, c1 = brut(port, chemin, jeton, False)
            s2, e2, c2 = brut(port, chemin, jeton, True)
            s3, e3, c3 = brut(port, chemin, jeton, False)
            d = gzip.decompress(c2) if e2.get('content-encoding') == 'gzip' else b''
            meme = json.loads(d or b'null') in (json.loads(c1), json.loads(c3))
            if meme:
                break
        verifier(s1 == 200 and s3 == 200 and 'content-encoding' not in e1 and 'content-encoding' not in e3,
                 f'{chemin} sans gzip annoncé : JSON tel quel ({len(c1)} octets)')
        verifier(s2 == 200 and e2.get('content-encoding') == 'gzip' and 'accept-encoding' in e2.get('vary', '').lower(),
                 f'{chemin} avec gzip : compressé, « vary: accept-encoding » ({len(c2)} octets)')
        verifier(meme and len(c2) * 3 < len(c1),
                 f'{chemin} : même JSON une fois décompressé qu\'une réponse sans gzip prise juste avant ou'
                 f' juste après (essai {essai}), au moins 3 fois plus petit')
    s, e, c = brut(port, '/api/v1/me', jeton, True)
    verifier(s == 200 and 'content-encoding' not in e, '/api/v1/me (petite réponse) : jamais compressée')


def compacte(port, jeton, qui):
    s1, _, c1 = brut(port, '/api/v1/bases-compact', jeton, False)
    s2, _, c2 = brut(port, '/api/v1/bases-compact?seuil=0', jeton, False)
    s3, _, c3 = brut(port, '/api/v1/bases?limit=2000', jeton, False)
    a, b, liste = json.loads(c1), json.loads(c2), json.loads(c3)
    vraies = [x for x in liste.get('items', []) if x.get('state') != 'archived']
    verifier(s1 == 200 and a.get('grand') is False and a.get('seuil') == 2000,
             f'{qui} : bases-compact sous le seuil, réponse courte ({c1.decode()})')
    verifier(s2 == 200 and b.get('grand') is True and a.get('total') == b.get('total') == len(b.get('lignes', [])) == len(vraies),
             f'{qui} : même total que le chemin complet ({a.get("total")} / {b.get("total")}, {len(b.get("lignes", []))} lignes,'
             f' {len(vraies)} bases non archivées dans /bases)')


def pages(port, racine, compte='admin', cle='pages'):
    """Pages de la partie `cle` de plafonds.json, ouvertes par `compte` (toutes celles du banc pour l'administrateur)."""
    sortie = racine / f'{cle}.json'
    plafonds = json.loads(PLAFONDS.read_text())[cle]
    choix = [] if cle == 'pages' else ['--utilisateur', compte, '--pages', ','.join(plafonds)]
    debut = time.monotonic()
    code = subprocess.run(['node', str(RACINE / 'scripts' / 'banc-vigie-vitesse.cjs'), '--hub', f'http://127.0.0.1:{port}',
                           '--mdp', ADMIN, '--sortie', str(sortie), '--tours', '1', '--ralenti', '1', *choix], cwd=RACINE).returncode
    verifier(code == 0, f'{compte} : parcours des pages dans Chromium (code {code})')
    if code != 0:
        return
    duree, suivis = time.monotonic() - debut, 0
    j = json.loads(sortie.read_text())
    verifier(not j.get('erreurs'), 'aucune erreur de page' + (f' : {j["erreurs"][:3]}' if j.get('erreurs') else ''))
    vus = set()
    for c in j['clics']:
        if c['tour'] != 1:
            continue
        p, pl = c['page'], plafonds.get(c['page'])
        vus.add(p)
        if not pl:
            verifier(False, f'{p} : plafond absent de {PLAFONDS.name}')
            continue
        verifier(c['contenu'] and not c['plafond'], f'{compte}, {p} : page rendue')
        if cle != 'pages' and p == 'bases.html':
            verifier(any(x['url'] == '/api/v1/meteo/accord/mes-bases' and x['statut'] == 200 for x in c['detail']),
                     f'{compte}, {p} : ses accords pour la météo sont lus (sans quoi ce cas ne serait pas mesuré)')
        lus = [x['octets'] for x in c['detail'] if x['url'] == SUIVI]
        suivis, requetes, octets = suivis + len(lus), c['requetes'] - len(lus), c['octets'] - sum(lus)
        if lus:
            verifier(max(lus) <= SUIVI_OCTETS, f'{compte}, {p} : suivi de mise à jour, {max(lus)} octets (plafond {SUIVI_OCTETS})')
        verifier(requetes <= pl['requetes'], f'{compte}, {p} : {requetes} requêtes au serveur (plafond {pl["requetes"]})')
        verifier(octets <= pl['octets'], f'{compte}, {p} : {octets} octets reçus (plafond {pl["octets"]})')
    permis = int(duree // SUIVI_S) + 1 if compte == 'admin' else 0
    verifier(suivis <= permis, f'{compte} : suivi de mise à jour lu {suivis} fois en {duree:.0f} s (au plus {permis})')
    verifier(vus == set(plafonds), f'{compte} : toutes les pages parcourues ({len(vus)} sur {len(plafonds)})')


def jouer(args, base_url, racine):
    base_densite.migrer(args.c, base_url, DB)
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', DB, '-v', 'ON_ERROR_STOP=1', '-f', str(ICI / 'tools' / 'base_vigie_vitesse.sql')],
                       capture_output=True, timeout=3600)
    verifier(r.returncode == 0, 'jeu de données du banc' + (' : ' + r.stderr.decode(errors='replace')[:400] if r.returncode else ''))
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'MH_MODE_DEMO': '0', 'TZ': 'UTC'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.31')
        jeton = js['token'] if st == 200 and js else ''
        verifier(bool(jeton), 'connexion de l\'administrateur')
        compression(h.port, jeton)
        compacte(h.port, jeton, 'administrateur')
        # Un propriétaire de 7 bases (dont 2 archivées) : il ne compte que les siennes.
        socle.psql(base_url, DB, "INSERT INTO users (username, password_hash, role) SELECT 'proprio', password_hash, 'owner'"
                   " FROM users WHERE username = 'admin'")
        socle.psql(base_url, DB, "UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio')"
                   " WHERE mountpoint IN ('VV002', 'VV011', 'VV023', 'VV030', 'VV049', 'VA0007', 'VA1499')")
        st, js = login(h.port, 'proprio', ADMIN, '198.51.100.32')
        jp = js['token'] if st == 200 and js else ''
        verifier(bool(jp), 'connexion du propriétaire')
        compacte(h.port, jp, 'propriétaire')
        pages(h.port, racine)
        pages(h.port, racine, 'proprio', 'pages_proprietaire')
    finally:
        code = h.arreter()
    verifier(code == 0, 'le hub s\'arrête proprement')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice-san')
    args = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-vigie-vitesse-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if not ECHECS:
            shutil.rmtree(racine, ignore_errors=True)
    if ECHECS:
        print(f'{len(ECHECS)} échec(s) ; journaux dans {racine}')
        sys.exit(1)
    print('essai_vigie_vitesse : tout est bon')


if __name__ == '__main__':
    main()
