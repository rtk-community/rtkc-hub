"""Hub de RTK Community : bibliothèque cliente Python pour les rovers (un seul fichier).

Python 3.9+, bibliothèque standard seulement (urllib, json, socket, ssl, base64, time).
Contrat : docs/contrat-api-rover/openapi-rover-v1.yaml (et documents R01 à R12).

Exemple ::

    from rtkc_rover import RoverClient, RtkcError, ntrip_stream, gga_sentence, msg_type

    hub = RoverClient("https://hub.example.org", token="rv1.<id12>.<secret32>")

    # 1. Base conseillée pour un point (anonyme, rien n'est conservé côté hub)
    conseil = hub.advice(45.12, 3.45)
    if conseil["recommended"]:
        print("monter sur", conseil["recommended"]["mountpoint"])

    # 2. Événements de l'appareil en lecture longue (reprise et reculs gérés)
    for ev in hub.events_iter():
        print(ev["seq"], ev["type"], ev["message"])

    # 3. Flux de corrections RTCM 3 (NTRIP v2)
    gga = gga_sentence(45.12, 3.45, 420.0)
    for trame in ntrip_stream("hub.example.org", 2101, "NEAR", gga=gga):
        print(msg_type(trame), len(trame))

Bon usage (R11) : une GGA à la connexion puis toutes les 10 s (1 par seconde au plus) ;
reconnexion avec recul ; quotas de 60 requêtes par minute et par adresse.
Vie privée (R10) : cette bibliothèque ne journalise rien ; ne journalisez jamais une position
(GGA, latitude, longitude) ni un jeton dans votre application.
"""

import base64
import json
import math
import random
import socket
import ssl
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

__all__ = [
    "RoverClient",
    "RtkcError",
    "ntrip_stream",
    "ntrip_reconnecting",
    "gga_sentence",
    "msg_type",
    "crc24q",
    "backoff_delay",
]

__version__ = "1.0"
USER_AGENT_NTRIP = "NTRIP rtkc-rover-py/1.0"
USER_AGENT_HTTP = "rtkc-rover-py/1.0"
_HOTES_LOCAUX = ("localhost", "127.0.0.1", "::1")


class RtkcError(Exception):
    """Erreur renvoyée par le hub (JSON commun) ou par le transport.

    Attributs : ``status`` (code HTTP, 0 si réseau), ``code`` (code stable, à tester dans le
    programme), ``retryable``, ``retry_after_s`` (entier ou None), ``request_id`` (à donner à
    l'opérateur) et ``extra`` (autres champs de l'erreur, p. ex. ``oldest_available_seq``,
    ``last_seq``, ``hub_instance_id`` pour ``cursor_ahead`` et ``events_expired``).
    """

    def __init__(self, message, status=0, code="error", retryable=False,
                 retry_after_s=None, request_id=None, extra=None):
        super().__init__(message)
        self.message = message
        self.status = status
        self.code = code
        self.retryable = retryable
        self.retry_after_s = retry_after_s
        self.request_id = request_id
        self.extra = extra or {}

    def __str__(self):
        return "[%s %s] %s (request_id=%s)" % (self.status, self.code, self.message, self.request_id)


def backoff_delay(n, base=2.0, cap=300.0, rng=random.random):
    """Délai de recul (R11) : min(cap, base × 2^n) × gigue uniforme [0,5 ; 1,0], au moins ``base``."""
    try:
        delai = min(cap, math.ldexp(base, n))
    except OverflowError:
        delai = cap
    return max(base, delai * (0.5 + 0.5 * rng()))


# ---------------------------------------------------------------------------------------------
# API REST
# ---------------------------------------------------------------------------------------------

