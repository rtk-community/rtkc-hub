# SPDX-License-Identifier: AGPL-3.0-or-later
"""Dossiers de données du hub (migrations SQL, fichiers servis), pour les essais et le banc.

Ce ne sont pas du Rust : ils sont dans crates/hub tant que le hub Rust existe, puis dans
c/rtkc-hub (sortie du Rust, étape 4 : docs/hub-c/sortie-du-rust.md). Ordre de recherche :
variable HUB_MIGRATIONS ou HUB_STATIC (posées par le Makefile), c/rtkc-hub/<nom>, puis
crates/hub/<nom>.
"""
import os
from pathlib import Path

HUB_C = Path(__file__).resolve().parent.parent
DEPOT = HUB_C.parent.parent


def dossier(nom):
    """nom : 'migrations' ou 'static'. Rend le premier dossier existant (sinon l'emplacement final)."""
    v = os.environ.get({'migrations': 'HUB_MIGRATIONS', 'static': 'HUB_STATIC'}[nom])
    if v:
        return Path(v)
    for p in (HUB_C / nom, DEPOT / 'crates' / 'hub' / nom):
        if p.is_dir():
            return p
    return HUB_C / nom


def migrations():
    return dossier('migrations')


def statique():
    return dossier('static')
