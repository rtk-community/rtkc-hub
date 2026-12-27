#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Réglages et inventaire sur une arborescence temporaire, sans service ni base."""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[3] / 'deploy/host/sauvegarde-vigie.py'


class Agent(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        self.hub = h = Path(tmp.name)
        os.chdir(h)
        for rep in ('c/rtkc-hub', 'data/tls/essai', 'data/backup/.vigie', 'backups',
                    'data/antex', 'data/host', 'data/updates/.sauvegarde', 'simulation'):
            (h / rep).mkdir(parents=True, exist_ok=True)
        (h / 'c/rtkc-hub/VERSION').write_text('0.1.0')
        module = importlib.util.spec_from_file_location('agent', SOURCE)
        self.a = a = importlib.util.module_from_spec(module)
        module.loader.exec_module(a)
        a.WG = h / 'simulation'
        a.etat['task'] = {}
        (h / '.env').write_text('DB_PASSWORD=local\n')
        (h / '.env.example').write_text('SMTP_URL=\nJWT_SECRET=\nMAPI_PASSWORD=\n')
        (h / 'docker-compose.yml').touch()

    def test_lecture(self):
        d = self.hub / 'data/tls/essai'
        (d / 'temoin').write_bytes(b'A')
        chemin = dict(self.a.fichiers())['data/tls/essai/temoin']
        d.rename(d.with_name('original'))
        d.symlink_to('original', target_is_directory=True)
        with self.assertRaises((OSError, self.a.Refus)):
            with self.a.regulier(chemin):
                pass

    def test_reglages(self):
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        param = contenu / '.env'
        debut = 'DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\n'
        for texte in ('valeur' + chr(96) + 'suite', '"mot de passe" # essai', '$' + '{X}'):
            param.write_text(debut + 'SMTP_URL=' + texte + '\n')
            env = self.a.parametres(contenu)['.env'].decode()
            self.assertIn('DB_PASSWORD=local', env)
            self.assertIn("SMTP_URL='", env)
            self.assertNotIn('# essai', env)
        param.write_text(debut + 'SMTP_URL="valeur incomplète\n')
        with self.assertRaisesRegex(self.a.Refus, 'setting'):
            self.a.parametres(contenu)
        self.assertEqual(self.a.etat['task'], {'setting': 'SMTP_URL'})

    def test_espace(self):
        a = self.a
        a.etat.clear()
        (self.hub / 'backups/hub-20261226-0200.sql.gz').write_bytes(bytes(1024))
        (self.hub / 'backups/hub-avant-maj-20261226-123000.sql.gz').touch()
        (self.hub / 'backups/hub-avant-restauration-20261226-220000.sql.gz').touch()
        with patch.object(a, 'commande', return_value=b'1000000000|196'):
            a.inventaire()
        self.assertLess(a.etat['needed'], 129 * a.MIO)
        self.assertEqual({x['kind'] for x in a.etat['nightly']}, {'nightly', 'before_restore', 'before_update'})
        with patch.object(a, 'commande', return_value=b'disque 1 1 9999999 1% /base'):
            _, besoin = a.place_restauration(1024, {'sql_bytes': 400 * a.MIO})
        self.assertLess(besoin, 130 * a.MIO)

    def test_purge(self):
        a = self.a
        (a.HOST / '.sauvegarde-tmp-exemple').write_bytes(b'incomplet')
        (a.HOST / 'autre').touch()
        for i in range(5):
            d = a.PRIVE / ('avant-' + str(i) * 32)
            d.mkdir()
            os.utime(d, (i + 1, i + 1))
        a.purger()
        self.assertEqual([x.name for x in a.HOST.iterdir()], ['autre'])
        self.assertEqual(sorted(x.name for x in a.PRIVE.iterdir()), ['avant-' + str(i) * 32 for i in (2, 3, 4)])

    def test_droits(self):
        a = self.a
        for nom, mode in [('data/antex/perso.atx', 0o644), ('data/decipede/config', 0o644),
                          ('data/caster-conf/config', 0o644), ('data/tls/ca.pem', 0o644),
                          ('data/tls/ca.key', 0o600), ('.env', 0o600)]:
            self.assertEqual(a.mode_initial(nom), mode)
            a.poser_fichier(self.hub / nom, b'contenu', os.getuid(), mode, os.getgid())
            self.assertEqual((self.hub / nom).stat().st_mode & 0o777, mode)


if __name__ == '__main__':
    unittest.main()
