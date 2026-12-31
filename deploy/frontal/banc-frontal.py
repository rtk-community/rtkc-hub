#!/usr/bin/env python3
"""Banc local du frontal public (R12), sans Docker : nginx avec le module stream, openssl, curl.

Démarre entrypoint.sh avec des ports d'essai, un faux back-office (HTTP, renvoie le chemin et
X-Forwarded-For) et un faux caster (NTRIP 1 : « ICY 200 OK » puis des octets), puis vérifie :
aiguillage par le nom (SNI), routes publiques seulement, adresse du client non usurpable, NTRIP 1
en TLS, port 80 (ACME, 426, redirection), certificat provisoire puis Let's Encrypt pris en compte
sans redémarrage.

    sudo python3 deploy/frontal/banc-frontal.py
    python3 deploy/frontal/banc-frontal.py --reel PORT_CASTER PORT_BACKOFFICE MONTAGE

Le mode --reel place le frontal devant le vrai caster et le vrai back-office de l'essai de bout en
bout : API des rovers, NTRIP 2 en TLS et passerelle WebSocket au travers du frontal.
"""
import base64
import ctypes
from contextlib import ExitStack
import http.client
import http.server
import io
import json
import os
import shutil
import socket
import socketserver
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
STREAM_MODULE = "/usr/lib/nginx/modules/ngx_stream_module.so"
API, NTRIP = "api.essai.test", "ntrip.essai.test"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Back(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"path": self.path, "xff": self.headers.get("X-Forwarded-For"),
                           "proto": self.headers.get("X-Forwarded-Proto")}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


PROXY_LINES = []
CLIENT = "127.0.0.2"
LIBEREE = threading.Event()  # le caster a vu la fin de la connexion au réseau coupé


def couper_reseau(s):
    """Le système jette tout ce qui arrive à ce client : liaison perdue, sans fermeture."""
    jeter = ctypes.create_string_buffer(struct.pack("HBBI", 0x06, 0, 0, 0))  # BPF : « ret 0 »
    s.setsockopt(socket.SOL_SOCKET, 26, struct.pack("HL", 1, ctypes.addressof(jeter)))  # SO_ATTACH_FILTER


class Caster(socketserver.BaseRequestHandler):
    def handle(self):
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = self.request.recv(1024)
            if not chunk:
                return
            data += chunk
        # Le frontal envoie d'abord une ligne PROXY (protocole v1) avec l'adresse du client.
        PROXY_LINES.append(data.split(b"\r\n", 1)[0].decode(errors="replace"))
        self.request.sendall(b"ICY 200 OK\r\n\r\n" + bytes([0xD3, 0x00, 0x02, 0x41, 0x42]))
        if b"GET /ATTENTE " in data:
            while self.request.recv(1024):
                pass
            LIBEREE.set()
        time.sleep(0.2)


def cert(d: Path, cn: str, days=30):
    d.mkdir(parents=True, exist_ok=True)
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", str(days),
                    "-subj", f"/CN={cn}", "-addext", f"subjectAltName=DNS:{API},DNS:{NTRIP}",
                    "-keyout", str(d / "privkey.pem.tmp"), "-out", str(d / "fullchain.pem.tmp")],
                   check=True, capture_output=True)
    os.replace(d / "privkey.pem.tmp", d / "privkey.pem")
    os.replace(d / "fullchain.pem.tmp", d / "fullchain.pem")


def read_http(s, *, header_only=False):
    """Lit les réponses finies jusqu’à la fermeture, ou juste l’en-tête des flux."""
    deadline = time.monotonic() + 10
    response = bytearray()
    end = -1
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise SystemExit("frontal HTTP : délai total de lecture dépassé")
        s.settimeout(remaining)
        try:
            part = s.recv(1 if header_only else 4096)
        except TimeoutError:
            raise SystemExit("frontal HTTP : délai total de lecture dépassé")
        except OSError as exc:
            raise SystemExit(f"frontal HTTP : lecture interrompue ({type(exc).__name__})")
        if not part:
            break
        start = len(response)
        response.extend(part)
        if end < 0:
            end = response.find(b"\r\n\r\n", max(0, start - 3))
            if (end if end >= 0 else len(response)) > 65536:
                raise SystemExit("frontal HTTP : en-tête trop long")
            if header_only and end >= 0:
                s.settimeout(10)
                return bytes(response)
    if not response:
        raise SystemExit("frontal HTTP : réponse vide, connexion fermée")
    if end < 0:
        raise SystemExit(f"frontal HTTP : en-tête incomplet à la fermeture ({len(response)} octets)")
    return bytes(response)


