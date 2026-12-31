"""Essais de rtkc_rover : faux hub HTTP et faux caster NTRIP locaux, aucun réseau externe."""

import json
import socket
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from unittest.mock import Mock, patch

import rtkc_rover as mr

ENVELOPPE = {"api_version": "1.0", "hub_instance_id": "11111111-1111-4111-8111-111111111111",
             "time_scale": "UTC", "observed_at_utc": "2026-11-03T10:00:00.000Z", "stale_after_s": 60}
BASE = {"mountpoint": "CT01", "network": "local", "kind": "real",
        "approx": {"lat": 45.12, "lon": 3.45, "precision_deg": 0.01}, "state": "active",
        "health": "good", "fresh": True, "age_s": 0.4, "systems": ["GPS"], "signals": ["L1"],
        "messages": [1005, 1077], "reference_generation": 1, "position_verdict": "stable",
        "served_by_near": True}


class FauxHub(BaseHTTPRequestHandler):
    """Réponses calquées sur openapi-rover-v1.yaml. L'état partagé est dans la classe."""
    vus = []
    appels_events = 0

    def log_message(self, *a):
        pass

    def _json(self, code, corps, extra=None):
        data = json.dumps(corps).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def _corps(self):
        n = int(self.headers.get("Content-Length") or 0)
        return json.loads(self.rfile.read(n)) if n else None

    def do_GET(self):
        FauxHub.vus.append(("GET", self.path, dict(self.headers), None))
        chemin = self.path.split("?")[0]
        if chemin == "/api/v1/rover/bases":
            if "after=" in self.path:
                return self._json(200, dict(ENVELOPPE, bases=[dict(BASE, mountpoint="CT02")], next=None))
            return self._json(200, dict(ENVELOPPE, bases=[BASE], next="CT01"))
        if chemin == "/api/v1/rover/bases/INCONNUE":
            return self._json(404, {"error": "base inconnue", "code": "mountpoint_unknown",
                                    "retryable": False, "retry_after_s": None, "request_id": "req-1"})
        if chemin == "/api/v1/rover/advice":
            return self._json(200, dict(ENVELOPPE, recommended={
                "mountpoint": "NEAR", "resolves_to": "CT01", "baseline_km": 4.2, "kind": "near"},
                alternatives=[], reasons=["nearest_healthy"], warnings=[]))
        if chemin == "/api/v1/rover/events":
            FauxHub.appels_events += 1
            if FauxHub.appels_events == 1:
                return self._json(429, {"error": "quota", "code": "quota_exceeded", "retryable": True,
                                        "retry_after_s": 7, "request_id": "req-2"}, {"Retry-After": "7"})
            apres = int(self.path.split("after=")[1].split("&")[0])
            evs = [] if apres >= 2 else [
                {"seq": 1, "at_utc": "2026-11-03T10:00:00.000Z", "type": "base_degraded",
                 "severity": "warning", "session_id": "s-1", "mountpoint": "CT01", "message": "x"},
                {"seq": 2, "at_utc": "2026-11-03T10:00:05.000Z", "type": "base_restored",
                 "severity": "info", "session_id": "s-1", "mountpoint": "CT01", "message": "y"}]
            return self._json(200, dict(ENVELOPPE, device_id="DEV", oldest_available_seq=1,
                                        last_seq=2, retention_days=7, events=evs))
        if chemin == "/api/v1/rover/rinex/J1/files/obs.rnx":
            data = b"RINEX 3.04\n"
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            return self.wfile.write(data)
        return self._json(404, {"error": "?", "code": "not_found", "retryable": False,
                                "retry_after_s": None, "request_id": "r"})

    def do_POST(self):
        corps = self._corps()
        FauxHub.vus.append(("POST", self.path, dict(self.headers), corps))
        if self.path == "/api/v1/rover/advice":
            r = dict(ENVELOPPE, recommended=None, alternatives=[], reasons=[], warnings=["zone_split"])
            if corps and "zone" in corps:
                r["zone"] = {"max_baseline_km": 12.0, "bases_used": ["CT01"]}
                r["zone_area_km2"] = 3.1
            return self._json(200, r)
        if self.path == "/api/v1/rover/ws-ticket":
            return self._json(200, {"ticket": "T" * 32, "expires_in_s": 30,
                                    "subprotocol": "ntrip.v2.rtkc"})
        if self.path == "/api/v1/rover/devices":
            return self._json(201, {"id": "abcdefghijkl", "name": corps.get("name", ""),
                                    "scopes": ["session:read"], "token": "rv1.abcdefghijkl.FAUX",
                                    "ntrip": {"user": "rv-x", "password": "faux", "note": ""}, "note": ""})
        if self.path == "/api/v1/rover/rinex":
            return self._json(202, {"job_id": "J1", "state": "queued", "mountpoint": "CT01",
                                    "from_utc": corps["from_utc"], "to_utc": corps["to_utc"],
                                    "interval_s": 1, "systems": ["GPS"], "error": None,
                                    "created_at_utc": "2026-11-03T10:00:00.000Z",
                                    "finished_at_utc": None, "poll_after_s": 10})
        return self._json(404, {"error": "?", "code": "not_found", "retryable": False,
                                "retry_after_s": None, "request_id": "r"})

    def do_DELETE(self):
        FauxHub.vus.append(("DELETE", self.path, dict(self.headers), None))
        self._json(200, {"id": self.path.rsplit("/", 1)[1], "revoked": True})


