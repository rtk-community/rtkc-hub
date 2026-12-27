# SPDX-License-Identifier: AGPL-3.0-or-later
"""Pile C isolée sur la boucle locale, d'après charge-hub.sh."""
import base64
import http.client
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import ssl
import subprocess
import time

BASES = {"END1": 45.0, "END2": 45.09}

RACINE = Path(__file__).resolve().parents[2]
CASTER = RACINE / "target/caster-c23/caster"
IP = "127.0.0.1"
SOURCE, ADMIN, TLS, HUB, PG = 13101, 13103, 13102, 19080, 15432
YAML = f"""listen:
  - port: {SOURCE}
    ip: {IP}
    no_adm: true
  - port: {ADMIN}
    ip: {IP}
  - port: {TLS}
    ip: {IP}
    no_adm: true
    tls: true
    tls_full_certificate_chain: cert.pem
    tls_private_key: cle.pem
host_auth_file: host.auth
blocklist_file: gen/blocklist
source_auth_file: gen/source.auth
rover_auth_file: gen/rover.auth
sourcetable_file: gen/sourcetable.dat
admin_user: admin
near_respect_rights: true
metrics: true
virtual_api: true
log_level: WARNING
log: /dev/stderr
access_log: /dev/null
"""
SQL = """
SELECT json_build_object('db_octets', pg_database_size(current_database()),
  'connexions', (SELECT count(*) FROM pg_stat_activity WHERE datname=current_database()),
  'qc', coalesce(json_object_agg(mountpoint, ligne), '{}'))
FROM (SELECT mountpoint, json_build_object('epoques', sum(epochs), 'crc', sum(crc_errors),
             'trames', sum(frames), 'latence_max_ms', max(latency_ms_max)) AS ligne
      FROM stream_qc WHERE at > now() - interval '60 seconds'
      AND mountpoint IN ('END1', 'END2') GROUP BY mountpoint) q
"""


def api(route="/health", donnees=None, jeton=None, methode="POST"):
    c = http.client.HTTPConnection(IP, HUB, timeout=4)
    try:
        entetes = {"Content-Type": "application/json"}
        if jeton:
            entetes["Authorization"] = "Bearer " + jeton
        c.request(methode if donnees else "GET", route, json.dumps(donnees) if donnees else None, entetes)
        r = c.getresponse()
        if r.status not in (200, 201):
            raise RuntimeError(f"{route} HTTP {r.status}")
        doc = json.load(r)
        if jeton and not doc.get("caster_reloaded"):
            raise RuntimeError("configuration non appliquée " + route)
        return doc
    finally:
        c.close()


def sain():
    h = api()
    return h["db"] and h["caster"] and h["auth"] == "on"


def attendre(nom, pret):
    limite = time.monotonic() + 120
    while time.monotonic() < limite:
        try:
            if pret():
                return
        except (OSError, subprocess.CalledProcessError):
            pass
        time.sleep(1)
    raise RuntimeError("indisponible " + nom)