class RoverClient:
    """Client de l'API des rovers (``/api/v1/meta`` et ``/api/v1/rover/…``).

    ``base_url`` : adresse du hub (``https://hub.example.org``) ; ``/api/v1`` est ajouté s'il manque.
    ``token`` : jeton d'appareil ``rv1.…``, d'application ``ra1.…`` ou de compte, selon les routes
    appelées ; il ne voyage que dans l'en-tête ``Authorization``, jamais dans l'URL.
    ``timeout`` : secondes, par requête (relevé automatiquement pour les lectures longues).

    Le HTTP en clair est refusé hors boucle locale (R12) ; ``allow_http=True`` lève ce refus.
    Toutes les méthodes rendent le JSON décodé (dict) et lèvent :class:`RtkcError`.
    """

    def __init__(self, base_url, token=None, timeout=15, allow_http=False, sleep=time.sleep):
        base = base_url.rstrip("/")
        parts = urllib.parse.urlsplit(base)
        if parts.scheme not in ("http", "https") or not parts.hostname:
            raise ValueError("base_url doit être une adresse http(s) complète")
        if parts.scheme == "http" and not allow_http and parts.hostname not in _HOTES_LOCAUX:
            raise ValueError("HTTP en clair refusé hors boucle locale (R12) : utilisez https")
        if "/api/" not in parts.path + "/":
            base += "/api/v1"
        self.base_url = base
        self.token = token
        self.timeout = timeout
        self._sleep = sleep

    # -- transport --------------------------------------------------------------------------

    def _request(self, method, path, params=None, body=None, headers=None, raw=False, timeout=None):
        url = self.base_url + path
        if params:
            q = {k: v for k, v in params.items() if v is not None}
            if q:
                url += "?" + urllib.parse.urlencode(q)
        h = {"Accept": "application/json", "User-Agent": USER_AGENT_HTTP}
        if self.token:
            h["Authorization"] = "Bearer " + self.token
        data = None
        if body is not None:
            data = json.dumps(body).encode("utf-8")
            h["Content-Type"] = "application/json"
        elif method == "POST":
            data = b""
        if headers:
            h.update(headers)
        req = urllib.request.Request(url, data=data, method=method, headers=h)
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as r:
                payload = r.read()
        except urllib.error.HTTPError as e:
            raise self._erreur(e) from None
        except (urllib.error.URLError, OSError) as e:
            raise RtkcError("réseau : %s" % getattr(e, "reason", e), 0, "network", True) from None
        if raw:
            return payload
        if not payload:
            return {}
        try:
            return json.loads(payload.decode("utf-8"))
        except ValueError:
            raise RtkcError("réponse non JSON", 200, "bad_response", True) from None

    @staticmethod
    def _erreur(e):
        """Construit une RtkcError depuis une réponse HTTP d'erreur."""
        try:
            corps = json.loads(e.read().decode("utf-8"))
            if not isinstance(corps, dict):
                raise ValueError
        except Exception:
            corps = {}
        ra = corps.get("retry_after_s")
        if ra is None:
            try:
                ra = int(e.headers.get("Retry-After"))
            except (TypeError, ValueError):
                ra = None
        connus = ("error", "code", "retryable", "retry_after_s", "request_id")
        retryable = corps.get("retryable")
        if retryable is None:
            retryable = e.code in (429, 500, 502, 503, 504)
        return RtkcError(
            corps.get("error") or "HTTP %d" % e.code,
            e.code,
            corps.get("code") or "http_%d" % e.code,
            bool(retryable),
            ra,
            corps.get("request_id") or e.headers.get("X-Request-Id"),
            {k: v for k, v in corps.items() if k not in connus},
        )

    @staticmethod
    def _seg(valeur):
        return urllib.parse.quote(str(valeur), safe="")

    # -- découverte et public ------------------------------------------------------------------

    def meta(self):
        """``GET /meta`` : version, services en service (``rover.features``), quotas."""
        return self._request("GET", "/meta")

    def bases(self, bbox=None, after=None):
        """``GET /rover/bases`` : carte publique des bases (60 s au plus en cadence continue).

        ``bbox`` : ``(lon_min, lat_min, lon_max, lat_max)`` ou chaîne ``"lon_min,lat_min,lon_max,lat_max"``.
        ``after`` : valeur de ``next`` de la page précédente. Voir aussi :meth:`bases_all`.
        """
        if isinstance(bbox, (tuple, list)):
            bbox = ",".join(repr(float(v)) for v in bbox)
        return self._request("GET", "/rover/bases", {"bbox": bbox, "after": after})

    def bases_all(self, bbox=None):
        """Générateur : toutes les bases, en suivant ``next`` page après page."""
        after = None
        while True:
            page = self.bases(bbox=bbox, after=after)
            for b in page.get("bases", []):
                yield b
            after = page.get("next")
            if not after:
                return

    def base(self, mountpoint):
        """``GET /rover/bases/{mp}`` : une base publique (``404 mountpoint_unknown`` sinon)."""
        return self._request("GET", "/rover/bases/" + self._seg(mountpoint))

    def advice(self, lat, lon):
        """``GET /rover/advice`` : base conseillée pour un point. Position ni conservée ni journalisée."""
        return self._request("GET", "/rover/advice", {"lat": lat, "lon": lon})

    def advice_post(self, lat, lon):
        """``POST /rover/advice`` avec ``{lat, lon}`` (même réponse que :meth:`advice`, position hors URL)."""
        return self._request("POST", "/rover/advice", body={"lat": lat, "lon": lon})

    def advice_zone(self, zone):
        """``POST /rover/advice`` avec une zone de mission.

        ``zone`` : polygone GeoJSON (``{"type": "Polygon", "coordinates": [[[lon, lat], …]]}``)
        ou simple liste de sommets ``[(lon, lat), …]`` (l'anneau est fermé au besoin).
        3 à 200 sommets, 2 500 km² au plus (sinon ``422 invalid_zone`` / ``zone_too_large``).
        """
        if not isinstance(zone, dict):
            ring = [list(p) for p in zone]
            if ring and ring[0] != ring[-1]:
                ring.append(list(ring[0]))
            zone = {"type": "Polygon", "coordinates": [ring]}
        return self._request("POST", "/rover/advice", body={"zone": zone})

    def ws_ticket(self):
        """``POST /rover/ws-ticket`` : ticket à usage unique (30 s) pour la passerelle WebSocket.

        Sans jeton la session est anonyme ; avec un jeton d'appareil elle lui est rattachée.
        Cette bibliothèque n'ouvre pas de WebSocket (utilisez NTRIP, :func:`ntrip_stream`) ;
        le ticket sert aux clients WebSocket (navigateur, voir ``clients/js``).
        """
        return self._request("POST", "/rover/ws-ticket")

    # -- appareil ------------------------------------------------------------------------------

    def session(self):
        """``GET /rover/session`` : ma session vue du hub (jeton d'appareil, 10 s au plus)."""
        return self._request("GET", "/rover/session")

    def events(self, after=0, wait_s=30):
        """``GET /rover/events`` : une lecture longue (jusqu'à ``wait_s`` secondes, 60 au plus).

        Rend ``{events, last_seq, oldest_available_seq, hub_instance_id, …}`` ; ``events`` peut
        être vide. Pour une lecture continue, préférez :meth:`events_iter`.
        """
        wait_s = max(0, min(60, int(wait_s)))
        return self._request("GET", "/rover/events", {"after": int(after), "wait_s": wait_s},
                             timeout=max(self.timeout, wait_s + 10))

    def events_iter(self, after=0, wait_s=30, stop=None, on_resync=None):
        """Générateur d'événements en lecture longue continue (R7, R11).

        Rejoue la lecture sans fin et rend chaque événement (dict) dans l'ordre de ``seq`` :
          - ``429`` : attend ``retry_after_s`` (qui prime sur la gigue) ;
          - erreur ``retryable`` sans délai (500, 502, 503, réseau) : recul 2 s doublé jusqu'à
            300 s avec gigue, remis à zéro au premier succès ;
          - ``410 events_expired`` : reprend à ``oldest_available_seq - 1`` (des événements sont
            perdus ; ``on_resync("events_expired", erreur)`` est appelé si fourni) ;
          - ``409 cursor_ahead`` : remonte l'erreur (vérifiez ``hub_instance_id`` avant de
            repartir de ``erreur.extra["last_seq"]``) ;
          - autre erreur (``retryable: false``) : remonte l'erreur, sans la répéter.

        ``stop`` : fonction sans argument rendant True pour arrêter proprement (testée entre deux
        lectures). ``after`` : dernier ``seq`` déjà traité ; mémorisez ``seq`` pour reprendre
        après un redémarrage.
        """
        curseur = int(after)
        echecs = 0
        while not (stop and stop()):
            try:
                page = self.events(curseur, wait_s)
            except RtkcError as e:
                if e.code == "events_expired":
                    if on_resync:
                        on_resync("events_expired", e)
                    curseur = max(0, int(e.extra.get("oldest_available_seq", 1)) - 1)
                    continue
                if not e.retryable:
                    raise
                if e.retry_after_s is not None:
                    attente = max(1, int(e.retry_after_s))
                else:
                    attente = backoff_delay(echecs)
                echecs += 1
                self._sleep(attente)
                continue
            echecs = 0
            for ev in page.get("events", []):
                curseur = max(curseur, int(ev["seq"]))
                yield ev

    # -- appareils (application ou compte) -------------------------------------------------------

    def devices(self):
        """``GET /rover/devices`` : appareils (sans secret, révoqués compris), jeton ``ra1`` ou de compte."""
        return self._request("GET", "/rover/devices")

    def device_create(self, name=""):
        """``POST /rover/devices`` : crée un appareil (201).

        La réponse porte ``token`` (``rv1.…``) et ``ntrip.{user,password}`` **une seule fois** :
        stockez-les dans un coffre, ne les journalisez pas.
        """
        return self._request("POST", "/rover/devices", body={"name": name} if name else {})

    def device_revoke(self, device_id):
        """``DELETE /rover/devices/{id}`` : révoque l'appareil (son jeton est refusé ensuite)."""
        return self._request("DELETE", "/rover/devices/" + self._seg(device_id))

    def device_erase(self, device_id, idempotency_key=None):
        """``POST /rover/devices/{id}/erase`` : efface l'appareil et ses données (R10, effet immédiat).

        Un appareil ne peut effacer que lui-même. ``Idempotency-Key`` est accepté mais inutile.
        """
        h = {"Idempotency-Key": idempotency_key} if idempotency_key else None
        return self._request("POST", "/rover/devices/" + self._seg(device_id) + "/erase", headers=h)

    # -- RINEX (post-traitement PPK) -----------------------------------------------------------------

    def rinex_create(self, mountpoint, from_utc, to_utc, interval_s=None, systems=None,
                     fmt=None, idempotency_key=None):
        """``POST /rover/rinex`` : demande le RINEX 3 d'une base sur une période (24 h au plus).

        ``from_utc``, ``to_utc`` : chaînes ISO 8601 UTC (``2026-11-02T07:30:00Z``) ou ``datetime``
        avec fuseau. ``interval_s`` 1 à 60 (absent : 1 s jusqu'à 4 h, 30 s au-delà) ; 14 400 époques au
        plus, soit 4 h à 1 s ou 24 h à 6 s, sinon ``422 rinex_too_large``. ``systems`` parmi GPS, GLO,
        GAL, BDS, QZS.
        ``idempotency_key`` (UUID) est obligatoire côté hub : généré ici si absent ; réutilisez la
        même clé pour rejouer la même demande sans consommer le quota (20 par 24 h).
        """
        corps = {"mountpoint": mountpoint, "from_utc": _iso(from_utc), "to_utc": _iso(to_utc)}
        if interval_s is not None:
            corps["interval_s"] = interval_s
        if systems is not None:
            corps["systems"] = list(systems)
        if fmt is not None:
            corps["format"] = fmt
        cle = idempotency_key or str(uuid.uuid4())
        return self._request("POST", "/rover/rinex", body=corps, headers={"Idempotency-Key": cle})

    def rinex_status(self, job_id):
        """``GET /rover/rinex/{job}`` : état (``queued``, ``running``, ``done``, ``partial``, ``failed``)."""
        return self._request("GET", "/rover/rinex/" + self._seg(job_id))

    def rinex_files(self, job_id):
        """``GET /rover/rinex/{job}/files`` : fichiers et reçu (``409 job_not_ready`` si pas terminé)."""
        return self._request("GET", "/rover/rinex/" + self._seg(job_id) + "/files")

    def rinex_download(self, job_id, name, dest=None):
        """``GET /rover/rinex/{job}/files/{name}`` (``obs.rnx`` ou ``nav.rnx``) : rend les octets.

        Si ``dest`` (chemin) est donné, écrit le fichier et rend le chemin. Comparez l'empreinte
        SHA-256 avec ``receipt.sha256`` de :meth:`rinex_files`.
        """
        data = self._request("GET", "/rover/rinex/%s/files/%s" % (self._seg(job_id), self._seg(name)),
                             raw=True)
        if dest:
            with open(dest, "wb") as f:
                f.write(data)
            return dest
        return data

    def rinex_wait(self, job_id, max_wait_s=900):
        """Suit le travail à la cadence du hub jusqu’à un état final ou au délai demandé.

        Une première lecture est faite même avec un délai nul. ``max_wait_s`` limite les
        relances. Une requête déjà en cours conserve son propre délai HTTP.
        """
        if math.isnan(max_wait_s):
            raise ValueError("max_wait_s ne peut pas valoir NaN")
        fin = time.monotonic() + max_wait_s
        t = self.rinex_status(job_id)
        while t.get("state") not in ("done", "partial", "failed"):
            reste = fin - time.monotonic()
            if reste > 0:
                pause = max(1, int(t.get("poll_after_s") or 10))
                self._sleep(min(pause, reste))
            if time.monotonic() >= fin:
                raise RtkcError("délai dépassé en attendant le travail", 0, "timeout", True)
            t = self.rinex_status(job_id)
        return t