class TestClientREST(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = HTTPServer(("127.0.0.1", 0), FauxHub)
        threading.Thread(target=cls.srv.serve_forever, daemon=True).start()
        cls.url = "http://127.0.0.1:%d" % cls.srv.server_port

    @classmethod
    def tearDownClass(cls):
        cls.srv.shutdown()
        cls.srv.server_close()

    def setUp(self):
        FauxHub.vus.clear()
        FauxHub.appels_events = 0
        self.dormi = []
        self.c = mr.RoverClient(self.url, token="rv1.abcdefghijkl.FAUX", sleep=self.dormi.append)

    def test_http_clair_refuse_hors_boucle_locale(self):
        with self.assertRaises(ValueError):
            mr.RoverClient("http://hub.example.org")
        mr.RoverClient("http://hub.example.org", allow_http=True)

    def test_bases_pagination_et_jeton_en_en_tete(self):
        p = self.c.bases(bbox=(2.5, 44.5, 4.0, 45.5))
        self.assertEqual(p["bases"][0]["mountpoint"], "CT01")
        self.assertIn("bbox=2.5%2C44.5%2C4.0%2C45.5", FauxHub.vus[0][1])
        self.assertEqual(FauxHub.vus[0][2]["Authorization"], "Bearer rv1.abcdefghijkl.FAUX")
        self.assertNotIn("rv1.", FauxHub.vus[0][1])
        self.assertEqual([b["mountpoint"] for b in self.c.bases_all()], ["CT01", "CT02"])

    def test_advice_point_et_zone(self):
        r = self.c.advice(45.12, 3.45)
        self.assertEqual(r["recommended"]["resolves_to"], "CT01")
        r = self.c.advice_zone([(3.0, 45.0), (3.2, 45.0), (3.2, 45.1)])
        self.assertEqual(r["zone_area_km2"], 3.1)
        corps = FauxHub.vus[-1][3]
        self.assertEqual(corps["zone"]["coordinates"][0][0], corps["zone"]["coordinates"][0][-1])
        self.c.advice_post(45.0, 3.0)
        self.assertEqual(FauxHub.vus[-1][3], {"lat": 45.0, "lon": 3.0})

    def test_events_429_puis_succes(self):
        evs = []
        for ev in self.c.events_iter(stop=lambda: len(evs) >= 2):
            evs.append(ev["seq"])
        self.assertEqual(evs, [1, 2])
        self.assertEqual(self.dormi[0], 7)          # retry_after_s respecté tel quel
        self.assertIn("after=0", FauxHub.vus[0][1])
        self.assertIn("after=0", FauxHub.vus[1][1])

    def test_erreur_json_devient_rtkc_error(self):
        with self.assertRaises(mr.RtkcError) as cm:
            self.c.base("INCONNUE")
        e = cm.exception
        self.assertEqual((e.status, e.code, e.retryable, e.retry_after_s, e.request_id),
                         (404, "mountpoint_unknown", False, None, "req-1"))

    def test_devices_ticket_rinex(self):
        d = self.c.device_create("tracteur")
        self.assertTrue(d["token"].startswith("rv1."))
        self.assertEqual(FauxHub.vus[-1][3], {"name": "tracteur"})
        self.assertTrue(self.c.device_revoke("abc")["revoked"])
        self.assertEqual(self.c.ws_ticket()["expires_in_s"], 30)
        j = self.c.rinex_create("CT01", "2026-11-02T07:30:00Z", "2026-11-02T08:30:00Z", systems=["GPS"])
        self.assertEqual(j["job_id"], "J1")
        self.assertEqual(len(FauxHub.vus[-1][2]["Idempotency-Key"]), 36)
        self.assertEqual(self.c.rinex_download("J1", "obs.rnx"), b"RINEX 3.04\n")


class TestAttenteRinex(unittest.TestCase):
    def setUp(self):
        self.temps = 0
        self.pauses = []
        horloge = patch.object(mr.time, "monotonic", lambda: self.temps)
        horloge.start()
        self.addCleanup(horloge.stop)
        self.client = mr.RoverClient("https://hub.example.org", sleep=self.dormir)

    def dormir(self, secondes):
        self.pauses.append(secondes)
        self.temps += secondes

    def test_attente_bornee_sans_nouvelle_requete(self):
        for limite in (0, 0.25, 10):
            with self.subTest(limite=limite):
                self.pauses.clear()
                self.client.rinex_status = Mock(return_value={"state": "queued", "poll_after_s": 10})
                with self.assertRaises(mr.RtkcError) as cm:
                    self.client.rinex_wait("J1", max_wait_s=limite)
                self.assertEqual(cm.exception.code, "timeout")
                self.assertTrue(cm.exception.retryable)
                self.assertEqual(self.pauses, [limite] if limite else [])
                self.client.rinex_status.assert_called_once_with("J1")

    def test_delai_nan_refuse_sans_requete(self):
        self.client.rinex_status = Mock(return_value={"state": "done"})
        with self.assertRaises(ValueError):
            self.client.rinex_wait("J1", max_wait_s=float("nan"))
        self.client.rinex_status.assert_not_called()

    def test_reveil_tardif(self):
        self.client.rinex_status = Mock(return_value={"state": "running", "poll_after_s": 2})
        self.client._sleep = lambda secondes: self.dormir(secondes + 5)
        with self.assertRaises(mr.RtkcError):
            self.client.rinex_wait("J1", max_wait_s=4)
        self.client.rinex_status.assert_called_once_with("J1")

    def test_cadence_et_etats_finaux(self):
        for etat in ("done", "partial", "failed"):
            with self.subTest(etat=etat):
                self.pauses.clear()
                fin = {"state": etat}
                self.client.rinex_status = Mock(side_effect=[
                    {"state": "queued", "poll_after_s": 3}, {"state": "running"}, fin])
                self.assertIs(self.client.rinex_wait("J1", max_wait_s=15), fin)
                self.assertEqual(self.pauses, [3, 10])

    def test_resultat_immediat_sans_attente(self):
        fin = {"state": "done"}
        self.client.rinex_status = Mock(return_value=fin)
        self.assertIs(self.client.rinex_wait("J1", max_wait_s=0), fin)
        self.assertEqual(self.pauses, [])


# ---------------------------------------------------------------------------------------------

def trame(type_msg, charge=b"\x01\x02\x03\x04"):
    """Trame RTCM 3 valide : D3, longueur, 12 bits de type, charge utile, CRC24Q."""
    corps = bytes([(type_msg >> 4) & 0xFF, (type_msg & 0x0F) << 4]) + charge
    ent = bytes([0xD3, (len(corps) >> 8) & 0x03, len(corps) & 0xFF])
    t = ent + corps
    return t + mr.crc24q(t).to_bytes(3, "big")


def chunk(data):
    return ("%x\r\n" % len(data)).encode() + data + b"\r\n"


class FauxCaster(threading.Thread):
    """Caster NTRIP v2 minimal : lit la requête et la GGA, envoie 2 trames valides + 1 corrompue en chunked."""

    def __init__(self, reponse_entetes=None):
        super().__init__(daemon=True)
        self.s = socket.socket()
        self.s.bind(("127.0.0.1", 0))
        self.s.listen(1)
        self.port = self.s.getsockname()[1]
        self.requete = b""
        self.gga = b""
        self.entetes = reponse_entetes

    def run(self):
        c, _ = self.s.accept()
        c.settimeout(5)
        while b"\r\n\r\n" not in self.requete:
            self.requete += c.recv(4096)
        if self.entetes:
            c.sendall(self.entetes)
            c.close()
            self.s.close()
            return
        c.sendall(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
                  b"Transfer-Encoding: chunked\r\n\r\n")
        t1, t2 = trame(1005), trame(1077, b"\xaa" * 30)
        mauvaise = bytearray(trame(1087))
        mauvaise[-1] ^= 0xFF                              # CRC faux
        flux = t1 + bytes(mauvaise) + t2
        c.sendall(chunk(flux[:5]) + chunk(flux[5:20]))    # découpage au milieu des trames
        c.sendall(chunk(flux[20:]))
        try:
            self.gga = c.recv(4096)                       # la GGA envoyée par le rover
        except OSError:
            pass
        c.sendall(b"0\r\n\r\n")
        c.close()
        self.s.close()


class TestNtrip(unittest.TestCase):
    def test_deux_trames_valides_une_corrompue_et_gga(self):
        caster = FauxCaster()
        caster.start()
        gga = mr.gga_sentence(45.12, 3.45, 420.0)
        recues = []
        with self.assertRaises(mr.RtkcError) as cm:
            for f in mr.ntrip_stream("127.0.0.1", caster.port, "NEAR", user="rv-x", password="faux",
                                     gga=gga, idle_timeout_s=5):
                recues.append(f)
        self.assertEqual(cm.exception.code, "caster_closed")
        self.assertEqual([mr.msg_type(f) for f in recues], [1005, 1077])
        caster.join(5)
        req = caster.requete.decode()
        self.assertIn("GET /NEAR HTTP/1.1", req)
        self.assertIn("Ntrip-Version: Ntrip/2.0", req)
        self.assertIn("User-Agent: NTRIP rtkc-rover-py/1.0", req)
        self.assertIn("Authorization: Basic cnYteDpmYXV4", req)
        self.assertEqual(caster.gga.strip().decode(), gga)

    def test_401_et_table_des_sources(self):
        c = FauxCaster(b"HTTP/1.1 401 Unauthorized\r\n\r\n")
        c.start()
        with self.assertRaises(mr.RtkcError) as cm:
            next(mr.ntrip_stream("127.0.0.1", c.port, "X"))
        self.assertEqual((cm.exception.code, cm.exception.retryable), ("ntrip_unauthorized", False))
        c = FauxCaster(b"HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n")
        c.start()
        with self.assertRaises(mr.RtkcError) as cm:
            next(mr.ntrip_stream("127.0.0.1", c.port, "X"))
        self.assertEqual(cm.exception.code, "mountpoint_unknown")


class TestRepriseNtrip(unittest.TestCase):
    def test_reprise_apres_erreur_de_transport(self):
        attendu = trame(1077)
        reponse = b"HTTP/1.1 200 OK\r\n\r\n" + attendu
        for etape in ("requête", "en-têtes", "GGA"):
            with self.subTest(etape=etape):
                avant, apres = Mock(), Mock()
                avant.recv.return_value = apres.recv.return_value = reponse
                if etape == "requête":
                    avant.sendall.side_effect = BrokenPipeError()
                elif etape == "en-têtes":
                    avant.recv.side_effect = [b"HTTP/1.1 200 OK\r\n", socket.timeout()]
                else:
                    avant.sendall.side_effect = [None, ConnectionResetError()]
                attentes = []
                with patch.object(mr.socket, "create_connection", side_effect=[avant, apres]) as connexion, \
                     patch.object(mr.time, "monotonic", return_value=100.0):
                    flux = mr.ntrip_reconnecting("caster.example", 2101, "NEAR",
                                                gga=mr.gga_sentence(45.12, 3.45, 420.0),
                                                sleep=attentes.append)
                    try:
                        self.assertEqual(next(flux), attendu)
                    finally:
                        flux.close()
                self.assertEqual(attentes, [2.0])
                self.assertEqual(connexion.call_count, 2)
                avant.close.assert_called_once_with()
                apres.close.assert_called_once_with()

    def test_gga_immediate_des_le_demarrage(self):
        sock = Mock()
        sock.recv.return_value = b"HTTP/1.1 200 OK\r\n\r\n" + trame(1077)
        gga = mr.gga_sentence(45.12, 3.45, 420.0)
        with patch.object(mr.socket, "create_connection", return_value=sock), \
             patch.object(mr.time, "monotonic", return_value=0.25):
            flux = mr.ntrip_stream("caster.example", 2101, "NEAR", gga=gga)
            try:
                self.assertEqual(next(flux), trame(1077))
                sock.sendall.assert_called_with(gga.strip().encode("ascii") + b"\r\n")
            finally:
                flux.close()

    def test_dernier_morceau_avec_trame(self):
        sock = Mock()
        data = trame(1077)
        entetes = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        sock.recv.side_effect = [entetes + b"%x\r\n" % len(data) + data + b"\r\n0\r\n\r\n",
                                 AssertionError("lecture après la fin du flux")]
        with patch.object(mr.socket, "create_connection", return_value=sock):
            flux = mr.ntrip_stream("caster.example", 2101, "NEAR")
            self.assertEqual(next(flux), data)
            with self.assertRaises(mr.RtkcError) as erreur:
                next(flux)
            self.assertEqual(erreur.exception.code, "caster_closed")
            self.assertTrue(erreur.exception.retryable)
        sock.close.assert_called_once_with()

    def test_erreur_du_rappel_gga_reste_visible(self):
        sock = Mock()
        sock.recv.return_value = b"HTTP/1.1 200 OK\r\n\r\n"
        gga = Mock(side_effect=OSError("lecture du récepteur"))
        with patch.object(mr.socket, "create_connection", return_value=sock), \
             patch.object(mr.time, "monotonic", return_value=100.0):
            with self.assertRaisesRegex(OSError, "lecture du récepteur"):
                next(mr.ntrip_stream("caster.example", 2101, "NEAR", gga=gga))
        sock.close.assert_called_once_with()


class TestOutils(unittest.TestCase):
    def test_gga_somme_de_controle_et_champs(self):
        g = mr.gga_sentence(45.12, -3.45, 420.0, fix=4, sats=18)
        corps, cs = g[1:].split("*")
        x = 0
        for ch in corps.encode():
            x ^= ch
        self.assertEqual(cs, "%02X" % x)
        champs = corps.split(",")
        self.assertEqual(champs[2:6], ["4507.20000", "N", "00327.00000", "W"])
        self.assertEqual(champs[6:8], ["4", "18"])
        self.assertLessEqual(len(g), 120)

    def test_crc24q_et_msg_type(self):
        self.assertEqual(mr.crc24q(b"123456789"), 0xCDE703)    # vecteur de référence CRC-24Q
        self.assertEqual(mr.msg_type(trame(1077)), 1077)
        self.assertIsNone(mr.msg_type(b"\x00\x01"))

    def test_backoff_apres_une_longue_coupure(self):
        self.assertEqual(mr.backoff_delay(1024, cap=60.0, rng=lambda: 0.0), 30.0)
        self.assertEqual(mr.backoff_delay(10000, rng=lambda: 1.0), 300.0)

    def test_backoff(self):
        self.assertGreaterEqual(mr.backoff_delay(0), 2.0)
        self.assertLessEqual(mr.backoff_delay(20, rng=lambda: 1.0), 300.0)

    def test_type_rtcm_exige_une_charge_et_une_trame_complete(self):
        for charge in (b"", b"\x43"):
            entete = b"\xd3\x00" + bytes([len(charge)])
            corps = entete + charge
            courte = corps + mr.crc24q(corps).to_bytes(3, "big")
            with self.subTest(charge=len(charge)):
                self.assertIsNone(mr.msg_type(courte))
        minimale = trame(1077, b"")
        self.assertEqual(mr.msg_type(minimale), 1077)
        self.assertIsNone(mr.msg_type(minimale[:-1]))
        longue = trame(1127, bytes(1021))
        self.assertEqual(mr.msg_type(longue), 1127)
        self.assertIsNone(mr.msg_type(longue[:-1]))

    def test_tramage_fractionne_et_reprise_apres_crc_invalide(self):
        courte = b"\xd3\x00\x00"
        courte += mr.crc24q(courte).to_bytes(3, "big")
        fausse = bytearray(trame(1087))
        fausse[3] ^= 1
        valide = trame(1077, bytes(1021))
        tramage = mr._Tramage()
        self.assertEqual(list(tramage.push(b"bruit" + courte[:1])), [])
        self.assertEqual(list(tramage.push(courte[1:] + fausse + valide[:720])), [courte])
        self.assertEqual(list(tramage.push(valide[720:])), [valide])
        self.assertEqual(tramage.rejetees, 1)


if __name__ == "__main__":
    unittest.main()
