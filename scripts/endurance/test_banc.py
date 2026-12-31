# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercices déterministes. Aucun processus ni écoute réseau."""
import contextlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

import banc
import pile
from mesure import Flux, crc24q, verdict, alertes, derive_caster


def gps(tow):
    # MSM7 avec un satellite, un signal et une cellule mesurée.
    bits = f"{1077:012b}{7:012b}{tow:030b}" + "0" * 19
    bits += "1" + "0" * 63 + "1" + "0" * 31 + "1" + "0" * (36 + 80)
    bits += "0" * (-len(bits) % 8)
    trame = bytes([0xd3, 0, len(bits) // 8]) + int(bits, 2).to_bytes(len(bits) // 8, "big")
    return trame + crc24q(trame).to_bytes(3, "big")


class Banc(unittest.TestCase):
    def test_a_blanc(self):
        for args in ([], ["--a-blanc"]):
            with patch("socket.socket", side_effect=AssertionError), patch(
                    "subprocess.Popen", side_effect=AssertionError), contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(banc.main(args), 0)
            plan = json.loads(out.getvalue())
            self.assertEqual(plan["etat"], "a_blanc")
            self.assertEqual(plan["duree_s"], 604800)
            self.assertEqual(plan["releves"], 10080)
            self.assertEqual(plan["reconnexions"], 7)
            self.assertEqual(plan["adresse"], "127.0.0.1")

    def test_pas_de_raccourci(self):
        for args in (["--duree", "1"], ["--lancer", "dir"], ["--a-blanc", "--lancer-7-jours", "dir"]):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                banc.main(args)
        with patch("socket.if_nameindex", return_value=[(1, "lo"), (2, "eth0")]), self.assertRaises(RuntimeError):
            banc.verifier_reseau()

    def test_pile_simulee(self):
        def reponse(route, donnees, *args):
            return dict(token="test", password="test", source_credentials={"password": "test"})

        with (tempfile.TemporaryDirectory() as d,
              patch("os.access", return_value=True),
              patch("socket.socket") as socket,
              patch("ssl.create_default_context") as tls,
              patch("subprocess.Popen", side_effect=AssertionError),
              patch("pile.sain", return_value=True),
              patch("pile.api", side_effect=reponse) as api):
            p = pile.Pile(Path(d))
            p.commande = Mock(return_value="MH_POLLER=/bin/mh-poller\0")
            p.lancer = Mock()
            p.sql = Mock(side_effect=[1, {"qc": dict.fromkeys(pile.BASES, {"epoques": 1})}])
            p.demarrer()
            self.assertEqual(set(p.comptes), {"END1", "END2", "NEAR"})
            self.assertEqual(api.call_args.args[1], {"reserve_all": True})
            self.assertEqual({a.args[0] for a in p.lancer.call_args_list},
                             {"postgres", "caster", "hub", "qc", "END1", "END2"})
            self.assertIn("@127.0.0.1:", p.env["DATABASE_URL"])
            self.assertTrue(p.env["HUB_BIND"].startswith("127.0.0.1:"))
            self.assertEqual(p.env["CASTER_HOST"], "127.0.0.1")
            self.assertTrue(p.env["NTRIP_SERVICE_PASSWORD"])
            self.assertEqual(tls.call_args.kwargs["cafile"], str(Path(d) / "cert.pem"))
            liaisons = socket.return_value.__enter__.return_value.bind.call_args_list
            self.assertEqual(len(liaisons), 5)
            self.assertTrue(all(c.args[0][0] == "127.0.0.1" for c in liaisons))

    def test_fragmentation_crc_et_semaine(self):
        self.assertEqual(crc24q(b"123456789"), 0xcde703)
        flux = Flux(0)
        avant, apres = gps(604799000), gps(0)
        mauvais = avant[:-1] + bytes([avant[-1] ^ 1])
        flux.lire(avant[:4], 0, 0)
        flux.lire(avant[4:] + avant, 1, 604799010)
        flux.lire(mauvais + apres, 2, 20)
        m = flux.relever(3)
        self.assertEqual((m["trames"], m["epoques"], m["crc"]), (3, 2, 1))
        self.assertEqual(m["p99_ms"], 20)
        self.assertEqual(m["trou_s"], 1)
        self.assertEqual(flux.relever(12)["trou_s"], 10)

    def test_une_minute_avec_rejeu(self):
        flux = Flux(0)
        # 20 groupes de trois messages dont l'un répète une époque déjà passée.
        for seconde in range(3, 61, 3):
            t = seconde * 1000
            flux.lire(gps(t - 1000) + gps(t) + gps(t - 1000), seconde, t)
        r = flux.relever(60)
        ok = dict(epoques=60, p99_ms=400, trou_s=1, crc=0)
        qc = dict(END1=ok, END2=ok)
        self.assertEqual(alertes(dict(END1=ok, END2=ok, NEAR=r), qc), ["flux NEAR"])
        self.assertEqual((r["trames"], r["epoques"], r["trou_s"], r["crc"]), (60, 40, 3, 0))

    def test_retour_arriere_entre_fenetres(self):
        flux = Flux(0)
        flux.lire(gps(3000), 3, 3000)
        flux.relever(3)
        flux.lire(gps(2000) + gps(3000), 9, 9000)
        self.assertEqual(flux.relever(9)["epoques"], 0)
        self.assertEqual(flux.dernier, 3)
        flux.lire(gps(10000), 10, 10000)
        self.assertEqual(flux.relever(10)["trou_s"], 7)

    def test_heure_hors_semaine(self):
        flux = Flux(0)
        flux.lire(gps(604800000), 1, 0)
        self.assertEqual(flux.relever(1)["epoques"], 0)

    def test_fenetre_invalide(self):
        r = {"epoques": 60, "p99_ms": 400, "trou_s": 1, "crc": 0}
        qc = {"END1": {"epoques": 60, "crc": 0}, "END2": {"epoques": 60, "crc": 0}}
        rovers = dict.fromkeys(("END1", "END2", "NEAR"), r)
        self.assertFalse(alertes(rovers, qc))
        for anomalie in ({"epoques": 1}, {"crc": 1}, {"trou_s": 7}, {"p99_ms": 2100}):
            self.assertTrue(alertes(dict(rovers, NEAR={**r, **anomalie}), qc))
        self.assertTrue(alertes(rovers, {}))
        self.assertTrue(alertes(rovers, dict(qc, END1={"epoques": 0, "crc": 0})))

    def test_une_semaine_entiere_exigee(self):
        self.assertEqual(verdict(604800, 10080, 7, 0), "reussi")
        for cas in [(604799, 10080, 7, 0), (604800, 10079, 7, 0),
                    (604800, 10080, 6, 0), (604800, 10080, 7, 1)]:
            self.assertNotEqual(verdict(*cas), "reussi")

    def test_derives(self):
        depart = {"rss_octets": 10000000, "fd": 20}
        self.assertFalse(derive_caster([depart] * 120)[1])
        for ecart in ({"rss_octets": 90000000}, {"fd": 72}):
            self.assertTrue(derive_caster([depart] * 60 + [{**depart, **ecart}] * 60)[1])


if __name__ == "__main__":
    unittest.main()
