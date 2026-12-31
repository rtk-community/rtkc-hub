#!/usr/bin/env python3
"""Client de l'API des rovers du Hub de RTK Community (v1) et client NTRIP 2 avec GGA.

Bibliothèque standard seulement (Python 3.9 ou plus) : à copier tel quel dans une application, ou à
lancer en ligne de commande pour essayer un hub.

    python3 rtkc_rover.py --hub https://hub.example.org meta
    python3 rtkc_rover.py --hub https://hub.example.org bases --bbox 2.5,44.5,4.0,45.5
    python3 rtkc_rover.py --hub https://hub.example.org conseil 45.12 3.45
    python3 rtkc_rover.py --hub https://hub.example.org ntrip NEAR 45.12 3.45 --secondes 20
    RTKC_TOKEN=rv1.… python3 rtkc_rover.py --hub … session
    RTKC_TOKEN=rv1.… python3 rtkc_rover.py --hub … evenements
    RTKC_TOKEN=rv1.… python3 rtkc_rover.py --hub … rinex CT01 2026-11-02T07:30:00Z 2026-11-02T08:30:00Z

Le jeton d'appareil (`rv1.…`) et le mot de passe NTRIP se lisent dans l'environnement
(`RTKC_TOKEN`, `RTKC_NTRIP_PASSWORD`) : jamais sur la ligne de commande, jamais dans une
URL, jamais dans un journal. Contrat : docs/contrat-api-rover/ (R1 à R12) et
openapi-rover-v1.yaml.
"""
import argparse
import base64
import hashlib
import json
import os
import random
import socket
import ssl
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from datetime import datetime, timezone

USER_AGENT = "MonApplication/1.0 (rtkc_rover.py)"


class ErreurHub(Exception):
    """Erreur JSON du hub : {error, code, retryable, retry_after_s, request_id} (R12)."""

    def __init__(self, status, corps):
        self.status = status
        self.corps = corps if isinstance(corps, dict) else {}
        self.code = self.corps.get("code", "http_%d" % status)
        self.retryable = bool(self.corps.get("retryable", status >= 500))
        self.retry_after_s = self.corps.get("retry_after_s")
        self.request_id = self.corps.get("request_id")
        super().__init__("%d %s : %s" % (status, self.code, self.corps.get("error", "")))


