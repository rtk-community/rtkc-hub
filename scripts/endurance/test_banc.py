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
from mesure import (Flux, crc24q, verdict, alertes, derive_caster, compter_absentes, conclure,
                    DUREE, MINUTES, ROVERS, REPRISES, ABSENTES_MAX, REPRISE_MAX_S, AGE_MAX_MS)


def gps(tow):
    # MSM7 avec un satellite, un signal et une cellule mesurée.
    bits = f"{1077:012b}{7:012b}{tow:030b}" + "0" * 19
    bits += "1" + "0" * 63 + "1" + "0" * 31 + "1" + "0" * (36 + 80)
    bits += "0" * (-len(bits) % 8)
    trame = bytes([0xd3, 0, len(bits) // 8]) + int(bits, 2).to_bytes(len(bits) // 8, "big")
    return trame + crc24q(trame).to_bytes(3, "big")


def bilan():
    return dict(minutes=MINUTES, duree_s=DUREE, epoques=dict.fromkeys(ROVERS, DUREE),
                rotations=[dict(minute=m, absentes=0, delai_s=1) for m in REPRISES],
                lacunes_gps=dict.fromkeys(ROVERS, 0), reprises=len(REPRISES), incidents=0)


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

    def test_premiere_correction_distincte_de_la_reprise(self):
        flux = Flux(100)
        t = gps(1000)
        flux.lire(t[:-1] + bytes([t[-1] ^ 1]) + t[:7], 100.5, 500)
        self.assertIsNone(flux.premiere_correction_s)
        flux.lire(t[7:] + t, 101.25, 1250)
        self.assertEqual(flux.premiere_correction_s, 1.25)
        flux.relever(102)
        flux.depuis_fermeture(REPRISES[0], 102, 2000)
        flux.lire(t + gps(3000), 103, 3000)
        self.assertEqual(flux.retour["delai_s"], 1)
        self.assertEqual(flux.premiere_correction_s, 1.25)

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
        self.assertEqual(verdict(604800, 10080, 7, 0, dict.fromkeys(ROVERS, 0)), "reussi")
        for cas in [(604799, 10080, 7, 0), (604800, 10079, 7, 0),
                    (604800, 10080, 6, 0), (604800, 10080, 7, 1)]:
            self.assertNotEqual(verdict(*cas, dict.fromkeys(ROVERS, 0)), "reussi")

    def test_budget_absolu_par_rover(self):
        self.assertEqual(ABSENTES_MAX, 60)
        for rover in ROVERS:
            for n, attendu in ((60, "reussi"), (61, "echec")):
                b = bilan()
                b["epoques"][rover] -= n
                compter_absentes(b)
                self.assertEqual(b["absentes"][rover], n)
                self.assertEqual(verdict(DUREE, MINUTES, len(REPRISES), 0, b["absentes"]), attendu)
        self.assertEqual(verdict(DUREE, MINUTES, len(REPRISES), 0, {}), "incomplet")

    def test_aucun_credit_hors_rotation(self):
        for rover in ROVERS:
            b = bilan()
            conclure(b)
            self.assertEqual(b["etat"], "reussi")
            b["epoques"][rover] -= 1
            conclure(b)
            self.assertEqual(b["absentes_hors_rotation"][rover], 1)
            self.assertEqual(b["etat"], "echec")

    def test_absences_durant_les_seules_rotations(self):
        b = bilan()
        for r in b["rotations"]:
            r.update(absentes=3, delai_s=REPRISE_MAX_S)
        b["epoques"]["END2"] -= 21
        b["lacunes_gps"]["END2"] = 21
        conclure(b)
        self.assertEqual(b["absentes_rotation"], {"END1": 0, "END2": 21, "NEAR": 0})
        self.assertEqual(b["etat"], "reussi")
        b["rotations"][0]["delai_s"] += .001
        conclure(b)
        self.assertEqual(b["etat"], "echec")
        self.assertEqual(b["absentes_hors_rotation"]["END2"], 3)

    def test_un_trou_cache_par_un_excedent_reste_observe(self):
        b = bilan()
        b["lacunes_gps"]["NEAR"] = 1
        conclure(b)
        self.assertEqual(b["etat"], "echec")
        self.assertEqual(b["absentes_hors_rotation"]["NEAR"], 1)

    def test_une_absence_avant_fermeture_ne_passe_pas_en_rotation(self):
        f = Flux(0)
        f.lire(gps(604798000), 0, 604798000)
        f.depuis_fermeture(REPRISES[0], 1.5, 604799500)
        f.lire(gps(604798000), 1.8, 604799800)
        self.assertIsNone(f.retour)
        f.lire(gps(2000) + gps(3000), 5, 3000)
        self.assertEqual(f.lacunes, 3)
        self.assertEqual(f.retour["absentes"], 2)
        self.assertEqual(f.retour["delai_s"], 3.5)

    def test_minute_tardive_sans_absence(self):
        f = Flux(0)
        for i in range(60):
            f.lire(gps(1000 * i), i + 1, 1000 * i + (AGE_MAX_MS + 1 if i == 30 else 0))
        releve = f.relever(60)
        self.assertEqual(releve["epoques"], 60)
        self.assertTrue(alertes(dict.fromkeys(ROVERS, releve),
                                dict.fromkeys(pile.BASES, {"epoques": 60, "crc": 0})))
        b = bilan()
        b.update(minutes=1, epoques=dict.fromkeys(ROVERS, 60), incidents=1)
        compter_absentes(b)
        self.assertEqual(b["absentes"], dict.fromkeys(ROVERS, 0))

    def test_reprises_non_prouvees(self):
        b = bilan()
        b["rotations"][-1] = b["rotations"][0]
        conclure(b)
        self.assertEqual(b["etat"], "echec")

    def test_derives(self):
        depart = {"rss_octets": 10000000, "fd": 20}
        self.assertFalse(derive_caster([depart] * 120)[1])
        for ecart in ({"rss_octets": 90000000}, {"fd": 72}):
            self.assertTrue(derive_caster([depart] * 60 + [{**depart, **ecart}] * 60)[1])


if __name__ == "__main__":
    unittest.main()