def http_body(out):
    # HTTPResponse vérifie Content-Length et le découpage chunked, y compris le dernier bloc.
    class BufferedResponse:
        def makefile(self, mode):
            return io.BytesIO(out)

    try:
        with http.client.HTTPResponse(BufferedResponse()) as response:
            response.begin()
            return response.read()
    except http.client.IncompleteRead:
        raise SystemExit("frontal HTTP : corps incomplet à la fermeture")
    except (http.client.HTTPException, ValueError):
        raise SystemExit("frontal HTTP : réponse mal formée")


def tls(port, name, payload):
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    # Client depuis 127.0.0.2 : distinct de l'adresse du frontal lui-même (127.0.0.1), sinon une
    # adresse perdue en route passerait inaperçue (audit du 8/11).
    with socket.create_connection(("127.0.0.1", port), timeout=5, source_address=(CLIENT, 0)) as raw:
        with ctx.wrap_socket(raw, server_hostname=name) as s:
            peer = s.getpeercert(binary_form=True)
            s.sendall(payload)
            if name == API:
                out = read_http(s)
                http_body(out)
                return out, peer
            out = b""
            try:
                while True:
                    c = s.recv(4096)
                    if not c:
                        break
                    out += c
            except (socket.timeout, ssl.SSLError, ConnectionResetError):
                pass
            return out, peer


def subject_cn(der):
    p = subprocess.run(["openssl", "x509", "-inform", "DER", "-noout", "-subject"],
                       input=der, capture_output=True, check=True)
    return p.stdout.decode().strip()


