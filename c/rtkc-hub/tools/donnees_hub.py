# SPDX-License-Identifier: AGPL-3.0-or-later
"""Dossiers de données du hub (migrations SQL, fichiers servis), pour les essais et le banc.

Le Makefile peut désigner une autre copie par HUB_MIGRATIONS ou HUB_STATIC.
"""
import os
from pathlib import Path

HUB_C = Path(__file__).resolve().parent.parent
DEPOT = HUB_C.parent.parent


def dossier(nom):
    v = os.environ.get({'migrations': 'HUB_MIGRATIONS', 'static': 'HUB_STATIC'}[nom])
    return Path(v) if v else HUB_C / nom


def migrations():
    return dossier('migrations')


def statique():
    return dossier('static')
