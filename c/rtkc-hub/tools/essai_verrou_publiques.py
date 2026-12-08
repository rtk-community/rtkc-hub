#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de charge du verrou des pages publiques (hub C, 127.0.0.1 seulement).

Une page publique lue en boucle ne doit bloquer ni l'API ni les autres pages publiques, même quand
sa lecture en base est lente. Pour rendre la lecture lente à coup sûr, une session psql prend un
verrou exclusif sur la table service_probes (lue par /etat, et par aucune des routes ci-dessous)
pendant VERROU_S secondes. Pendant ce temps :
  - un fil lit /etat en boucle (une demande à la fois) : la première reste bloquée sur la base,
    ce qui prouve que la lecture est vraiment lente ;
  - l'API répond vite (moins de LIMITE_S secondes chacune) : réglages des pages publiques (lecture et
    écriture journalisée), nom de l'exploitant, et une autre page publique (/aide) calculée.
Avant la correction, le verrou du module des pages publiques était tenu pendant la lecture en base :
l'écriture des réglages et /aide attendaient la fin de la lecture de /etat.

Appelé par tools/essai_vigie_ui.py (groupe des pages publiques). Seul, contre n'importe quel
binaire : tools/base_jetable.sh python3 -I tools/essai_verrou_publiques.py --c BINAIRE --mdp MOT_DE_PASSE
(mot de passe donné au compte « admin » de la base jetable, inventé pour l'essai).
"""
import argparse
import os
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

VERROU_S = 8.0
LIMITE_S = 2.0


def tenir_verrou(base_url, base):
    """Session psql qui prend le verrou exclusif sur service_probes et le garde VERROU_S secondes."""
    u = urllib.parse.urlsplit(base_url)
    sql = f'BEGIN; LOCK TABLE service_probes IN ACCESS EXCLUSIVE MODE; SELECT pg_sleep({VERROU_S}); COMMIT;'
    return subprocess.Popen([str(socle.pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                             '-d', base, '-v', 'ON_ERROR_STOP=1', '-Atqc', sql],
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def verrou_pris(base_url, base):
    return socle.psql(base_url, base, "SELECT count(*) FROM pg_locks l JOIN pg_class c ON c.oid = l.relation"
                      " WHERE c.relname = 'service_probes' AND l.mode = 'AccessExclusiveLock' AND l.granted") == '1'


def essayer(port, base_url, base, mdp, verifier):
    st, js = login(port, 'admin', mdp, None)
    jeton = (js or {}).get('token', '')
    verifier(st == 200 and jeton, f'verrou : connexion de l’administrateur ({st})')
    # Limite de visites par adresse relevée : chaque lecture de /etat doit aller jusqu'à la base, et non
    # recevoir 429 parce que l'essai précédent a déjà beaucoup lu depuis 127.0.0.1 dans la minute.
    st, _ = requete(port, 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.etat': True, 'pages_publiques.aide': False,
                                                                     'pages_publiques.visites_par_minute': 6000}, jeton=jeton)
    verifier(st == 200, f'verrou : /etat allumée, /aide éteinte, limite de visites relevée ({st})')
    psql = tenir_verrou(base_url, base)
    try:
        fin = time.time() + 10
        while not verrou_pris(base_url, base) and time.time() < fin:
            time.sleep(0.05)
        debut = time.monotonic()
        verifier(psql.poll() is None and verrou_pris(base_url, base), 'verrou : service_probes verrouillée par une autre session')
        # Fil qui lit /etat en boucle, une demande à la fois, jusqu'à la fin du verrou.
        lus = []
        arret = threading.Event()

        def boucle():
            while not arret.is_set():
                t = time.monotonic()
                try:
                    s, _ = requete(port, 'GET', '/etat')
                except OSError:
                    s = 0
                lus.append((s, t - debut, time.monotonic() - debut))
        fil = threading.Thread(target=boucle, daemon=True)
        fil.start()
        time.sleep(1.0)
        verifier(not lus, 'verrou : la lecture de /etat est bloquée par la base (aucune réponse après 1 s)')
        # L'API pendant que /etat attend la base.
        appels = [
            ('GET réglages des pages publiques', 'GET', '/api/v1/public-pages/settings', None, 200),
            ('PUT réglage journalisé (/aide allumée)', 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.aide': True}, 200),
            ('GET /aide (autre page publique, calculée)', 'GET', '/aide', None, 200),
            ('PUT nom de l’exploitant', 'PUT', '/api/v1/public-pages/operator', {'name': 'Essai du verrou'}, 200),
            ('GET nom de l’exploitant', 'GET', '/api/v1/public-pages/operator', None, 200),
            ('PUT nom de l’exploitant remis par défaut', 'PUT', '/api/v1/public-pages/operator', {'name': ''}, 200),
            ('PUT réglage journalisé (/aide éteinte)', 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.aide': False}, 200),
            ('GET /api/v1/me', 'GET', '/api/v1/me', None, 200),
        ]
        for quoi, m, chemin, corps, attendu in appels:
            t = time.monotonic()
            s, _ = requete(port, m, chemin, corps, jeton=None if chemin == '/aide' else jeton)
            d = time.monotonic() - t
            verifier(s == attendu and d < LIMITE_S, f'verrou : {quoi} pendant la lecture bloquée de /etat : {s} en {d * 1000:.0f} ms')
        tenu = time.monotonic() - debut
        verifier(tenu < VERROU_S and psql.poll() is None and not lus,
                 f'verrou : tous ces appels ont répondu pendant que /etat attendait encore la base ({tenu:.1f} s sur {VERROU_S:.0f} s)')
        psql.wait(timeout=VERROU_S + 30)
        verifier(psql.returncode == 0, 'verrou : session psql terminée, verrou rendu')
        time.sleep(0.2)
        arret.set()
        fil.join(timeout=30)
        verifier(bool(lus) and lus[0][0] == 200 and lus[0][2] >= tenu,
                 f'verrou : /etat servie (200) une fois la base libre, après {lus[0][2] if lus else 0:.1f} s ; {len(lus)} lectures '
                 f'({", ".join(sorted({str(x[0]) for x in lus}))})')
        verifier(all(x[0] == 200 for x in lus), 'verrou : chaque lecture en boucle de /etat a répondu 200')
    finally:
        if psql.poll() is None:
            psql.kill()
            psql.wait(timeout=5)
    st, _ = requete(port, 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.etat': False, 'pages_publiques.visites_par_minute': 60},
                    jeton=jeton)
    verifier(st == 200, f'verrou : /etat éteinte de nouveau, limite remise à 60 par minute ({st})')


ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--c', required=True, help='mh-backoffice')
    ap.add_argument('--mdp', required=True, help='mot de passe du compte « admin » de la base jetable (inventé pour l’essai)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_verrou')
    with tempfile.TemporaryDirectory(prefix='essai-verrou-') as d:
        h = socle.Hub(Path(a.c).resolve(), base_url, 'essai_verrou', Path(d), {'ADMIN_PASSWORD': a.mdp})
        try:
            verifier(h.attendre(), 'le hub démarre')
            essayer(h.port, base_url, 'essai_verrou', a.mdp, verifier)
        finally:
            h.arreter()
    print(f'essai du verrou des pages publiques : {"OK" if not ECHECS else str(len(ECHECS)) + " échec(s)"}')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
