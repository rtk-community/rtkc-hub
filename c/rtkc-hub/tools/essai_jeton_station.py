#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Jetons des Stations vérifiés par une empreinte rapide (src/jeton_rapide.h), sur le vrai hub et une base jetable.

  tools/base_jetable.sh python3 -I tools/essai_jeton_station.py --c build/mh-backoffice --auth build/mh-auth-cli-san \\
      [--avant ancien/mh-backoffice] [--stations 500]

--auth vérifie les empreintes comme un hub d'avant ce format. --avant : vrai programme d'avant, pour essayer le retour
en arrière et mesurer la différence. Tout sur 127.0.0.1, secrets tirés pour l'essai.
"""
import argparse
import concurrent.futures
import http.client
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-jeton'
NEUF = re.compile(r'\$argon2id\$v=19\$m=19456,t=2,p=1,data=[A-Za-z0-9+/]{43}\$[A-Za-z0-9+/]{22}\$[A-Za-z0-9+/]{43}')
ANCIEN = re.compile(r'\$argon2id\$v=19\$m=19456,t=2,p=1\$[A-Za-z0-9+/]{22}\$[A-Za-z0-9+/]{43}')
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


class Auth:
    """mh-auth-cli : mêmes fonctions que le hub d'avant pour écrire et vérifier une empreinte."""

    def __init__(self, prog):
        self.prog = prog

    def _un(self, ligne):
        r = subprocess.run([self.prog], input=ligne + '\n', capture_output=True, text=True, timeout=60)
        return r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr

    def hacher(self, secret):
        return self._un(f'hash {secret.encode().hex()}')

    def verifie(self, secret, empreinte):
        return self._un(f'verify {secret.encode().hex()} {empreinte.encode().hex()}') == '1'


def cpu(h):
    c = Path(f'/proc/{h.p.pid}/stat').read_text().rsplit(')', 1)[1].split()
    return (int(c[11]) + int(c[12])) / os.sysconf('SC_CLK_TCK')


def statut(port, jeton):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=60)
    t = time.monotonic()
    c.request('GET', '/api/v1/station/generations', headers={'Authorization': f'Bearer {jeton}'})
    r = c.getresponse()
    r.read()
    c.close()
    return r.status, time.monotonic() - t


def faux(jeton):
    return jeton[:-1] + ('A' if jeton[-1] != 'A' else 'B')