class ClientRover:
    """Appels de l'API des rovers, avec la politique de reprise du contrat (R11, R12).

    - `retry_after_s` prime toujours (quota, saturation) ;
    - erreur `retryable` sans délai (500, 502, 503, réseau) : recul de 2 s doublé jusqu'à 300 s,
      avec gigue ;
    - `retryable: false` : on ne répète pas.
    """

    def __init__(self, hub, jeton=None, user_agent=USER_AGENT, delai_s=70, essais=6):
        self.hub = hub.rstrip("/")
        self.jeton = jeton
        self.user_agent = user_agent
        self.delai_s = delai_s
        self.essais = essais
        if urllib.parse.urlparse(self.hub).scheme != "https" and not self._local():
            raise ValueError("HTTPS exigé hors de la boucle locale (R12)")

    def _local(self):
        h = urllib.parse.urlparse(self.hub).hostname or ""
        return h in ("localhost", "127.0.0.1", "::1")

    def _une_requete(self, methode, chemin, query=None, corps=None, entetes=None, brut=False):
        url = self.hub + "/api/v1" + chemin
        if query:
            url += "?" + urllib.parse.urlencode({k: v for k, v in query.items() if v is not None})
        h = {"User-Agent": self.user_agent, "Accept": "application/json"}
        if self.jeton:
            # Le jeton ne voyage que dans Authorization, jamais dans l'URL.
            h["Authorization"] = "Bearer " + self.jeton
        data = None
        if corps is not None:
            if isinstance(corps, (bytes, bytearray)):
                data = bytes(corps)
                h["Content-Type"] = "application/octet-stream"
            else:
                data = json.dumps(corps).encode()
                h["Content-Type"] = "application/json"
        h.update(entetes or {})
        req = urllib.request.Request(url, data=data, headers=h, method=methode)
        try:
            with urllib.request.urlopen(req, timeout=self.delai_s) as r:
                contenu = r.read()
                return (contenu if brut else json.loads(contenu or b"null")), dict(r.headers)
        except urllib.error.HTTPError as e:
            try:
                c = json.loads(e.read() or b"{}")
            except ValueError:
                c = {}
            raise ErreurHub(e.code, c) from None

    def appel(self, methode, chemin, **kw):
        recul = 2.0
        for essai in range(1, self.essais + 1):
            try:
                return self._une_requete(methode, chemin, **kw)
            except ErreurHub as e:
                if not e.retryable or essai == self.essais:
                    raise
                attente = e.retry_after_s if e.retry_after_s is not None else recul * random.uniform(0.5, 1.0)
            except (urllib.error.URLError, socket.timeout, ConnectionError):
                if essai == self.essais:
                    raise
                attente = recul * random.uniform(0.5, 1.0)
            time.sleep(attente)
            recul = min(recul * 2, 300.0)
        raise RuntimeError("inaccessible")

    # --- Niveau public (anonyme) -------------------------------------------------------------

    def meta(self):
        """Version et services en marche (R1) : masquer ce qui n'est pas dans rover.features."""
        return self.appel("GET", "/meta")[0]

    def bases(self, bbox=None):
        """Bases publiques (R3), toutes pages ; bbox = (lon_min, lat_min, lon_max, lat_max)."""
        apres = None
        while True:
            q = {"after": apres}
            if bbox:
                q["bbox"] = ",".join(str(v) for v in bbox)
            page = self.appel("GET", "/rover/bases", query=q)[0]
            for b in page.get("bases", []):
                yield b
            apres = page.get("next")
            if not apres:
                return

    def conseil(self, lat, lon):
        """Base conseillée pour un point (R4) ; la position n'est ni gardée ni journalisée."""
        return self.appel("GET", "/rover/advice", query={"lat": lat, "lon": lon})[0]

    def conseil_zone(self, sommets_lon_lat):
        """Base(s) conseillée(s) pour une zone de mission (polygone, 3 à 200 sommets [lon, lat])."""
        anneau = list(sommets_lon_lat)
        if anneau[0] != anneau[-1]:
            anneau.append(anneau[0])
        return self.appel("POST", "/rover/advice", corps={"zone": {"type": "Polygon", "coordinates": [anneau]}})[0]

    def ticket_websocket(self):
        """Ticket de 30 s pour la passerelle WebSocket (navigateur) : wss://…/api/v1/rover/ntrip/<mp>?ticket=…"""
        return self.appel("POST", "/rover/ws-ticket")[0]

    # --- Niveau appareil (jeton rv1.…) -------------------------------------------------------

    def session(self):
        """Ma session vue du hub (R6) : base servie, âge des corrections ; jamais la position."""
        return self.appel("GET", "/rover/session")[0]

    def evenements(self, apres=0, attente_s=30):
        """Événements de l'appareil en lecture longue (R7), sans fin ; rend (seq, événement).

        Garder `seq` du dernier événement traité pour reprendre après un redémarrage.
        """
        instance = None
        while True:
            try:
                r = self.appel("GET", "/rover/events", query={"after": apres, "wait_s": attente_s})[0]
            except ErreurHub as e:
                c = e.corps
                if e.code == "events_expired":
                    apres = max(0, int(c.get("oldest_available_seq", 1)) - 1)
                    continue
                if e.code == "cursor_ahead":
                    # Hub réinitialisé (autre hub_instance_id) : on repart de son dernier seq.
                    instance = c.get("hub_instance_id")
                    apres = int(c.get("last_seq", 0))
                    continue
                raise
            if instance and r.get("hub_instance_id") not in (None, instance):
                apres = 0
            instance = r.get("hub_instance_id", instance)
            for ev in r.get("events", []):
                apres = ev["seq"]
                yield ev["seq"], ev

    def demander_rinex(self, base, debut_utc, fin_utc, pas_s=1, systemes=("GPS", "GAL", "GLO", "BDS")):
        """RINEX de la base sur une période (R9, PPK) : travail asynchrone, clé d'idempotence.

        14 400 époques au plus : 4 h au pas de 1 s, 24 h au pas de 6 s."""
        corps = {"mountpoint": base, "from_utc": debut_utc, "to_utc": fin_utc, "interval_s": pas_s,
                 "systems": list(systemes), "format": "rinex3"}
        cle = str(uuid.uuid4())
        return self.appel("POST", "/rover/rinex", corps=corps, entetes={"Idempotency-Key": cle})[0]

    def attendre_travail(self, travail, chemin="/rover/rinex/"):
        """Suit un travail à la cadence `poll_after_s` jusqu'à done, partial ou failed."""
        while travail.get("state") in ("queued", "running"):
            time.sleep(max(1, int(travail.get("poll_after_s") or 10)))
            travail = self.appel("GET", chemin + travail["job_id"])[0]
        return travail

    def telecharger_rinex(self, job_id, dossier="."):
        """Télécharge obs.rnx et nav.rnx, vérifie les empreintes du reçu ; rend (reçu, chemins)."""
        f = self.appel("GET", "/rover/rinex/%s/files" % job_id)[0]
        recu = f.get("receipt", {})
        chemins = []
        for fic in f.get("files", []):
            nom = fic["name"]
            contenu = self.appel("GET", "/rover/rinex/%s/files/%s" % (job_id, nom), brut=True)[0]
            # Empreintes du reçu : {"obs": …, "nav": …}.
            attendu = (recu.get("sha256") or {}).get(nom.split(".")[0])
            if attendu and hashlib.sha256(contenu).hexdigest() != attendu:
                raise ValueError("empreinte de %s différente du reçu" % nom)
            chemin = os.path.join(dossier, "%s-%s" % (job_id, nom))
            with open(chemin, "wb") as out:
                out.write(contenu)
            chemins.append(chemin)
        return recu, chemins


