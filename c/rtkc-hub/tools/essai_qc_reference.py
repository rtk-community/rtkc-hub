#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Référence ou banc d'une base changés pendant son suivi : le contrôle qualité garde son écoute ouverte.

mh-qc sur une base PostgreSQL jetable, un faux caster sur 127.0.0.1 et une base qui envoie une époque par seconde,
sans trou. La référence change, puis le banc. Si l'écoute se ferme, l'époque due part à cet instant même : elle
manquerait alors au hub. Vérifié : une seule connexion, aucune époque manquante ni incident de pertes, la nouvelle
référence prise en compte, et chaque octet envoyé présent dans l'archive RTCM.

  tools/base_jetable.sh python3 -I tools/essai_qc_reference.py --qc build/mh-qc-san --mh-gnss build/mh-gnss
"""
import argparse
import base64
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
import compare_qc_service as qcs  # noqa: E402

# mh-qc relit la liste des bases à son démarrage, puis toutes les 30 s.
REFERENCE, BANC, FIN = 15, 45, 82


PAIRES = (b'un:flux-fictif-1', b'deux:flux-fictif-1', b'un:flux-fictif-2')


class Caster:
    """Sert le même flux à chaque écoute ouverte ; dit quand une écoute se ferme."""

    def __init__(self, mp='BASE'):
        self.mp = mp
        self.acces = []
        self.s = socket.create_server(('127.0.0.1', 0))
        self.port = self.s.getsockname()[1]
        self.verrou, self.ecoutes, self.ouvertes, self.fermee = threading.Lock(), set(), 0, threading.Event()
        threading.Thread(target=self.accepter, daemon=True).start()

    def accepter(self):
        while True:
            c, _ = self.s.accept()
            threading.Thread(target=self.servir, args=(c,), daemon=True).start()

    def servir(self, c):
        demande = b''
        while b'\r\n\r\n' not in demande:
            x = c.recv(4096)
            if not x:
                return
            demande += x
        if not demande.startswith(f'GET /{self.mp} '.encode()):
            c.close()
            return
        with self.verrou:
            c.sendall(b'ICY 200 OK\r\n\r\n')
            self.ecoutes.add(c)
            self.ouvertes += 1
            if self.mp != 'BASE':
                # Seul le numéro de la paire d'essai reçue est conservé.
                self.acces.append(next((i for i, paire in enumerate(PAIRES)
                                         if b'Authorization: Basic ' + base64.b64encode(paire) + b'\r\n' in demande), -1))
        try:
            while c.recv(4096):
                pass
        except OSError:
            pass
        with self.verrou:
            self.ecoutes.discard(c)
        self.fermee.set()

    def envoyer(self, octets):
        """Vrai si quelqu'un écoutait."""
        with self.verrou:
            for c in self.ecoutes:
                try:
                    c.sendall(octets)
                except OSError:
                    pass
            return bool(self.ecoutes)


