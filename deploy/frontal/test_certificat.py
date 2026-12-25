# SPDX-License-Identifier: AGPL-3.0-or-later
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class Certificat(unittest.TestCase):
    def test_transition(self):
        for essai, test, attendu in [(0, 1, True), (1, 1, False), (0, 0, False), (0, 2, True)]:
            with self.subTest(essai=essai, test=test), tempfile.TemporaryDirectory() as t:
                d = Path(t)
                (d / "chaine").write_text("présent")
                (d / "sleep").write_text('#!/bin/sh\n[ "$1" = 20 ] || { echo "sleep $1" >> appels; exit 1; }\n')
                (d / "certbot").write_text("""#!/bin/sh
echo "$*" >> appels
if [ "$TEST" = 2 ]; then
    echo "  Domains: a.invalid"
    [ "$1" != certonly ] || exit 1
else
    echo "  Domains: a.invalid b.invalid"
fi
if [ "$TEST" = 1 ]; then echo "  Expiry Date: (INVALID: TEST_CERT)"; fi
""")
                for f in ("sleep", "certbot"):
                    (d / f).chmod(0o700)
                script = Path(__file__).with_name("certbot.sh").read_text()
                script = script.replace("/etc/letsencrypt/live/rtkc/fullchain.pem", "chaine")
                env = dict(PATH=f"{t}:/usr/bin:/bin", TEST=str(test), ACME_STAGING=str(essai),
                           PUBLIC_API_NAME="a.invalid", PUBLIC_NTRIP_NAME="b.invalid", ACME_EMAIL="test@example.invalid")
                r = subprocess.run(["sh", "-c", script], env=env, cwd=d, capture_output=True, timeout=4)
                self.assertEqual(r.returncode, 1, r.stderr)
                appels = (d / "appels").read_text().splitlines()
                demandes = [a for a in appels if a.startswith("certonly ")]
                self.assertEqual(len(demandes), int(attendu))
                if test == 2:
                    self.assertEqual([a.split()[0] for a in appels], ["certificates", "certonly", "renew", "sleep"])
                    self.assertEqual(appels[-1], "sleep 3600")
                    self.assertNotIn("--force-renewal", demandes[0])
                elif attendu:
                    self.assertIn("--force-renewal", demandes[0])
                    self.assertNotIn("--staging", demandes[0])


if __name__ == "__main__":
    unittest.main()
