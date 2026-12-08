#!/usr/bin/env python3
"""Local launcher checks: disposable files and a harmless executable, no services."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

LAUNCHER = Path(__file__).resolve().parents[1] / "deploy/station/station-launcher.sh"


def run_case(attempts, limits=None, expected=78):
    with tempfile.TemporaryDirectory(prefix="station-launcher-test-") as name:
        root = Path(name)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        versions = root / "bin"
        versions.mkdir()
        marker = root / "injected"
        value = attempts.replace("MARKER", str(marker)) if isinstance(attempts, str) else attempts
        (versions / "pending.json").write_text(json.dumps({"attempts": value, "update_id": 1}))
        env = {**os.environ, "STATION_BASE_DIR": str(root)}
        env.pop("STATION_UPDATE_MAX_ATTEMPTS", None)
        env.pop("STATION_UPDATE_MAX_AGE_S", None)
        env.update(limits or {})
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)], env=env,
                                capture_output=True, timeout=3)
        assert not marker.exists(), "arithmetic expression executed a command"
        assert result.returncode == expected, (attempts, result.returncode, result.stderr.decode())


def metadata_case(name, kind):
    with tempfile.TemporaryDirectory(prefix="station-launcher-metadata-") as tmp:
        root = Path(tmp)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        (root / "bin").mkdir()
        target = root / "bin" / name
        victim = root / "victim"
        victim.write_text("unchanged")
        if kind == "fifo":
            os.mkfifo(target)
        elif kind == "link":
            target.symlink_to(victim)
        elif kind == "directory":
            target.mkdir()
        else:
            target.write_bytes(b"x" * 65537)
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(root)},
                                capture_output=True, timeout=3)
        assert result.returncode == 78, (name, kind, result.stderr.decode())
        assert victim.read_text() == "unchanged"


def rollback_link_case():
    with tempfile.TemporaryDirectory(prefix="station-launcher-rollback-") as tmp:
        root = Path(tmp)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        versions = root / "bin"
        versions.mkdir()
        victim = root / "victim"
        victim.write_text("unchanged")
        (versions / "rollback.json").symlink_to(victim)
        (versions / "pending.json").write_text(json.dumps({"attempts": 4, "update_id": 1}))
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(root)},
                                capture_output=True, timeout=3)
        assert victim.read_text() == "unchanged", "rollback écrit à travers un lien"
        assert result.returncode == 0
        assert json.loads((versions / "rollback.json").read_text())["update_id"] == 1


def linked_directory_case(which):
    with tempfile.TemporaryDirectory(prefix="station-launcher-directory-") as tmp:
        root = Path(tmp)
        base = root / "base"
        base.mkdir()
        outside = root / "outside"
        outside.mkdir()
        victim = outside / "victim"
        victim.write_text("unchanged")
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        if which == "base":
            base.rmdir()
            base.symlink_to(outside)
        elif which == "bin":
            (base / "bin").symlink_to(outside)
        else:
            (base / "bin").mkdir()
            (base / "bin" / which).symlink_to(outside)
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(base)},
                                capture_output=True, timeout=3)
        assert result.returncode == 78, which
        assert victim.read_text() == "unchanged"
        assert len(list(outside.iterdir())) == 1


def previous_version_case(target, expected):
    with tempfile.TemporaryDirectory(prefix="station-launcher-version-") as tmp:
        root = Path(tmp)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        versions = root / "bin"
        (versions / "old").mkdir(parents=True)
        (versions / "old/rtkc-station").write_text("#!/bin/sh\nexit 42\n")
        (versions / "old/rtkc-station").chmod(0o700)
        (versions / "previous").symlink_to(target)
        (versions / "pending.json").write_text(json.dumps({"attempts": 4, "update_id": 1}))
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(root)},
                                capture_output=True, timeout=3)
        assert result.returncode == expected, (target, result.stderr.decode())
        if expected == 42:
            assert (versions / "current").readlink() == Path("old")
            assert json.loads((versions / "rollback.json").read_text())["update_id"] == 1


def json_case(payload, expected=78):
    with tempfile.TemporaryDirectory(prefix="station-launcher-json-") as tmp:
        root = Path(tmp)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        (root / "bin").mkdir()
        pending = root / "bin/pending.json"
        pending.write_bytes(payload.encode())
        env = {**os.environ, "STATION_BASE_DIR": str(root)}
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)], env=env,
                                capture_output=True, timeout=3)
        assert result.returncode == expected, (payload, result.stderr.decode())
        if expected == 78:
            assert pending.read_bytes() == payload.encode()
            assert not (root / "bin/installed.sha256").exists(), "refus avant toute publication"
        else:
            parsed = json.loads(pending.read_text())
            assert parsed["attempts"] == 1
            assert pending.stat().st_mode & 0o777 == 0o600
            original = json.loads(payload)
            assert {k: v for k, v in parsed.items() if k != "attempts"} == {k: v for k, v in original.items() if k != "attempts"}
            for _ in range(3):
                result = subprocess.run(["bash", str(LAUNCHER), str(binary)], env=env,
                                        capture_output=True, timeout=3)
                assert result.returncode == 0
            assert not pending.exists(), "quatrième lancement : retour arrière obligatoire"
            assert json.loads((root / "bin/rollback.json").read_text())["update_id"] == 1


def counter_write_failure():
    with tempfile.TemporaryDirectory(prefix="station-counter-write-failure-") as tmp:
        root = Path(tmp)
        (root / "bin").mkdir()
        pending = root / "bin/pending.json"
        pending.write_text('{"attempts":0,"update_id":1}')
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 42\n")
        binary.chmod(0o700)
        commands = root / "commands"
        commands.mkdir()
        # Échec local déterministe de la seule publication du compteur.
        (commands / "mv").write_text('#!/bin/sh\nfor arg; do case "$arg" in */pending.json) exit 1;; esac; done\nexec /bin/mv "$@"\n')
        (commands / "mv").chmod(0o700)
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(root),
                                     "PATH": str(commands) + ":" + os.environ["PATH"]},
                                capture_output=True, timeout=3)
        assert result.returncode == 78, result.stderr.decode()
        assert json.loads(pending.read_text())["attempts"] == 0
        assert not list((root / "bin").glob(".launcher.*"))


def ancestor_case(linked):
    with tempfile.TemporaryDirectory(prefix="station-launcher-ancestor-") as tmp:
        root = Path(tmp)
        outside = root / "outside"
        outside.mkdir()
        parent = root / "parent"
        if linked:
            parent.symlink_to(outside, target_is_directory=True)
        else:
            parent.mkdir()
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                env={**os.environ, "STATION_BASE_DIR": str(parent / "new" / "base")},
                                capture_output=True, timeout=3)
        assert result.returncode == (78 if linked else 0), result.stderr.decode()
        assert not list(outside.iterdir()), "ancestor link allowed external writes"
        if not linked:
            assert (parent / "new/base/bin/installed.sha256").is_file()


def history_same_second():
    """Deux retours arrière à UTC identique conservent les deux preuves."""
    with tempfile.TemporaryDirectory(prefix="station-history-collision-") as tmp:
        root = Path(tmp)
        binary = root / "installed"
        binary.write_text("#!/bin/sh\nexit 0\n")
        binary.chmod(0o700)
        versions = root / "bin"
        versions.mkdir()
        commands = root / "commands"
        commands.mkdir()
        fake_date = commands / "date"
        fake_date.write_text('#!/bin/sh\ncase "$*" in *+%Y%m%dT%H%M%SZ*) echo 20261107T230000Z;; *) exec /bin/date "$@";; esac\n')
        fake_date.chmod(0o700)
        env = {**os.environ, "STATION_BASE_DIR": str(root),
               "PATH": str(commands) + ":" + os.environ["PATH"]}
        snapshots = []
        for update_id in [101, 102]:
            pending = json.dumps({"attempts": 3, "update_id": update_id})
            (versions / "pending.json").write_text(pending)
            result = subprocess.run(["bash", str(LAUNCHER), str(binary)],
                                    env=env, capture_output=True, timeout=3)
            assert result.returncode == 0, result.stderr.decode()
            snapshots.append(pending)
        files = list((versions / "history").glob("*pending-rolled-back*.json"))
        assert sorted(p.read_text() for p in files) == sorted(snapshots), "historique écrasé dans la même seconde"


if __name__ == "__main__":
    history_same_second()
    ancestor_case(True)
    ancestor_case(False)
    counter_write_failure()
    rollback_link_case()
    for directory in ["base", "bin", "history", "system"]:
        linked_directory_case(directory)
    for target in ["../outside", "/tmp", "bad\"name", "a..b"]:
        previous_version_case(target, 78)
    previous_version_case("old", 42)
    for bad in ["BASH_VERSINFO[$(touch MARKER)]", "1+1", "-1", "999999999999999999999", "1.5", "x"]:
        run_case(bad)
    for field in ["STATION_UPDATE_MAX_ATTEMPTS", "STATION_UPDATE_MAX_AGE_S"]:
        for bad in ["-1", "1+1", "x", "999999999999999999999", "0"]:
            run_case(0, {field: bad})
    for good in [0, 1]:
        run_case(good, expected=0)
    bad_json = [
        '', '{}', '[]', '{"update_id":1}', '{"attempts":0}',
        '{"attempts":"0","update_id":1}', '{"attempts":"008","update_id":1}',
        '{"attempts":00,"update_id":1}', '{"attempts":0.0,"update_id":1}',
        '{"attempts":false,"update_id":1}', '{"attempts":null,"update_id":1}',
        '{"attempts":0,"attempts":1,"update_id":1}',
        '{"attempts":0,"update_id":1,"update_id":2}',
        '{"nested":{"attempts":0,"update_id":1}}',
        '{"attempts":0,"update_id":1,}', '{,"attempts":0,"update_id":1}',
        '{"attempts":0,"update_id":1} junk',
        '{"attempts":0,"update_id":1}\x00',
        '{"attempts":0,"update_id":"1"}',
        '{"attempts":0,"update_id":1,"unknown":2}',
        '{"attempts":0,"update_id":1,"applied_at_utc":"2026-02-31T00:00:00Z"}',
        '{"attempts":0,"update_id":1,"version":"escape\\n"}',
    ]
    for payload in bad_json:
        json_case(payload)
    for payload in [
        '{"attempts":0,"update_id":1}',
        ' \n { "update_id" : 1, "attempts" : 0 } \n',
        json.dumps({"attempts": 0, "update_id": 1, "origin": "manual", "version": "1.2.3-rc.1",
                    "sha256": "a" * 64, "confirm_within_s": 300}),
    ]:
        json_case(payload, 0)
    for name in ["pending.json", "installed.sha256"]:
        for kind in ["fifo", "link", "directory", "oversize"]:
            metadata_case(name, kind)
    print("PASS: 18 numeric + 8 metadata + 10 rollback/path + 25 JSON + 1 write-failure + 2 ancestor + 1 same-second history cases; no services")