def simuler(mh_gnss, dossier, debut):
    """FIN époques datées de seconde en seconde à partir de `debut` : une liste d'octets, une époque chacune."""
    subprocess.run([str(mh_gnss), 'archive', str(dossier), 'B', str(debut), str(FIN + 2), '1', '7', '8', *map(repr, qcs.REF1), '0',
                    str(debut - 86400)], check=True, capture_output=True, env={'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=600)
    epoques = []
    for f in qcs.trames(b''.join(f.read_bytes() for f in sorted(dossier.rglob('*.rtcm3')))):
        if (f[3] << 4) | (f[4] >> 4) == 1077 or not epoques:
            epoques.append(b'')
        epoques[-1] += f
    return epoques[1:]   # le premier morceau n'a que la position et les éphémérides


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--qc', required=True)
    ap.add_argument('--mh-gnss', required=True)
    a = ap.parse_args()
    url, pg = os.environ['MH_PUB_DB_URL'], os.environ.get('PG_BIN')
    psql = [f'{pg}/psql' if pg else 'psql', url, '-X', '-Atq', '-v', 'ON_ERROR_STOP=1']

    def sql(*args):
        p = subprocess.run([*psql, *args], capture_output=True, text=True, timeout=120)
        if p.returncode:
            raise RuntimeError(p.stderr[-500:])
        return p.stdout.strip()
    for f in sorted((ICI.parents[2] / 'crates' / 'hub' / 'migrations').glob('*.sql')):
        sql('-1', '-f', str(f))
    x, y, z = qcs.ecef(*qcs.REF1)
    sql('-c', "INSERT INTO benches (name) VALUES ('un'), ('deux')")
    sql('-c', f"INSERT INTO bases (mountpoint, origin, state, ref_x, ref_y, ref_z, bench) VALUES ('BASE', 'local', 'active', {x}, {y}, {z}, 'un')")

    caster, echecs, envoyes = Caster(), [], []
    # Deux écritures numériques de la boucle locale, sans résolution de nom.
    adresses = socket.getaddrinfo('127.1', 0, socket.AF_INET, socket.SOCK_STREAM, 0, socket.AI_NUMERICHOST)
    if {a[4][0] for a in adresses} != {'127.0.0.1'}:
        raise RuntimeError('adresse hors de la boucle locale')
    sources = {mp: Caster(mp) for mp in ('ADRESSE', 'PORT', 'NOM', 'CODE', 'ENSEMBLE', 'FIXE')}
    nouvelles = {mp: Caster(mp) for mp in ('PORT', 'ENSEMBLE')}
    for mp, origine in sources.items():
        sql('-c', f"""INSERT INTO bases (mountpoint, origin, state, qc_enabled, ref_x, ref_y, ref_z,
                remote_host, remote_port, remote_user, remote_password)
            VALUES ('{mp}', 'remote', 'active', true, {x}, {y}, {z}, '127.0.0.1', {origine.port}, 'un', 'flux-fictif-1')""")
    with tempfile.TemporaryDirectory(prefix='qc-reference-') as t:
        d = Path(t)
        debut = int(time.time()) + 5
        epoques = simuler(Path(a.mh_gnss).resolve(), d / 'sim', debut)
        time.sleep(max(0.0, debut - 1 - time.time()))
        env = {'PATH': '/usr/bin:/bin', 'DATABASE_URL': url, 'JWT_SECRET': 'x' * 48, 'ADMIN_PASSWORD': 'x' * 24, 'MAPI_PASSWORD': 'x' * 24,
               'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(caster.port), 'CASTER_ADM_PORT': '1', 'HUB_ARCHIVE_DIR': str(d / 'archive'),
               'HUB_ARCHIVE_DAYS': '2', 'HUB_ARCHIVE_GZIP': '0', 'RUST_LOG': 'info',
               **{k: v for k, v in os.environ.items() if k in ('ASAN_OPTIONS', 'UBSAN_OPTIONS', 'TSAN_OPTIONS')}}
        journal = d / 'qc.log'
        with journal.open('wb') as sortie:
            qc = subprocess.Popen([str(Path(x).resolve()) if '/' in x else x for x in a.qc.split()], env=env, cwd=d, stdout=sortie, stderr=subprocess.STDOUT)
        try:
            for k, octets in enumerate(epoques[:FIN]):
                time.sleep(max(0.0, debut + k - time.time()))
                if k == REFERENCE:
                    sql('-c', f"UPDATE bases SET ref_x = {x} + 5 WHERE mountpoint = 'BASE'")
                    sql('-c', f"""
                        UPDATE bases SET remote_host = '127.1' WHERE mountpoint = 'ADRESSE';
                        UPDATE bases SET remote_port = {nouvelles['PORT'].port} WHERE mountpoint = 'PORT';
                        UPDATE bases SET remote_user = 'deux' WHERE mountpoint = 'NOM';
                        UPDATE bases SET remote_password = 'flux-fictif-2' WHERE mountpoint = 'CODE';
                        UPDATE bases SET remote_host = '127.1', remote_port = {nouvelles['ENSEMBLE'].port},
                            ref_x = {x} + 5 WHERE mountpoint = 'ENSEMBLE';
                        UPDATE bases SET ref_x = {x} + 5 WHERE mountpoint = 'FIXE';
                    """)
                if k == BANC:
                    sql('-c', "UPDATE bases SET bench = 'deux' WHERE mountpoint = 'BASE'")
                if k > REFERENCE:
                    # Fermeture de l'écoute : l'époque due part à cet instant, sinon 0,8 s après sa date.
                    caster.fermee.clear()
                    caster.fermee.wait(max(0.0, debut + k + 0.8 - time.time()))
                if caster.envoyer(octets) or envoyes:
                    envoyes.append(octets)
                for source in (*sources.values(), *nouvelles.values()):
                    source.envoyer(octets)
            time.sleep(3)
            fermees = caster.ouvertes - len(caster.ecoutes)
            actives = {mp: len(source.ecoutes) for mp, source in sources.items()}
            bascules = {mp: len(source.ecoutes) for mp, source in nouvelles.items()}
        finally:
            qc.terminate()
            code = qc.wait(60)
        texte = journal.read_text(errors='replace')
        archive = b''.join(f.read_bytes() for f in sorted((d / 'archive').rglob('*.rtcm3')))
    jour = json.loads(sql('-c', "SELECT json_build_array(sum(recues), sum(lacunes), min(recues)) FROM vigie_reception_jour WHERE mp = 'BASE'"))
    incidents = sql('-c', "SELECT count(*) FROM vigie_reception_incident WHERE etat = 'pertes'")
    ecarts = [float(v) for v in sql('-c', "SELECT pos_dev_m FROM stream_qc WHERE mountpoint = 'BASE' AND pos_dev_m IS NOT NULL ORDER BY at").split()]
    prises = [i for i, e in enumerate(ecarts) if abs(e - ecarts[0]) > 1]

    def verifier(quoi, ok, detail):
        print(('ok    ' if ok else 'ÉCHEC ') + quoi + ('' if ok else f' : {detail}'))
        if not ok:
            echecs.append(quoi)
    verifier('une seule écoute, jamais fermée', caster.ouvertes == 1 and not fermees, f'{caster.ouvertes} ouvertes, {fermees} fermées')
    verifier('la base a été écoutée pendant les deux changements', len(envoyes) > FIN - 10, f'{len(envoyes)} époques')
    verifier('aucune époque manquante annoncée', jour[0] and jour[1] == 0 and incidents == '0', f'{jour}, {incidents} incident(s)')
    verifier('la nouvelle référence sert', bool(prises) and prises == list(range(prises[0], len(ecarts))), ecarts)
    verifier('archive : chaque octet envoyé', archive == b''.join(envoyes), f'{len(archive)} octets pour {sum(map(len, envoyes))}')
    for mp, attendu in {'ADRESSE': [0, 0], 'NOM': [0, 1], 'CODE': [0, 2], 'FIXE': [0]}.items():
        verifier(f'écoute distante {mp}', sources[mp].acces == attendu and actives[mp] == 1, sources[mp].acces)
    for mp in nouvelles:
        verifier(f'changement de source {mp}', sources[mp].acces == [0] and actives[mp] == 0 and
                 nouvelles[mp].acces == [0] and bascules[mp] == 1, (actives[mp], bascules[mp]))
    for mp in ('FIXE', 'ENSEMBLE'):
        mesures = [float(v) for v in sql('-c', f"SELECT pos_dev_m FROM stream_qc WHERE mountpoint = '{mp}' AND pos_dev_m IS NOT NULL ORDER BY at").split()]
        verifier(f'nouvelle référence {mp}', len(mesures) >= 2 and abs(mesures[0] - mesures[-1]) > 1, mesures)
    verifier('journal sans les mots de passe simulés', all(p.split(b':')[1].decode() not in texte and
             base64.b64encode(p).decode() not in texte for p in PAIRES), 'valeur présente')
    verifier('arrêt propre', code == 0 and 'Sanitizer' not in texte and 'runtime error' not in texte, f'code {code}')
    print(f'référence changée pendant le suivi : 15 vérifications, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