def _iso(t):
    """Chaîne ISO 8601 UTC à la seconde, avec ``Z`` (accepte str ou datetime avec fuseau)."""
    if isinstance(t, str):
        return t
    import datetime as _dt
    if t.tzinfo is None:
        raise ValueError("datetime sans fuseau : donnez une heure UTC explicite")
    return t.astimezone(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


# ---------------------------------------------------------------------------------------------
# NMEA et RTCM 3
# ---------------------------------------------------------------------------------------------

def gga_sentence(lat, lon, h, fix=1, sats=12):
    """Phrase NMEA GGA (sans CR LF) avec somme de contrôle, à partir de degrés décimaux.

    ``h`` : altitude en mètres. ``fix`` : qualité (1 autonome, 2 DGNSS, 4 RTK fixe, 5 RTK flottant).
    La date est l'heure UTC courante. La phrase respecte les 120 caractères du hub.
    Attention (R10) : c'est une position, ne la journalisez pas.
    """
    t = time.gmtime()
    hms = "%02d%02d%02d.00" % (t.tm_hour, t.tm_min, t.tm_sec)

    def dm(valeur, largeur):
        a = abs(valeur)
        c = int(round(a * 60 * 100000))          # centièmes de millième de minute
        deg, reste = divmod(c, 60 * 100000)
        return "%0*d%08.5f" % (largeur, deg, reste / 100000.0)

    corps = "GPGGA,%s,%s,%s,%s,%s,%d,%02d,1.0,%.1f,M,0.0,M,," % (
        hms, dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3), "E" if lon >= 0 else "W",
        int(fix), int(sats), h)
    cs = 0
    for c in corps.encode("ascii"):
        cs ^= c
    return "$%s*%02X" % (corps, cs)


