"""Drone : la base conseillée suit un profil de quelques points.

Le lien MAVLink lui-même est décrit dans docs/rover/mavlink-sitl.md.
Sans HUB_URL, aucune connexion.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "clients" / "python"))

from commun import hub_ou_sortie
from rtkc_rover import RoverClient


PROFIL = ((45.10, 3.40), (45.11, 3.42), (45.12, 3.44))


def main() -> int:
    url, jeton = hub_ou_sortie()
    hub = RoverClient(url, token=jeton)
    for lat, lon in PROFIL:
        conseil = hub.advice(lat, lon)
        base = (conseil.get("recommended") or {}).get("mountpoint")
        print(lat, lon, base or "aucune")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
