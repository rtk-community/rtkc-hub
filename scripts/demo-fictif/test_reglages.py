# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrat du lanceur sur la boucle locale, sans lancer Docker."""
import json
import re
import threading
import unittest
from contextlib import redirect_stderr
from http.client import HTTPConnection
from http.server import ThreadingHTTPServer
from io import StringIO

import lancer


class Reglages(unittest.TestCase):
    def test_lancement(self):
        self.assertEqual(lancer.options([]), (6, 3))
        for b, r in [(6, 0), (50, 200), (18, 19)]:
            self.assertEqual(lancer.options(["--bases", str(b), "--rovers", str(r)]), (b, r))
        for argument, texte in [("--bases", "5"), ("--bases", "51"), ("--rovers", "-1"),
                                 ("--rovers", "201"), ("--bases", "6.0"), ("--rovers", "abc")]:
            with self.subTest(texte=texte), self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                lancer.options([argument, texte])

    def setUp(self):
        serveur = ThreadingHTTPServer(("127.0.0.1", 0), lancer.Vue)
        self.addCleanup(serveur.server_close)
        self.etat = serveur.etat = lancer.Etat((6, 3))
        self.ancien = {"ages": {"FICTIF-R1": 0}, "rovers": [10] * 3, "banc": {}}
        self.etat.publier((6, 3), self.ancien)
        self.port = serveur.server_port
        self.hote = f"127.0.0.1:{self.port}"
        threading.Thread(target=serveur.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True).start()
        self.addCleanup(serveur.shutdown)
        page = self.requete("GET", "/", 200)
        jeton = re.search(rb'name="session" content="([^"]+)"', page)[1].decode()
        self.assertGreater(len(jeton), 30)
        self.entetes = {"Content-Type": "application/json", "Origin": "http://" + self.hote,
                        "X-Session": jeton}

    def requete(self, methode, chemin, attendu, corps=None, entetes=None):
        c = HTTPConnection("127.0.0.1", self.port, timeout=3)
        try:
            c.request(methode, chemin, corps, entetes or {})
            r = c.getresponse()
            self.assertEqual(r.status, attendu)
            self.assertIsNone(r.getheader("Access-Control-Allow-Origin"))
            return r.read()
        finally:
            c.close()

    def lire(self):
        return json.loads(self.requete("GET", "/etat", 200))

    def test_refus_sans_changement(self):
        for b, r in [(5, 0), (51, 0), (6, -1), (6, 201), ("6", 3), (6, "3"),
                     (6.0, 3), (6, 3.2), (6, True), (6, None), (6, [])]:
            with self.subTest(b=b, r=r):
                self.requete("POST", "/reglages", 400, json.dumps({"bases": b, "rovers": r}), self.entetes)
        for corps in ["", "[]", "{}", "{", '{"bases":6}', '{"bases":6,"rovers":0,"texte":"x"}',
                      '{"bases":6,"bases":8,"rovers":3}', '{"bases":6,"rovers":0}' + " " * 128]:
            self.requete("POST", "/reglages", 400, corps, self.entetes)
        corps = '{"bases":50,"rovers":200}'
        for cle, valeur in [("Host", "localhost"), ("Origin", "http://autre.invalid"),
                            ("Origin", "null"), ("Origin", None), ("X-Session", "absent"),
                            ("X-Session", None), ("Content-Type", "text/plain")]:
            entetes = self.entetes.copy()
            if valeur is None:
                del entetes[cle]
            else:
                entetes[cle] = valeur
            self.requete("POST", "/reglages", 403 if cle != "Content-Type" else 400, corps, entetes)
        self.requete("POST", "/autre", 404, corps, self.entetes)
        self.requete("GET", "/", 403, entetes={"Host": "localhost"})
        self.assertFalse(self.etat.relancer.is_set())
        self.assertEqual(self.lire()["releve"], self.ancien)

    def test_changement_et_releve_retardataire(self):
        self.requete("POST", "/reglages", 200, '{"bases":6,"rovers":3}', self.entetes)
        self.assertFalse(self.etat.relancer.is_set())
        for taille in ((50, 200), (6, 0), (6, 3)):
            b, r = taille
            self.requete("POST", "/reglages", 202, json.dumps(dict(bases=b, rovers=r)), self.entetes)
            self.assertTrue(self.etat.relancer.is_set())
            self.requete("POST", "/reglages", 409, '{"bases":7,"rovers":1}', self.entetes)
            self.etat.publier((7, 1), self.ancien)
            self.assertEqual(self.lire(), dict(bases=b, rovers=r, actualisation=True, releve=None))
            self.etat.relancer.clear()
            nouveau = {"ages": {"FICTIF-R1": 0}, "rovers": [12] * r, "banc": {}}
            self.etat.publier(taille, nouveau)
            self.assertEqual(self.lire(), dict(bases=b, rovers=r, actualisation=False, releve=nouveau))


if __name__ == "__main__":
    unittest.main()