def _crc24q_octet(octet):
    """Effet des huit décalages sur l’octet de poids fort du CRC-24Q."""
    crc = octet << 16
    for _ in range(8):
        crc <<= 1
        if crc & 0x1000000:
            crc ^= 0x1864CFB
    return crc


_CRC24Q_TABLE = tuple(_crc24q_octet(i) for i in range(256))


def crc24q(data):
    """CRC-24Q (polynôme 0x1864CFB, initial 0) de RTCM 3 / Qualcomm, sur ``data`` (bytes)."""
    crc = 0
    table = _CRC24Q_TABLE
    for b in data:
        crc = ((crc << 8) & 0xFFFFFF) ^ table[(crc >> 16) ^ b]
    return crc


def msg_type(frame):
    """Numéro de message RTCM 3 (12 bits) d’une trame entière, ou None sans type lisible."""
    if len(frame) < 8 or frame[0] != 0xD3:
        return None
    n = ((frame[1] & 0x03) << 8) | frame[2]
    if n < 2 or len(frame) < 3 + n + 3:
        return None
    return (frame[3] << 4) | (frame[4] >> 4)


class _Tramage:
    """Extrait les trames RTCM 3 valides (préambule 0xD3, 6 bits réservés, longueur 10 bits, CRC24Q)."""

    MAX = 3 + 1023 + 3

    def __init__(self):
        self.buf = bytearray()
        self.rejetees = 0

    def push(self, data):
        self.buf += data
        while True:
            i = self.buf.find(b"\xd3")
            if i < 0:
                self.buf.clear()
                return
            if i:
                del self.buf[:i]
            if len(self.buf) < 3:
                return
            n = ((self.buf[1] & 0x03) << 8) | self.buf[2]
            total = 3 + n + 3
            if len(self.buf) < total:
                return
            trame = bytes(self.buf[:total])
            if crc24q(trame[:-3]) == int.from_bytes(trame[-3:], "big"):
                del self.buf[:total]
                yield trame
            else:                                  # corrompue : on resynchronise sur le 0xD3 suivant
                self.rejetees += 1
                del self.buf[:1]


