"""Garde-fou commun : sans HUB_URL, aucun exemple n'ouvre de connexion."""

import os
import sys


def hub_ou_sortie():
    url = os.environ.get("HUB_URL", "").strip()
    if not url:
        print("HUB_URL manquant : rien n'est contacté.", file=sys.stderr)
        raise SystemExit(2)
    jeton = os.environ.get("HUB_TOKEN", "").strip() or None
    return url, jeton