def mesurer(h, jetons, appels):
    """Processeur du hub par appel et durées, `appels` par jeton, 16 à la fois."""
    c0 = cpu(h)
    with concurrent.futures.ThreadPoolExecutor(16) as ex:
        r = list(ex.map(lambda j: statut(h.port, j), jetons * appels))
    t = sorted(x[1] for x in r)
    return {'codes': sorted({x[0] for x in r}), 'cpu_ms': 1000 * (cpu(h) - c0) / len(r), 'mediane_ms': 1000 * t[len(t) // 2],
            'p99_ms': 1000 * t[int(len(t) * .99)]}


def ligne(m):
    return f'{m["cpu_ms"]:.2f} ms de processeur par appel, réponse {m["mediane_ms"]:.1f} ms (médiane), {m["p99_ms"]:.1f} ms (99 %)'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--auth', required=True)
    ap.add_argument('--avant')
    ap.add_argument('--stations', type=int, default=20)
    a = ap.parse_args()
    base_url, racine, auth = os.environ['MH_PUB_DB_URL'], Path(tempfile.mkdtemp(prefix='essai-jeton-')), Auth(a.auth)
    socle.psql(base_url, 'postgres', 'CREATE DATABASE jeton')

    def q(sql):
        return socle.psql(base_url, 'jeton', sql)

    def hub(prog, nom):
        h = socle.Hub(Path(prog).resolve(), base_url, 'jeton', racine / nom,
                      {'ADMIN_PASSWORD': ADMIN, 'MH_LOG': 'warn', 'HUB_STATION_QUOTA_PER_MIN': '100000'})
        verifier(h.attendre(), f'le hub démarre ({nom})')
        return h, login(h.port, 'admin', ADMIN, None)[1]['token']

    def emettre(h, admin, mp):
        st, js = requete(h.port, 'POST', f'/api/v1/bases/{mp}/station-tokens', {}, jeton=admin)
        if st not in (200, 201):
            raise SystemExit(f'jeton de {mp} : {st} {js}')
        return js['token']

    def empreinte(jeton):
        return q(f"SELECT secret_hash FROM station_tokens WHERE token_id = '{jeton.split('.')[1]}'")

    def poser_ancienne(jetons):
        for j in jetons:
            q(f"UPDATE station_tokens SET secret_hash = '{auth.hacher(j.split('.')[2])}' WHERE token_id = '{j.split('.')[1]}'")

    h, admin = hub(a.c, 'neuf')
    try:
        q("INSERT INTO bases (mountpoint, origin, state) SELECT 'JET' || g, 'local', 'active' FROM generate_series(1, 6) g")
        neuf = emettre(h, admin, 'JET1')
        id_, secret = neuf.split('.')[1:]
        verifier(re.fullmatch('[A-HJ-NP-Za-km-z2-9]{32}', secret) is not None, 'le secret : 32 caractères tirés parmi 57 (environ 186 bits)')
        verifier(NEUF.fullmatch(empreinte(neuf)) is not None, 'un jeton neuf porte l\'empreinte rapide')
        verifier(secret not in q('SELECT row_to_json(t)::text FROM station_tokens t'), 'le secret n\'est pas en base')
        verifier(auth.verifie(secret, empreinte(neuf)) and not auth.verifie(faux(secret), empreinte(neuf)),
                 'un hub d\'avant ce format vérifie la même empreinte')
        verifier(statut(h.port, neuf)[0] == 200, 'le jeton neuf est accepté')
        verifier(statut(h.port, faux(neuf))[0] == 401, 'un secret faux d\'un caractère est refusé')
        autre = emettre(h, admin, 'JET2')
        verifier(statut(h.port, f'st1.{id_}.{autre.split(".")[2]}')[0] == 401, 'le secret d\'une autre Station est refusé')

        # Jeton d'avant : accepté, converti au premier usage réussi seulement.
        vieux = emettre(h, admin, 'JET3')
        poser_ancienne([vieux])
        e0 = empreinte(vieux)
        verifier(ANCIEN.fullmatch(e0) is not None, 'jeton d\'avant : empreinte argon2 seule')
        verifier(statut(h.port, faux(vieux))[0] == 401 and empreinte(vieux) == e0, 'secret faux : refusé, rien n\'est converti')
        verifier(statut(h.port, vieux)[0] == 200, 'secret juste : accepté')
        e1 = empreinte(vieux)
        verifier(NEUF.fullmatch(e1) is not None and auth.verifie(vieux.split('.')[2], e1), 'empreinte convertie, lisible par le hub d\'avant')
        verifier(statut(h.port, vieux)[0] == 200 and empreinte(vieux) == e1, 'usage suivant : accepté, plus rien n\'est réécrit')

        # Révocation, échéance, rotation : au premier appel qui suit.
        q(f"UPDATE station_tokens SET revoked_at = now() WHERE token_id = '{vieux.split('.')[1]}'")
        verifier(statut(h.port, vieux)[0] == 401, 'jeton révoqué : refusé aussitôt')
        q(f"UPDATE station_tokens SET expires_at = now() - interval '1 second' WHERE token_id = '{autre.split('.')[1]}'")
        verifier(statut(h.port, autre)[0] == 401, 'jeton échu : refusé aussitôt')
        revoque = emettre(h, admin, 'JET4')
        poser_ancienne([revoque])
        q(f"UPDATE station_tokens SET revoked_at = now() WHERE token_id = '{revoque.split('.')[1]}'")
        e2 = empreinte(revoque)
        verifier(statut(h.port, revoque)[0] == 401 and empreinte(revoque) == e2, 'jeton d\'avant révoqué : refusé, pas converti')

        # Une empreinte abîmée ne laisse passer personne.
        abime = emettre(h, admin, 'JET5')
        e3 = empreinte(abime)
        for quoi, x in (('somme changée', e3.replace('data=' + e3[36:40], 'data=AAAA')), ('coupée', e3[:60]), ('vide', ''), ('illisible', '$sha256$x')):
            q(f"UPDATE station_tokens SET secret_hash = '{x}' WHERE token_id = '{abime.split('.')[1]}'")
            verifier(statut(h.port, abime)[0] == 401, f'empreinte {quoi} : refusé')
        q(f"UPDATE station_tokens SET secret_hash = '{e3}' WHERE token_id = '{abime.split('.')[1]}'")
        verifier(statut(h.port, abime)[0] == 200, 'empreinte remise : accepté')

        # Les mots de passe des personnes ne changent pas.
        verifier(ANCIEN.fullmatch(q("SELECT password_hash FROM users WHERE username = 'admin'")) is not None,
                 'mot de passe d\'une personne : argon2 seul, comme avant')

        # Mesure.
        q(f"INSERT INTO bases (mountpoint, origin, state) SELECT 'MES' || g, 'local', 'active' FROM generate_series(1, {a.stations}) g")
        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            jetons = list(ex.map(lambda i: emettre(h, admin, f'MES{i}'), range(1, a.stations + 1)))
        appels = max(2, 400 // a.stations)
        m = mesurer(h, jetons, appels)
        print(f'mesure, {a.stations} Stations, jetons rapides : {ligne(m)}')
        verifier(m['codes'] == [200], f'tous les appels passent ({m["codes"]})')
        # Un calcul argon2 prend à lui seul une dizaine de millisecondes de processeur, ou plus sous les assainisseurs.
        poser_ancienne(jetons[:20])
        lent, rapide = mesurer(h, jetons[:20], 1), mesurer(h, jetons[:20], 5)
        print(f'mesure, 20 premiers usages (vérification et conversion) : {ligne(lent)}')
        verifier(rapide['cpu_ms'] * 4 < lent['cpu_ms'], f'après conversion, au moins quatre fois moins de processeur ({lent["cpu_ms"]:.1f} → {rapide["cpu_ms"]:.1f} ms)')
        verifier(q('SELECT count(*) FROM station_tokens WHERE secret_hash NOT LIKE \'%data=%\' AND revoked_at IS NULL') == '0', 'toutes converties')
    finally:
        verifier(h.arreter() == 0, 'arrêt propre')
    socle.sans_rapport_assainisseur(h.texte(), 'hub')
    ECHECS.extend(socle.ECHECS if hasattr(socle, 'ECHECS') else [])
    if a.avant:
        # Retour à la version précédente, sur la même base : les mêmes jetons marchent.
        h, admin = hub(a.avant, 'avant')
        try:
            verifier(statut(h.port, neuf)[0] == 200 and statut(h.port, abime)[0] == 200, 'version précédente : les jetons neufs marchent')
            verifier(statut(h.port, faux(neuf))[0] == 401 and statut(h.port, vieux)[0] == 401, 'version précédente : faux et révoqué refusés')
            print(f'mesure, {a.stations} Stations, version précédente : {ligne(mesurer(h, jetons, appels))}')
        finally:
            h.arreter()
    print(f'essai_jeton_station : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