# --- NTRIP 2 et GGA ----------------------------------------------------------------------------

def gga(lat, lon, h_m=0.0, utc=None, qualite=1, satellites=12, hdop=1.0):
    """Phrase NMEA GGA avec somme de contrôle (position approchée : NEAR et VBS en ont besoin)."""
    utc = utc or datetime.now(timezone.utc)
    def dm(v, deg_chiffres):
        a = abs(v)
        d = int(a)
        m = (a - d) * 60
        return "%0*d%07.4f" % (deg_chiffres, d, m)
    corps = "GPGGA,%s,%s,%s,%s,%s,%d,%02d,%.1f,%.1f,M,0.0,M,," % (
        utc.strftime("%H%M%S.00"), dm(lat, 2), "N" if lat >= 0 else "S",
        dm(lon, 3), "E" if lon >= 0 else "W", qualite, satellites, hdop, h_m)
    s = 0
    for c in corps.encode():
        s ^= c
    return "$%s*%02X\r\n" % (corps, s)


def trames_rtcm(tampon):
    """Découpe des trames RTCM 3 (préambule 0xD3, longueur 10 bits) ; rend (types, reste)."""
    types = []
    i = 0
    while True:
        j = tampon.find(b"\xd3", i)
        if j < 0 or len(tampon) - j < 6:
            return types, tampon[j:] if j >= 0 else b""
        n = ((tampon[j + 1] & 0x03) << 8) | tampon[j + 2]
        if len(tampon) - j < n + 6:
            return types, tampon[j:]
        if n >= 2:
            types.append((tampon[j + 3] << 4) | (tampon[j + 4] >> 4))
        i = j + n + 6


def ntrip(hote, port, point, lat, lon, utilisateur=None, mot_de_passe=None, tls=False, secondes=30,
          sortie=None, gga_toutes_s=10):
    """Client NTRIP 2 : GGA à la connexion puis toutes les `gga_toutes_s` s (R11), RTCM reçu.

    Rend un résumé {octets, trames, types}. `sortie` : fichier où écrire le RTCM brut.
    """
    s = socket.create_connection((hote, port), timeout=15)
    if tls:
        contexte = ssl.create_default_context()
        contexte.minimum_version = ssl.TLSVersion.TLSv1_2
        s = contexte.wrap_socket(s, server_hostname=hote)
    entetes = ["GET /%s HTTP/1.1" % point, "Host: %s:%d" % (hote, port), "Ntrip-Version: Ntrip/2.0",
               "User-Agent: NTRIP " + USER_AGENT, "Ntrip-GGA: " + gga(lat, lon).strip(), "Connection: close"]
    if utilisateur:
        jeton = base64.b64encode(("%s:%s" % (utilisateur, mot_de_passe or "")).encode()).decode()
        entetes.append("Authorization: Basic " + jeton)
    s.sendall(("\r\n".join(entetes) + "\r\n\r\n").encode())
    tete = b""
    while b"\r\n\r\n" not in tete:
        morceau = s.recv(4096)
        if not morceau:
            raise ConnectionError("le caster a fermé la connexion")
        tete += morceau
    tete, reste = tete.split(b"\r\n\r\n", 1)
    ligne = tete.split(b"\r\n")[0].decode(errors="replace")
    if " 200" not in ligne:
        raise ConnectionError("refus du caster : " + ligne)
    par_morceaux = b"transfer-encoding: chunked" in tete.lower()
    fin = time.time() + secondes
    prochaine_gga = time.time() + gga_toutes_s
    # `tampon` : octets reçus pas encore décodés (en-têtes de morceaux) ; `analyse` : RTCM pas encore
    # découpé en trames (une trame peut arriver en plusieurs morceaux). Seuls les octets nouveaux
    # sont écrits et comptés (revue du 7/11 : le reste d'une trame était réécrit).
    analyse, compte, types = b"", 0, {}
    tampon, total = reste, 0
    out = open(sortie, "wb") if sortie else None
    s.settimeout(2)
    try:
        while time.time() < fin:
            if time.time() >= prochaine_gga:
                s.sendall(gga(lat, lon).encode())
                prochaine_gga += gga_toutes_s
            try:
                d = s.recv(8192)
                if not d:
                    break
                tampon += d
            except socket.timeout:
                pass
            # NTRIP 2 : corps en transfert par morceaux (« chunked »).
            nouveau = b""
            if par_morceaux:
                while True:
                    k = tampon.find(b"\r\n")
                    if k < 0:
                        break
                    taille = int(tampon[:k].split(b";")[0] or b"0", 16)
                    if len(tampon) < k + 2 + taille + 2:
                        break
                    nouveau += tampon[k + 2:k + 2 + taille]
                    tampon = tampon[k + 2 + taille + 2:]
            else:
                nouveau, tampon = tampon, b""
            if nouveau:
                total += len(nouveau)
                if out:
                    out.write(nouveau)
                vus, analyse = trames_rtcm(analyse + nouveau)
                compte += len(vus)
                for t in vus:
                    types[t] = types.get(t, 0) + 1
    finally:
        s.close()
        if out:
            out.close()
    return {"octets": total, "trames": compte, "types": dict(sorted(types.items()))}


