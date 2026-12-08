"""Offline provisioning regressions; all credentials are temporary synthetic values."""
import base64
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import prepare_invitations as subject


class Provisioning(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = tempfile.TemporaryDirectory(prefix='station-invitation-test-')
        root = Path(cls.fixture.name)
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                        '-keyout', str(root / 'key'), '-out', str(root / 'ca'),
                        '-days', '1', '-subj', '/CN=offline-test'],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cls.ca = (root / 'ca').read_text()

    @classmethod
    def tearDownClass(cls):
        cls.fixture.cleanup()

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='station-provision-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.output = self.root / 'private'
        self.rows = [{'station_id': 'station-1', 'pipeline': 'main', 'mountpoint': 'TEST1'}]

    def prepare(self, **options):
        args = dict(rows=self.rows, url='https://127.0.0.1:8443', ca=self.ca, output=self.output)
        args.update(options)
        return subject.prepare(**args)

    def test_1001_unique_private_invitations_and_manifest(self):
        rows = [dict(station_id=f'station-{i}', pipeline='main', mountpoint=f'TEST{i}') for i in range(1001)]
        self.assertEqual(self.prepare(rows=rows), dict(stations=1001, batches=11, complete=True))
        manifest = json.loads((self.output / 'complete.json').read_text())
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o700)
        entries = {}
        for filename in manifest['batches']:
            batch = json.loads((self.output / filename).read_text())
            self.assertLessEqual(len(batch['entries']), 100)
            for entry in batch['entries']:
                self.assertNotIn(entry['station_id'], entries)
                entries[entry['station_id']] = entry
                self.assertNotIn('secret', entry)
        secrets_seen = set()
        for row in rows:
            invitation = json.loads((self.output / (row['station_id'] + '.invitation.json')).read_text())
            secret = base64.b64decode(invitation['secret'], validate=True)
            self.assertEqual(len(secret), 32)
            self.assertNotIn(secret, secrets_seen)
            secrets_seen.add(secret)
            entry = entries[row['station_id']]
            self.assertEqual(entry['secret_sha256'], hashlib.sha256(secret).hexdigest())
            self.assertEqual(entry['id'], invitation['id'])
            self.assertEqual(entry['scopes'], ['status:read'])
        self.assertEqual(len(manifest['sha256']), 1012)
        for name, digest in manifest['sha256'].items():
            path = self.output / name
            self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), digest)
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE((self.output / 'complete.json').stat().st_mode), 0o600)

    def test_bad_inventory_creates_nothing(self):
        bad = [[], self.rows * 2, [dict(self.rows[0], station_id='../escape')],
               [dict(self.rows[0], scopes=['unknown'])], [dict(self.rows[0], scopes=['status:read'] * 2)],
               [dict(self.rows[0], secret='do-not-accept')]]
        for rows in bad:
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                self.prepare(rows=rows)
            self.assertFalse(self.output.exists())

    def test_reject_untrusted_origin(self):
        for url in ['http://127.0.0.1', 'https://localhost', 'https://user:password@127.0.0.1',
                    'https://127.0.0.1/path', 'https://127.0.0.1?x=1', 'https://127.0.0.1:0']:
            with self.subTest(url=url), self.assertRaises(ValueError):
                self.prepare(url=url)
            self.assertFalse(self.output.exists())

    def test_existing_pack_never_overwritten(self):
        self.prepare()
        before = {p.name: p.read_bytes() for p in self.output.iterdir()}
        with self.assertRaises(FileExistsError):
            self.prepare()
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.output.iterdir()})

    def test_common_dns_origin_preserved(self):
        self.prepare(url='https://hub.example.org:8443')
        invitation=json.loads((self.output/'station-1.invitation.json').read_text())
        self.assertEqual(invitation['url'],'https://hub.example.org:8443')
        self.assertEqual(invitation['ca_pem'],self.ca)

    def test_symlink_ancestor_refused(self):
        target = self.root / 'target'
        target.mkdir()
        link = self.root / 'link'
        link.symlink_to(target, target_is_directory=True)
        with self.assertRaises(OSError):
            self.prepare(output=link / 'pack')
        self.assertEqual(list(target.iterdir()), [])

    def test_interrupted_pack_is_not_complete(self):
        with patch.object(subject.secrets, 'token_bytes', side_effect=OSError('injected')):
            with self.assertRaises(OSError):
                self.prepare()
        self.assertFalse((self.output / 'complete.json').exists())
        with self.assertRaises(FileExistsError):
            self.prepare()

    def test_bounded_inputs_and_symlinks(self):
        sample = self.root / 'sample'
        sample.write_bytes(b'abcd')
        self.assertEqual(subject.read_bounded(sample, 4), b'abcd')
        with self.assertRaises(ValueError):
            subject.read_bounded(sample, 3)
        link = self.root / 'alias'
        link.symlink_to(sample)
        with self.assertRaises(OSError):
            subject.read_bounded(link, 4)


if __name__ == '__main__':
    unittest.main()