def main():
    if os.geteuid() != 0:
        raise SystemExit("banc-frontal : à lancer avec sudo, l'essai de liaison perdue coupe un client du réseau")
    for tool in ("nginx", "openssl", "envsubst"):
        if not shutil.which(tool):
            sys.exit(f"{tool} manquant")
    ok = 0
    w = Path(tempfile.mkdtemp(prefix="frontal-"))
    # Les processus de travail de nginx (nobody) lisent les défis ACME, comme dans le conteneur.
    os.chmod(w, 0o755)
    pb, pc = free_port(), free_port()
    back = http.server.ThreadingHTTPServer(("127.0.0.1", pb), Back)
    threading.Thread(target=back.serve_forever, daemon=True).start()
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    caster = socketserver.ThreadingTCPServer(("127.0.0.1", pc), Caster)
    threading.Thread(target=caster.serve_forever, daemon=True).start()
    p443, p80 = free_port(), free_port()
    env = dict(os.environ, PUBLIC_API_NAME=API, PUBLIC_NTRIP_NAME=NTRIP,
               FRONTAL_TEMPLATE=str(HERE / "nginx.conf.template"), FRONTAL_RUN_DIR=str(w / "run"),
               LE_DIR=str(w / "le"), ACME_ROOT=str(w / "acme"),
               NGINX_LOAD_STREAM=f"load_module {STREAM_MODULE};" if Path(STREAM_MODULE).exists() else "",
               LISTEN_HTTPS=f"127.0.0.1:{p443}", LISTEN_HTTP=f"127.0.0.1:{p80}",
               INNER_API_PORT=str(free_port()), INNER_NTRIP_PORT=str(free_port()), INNER_HTTP_PORT=str(free_port()),
               CASTER_UPSTREAM=f"127.0.0.1:{pc}", BACKOFFICE_UPSTREAM=f"http://127.0.0.1:{pb}",
               FRONTAL_CHECK_S="1", HUB_FRONTAL_CONNECTIONS="512", HUB_FRONTAL_CPUS="2", HUB_FRONTAL_WEB="2")
    proc = subprocess.Popen(["sh", str(HERE / "entrypoint.sh")], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        for _ in range(50):
            try:
                socket.create_connection(("127.0.0.1", p443), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.1)

        def check(what, cond):
            nonlocal ok
            if not cond:
                raise AssertionError(what)
            print("ok ", what)
            ok += 1

        # Certificat provisoire tant que Let's Encrypt n'a rien produit.
        _, peer = tls(p443, API, b"GET /health HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        check("certificat provisoire avant Let's Encrypt", API in subject_cn(peer))
        ressources = {"/vigie/publiques.css", "/vigie/rover.js", "/vigie/rover-liaisons.js",
                      "/vigie/polices/exemple.woff2", "/rover-vigie.webmanifest", "/rover-vigie-icone.svg",
                      "/rover-vigie-sw.js", "/api/v1/rover-self/me"}
        import re
        for source in ("publiques_rover.c", "publiques_vigie.c"):
            texte = (HERE.parents[1] / "c/rtkc-hub/src" / source).read_text().replace(r'\"', '"')
            for chemin in re.findall(r'<(?:script|link) [^>]*?(?:src|href)="(/[^"?%]+)"', texte):
                check("ressource prévue " + chemin, chemin in ressources)
        for statut, chemins in [(200, sorted(ressources)), (404, ["/vigie/comptes.js", "/api/v1/users"])]:
            for chemin in chemins:
                req = f"GET {chemin} HTTP/1.1\r\nHost: {API}\r\nConnection: close\r\n\r\n"
                reponse, _ = tls(p443, API, req.encode())
                check(f"{chemin} ({statut})", reponse.startswith(f"HTTP/1.1 {statut} ".encode()))

        # API des rovers : routée, adresse du client imposée par le frontal (pas celle du client).
        out, _ = tls(p443, API, b"GET /api/v1/rover/bases HTTP/1.1\r\nHost: %s\r\nX-Forwarded-For: 6.6.6.6\r\nConnection: close\r\n\r\n" % API.encode())
        body = json.loads(out.split(b"\r\n\r\n", 1)[1])
        check("API des rovers servie", out.startswith(b"HTTP/1.1 200") and body["path"] == "/api/v1/rover/bases")
        check("X-Forwarded-For imposé (pas d'usurpation)", body["xff"] == CLIENT and body["proto"] == "https")
        check("HSTS", b"Strict-Transport-Security" in out)
        out, _ = tls(p443, API, b"GET /.well-known/rtkc-hub HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        check("annonce du Hub", out.startswith(b"HTTP/1.1 200") and
              json.loads(out.split(b"\r\n\r\n", 1)[1])["path"] == "/.well-known/rtkc-hub")
        for path in (b"/.well-known/rtkc-hub/", b"/api/v1/pairing", b"/api/v1/register", b"/api/v1/auth/login", b"/api/v1/bases", b"/metrics", b"/api/v1/station/status"):
            out, _ = tls(p443, API, b"GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % (path, API.encode()))
            check(f"{path.decode()} jamais public (404)", out.startswith(b"HTTP/1.1 404"))
        out, _ = tls(p443, API, b"GET /vie-privee HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        check("page Vie privée servie", out.startswith(b"HTTP/1.1 200"))
        out, _ = tls(p443, API, b"GET /points-de-montage?lang=en HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        check("page d'état publique transmise au hub", out.startswith(b"HTTP/1.1 200"))
        for path in (b"/etat", b"/couverture", b"/couverture.geojson", b"/recepteurs", b"/bilan?annee=2026"):
            out, _ = tls(p443, API, b"GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % (path, API.encode()))
            check(f"page publique {path.decode()} transmise au hub", out.startswith(b"HTTP/1.1 200"))
        out, _ = tls(p443, API, b"GET /source HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        check("lien vers le code source transmis au hub", out.startswith(b"HTTP/1.1 200"))
        # NTRIP 1 en TLS, par son nom et sans nom (adresse IP).
        for name in (NTRIP, None):
            out, _ = tls(p443, name, b"GET /STN HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
            check(f"NTRIP 1 en TLS ({name or 'sans SNI'})", out.startswith(b"ICY 200 OK") and out.endswith(bytes([0xD3, 0, 2, 0x41, 0x42])))
        check("ligne PROXY avec l'adresse du client vers le caster",
              len(PROXY_LINES) == 2 and all(l.startswith(f"PROXY TCP4 {CLIENT} ") for l in PROXY_LINES))
        # Un rover perd sa liaison : jugé à la fin, la place doit être rendue en 30 s.
        perdu = tls_open(p443, NTRIP)
        perdu.sendall(b"GET /ATTENTE HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
        check("rover servi avant la coupure", perdu.recv(4096).startswith(b"ICY 200 OK"))
        couper_reseau(perdu)
        coupe = time.monotonic()
        # Deux places web pour deux processus. Les réservations sont communes aux processus.
        with ExitStack() as stack:
            ctx = ssl.create_default_context()
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE

            def ouvrir():
                raw = stack.enter_context(socket.create_connection(('127.0.0.1', p443), timeout=4))
                return stack.enter_context(ctx.wrap_socket(raw, server_hostname=API))

            clients = [ouvrir(), ouvrir()]
            try:
                ouvrir()
            except (ssl.SSLEOFError, ConnectionResetError):
                refuse = True
            else:
                refuse = False
            check("troisième liaison web refusée avant HTTP", refuse)
            out, _ = tls(p443, NTRIP, b"GET /STN HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
            check("NTRIP disponible pendant que les places web sont prises",
                  out.endswith(bytes([0xD3, 0, 2, 0x41, 0x42])))
            for client, path in zip(clients, (b'/api/v1/meta', b'/vie-privee')):
                client.sendall(b"GET " + path + b" HTTP/1.1\r\nHost: " + API.encode() + b"\r\nConnection: close\r\n\r\n")
                check("connexion web conservée " + path.decode(), read_http(client).startswith(b'HTTP/1.1 200'))
        out, _ = tls(p443, API, b"GET /health HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        check("place web rendue après fermeture", out.startswith(b'HTTP/1.1 200'))
        conf = (w / 'run/nginx.conf').read_text()
        check("nombre de places et de processus appliqué",
              'worker_connections 512;' in conf and 'worker_processes 2;' in conf)
        # Port 80 : défi ACME servi, API refusée (426), pages redirigées.
        (w / "acme/.well-known/acme-challenge").mkdir(parents=True, exist_ok=True)
        (w / "acme/.well-known/acme-challenge/jeton").write_text("preuve")
        def http80(path):
            with socket.create_connection(("127.0.0.1", p80), timeout=5) as s:
                s.sendall(b"GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % (path, API.encode()))
                out = b""
                while (c := s.recv(4096)):
                    out += c
                return out
        check("défi ACME servi sur le port 80", http80(b"/.well-known/acme-challenge/jeton").endswith(b"preuve"))
        check("API en clair : 426", http80(b"/api/v1/rover/bases").startswith(b"HTTP/1.1 426"))
        check("pages en clair : redirection HTTPS", http80(b"/rover").startswith(b"HTTP/1.1 301"))
        with ExitStack() as stack:
            for _ in range(2):
                actif = stack.enter_context(socket.create_connection(('127.0.0.1', p80), timeout=4))
                actif.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n\r\n")
                check("place HTTP occupée", read_http(actif, header_only=True).startswith(b'HTTP/1.1 301'))
            try:
                ferme = not http80(b"/rover")
            except ConnectionResetError:
                ferme = True
            check("troisième liaison HTTP refusée", ferme)
            out, _ = tls(p443, NTRIP, b"GET /STN HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
            check("NTRIP disponible pendant que les places HTTP sont prises", out.startswith(b"ICY 200 OK"))
        # Certificat Let's Encrypt déposé : pris en compte sans redémarrage, puis renouvelé.
        cert(w / "le/live/rtkc", "Lets Encrypt essai 1")
        for _ in range(40):
            time.sleep(0.25)
            _, peer = tls(p443, API, b"GET /health HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
            if "essai 1" in subject_cn(peer):
                break
        check("certificat Let's Encrypt pris en compte (rechargement)", "essai 1" in subject_cn(peer))
        cert(w / "le/live/rtkc", "Lets Encrypt essai 2")
        for _ in range(40):
            time.sleep(0.25)
            _, peer = tls(p443, NTRIP, b"GET / HTTP/1.0\r\n\r\n")
            if "essai 2" in subject_cn(peer):
                break
        check("certificat renouvelé pris en compte (NTRIP)", "essai 2" in subject_cn(peer))
        check("liaison perdue : place rendue par le frontal", LIBEREE.wait(coupe + 40 - time.monotonic()))
        check("place rendue par le délai du frontal, pas par une fermeture", time.monotonic() - coupe > 20)
        check("nginx toujours en marche", proc.poll() is None)
    except Exception:
        proc.terminate()
        print(proc.communicate(timeout=10)[0].decode(errors="replace"))
        raise
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        back.shutdown()
        caster.shutdown()
        shutil.rmtree(w, ignore_errors=True)
    print(f"{ok} vérifications du frontal réussies")


def start(w, caster_port, back_port):
    p443, p80 = free_port(), free_port()
    env = dict(os.environ, PUBLIC_API_NAME=API, PUBLIC_NTRIP_NAME=NTRIP,
               FRONTAL_TEMPLATE=str(HERE / "nginx.conf.template"), FRONTAL_RUN_DIR=str(w / "run"),
               LE_DIR=str(w / "le"), ACME_ROOT=str(w / "acme"),
               NGINX_LOAD_STREAM=f"load_module {STREAM_MODULE};" if Path(STREAM_MODULE).exists() else "",
               LISTEN_HTTPS=f"127.0.0.1:{p443}", LISTEN_HTTP=f"127.0.0.1:{p80}",
               INNER_API_PORT=str(free_port()), INNER_NTRIP_PORT=str(free_port()), INNER_HTTP_PORT=str(free_port()),
               CASTER_UPSTREAM=f"127.0.0.1:{caster_port}", BACKOFFICE_UPSTREAM=f"http://127.0.0.1:{back_port}",
               FRONTAL_CHECK_S="1")
    proc = subprocess.Popen(["sh", str(HERE / "entrypoint.sh")], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    for _ in range(50):
        try:
            socket.create_connection(("127.0.0.1", p443), timeout=0.2).close()
            break
        except OSError:
            time.sleep(0.1)
    return proc, p443


def tls_open(port, name):
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    raw = socket.create_connection(("127.0.0.1", port), timeout=10, source_address=(CLIENT, 0))
    return ctx.wrap_socket(raw, server_hostname=name)


def reel(caster_port, back_port, mount):
    """Frontal devant le vrai caster et le vrai back-office (essai de bout en bout)."""
    w = Path(tempfile.mkdtemp(prefix="frontal-"))
    os.chmod(w, 0o755)
    proc, p443 = start(w, caster_port, back_port)
    done = []
    try:
        out, _ = tls(p443, API, b"GET /api/v1/rover/bases HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        assert out.startswith(b"HTTP/1.1 200"), out.splitlines()[0][:200]
        bases = json.loads(http_body(out))["bases"]
        assert any(b["mountpoint"] == mount for b in bases), [b["mountpoint"] for b in bases]
        done.append(f"API des rovers ({len(bases)} bases)")
        out, _ = tls(p443, API, b"GET /api/v1/auth/me HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n" % API.encode())
        assert out.startswith(b"HTTP/1.1 404"), out[:120]
        done.append("administration fermée")
        # NTRIP 2 en TLS au travers du frontal : en-tête 200 puis une trame RTCM.
        with tls_open(p443, NTRIP) as s:
            s.sendall(f"GET /{mount} HTTP/1.1\r\nHost: {NTRIP}\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP banc-frontal\r\n\r\n".encode())
            head = read_http(s, header_only=True)
            assert head.startswith(b"HTTP/1.1 200"), head[:200]
            data = b""
            t0 = time.time()
            while b"\xd3" not in data and time.time() - t0 < 10:
                data += s.recv(4096)
            assert b"\xd3" in data, data[:60]
        done.append("NTRIP 2 en TLS")
        # Passerelle WebSocket : ticket, puis flux NTRIP en trames binaires, au travers du frontal.
        out, _ = tls(p443, API, b"POST /api/v1/rover/ws-ticket HTTP/1.1\r\nHost: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" % API.encode())
        assert out.startswith(b"HTTP/1.1 20"), out.splitlines()[0][:200]
        ticket = json.loads(http_body(out))["ticket"]
        with tls_open(p443, API) as s:
            key = base64.b64encode(os.urandom(16)).decode()
            s.sendall((f"GET /api/v1/rover/ntrip/{mount}?ticket={ticket} HTTP/1.1\r\nHost: {API}\r\n"
                       f"Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                       f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n").encode())
            head = read_http(s, header_only=True)
            assert head.startswith(b"HTTP/1.1 101"), head[:200]
            data = b""
            t0 = time.time()
            while len(data) < 4 and time.time() - t0 < 10:
                data += s.recv(4096)
            assert data[0] & 0x0F == 0x2, data[:8]  # trame binaire
        done.append("passerelle WebSocket")
    except (json.JSONDecodeError, UnicodeDecodeError):
        raise SystemExit("frontal HTTP : corps JSON incomplet ou invalide")
    except Exception:
        proc.terminate()
        print(proc.communicate(timeout=10)[0].decode(errors="replace"), file=sys.stderr)
        raise
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        shutil.rmtree(w, ignore_errors=True)
    print(", ".join(done))


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "--reel":
        reel(int(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
    else:
        main()
