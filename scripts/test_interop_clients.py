# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérification hors ligne du banc NTRIP avec la seule bibliothèque standard."""
import os
from pathlib import Path
import runpy
import socket
import subprocess
import sys
import unittest
from unittest.mock import Mock, patch


banc = runpy.run_path(str(Path(__file__).with_name("interop-clients.py")))


class Interop(unittest.TestCase):
    def test_construction(self):
        executable = Path(sys.executable).resolve()
        with patch.dict(os.environ, {"E2E_CASTER": ""}), patch.object(subprocess, "check_output",
                   return_value=str(executable) + "\n") as construire, patch.object(subprocess, "run"):
            self.assertEqual(banc["construire"](), executable)
            self.assertEqual(Path(construire.call_args.args[0][-1]), banc["ROOT"] / "scripts" / "caster-c23.sh")
        with patch.dict(os.environ, {"E2E_CASTER": str(executable)}), patch.object(subprocess, "check_output") as appel:
            self.assertEqual(banc["construire"](), executable)
            appel.assert_not_called()

    def test_gga_sans_nouvelles_observations(self):
        # Une paire déjà en attente ne doit pas valider la reprise après la seconde GGA.
        with patch.object(socket, "create_connection") as ouvrir:
            sock = ouvrir.return_value
            sock.__enter__.return_value = sock
            sock.recv.side_effect = [b"ICY 200 OK\r\n\r\n" + banc["RTCM"], b"", b""]
            donnees = banc["client"](12345, b"GET /TEST HTTP/1.0\r\n\r\n", gga_s=0.01)
            self.assertNotIn(banc["RTCM"], donnees)
            self.assertEqual([x.args[0] for x in sock.sendall.call_args_list[1:]], [banc["gga"]()] * 2)

    def test_curl(self):
        table = b"STR;TEST;TEST;RTCM 3.3\r\nENDSOURCETABLE\r\n"
        v1 = b"SOURCETABLE 200 OK\r\n\r\n" + table
        v2 = b"HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n" + table
        with patch("shutil.which", return_value="/usr/bin/curl"), patch.object(subprocess, "run") as lancer:
            r = lancer.return_value
            r.returncode = 0
            r.stdout = v1
            self.assertIn("SOURCETABLE 200 OK", banc["curl"](12345, 1))
            self.assertIn("NTRIP interop", lancer.call_args.args[0])
            r.stdout = v2
            with self.assertRaises(SystemExit):
                banc["curl"](12345, 1)
            self.assertIn("HTTP/1.1 200 OK", banc["curl"](12345, 2))
            r.stdout = v2.replace(b"STR;TEST;", b"STR;AUTRE;")
            with self.assertRaises(SystemExit):
                banc["curl"](12345, 2)
            r.stdout, r.returncode = v2, 1
            with self.assertRaises(SystemExit):
                banc["curl"](12345, 2)

    def test_trames_emises(self):
        stop = Mock()
        stop.is_set.side_effect = [False, True]
        with patch.object(socket, "create_connection") as ouvrir:
            sock = ouvrir.return_value
            sock.recv.return_value = b"ICY 200 OK\r\n\r\n"
            banc["source"](12345, stop)
            self.assertEqual(ouvrir.call_args.args[0], ("127.0.0.1", 12345))
            donnees = sock.sendall.call_args.args[0]
        for type_rtcm, longueur in [(1005, 19), (1077, 36)]:
            self.assertEqual(donnees[:3], b"\xd3" + longueur.to_bytes(2, "big"))
            trame, donnees = donnees[:longueur + 6], donnees[longueur + 6:]
            self.assertEqual(int.from_bytes(trame[3:5], "big") >> 4, type_rtcm)
            crc = 0
            for octet in trame:
                crc ^= octet << 16
                for _ in range(8):
                    crc <<= 1
                    if crc & 0x1000000:
                        crc ^= 0x1864CFB
            self.assertEqual(crc, 0)
        self.assertEqual(donnees, b"")


if __name__ == "__main__":
    unittest.main()
