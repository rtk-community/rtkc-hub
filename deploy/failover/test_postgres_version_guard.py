"""Gardes de version PostgreSQL : une base d'une autre version majeure est refusée, jamais réinitialisée.

Les deux scripts (deploy/postgres/garde-version.sh pour le service db, et l'entrée de la bascule
deploy/failover/postgres-compose-entrypoint.sh) sont lancés dans une copie où l'entrée officielle
de l'image est remplacée par un faux qui note son appel. Sans Docker.
"""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

DEPLOY = Path(__file__).resolve().parents[1]
GARDE = DEPLOY / "postgres/garde-version.sh"
BASCULE = DEPLOY / "failover/postgres-compose-entrypoint.sh"
COPIE = "storage-copy-" + "0123456789abcdef" * 2


class Garde(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.trace = self.root / "entree.txt"
        fake = self.root / "docker-entrypoint.sh"
        fake.write_text(f'#!/bin/sh\necho "$PGDATA $*" > {self.trace}\n')
        fake.chmod(0o755)
        self.fake = fake

    def tearDown(self):
        self.temp.cleanup()

    def script(self, source, **replace):
        text = source.read_text().replace("/usr/local/bin/docker-entrypoint.sh", str(self.fake))
        for old, new in replace.items():
            text = text.replace(old, new)
        path = self.root / source.name
        path.write_text(text)
        return path

    def run_sh(self, path, env):
        return subprocess.run(["sh", str(path), "postgres", "-c", "x=1"], env=env,
                              capture_output=True, text=True, timeout=10)

    def garde(self, data, major="19"):
        env = {"PATH": os.environ["PATH"], "PGDATA": str(data), "PG_MAJOR": major}
        return self.run_sh(self.script(GARDE), env)

    def cluster(self, version, name="data"):
        data = self.root / name
        (data / "base").mkdir(parents=True)
        (data / "PG_VERSION").write_text(version + "\n")
        return data

    def snapshot(self, data):
        return sorted((str(p.relative_to(data)), p.read_bytes() if p.is_file() else b"")
                      for p in data.rglob("*"))

    def test_db_refuses_older_cluster_without_touching_it(self):
        data = self.cluster("17")
        before = self.snapshot(data)
        result = self.garde(data)
        self.assertEqual(result.returncode, 1)
        self.assertIn("PostgreSQL 17", result.stderr)
        self.assertIn("PostgreSQL 19", result.stderr)
        self.assertIn("docs/exploitation/montee-postgresql.md", result.stderr)
        self.assertIn("HUB_POSTGRES_IMAGE=postgres:17", result.stderr)
        self.assertFalse(self.trace.exists())
        self.assertEqual(self.snapshot(data), before)

    def test_db_accepts_same_major_and_passes_arguments(self):
        data = self.cluster("19")
        result = self.garde(data)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.trace.read_text().strip(), f"{data} postgres -c x=1")

    def test_db_rollback_image_accepts_its_own_cluster(self):
        self.assertEqual(self.garde(self.cluster("17"), major="17").returncode, 0)

    def test_db_empty_or_missing_directory_is_a_new_installation(self):
        empty = self.root / "vide"
        empty.mkdir()
        self.assertEqual(self.garde(empty).returncode, 0)
        self.assertEqual(self.garde(self.root / "absent").returncode, 0)

    def test_db_refuses_non_empty_directory_without_pg_version(self):
        data = self.root / "interrompu"
        (data / "ancien-20261128").mkdir(parents=True)
        result = self.garde(data)
        self.assertEqual(result.returncode, 1)
        self.assertIn("PG_VERSION absent", result.stderr)
        self.assertFalse(self.trace.exists())

    def test_db_refuses_symlinks(self):
        real = self.cluster("19", "vrai")
        link = self.root / "lien"
        link.symlink_to(real)
        self.assertEqual(self.garde(link).returncode, 1)
        data = self.root / "data2"
        data.mkdir()
        (data / "PG_VERSION").symlink_to(real / "PG_VERSION")
        self.assertEqual(self.garde(data).returncode, 1)
        self.assertFalse(self.trace.exists())

    def test_db_requires_image_major(self):
        env = {"PATH": os.environ["PATH"], "PGDATA": str(self.cluster("19"))}
        self.assertNotEqual(self.run_sh(self.script(GARDE), env).returncode, 0)
        self.assertFalse(self.trace.exists())

    def test_taille(self):
        data = self.cluster("19")
        path = self.script(GARDE)
        for valeur, attendu in [('512m', (128, 512)), ('1g', (256, 1024)), ('1024MiB', (256, 1024)),
                                ('1073741824', (256, 1024)), ('1.5GB', (384, 1536)),
                                ('2097152k', (512, 2048)), ('32g', (8192, 32768)),
                                ('64g', (8192, 65536)), ('1t', (8192, 131072))]:
            with self.subTest(valeur=valeur):
                r = self.run_sh(path, dict(PATH=os.environ['PATH'], PGDATA=str(data), PG_MAJOR='19',
                                           HUB_DB_MEMORY=valeur))
                self.assertEqual(r.returncode, 0, r.stderr)
                partage, cache = attendu
                self.assertEqual(self.trace.read_text().strip(),
                                 f"{data} postgres -c x=1 -c shared_buffers={partage}MB -c effective_cache_size={cache}MB")

    def test_taille_refusee(self):
        data = self.cluster("19")
        avant = self.snapshot(data)
        for valeur in ('', '0', '-1', '511m', '1.001t', 'inf', '512', '1x', '1 2g', '2g extra', '1e300', '9' * 40):
            with self.subTest(valeur=valeur):
                r = self.run_sh(self.script(GARDE), dict(PATH=os.environ['PATH'], PGDATA=str(data),
                                                       PG_MAJOR='19', HUB_DB_MEMORY=valeur))
                self.assertNotEqual(r.returncode, 0)
                self.assertIn('HUB_DB_MEMORY', r.stderr)
                self.assertFalse(self.trace.exists())
                self.assertEqual(avant, self.snapshot(data))

    def test_taille_apres_bascule(self):
        r, data = self.bascule('19', memoire='2g')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.trace.read_text().strip(),
                         f"{data} postgres -c x=1 -c shared_buffers=512MB -c effective_cache_size=2048MB")

    def test_compose_transmet_la_limite(self):
        compose = (DEPLOY.parent / 'docker-compose.yml').read_text()
        service = compose.split('\n  db:\n', 1)[1].split('\n  caster:\n', 1)[0]
        self.assertIn('mem_limit: ${HUB_DB_MEMORY:-1g}', service)
        self.assertIn('HUB_DB_MEMORY: ${HUB_DB_MEMORY:-1g}', service)
        self.assertNotIn('shared_buffers=', service)
        self.assertNotIn('effective_cache_size=', service)
        self.assertIn('-c work_mem=4MB', service)

    def bascule(self, version, major="19", memoire=None):
        copies = self.root / "copies"
        selection = self.root / "selection"
        selection.mkdir()
        self.cluster(version, f"copies/{COPIE}")
        (selection / "state.json").write_text(json.dumps(
            {"data_directory": "/registered/" + COPIE}, separators=(",", ":")) + "\n")
        path = self.script(BASCULE, **{
            "/run/rtkc-pg-garde.sh": str(self.script(GARDE)),
            "/run/rtkc-pg-selection": str(selection),
            "/var/lib/rtkc-pg-copies": str(copies)})
        env = {"PATH": os.environ["PATH"], "RTKC_PG_COPY_ROOT": "/registered", "PG_MAJOR": major}
        if memoire is not None:
            env["HUB_DB_MEMORY"] = memoire
        return self.run_sh(path, env), copies / COPIE

    def test_failover_refuses_pg17_copy_with_procedure(self):
        result, data = self.bascule("17")
        self.assertEqual(result.returncode, 1)
        self.assertIn("PostgreSQL 17", result.stderr)
        self.assertIn("image is PostgreSQL 19", result.stderr)
        self.assertIn("docs/exploitation/montee-postgresql.md", result.stderr)
        self.assertFalse(self.trace.exists())
        self.assertEqual((data / "PG_VERSION").read_text(), "17\n")

    def test_failover_starts_matching_copy(self):
        result, data = self.bascule("19")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.trace.read_text().strip(), f"{data} postgres -c x=1")


if __name__ == "__main__":
    unittest.main()
