# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérification statique uniquement. Aucun conteneur, aucun accès au démon."""
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile

LAB = Path(__file__).resolve().parent
BASE = LAB.parents[1] / "docker-compose.yml"
EXTRA = LAB / "limites.compose.yml"
SERVICES = ("caster", "backoffice", "qc", "transform", "ppp", "ssr")


def main():
    # Copie sans fichier .env ou .env.ssr, y compris si un déploiement existe à côté.
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        (d / BASE.name).write_bytes(BASE.read_bytes())
        (d / EXTRA.name).write_bytes(EXTRA.read_bytes())
        env = {k: os.environ[k] for k in ("PATH", "HOME", "USERPROFILE", "SYSTEMROOT", "PROGRAMFILES", "PROGRAMDATA",
                                         "APPDATA", "LOCALAPPDATA", "TEMP", "TMP")
               if k in os.environ}
        for key in ("DB_PASSWORD", "MAPI_PASSWORD", "JWT_SECRET"):
            env[key] = secrets.token_hex(32)
        params = {}
        for i, service in enumerate(SERVICES):
            prefix = "LAB_" + service.upper()
            params[prefix + "_CPUS"] = str((i + 1) / 4)
            params[prefix + "_MEMORY"] = str(100 + i) + "m"

        def config(*files, values=None, missing=None):
            cmd = ["docker", "compose", "-p", "verification"]
            for f in files:
                cmd.extend(["-f", f])
            cmd.extend(["config", "--format", "json"])
            p = subprocess.run(cmd, env={**env, **(values or {})}, cwd=d, capture_output=True, timeout=30)
            if missing:
                assert p.returncode and missing.encode() in p.stderr, missing
                return
            assert p.returncode == 0, "docker compose config a refusé la configuration fabriquée"
            return json.loads(p.stdout)

        default = config()
        assert default == config(values=params), "la configuration ordinaire ne doit pas charger le laboratoire"
        merged = config(BASE.name, EXTRA.name, values=params)
        for i, service in enumerate(SERVICES):
            original = default["services"][service]
            actual = merged["services"][service]
            assert float(actual["cpus"]) == (i + 1) / 4
            assert int(actual["mem_limit"]) == (100 + i) * 1024**2
            for key in ("cpus", "mem_limit"):
                if key in original:
                    actual[key] = original[key]
                else:
                    del actual[key]
        assert default == merged, "écart hors limites des six services"
        for key in params:
            config(BASE.name, EXTRA.name, values={**params, key: ""}, missing=key)
        print("Compose : configuration ordinaire inchangée, 6 services, 12 limites et 12 refus vérifiés")


if __name__ == "__main__":
    main()