class Pile:
    def __init__(self, dossier):
        self.dossier = dossier
        self.services = {}
        self.env = dict(PATH=os.environ["PATH"], HOME=str(dossier), LC_ALL="C", MH_LOG="warn")

    def commande(self, *args):
        return subprocess.run(args, cwd=self.dossier, env=self.env, timeout=60,
                              check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True).stdout

    def lancer(self, nom, *args):
        with (self.dossier / (nom + ".log")).open("wb") as sortie:
            self.services[nom] = subprocess.Popen(args, cwd=self.dossier, env=self.env, start_new_session=True,
                                                  stdin=subprocess.DEVNULL, stdout=sortie, stderr=sortie)

    def fermer(self):
        for nom, p in reversed(self.services.items()):
            try:
                # Inclure mh-poller dans l'arrêt du Hub. Arrêt rapide du seul cluster temporaire.
                os.killpg(p.pid, signal.SIGINT if nom == "postgres" else signal.SIGTERM)
                p.wait(timeout=45)
            except ProcessLookupError:
                p.wait()
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait()

    def sql(self, requete=SQL):
        return json.loads(self.commande("psql", "-XAtq", "-v", "ON_ERROR_STOP=1", "-c", requete))

    def demarrer(self):
        if os.getuid() == 0 or {n for _, n in socket.if_nameindex()} != {"lo"}:
            raise RuntimeError("compte non privilégié et boucle locale seule requis")
        d = self.dossier
        if not os.access(CASTER, os.X_OK):
            raise RuntimeError("construire le caster C23")
        # Le même montage que charge-hub.sh, sans compilation ni téléchargement durant l'essai.
        cmd = 'set -eu; . "$1"; HUB_C_SANS_CONSTRUCTION=1 hub_c_programmes "$PWD/bin" "$PWD/construction.log"; env -0'
        sortie = self.commande("bash", "-c", cmd, "banc", RACINE / "scripts/hub-c-programmes.sh")
        self.env.update(l.split("=", 1) for l in sortie.split("\0") if l.startswith("MH_"))
        for rep in ["gen", "archive", "tls", "surveys", "updates"]:
            (d / rep).mkdir()
        for port in (SOURCE, ADMIN, TLS, HUB, PG):
            with socket.socket() as test:
                test.bind((IP, port))
        cle = secrets.token_hex(24)
        (d / "mdp").write_text(cle + "\n")
        self.commande("initdb", "-D", "pg", "-U", "hub", "-E", "UTF8", "--auth=scram-sha-256", "--pwfile=mdp")
        (d / "mdp").unlink()
        self.lancer("postgres", "postgres", "-D", "pg", "-h", IP, "-p", str(PG), "-c", "unix_socket_directories=")
        self.env.update(PGHOST=IP, PGPORT=str(PG), PGDATABASE="postgres", PGUSER="hub", PGPASSWORD=cle)
        attendre("PostgreSQL", lambda: self.sql("SELECT 1") == 1)
        (d / "req.cnf").write_text("[req]\ndistinguished_name = dn\n[dn]\n")
        self.commande("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "10",
                      "-config", "req.cnf", "-addext", "basicConstraints=critical,CA:FALSE",
                      "-addext", "keyUsage=critical,digitalSignature,keyEncipherment", "-addext", "extendedKeyUsage=serverAuth",
                      "-subj", "/CN=" + IP, "-addext", "subjectAltName=IP:" + IP,
                      "-keyout", "cle.pem", "-out", "cert.pem")
        self.tls = ssl.create_default_context(cafile=str(d / "cert.pem"))
        mapi = secrets.token_hex(24)
        (d / "caster.yaml").write_text(YAML)
        (d / "host.auth").write_text("# vide\n")
        (d / "blocklist").write_text(IP + " -1\n")
        shutil.copyfile(d / "blocklist", d / "gen/blocklist")
        (d / "gen/source.auth").write_text(f"admin:admin:{mapi}\n")
        (d / "gen/rover.auth").write_text("public:*\n")
        header = RACINE / "deploy/caster/sourcetable.header"
        shutil.copyfile(header, d / "gen/sourcetable.dat")
        self.lancer("caster", CASTER, "-c", d / "caster.yaml")
        self.env.update(DATABASE_URL=f"postgres://hub:{cle}@{IP}:{PG}/postgres",
                        CASTER_HOST=IP, CASTER_PORT=str(SOURCE), CASTER_ADM_PORT=str(ADMIN),
                        MAPI_USER="admin", MAPI_PASSWORD=mapi, NTRIP_SERVICE_PASSWORD=secrets.token_hex(24),
                        CASTER_CONFIG_DIR=str(d / "gen"), SOURCETABLE_HEADER=str(header),
                        BLOCKLIST_BASE=str(d / "blocklist"), JWT_SECRET=secrets.token_hex(32),
                        ADMIN_PASSWORD=secrets.token_hex(24), HUB_BIND=f"{IP}:{HUB}",
                        HUB_ADMIN_NETWORKS=IP + "/32", HUB_TLS_DIR=str(d / "tls"),
                        HUB_ARCHIVE_DIR=str(d / "archive"), HUB_ARCHIVE_DAYS="2", HUB_UPDATES_DIR=str(d / "updates"),
                        SURVEY_DOWNLOAD="0", SURVEY_DIR=str(d / "surveys"))
        self.lancer("hub", d / "bin/backoffice")
        attendre("Hub et caster", sain)
        jeton = api("/api/v1/auth/login", dict(username="admin", password=self.env["ADMIN_PASSWORD"]))["token"]
        mots = {}
        for mp, lat in BASES.items():
            b = api("/api/v1/bases", dict(mountpoint=mp, lat=lat, lon=3.0, qc_enabled=True), jeton)
            mots[mp] = b["source_credentials"]["password"]
        self.comptes = {}
        for mp in BASES:
            nom = "test-" + mp
            compte = api("/api/v1/rover-accounts", dict(username=nom, all_mounts=True), jeton)
            self.comptes[mp] = nom + ":" + compte["password"]
        api("/api/v1/rover-access", dict(reserve_all=True), jeton, "PUT")
        origine = int(time.time()) // 3600 * 3600
        for i, (mp, lat) in enumerate(BASES.items(), 1):
            self.lancer(mp, d / "bin/gnss-sim", "world", IP, str(SOURCE), mp, mots[mp], f"lat={lat}",
                        "lon=3.0", "h=300", "systems=GERC", f"t0={origine}", f"rcv_seed={i}")
        self.lancer("qc", d / "bin/gnss-qc")

        def qc_pret():
            qc = self.sql()["qc"]
            return all(mp in qc and qc[mp]["epoques"] > 0 for mp in BASES)

        attendre("observations QC", qc_pret)


def connecter(pile, mp):
    with socket.create_connection((IP, TLS), timeout=4) as brut:
        s = pile.tls.wrap_socket(brut, server_hostname=IP)
    try:
        auth = base64.b64encode(pile.comptes[mp].encode()).decode()
        s.sendall((f"GET /{mp} HTTP/1.1\r\nHost: {IP}:{TLS}\r\nNtrip-Version: Ntrip/2.0\r\n"
                   f"User-Agent: NTRIP banc-local\r\nAuthorization: Basic {auth}\r\n\r\n").encode())
        # Le caster renvoie le RTCM brut. Ne pas consommer la première trame avec l'en-tête.
        tete = bytearray()
        while not tete.endswith(b"\r\n\r\n"):
            b = s.recv(1)
            if not b or len(tete) >= 8192:
                raise RuntimeError("réponse NTRIP incomplète " + mp)
            tete.extend(b)
        if not tete.startswith(b"HTTP/1.1 200 ") or b"gnss/data" not in tete:
            raise RuntimeError("flux NTRIP refusé " + mp)
        return s
    except BaseException:
        s.close()
        raise
