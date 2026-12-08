"""Sans HUB_URL, les quatre exemples s'arrêtent avant toute connexion."""

import subprocess
import sys
import unittest
from pathlib import Path

ICI = Path(__file__).resolve().parent
SCRIPTS = ("position.py", "mavlink_drone.py", "rinex_vol.py", "alerte_base.py")


class Exemples(unittest.TestCase):
    def test_sans_hub_aucune_connexion(self) -> None:
        for nom in SCRIPTS:
            proc = subprocess.run(
                [sys.executable, str(ICI / nom)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 2, nom)
            self.assertIn("HUB_URL", proc.stderr)


if __name__ == "__main__":
    unittest.main()
