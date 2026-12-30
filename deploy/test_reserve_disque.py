#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Réserve du disque des scripts (reserve-disque.sh, reserve_disque.py) : même nombre que le hub, et une sauvegarde
qui s'arrête avant de l'entamer sans rien effacer. « df » et pg_dump sont remplacés : aucun disque n'est rempli."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ICI = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(ICI))
import reserve_disque  # noqa: E402

G = 10 ** 9
R = 20 * G  # réserve des disques de 200 Go et plus


class Banc:
    """Faux « df » : taille et place lues dans deux fichiers."""

    def __init__(self, d):
        self.d = Path(d)
        self.bin = self.d / 'bin'
        self.bin.mkdir()
        self.commande('df', f'echo "Filesystem 1024-blocks Used Available"; echo "/dev/x $(cat {self.d}/total) 0 $(cat {self.d}/libre)"')
        self.env = dict(os.environ, PATH=f'{self.bin}:{os.environ["PATH"]}', RTKC_RESERVE_H=str(reserve_disque.SOURCE))

    def commande(self, nom, texte):
        (self.bin / nom).write_text('#!/bin/sh\n' + texte + '\n')
        (self.bin / nom).chmod(0o700)

    def place(self, total, libre):
        (self.d / 'total').write_text(str(total // 1024))
        (self.d / 'libre').write_text(str(libre // 1024))

    def ok(self, *arguments):
        r = subprocess.run(['sh', '-euc', f'. {ICI}/reserve-disque.sh; if rtkc_place_ok "$@"; then echo oui; else echo "$RTKC_PLACE"; fi', 'x', *arguments],
                           env=self.env, capture_output=True, text=True, check=True)
        return r.stdout.strip()


class Reserve(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.b = Banc(t.name)

    def test_meme_regle_partout(self):
        for total, libre, octets, attendu in (
                (20 * R, R + 10 ** 5, 0, True), (20 * R, R - 10 ** 5, 0, False),
                (20 * R, 2 * R, R - 10 ** 5, True), (20 * R, 2 * R, R + 10 ** 5, False),
                (120 * G, 12 * G + 10 ** 5, 0, True), (120 * G, 12 * G - 10 ** 5, 0, False),
                (32 * G, 5 * G + 10 ** 5, 0, True), (32 * G, 5 * G - 10 ** 5, 0, False)):
            with self.subTest(total=total, libre=libre, octets=octets):
                self.b.place(total, libre)
                self.assertEqual(self.b.ok('/', str(octets)) == 'oui', attendu)
                with mock.patch.object(reserve_disque.shutil, 'disk_usage', return_value=mock.Mock(total=total, free=libre)):
                    self.assertEqual(reserve_disque.place_ok('/', octets), attendu)
        self.b.place(20 * R, R + R // 10)
        self.assertEqual(self.b.ok('/', '0'), 'oui')
        self.assertIn('disque presque plein', self.b.ok('/', '0', 'reprise'))

    def test_un_seul_nombre(self):
        """Changer la ligne du hub suffit : les deux aides la relisent."""
        h = self.b.d / 'reserve.h'
        h.write_text(reserve_disque.SOURCE.read_text().replace('#define MH_RESERVE_MAX_GO 20\n', '#define MH_RESERVE_MAX_GO 60\n'))
        self.b.env['RTKC_RESERVE_H'] = str(h)
        self.b.place(100 * R, 2 * R)
        self.assertIn('disque presque plein', self.b.ok('/'))
        with mock.patch.object(reserve_disque, 'SOURCE', h):
            self.assertEqual(reserve_disque.reserve(100 * R), 3 * R)

    def test_illisible_ne_bloque_pas(self):
        self.b.commande('df', 'exit 1')
        self.assertEqual(self.b.ok('/'), 'oui')
        self.b.place(20 * R, 0)
        self.b.env['RTKC_RESERVE_H'] = '/absent'
        self.b.commande('df', 'echo x; echo "/dev/x 100 0 0"')
        self.assertEqual(subprocess.run(['sh', '-c', f'cd / && . {ICI}/reserve-disque.sh && rtkc_place_ok /'], env=self.b.env).returncode, 0)

    def sauvegarde(self, pg_dump):
        """Un passage de backup.sh : (sortie, copies, marque d'échec)."""
        copies = self.b.d / 'copies'
        copies.mkdir(exist_ok=True)
        self.b.commande('date', 'case "$*" in +%s) echo 1;; *+%s) echo 2;; *) echo 20270101-0230;; esac')
        self.b.commande('sleep', f'test ! -e {self.b.d}/fini && touch {self.b.d}/fini')
        self.b.commande('pg_dump', 'for f do :; done; ' + pg_dump)
        script = (ICI / 'backup.sh').read_text().replace('/backups', str(copies))
        r = subprocess.run(['sh', '-c', script], env=dict(self.b.env, RTKC_RESERVE_SH=str(ICI / 'reserve-disque.sh')), capture_output=True, text=True,
                           timeout=60)
        return r.stdout + r.stderr, sorted(p.name for p in copies.glob('hub-*')), (copies / '.copie-en-echec').exists()

    def test_sauvegarde_refusee_sous_la_reserve(self):
        (self.b.d / 'copies').mkdir()
        (self.b.d / 'copies' / 'hub-20260101-0230.sql.gz').write_bytes(b'a garder')
        self.b.place(20 * R, R - 10 ** 6)
        sortie, copies, echec = self.sauvegarde('echo appele >&2; exit 1')
        self.assertIn('sauvegarde non faite, disque presque plein', sortie)
        self.assertNotIn('appele', sortie)
        self.assertEqual((copies, echec), (['hub-20260101-0230.sql.gz'], True))

    def test_sauvegarde_arretee_en_route(self):
        (self.b.d / 'copies').mkdir()
        (self.b.d / 'copies' / 'hub-20260101-0230.sql.gz').write_bytes(b'a garder')
        self.b.place(20 * R, 2 * R)
        sortie, copies, echec = self.sauvegarde(f'echo debut > "$f"; echo 1024 > {self.b.d}/libre; exec tail -f /dev/null')
        self.assertIn('sauvegarde arrêtée, disque presque plein', sortie)
        self.assertEqual((copies, echec), (['hub-20260101-0230.sql.gz'], True))

    def test_place_faite_avec_les_copies_perimees_seulement(self):
        """Copies de 30, 20 et 16 jours, gardées 14 : les deux dernières entières restent, jamais une copie dans la durée."""
        import gzip
        import time
        copies = self.b.d / 'copies'
        copies.mkdir()
        entiere = gzip.compress(b'-- PostgreSQL database dump complete\n')
        def poser(nom, jours, contenu=entiere):
            (copies / nom).write_bytes(contenu)
            os.utime(copies / nom, (time.time() - jours * 86400,) * 2)
        poser('hub-20260101-0230.sql.gz', 30)
        poser('hub-20260111-0230.sql.gz', 20)
        poser('hub-20260115-0230.sql.gz', 16)
        poser('hub-20260130-0230.sql.gz', 1, b'coupee')
        self.b.place(20 * R, R - 10 ** 6)
        sortie, reste, echec = self.sauvegarde('exit 1')
        self.assertEqual(reste, ['hub-20260111-0230.sql.gz', 'hub-20260115-0230.sql.gz', 'hub-20260130-0230.sql.gz'], sortie)
        self.assertTrue(echec)
        self.assertIn('sauvegarde non faite', sortie)
        # La place suffit une fois la plus vieille partie : la copie se fait.
        poser('hub-20260101-0230.sql.gz', 30)
        (self.b.d / 'fini').unlink()
        (copies / '.copie-en-echec').unlink()
        self.b.commande('df', f'if [ -e {copies}/hub-20260101-0230.sql.gz ]; then l={(R - 10 ** 6) // 1024}; else l={2 * R // 1024}; fi; echo x; echo "/dev/x {20 * R // 1024} 0 $l"')
        sortie, reste, echec = self.sauvegarde('echo "PostgreSQL database dump complete" | gzip > "$f"')
        self.assertIn('sauvegarde OK', sortie)
        self.assertNotIn('hub-20260101-0230.sql.gz', reste)
        self.assertNotIn('hub-20260111-0230.sql.gz', reste)
        self.assertIn('hub-20260115-0230.sql.gz', reste)
        self.assertIn('hub-20260130-0230.sql.gz', reste)
        self.assertIn('hub-20270101-0230.sql.gz', reste)
        self.assertFalse(echec)

    def test_mise_a_jour_refusee_sans_place(self):
        """Le contrôle de update.sh : 10 Gio et la taille de la dernière copie, avant toute écriture."""
        texte = (ICI / 'update.sh').read_text()
        bloc = texte[texte.index('# Place : 10 Go'):texte.index('# Un « git » coupé net')]
        self.assertLess(texte.index('# Place : 10 Go'), texte.index('pg_dump -U hub'))
        (self.b.d / 'backups').mkdir()
        (self.b.d / 'deploy').symlink_to(ICI)
        with (self.b.d / 'backups' / 'hub-20260101-0230.sql.gz').open('wb') as f:
            f.truncate(3 * G)
        self.b.commande('docker', 'exit 1')
        for libre, attendu in ((10 * 2 ** 30 + 3 * G + 10 ** 6, 0), (10 * 2 ** 30 + 3 * G - 10 ** 6, 1)):
            self.b.place(250 * G, libre)
            r = subprocess.run(['bash', '-euo', 'pipefail', '-c', 'SUITE=\n' + bloc], cwd=self.b.d, env=self.b.env, capture_output=True, text=True)
            self.assertEqual(r.returncode, attendu, r.stderr)
            self.assertEqual('Mise à jour refusée' in r.stderr, bool(attendu))

    def test_sauvegarde_ordinaire(self):
        self.b.place(20 * R, 2 * R)
        sortie, copies, echec = self.sauvegarde('echo "PostgreSQL database dump complete" | gzip > "$f"')
        self.assertIn('sauvegarde OK', sortie)
        self.assertEqual((copies, echec), (['hub-20270101-0230.sql.gz'], False))


if __name__ == '__main__':
    unittest.main()