class _Dechunk:
    """Décodeur incrémental du ``Transfer-Encoding: chunked``."""

    def __init__(self):
        self.buf = bytearray()
        self.reste = 0          # octets restant dans le morceau courant
        self.fini = False
        self._attend_crlf = False

    def push(self, data):
        self.buf += data
        out = bytearray()
        while not self.fini:
            if self._attend_crlf:
                if len(self.buf) < 2:
                    break
                del self.buf[:2]
                self._attend_crlf = False
            if self.reste == 0:
                i = self.buf.find(b"\r\n")
                if i < 0:
                    break
                ligne = bytes(self.buf[:i]).split(b";")[0].strip()
                try:
                    self.reste = int(ligne, 16)
                except ValueError:
                    raise RtkcError("morceau chunked illisible", 0, "bad_stream", True)
                del self.buf[:i + 2]
                if self.reste == 0:
                    self.fini = True
                    break
            prend = min(self.reste, len(self.buf))
            if prend == 0:
                break
            out += self.buf[:prend]
            del self.buf[:prend]
            self.reste -= prend
            if self.reste == 0:
                self._attend_crlf = True
        return bytes(out)


# ---------------------------------------------------------------------------------------------
# NTRIP v2
# ---------------------------------------------------------------------------------------------

def _envoyer_ntrip(sock, data):
    try:
        sock.sendall(data)
    except OSError as e:
        raise RtkcError("réseau : %s" % e, 0, "network", True) from None


