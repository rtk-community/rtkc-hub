#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai du cycle de la minute sur un hub vide et une base jetable."""
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402


def main():
    source = os.environ['MH_PUB_DB_URL']
    nom = 'essai_agent_minute'
    socle.psql(source, 'postgres', 'CREATE DATABASE ' + nom)
    with tempfile.TemporaryDirectory() as dossier:
        env = {'ADMIN_PASSWORD': secrets.token_hex(18) + 'Az!', 'MH_MODE_DEMO': '0'}
        hub = socle.Hub(Path(sys.argv[1]).resolve(), source, nom, Path(dossier) / nom, env)
        try:
            if not hub.attendre():
                raise RuntimeError('Le hub de préparation ne répond pas')
        finally:
            code = hub.arreter()
        socle.sans_rapport_assainisseur(hub.texte(), 'Préparation')
        if code or socle.ECHECS:
            raise RuntimeError('Arrêt incorrect du hub de préparation')
        # Dossier de travail jetable : la minute écrit des fichiers privés, jamais dans les sources.
        subprocess.run([Path(sys.argv[2]).resolve()], check=True, cwd=dossier,
                       env={**os.environ, 'MH_ESSAI_MINUTE_URL': socle.url_pour(source, nom)})


if __name__ == '__main__':
    main()
