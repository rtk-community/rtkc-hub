"""Demande le RINEX d'une base pour un vol déjà terminé. Ne télécharge rien sans HUB_URL."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "clients" / "python"))

from commun import hub_ou_sortie
from rtkc_rover import RoverClient


def main() -> int:
    url, jeton = hub_ou_sortie()
    hub = RoverClient(url, token=jeton)
    travail = hub.rinex_create("BASE", "2026-11-09T10:00:00Z", "2026-11-09T10:30:00Z")
    print(travail.get("id") or travail.get("job") or travail)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
