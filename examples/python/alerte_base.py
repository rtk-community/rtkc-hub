"""Affiche les événements de dégradation de base. S'arrête sans HUB_URL."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "clients" / "python"))

from commun import hub_ou_sortie
from rtkc_rover import RoverClient


def main() -> int:
    url, jeton = hub_ou_sortie()
    hub = RoverClient(url, token=jeton)
    for ev in hub.events_iter():
        if ev.get("type") in ("base_degraded", "base_quarantined", "base_restored", "reference_changed"):
            print(ev.get("seq"), ev.get("type"), ev.get("mountpoint"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
