# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Remplace `certifi` pour les essais TLS de pygnssutils 1.1.x seulement.

Ces versions ne font confiance qu'aux autorités de `certifi` et n'ont aucun réglage pour en
ajouter une. Le certificat des essais est auto-signé, fait à la volée : ce module le donne
comme seule autorité (variable SSL_CERT_FILE). Avec un vrai certificat (Let's Encrypt), ce
remplacement ne sert à rien.
"""
import os


def where():
    return os.environ["SSL_CERT_FILE"]
