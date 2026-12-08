#!/usr/bin/env python3
"""Exercise Station mode migration with old and new binaries on loopback only."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def fixture(receivers):
    text = """# Fixture de migration
[station]
name = "Banc"
auto_receivers = false

[api]
listen = "127.0.0.1:0"

[[pipeline]]
id = "base"
enabled = false
"""
    for port in range(12001, 12001 + receivers):
        text += f'\n[[pipeline.input]]\nkind = "tcp"\naddress = "127.0.0.1:{port}"\n'
    return text + '\n[[pipeline.output]]\nkind = "file"\ndir = "archives"\n'


def boot(binary, config, environment, predicate):
    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen([binary, "--config", config], env=environment,
                                   stdout=log, stderr=log)
        try:
            for _ in range(100):
                if process.poll() is not None:
                    break
                if predicate():
                    return
                time.sleep(.05)
            log.seek(0)
            raise AssertionError(log.read().decode(errors="replace"))
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def run(old, new, edition, mode, receivers):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        config = root / "station.toml"
        original = fixture(receivers)
        config.write_text(original)
        env = dict(os.environ, STATION_BASE_DIR=tmp, STATION_ADD_RECEIVER="0")
        def old_check():
            subprocess.run([old, "--config", config, "--check"], env=env,
                           check=True, capture_output=True, timeout=5)
        old_check()
        pending = root / "bin" / "pending.json"
        pending.parent.mkdir()
        pending.write_text("{}")
        provenance = root / "mode-transition" / "legacy-edition"
        boot(new, config, env, provenance.exists)
        assert provenance.read_text() == f"{edition}\n"
        assert config.read_text() == original
        old_check()
        pending.unlink()
        provenance.unlink()
        boot(new, config, env, provenance.exists)
        assert config.read_text() == original
        old_check()
        print(f"{edition}: mode {mode}, legacy compatibility with and without A/B marker PASS")


if __name__ == "__main__":
    old_station, old_master, station, master = map(
        lambda value: str(Path(value).resolve(strict=True)), sys.argv[1:]
    )
    run(old_station, station, "station", "simple", 1)
    run(old_master, master, "master", "pro", 4)