def main():
    p = argparse.ArgumentParser(description="Essai de l'API des rovers d'un Hub de RTK Community")
    p.add_argument("--hub", required=True, help="adresse du hub, p. ex. https://hub.example.org")
    sp = p.add_subparsers(dest="cmd", required=True)
    sp.add_parser("meta")
    b = sp.add_parser("bases")
    b.add_argument("--bbox", help="lon_min,lat_min,lon_max,lat_max")
    c = sp.add_parser("conseil")
    c.add_argument("lat", type=float)
    c.add_argument("lon", type=float)
    sp.add_parser("session")
    e = sp.add_parser("evenements")
    e.add_argument("--apres", type=int, default=0)
    r = sp.add_parser("rinex")
    r.add_argument("base")
    r.add_argument("debut")
    r.add_argument("fin")
    r.add_argument("--dossier", default=".")
    n = sp.add_parser("ntrip")
    n.add_argument("point")
    n.add_argument("lat", type=float)
    n.add_argument("lon", type=float)
    n.add_argument("--hote", help="caster (défaut : hôte du hub)")
    n.add_argument("--port", type=int, help="2101 (443 en TLS)")
    n.add_argument("--tls", action="store_true")
    n.add_argument("--utilisateur", help="nom NTRIP de l'appareil (rv-…) ; mot de passe : RTKC_NTRIP_PASSWORD")
    n.add_argument("--secondes", type=int, default=30)
    n.add_argument("--sortie", help="fichier RTCM brut")
    a = p.parse_args()

    cl = ClientRover(a.hub, jeton=os.environ.get("RTKC_TOKEN"))
    try:
        if a.cmd == "meta":
            print(json.dumps(cl.meta(), indent=2, ensure_ascii=False))
        elif a.cmd == "bases":
            bbox = tuple(float(v) for v in a.bbox.split(",")) if a.bbox else None
            for x in cl.bases(bbox):
                print("%-12s %-10s %-11s santé %-7s fraîche %s" % (
                    x.get("mountpoint"), x.get("kind"), x.get("state"), x.get("health"), x.get("fresh")))
        elif a.cmd == "conseil":
            print(json.dumps(cl.conseil(a.lat, a.lon), indent=2, ensure_ascii=False))
        elif a.cmd == "session":
            print(json.dumps(cl.session(), indent=2, ensure_ascii=False))
        elif a.cmd == "evenements":
            for seq, ev in cl.evenements(a.apres):
                print(seq, ev.get("severity"), ev.get("type"), ev.get("mountpoint"), "—", ev.get("message"))
        elif a.cmd == "rinex":
            t = cl.demander_rinex(a.base, a.debut, a.fin)
            t = cl.attendre_travail(t)
            if t.get("state") not in ("done", "partial"):
                sys.exit("travail %s : %s" % (t.get("state"), t.get("error")))
            recu, chemins = cl.telecharger_rinex(t["job_id"], a.dossier)
            print("fichiers :", ", ".join(chemins))
            print("référence de la base :", json.dumps(recu.get("reference"), ensure_ascii=False))
        elif a.cmd == "ntrip":
            u = urllib.parse.urlparse(cl.hub)
            port = a.port or (443 if a.tls else 2101)
            res = ntrip(a.hote or u.hostname, port, a.point, a.lat, a.lon, a.utilisateur,
                        os.environ.get("RTKC_NTRIP_PASSWORD"), a.tls, a.secondes, a.sortie)
            print(json.dumps(res, ensure_ascii=False))
    except ErreurHub as e:
        sys.exit("hub : %s (requête %s)" % (e, e.request_id))


if __name__ == "__main__":
    main()