def _lire_entetes(sock, limite=16384):
    """Lit jusqu'à la fin des en-têtes ; rend (statut, ligne, dict d'en-têtes en minuscules, reste)."""
    buf = b""
    while b"\r\n\r\n" not in buf:
        if len(buf) > limite:
            raise RtkcError("en-têtes trop longs", 0, "bad_stream", True)
        try:
            morceau = sock.recv(4096)
        except OSError as e:
            raise RtkcError("réseau : %s" % e, 0, "network", True) from None
        if not morceau:
            raise RtkcError("le caster a fermé avant les en-têtes", 0, "caster_closed", True)
        buf += morceau
    tete, _, reste = buf.partition(b"\r\n\r\n")
    lignes = tete.decode("latin-1").split("\r\n")
    parts = lignes[0].split(" ", 2)
    try:
        statut = int(parts[1])
    except (IndexError, ValueError):
        raise RtkcError("réponse NTRIP illisible", 0, "bad_stream", True) from None
    entetes = {}
    for l in lignes[1:]:
        if ":" in l:
            k, v = l.split(":", 1)
            entetes[k.strip().lower()] = v.strip()
    return statut, lignes[0], entetes, reste


def ntrip_stream(host, port, mountpoint, user=None, password=None, gga=None, gga_every_s=10,
                 tls=False, timeout=10, idle_timeout_s=30, ca_file=None):
    """Générateur de trames RTCM 3 (``bytes``, une trame entière par élément) via NTRIP v2.

    Envoie ``GET /<mountpoint>`` avec ``Ntrip-Version: Ntrip/2.0``, ``User-Agent: NTRIP
    rtkc-rover-py/1.0`` et, si ``user`` est donné, ``Authorization: Basic``. Gère le
    ``Transfer-Encoding: chunked``, vérifie le CRC-24Q de chaque trame et ignore les trames
    corrompues (resynchronisation sur le préambule 0xD3).

    ``gga`` : phrase GGA (str, voir :func:`gga_sentence`) **ou fonction sans argument** rendant la
    phrase courante ; envoyée à la connexion puis toutes les ``gga_every_s`` secondes (R11 : 10 s,
    jamais plus d'une par seconde). Obligatoire pour ``NEAR`` et ``VBS``.
    ``tls`` : NTRIP sur TLS (certificat vérifié ; ``ca_file`` pour une autorité privée).

    Lève :class:`RtkcError` : ``ntrip_unauthorized`` (401, non retryable), ``mountpoint_unknown``
    (404 ou table des sources rendue, non retryable), ``caster_silent`` (``idle_timeout_s`` sans
    donnée), ``caster_closed`` (fin du flux), ``network``. Pour reprendre seul avec recul, voir
    :func:`ntrip_reconnecting`. Fermer le générateur (``.close()``) ferme la connexion.
    """
    gga_every_s = max(1.0, float(gga_every_s))
    try:
        brut = socket.create_connection((host, port), timeout=timeout)
    except OSError as e:
        raise RtkcError("connexion impossible : %s" % e, 0, "network", True) from None
    sock = brut
    try:
        if tls:
            ctx = ssl.create_default_context(cafile=ca_file)
            sock = ctx.wrap_socket(brut, server_hostname=host)
        requete = ["GET /%s HTTP/1.1" % mountpoint.lstrip("/"),
                   "Host: %s:%d" % (host, port),
                   "Ntrip-Version: Ntrip/2.0",
                   "User-Agent: " + USER_AGENT_NTRIP,
                   "Connection: close"]
        if user is not None:
            cred = base64.b64encode(("%s:%s" % (user, password or "")).encode("utf-8")).decode("ascii")
            requete.append("Authorization: Basic " + cred)
        _envoyer_ntrip(sock, ("\r\n".join(requete) + "\r\n\r\n").encode("latin-1"))
        statut, ligne, entetes, reste = _lire_entetes(sock)
        if statut == 401:
            raise RtkcError("identifiants NTRIP refusés", 401, "ntrip_unauthorized", False)
        if statut == 404:
            raise RtkcError("point de montage inconnu", 404, "mountpoint_unknown", False)
        if statut != 200:
            raise RtkcError("réponse NTRIP inattendue : " + ligne, statut, "caster_refused",
                                 statut >= 500)
        if "sourcetable" in entetes.get("content-type", "").lower():
            raise RtkcError("table des sources rendue : point de montage inconnu", 200,
                                 "mountpoint_unknown", False)
        chunked = "chunked" in entetes.get("transfer-encoding", "").lower()
        dechunk = _Dechunk() if chunked else None
        tramage = _Tramage()

        derniere_gga = None
        derniere_donnee = time.monotonic()
        sock.settimeout(1.0)
        pending = reste
        while True:
            maintenant = time.monotonic()
            if gga is not None and (derniere_gga is None or maintenant - derniere_gga >= gga_every_s):
                phrase = gga() if callable(gga) else gga
                if phrase:
                    _envoyer_ntrip(sock, phrase.strip().encode("ascii") + b"\r\n")
                derniere_gga = maintenant
            if pending:
                data, pending = pending, b""
            else:
                try:
                    data = sock.recv(8192)
                except (socket.timeout, ssl.SSLWantReadError):
                    if time.monotonic() - derniere_donnee > idle_timeout_s:
                        raise RtkcError("aucune donnée du caster depuis %ss" % idle_timeout_s,
                                             0, "caster_silent", True) from None
                    continue
                except OSError as e:
                    raise RtkcError("réseau : %s" % e, 0, "network", True) from None
                if not data:
                    raise RtkcError("le caster a fermé le flux", 0, "caster_closed", True)
            derniere_donnee = time.monotonic()
            if dechunk:
                data = dechunk.push(data)
            for trame in tramage.push(data):
                yield trame
            if dechunk and dechunk.fini:
                raise RtkcError("flux chunked terminé", 0, "caster_closed", True)
    finally:
        try:
            sock.close()
        except OSError:
            pass


def ntrip_reconnecting(host, port, mountpoint, sleep=time.sleep, stop=None, **kw):
    """Comme :func:`ntrip_stream`, mais se reconnecte seul selon R11.

    Coupure, fin de flux, 30 s sans donnée : reprise après ``max(2 s, min(60 s, 2 s × 2^n) × gigue)``,
    compteur remis à zéro après 60 s de session stable. ``401`` : attend 10 min puis réessaie ;
    ``404`` : attend 5 min. Les autres erreurs non retryables sont relevées. ``stop()`` vrai arrête.
    """
    n = 0
    while not (stop and stop()):
        debut = time.monotonic()
        try:
            for trame in ntrip_stream(host, port, mountpoint, **kw):
                yield trame
                if time.monotonic() - debut > 60:
                    n = 0
        except RtkcError as e:
            if e.code == "ntrip_unauthorized":
                attente = 600.0
            elif e.code == "mountpoint_unknown":
                attente = 300.0
            elif e.retryable:
                if time.monotonic() - debut > 60:
                    n = 0
                attente = backoff_delay(n, base=2.0, cap=60.0)
                n += 1
            else:
                raise
            sleep(attente)
