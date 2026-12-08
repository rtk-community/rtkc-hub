"""Position corrigée : base conseillée, puis une phrase GGA pour le flux NTRIP.

HUB_URL est obligatoire. Rien n'est appelé sans lui. Le simulateur gnss-sim n'est pas lancé ici.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "clients" / "python"))

from commun import hub_ou_sortie
from rtkc_rover import RoverClient, gga_sentence


def main() -> int:
    url, jeton = hub_ou_sortie()
    hub = RoverClient(url, token=jeton)
    conseil = hub.advice(45.12, 3.45)
    base = (conseil.get("recommended") or {}).get("mountpoint")
    print(base or "aucune base")
    print(gga_sentence(45.12, 3.45, 420.0))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
