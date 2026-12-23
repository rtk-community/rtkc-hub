#!/usr/bin/env python3
"""Vérification de bout en bout, étape 3, second volet : Station, rover et hub, en C comme en Rust.

Deux piles tournent côte à côte dans l'espace réseau privé de verif_cadre.py :

  pile Rust : caster + hub C (mh-backoffice, mh-poller) + Station Rust + rover Rust
  pile C    : caster + hub C (mh-backoffice, mh-poller) + Station C + rover C

Sortie du Rust, étape 4 (décision du propriétaire du 16/12/2026) : le hub est le hub C des deux
côtés (« C des deux côtés ») ; ce qui est comparé est la Station et le rover, Rust contre C, face au
même hub. Le hub C, lui, a été prouvé contre le hub Rust par verif-hub-complet et verif-integration,
dont le côté Rust est figé (tests/reference-rust). Le hub ne peut pas être figé ici : il est
l'interlocuteur vivant de la Station (appairage signé, jetons, AC tirés à chaque passage).
--rust-dir (hub Rust côté Rust, comme avant) reste possible tant que le hub Rust est dans le dépôt.

Le caster est le vrai caster du dépôt (caster C23 de la copie épinglée caster/, construit par
scripts/caster-c23.sh), le même des deux côtés. L'adresse NTRIP publique du hub, que la Station
reçoit à l'appairage, est un relais devant ce caster (classe Relais : la sonde réseau du diagnostic
de la Station y est relevée et comparée, sans devenir une session du caster). Déroulé, le même
pour les deux piles, au même instant :
  0. la Station démarre seule ; par sa page « Relier au hub » : une demande annulée, une adresse où
     rien n'écoute, une machine intercalée entre la Station et le hub (certificat étranger à l'AC
     annoncée, puis AC remplacée), un hub qui a déjà trop de demandes en attente ;
  1. la Station demande à être reliée (adresse du back-office telle qu'on la copie du navigateur :
     elle trouve seule l'adresse HTTPS d'appairage, contrat 20) ; l'opérateur du hub accepte avec le
     code lu sur la Station ; la Station enregistre sa liaison, confirme, et sort avec le code 76
     pour être relancée ;
  2. la télémétrie est activée par la page des réglages de la Station ;
  3. la Station pousse son flux au caster du hub avec les identifiants reçus ; s'y branchent : le
     rover (avec son faux récepteur NMEA), un client NTRIP, et la passerelle WebSocket du hub
     (ticket d'un appareil de rover) ;
  4. le faux récepteur de la Station parle : le flux descend toute la chaîne ;
  5. mise à jour de la Station par le hub (contrat 17) : version publiée et signée par le hub, plan
     de déploiement, téléchargement, bascule (code 75), relance par le vrai lanceur
     (deploy/station/station-launcher.sh), confirmation au hub ;
  6. le hub s'arrête : la Station diffuse toujours, puis se relie seule à son retour ;
  7. le hub revient avec le certificat d'une autre AC : la Station le refuse sans lui montrer son
     jeton, et diffuse toujours ; puis le hub retrouve son AC ;
  8. une Station à trois récepteurs : une seule démarche, trois bases, sans rien saisir.

Vérifié sur chaque pile, et comparé entre les deux : réponses de la page de la Station et de l'API
du hub, octets reçus par le client NTRIP, par la passerelle WebSocket et par le récepteur du rover,
état de la Station et du rover, ce que le hub sait de la Station (jeton utilisé, télémétrie) et du
rover (session, position), tables du hub.

Variante « Station C seule » (`--station-c-seule`, `make verif-station-chaine-c`) : la Station C
prend aussi la place de la Station Rust dans la pile Rust (rover Rust inchangé, hub comme
ci-dessus). Preuve de référence depuis la décision du propriétaire du 16/12/2026 (la Station passe
sans Rust) : chaque contrôle de chaque pile reste fait, et la comparaison mesure toujours le rover C
(et le hub C avec --rust-dir) contre sa version Rust, avec la même Station ; la parité de la
Station elle-même avec la Station Rust n'est plus mesurée ici (dernier résultat :
c_port/docs/station-parite-instantane.md).

    python3 -I tools/verif_station_chaine.py [--rust-dir …/target/debug] --c-dir build --caster …/caster \\
        --station-rust … --station-c … --rover-rust … --rover-c … [--temoin]
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import traceback
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]

TOML_STATION = """[station]
name = "Station de la chaine"

[api]
listen = "127.0.0.1:{api}"

[[pipeline]]
id = "base"

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"

[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:{tcp}"
max_clients = 2
"""

TOML_ROVER = """version = 1

[receiver]
kind = "tcp"
address = "127.0.0.1:{rx}"

[ntrip]
host = "127.0.0.1"
port = {ntrip}
mountpoint = "BASE"
version = 1
gga_interval_s = 1
wait_position_s = 20

[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:{nmea}"
max_clients = 2

[api]
listen = "127.0.0.1:{api}"

[hub]
url = "http://127.0.0.1:{hub}"
token_file = "{jeton}"
"""

REGLES_BASES = {
    'colonnes_masquees': {
        'station_tokens': {'token_id': 'aleatoire', 'secret_hash': 'prefixe_phc'},
        'pairing_requests': {'id': 'aleatoire', 'hub_nonce': 'aleatoire', 'code': 'aleatoire', 'token': 'aleatoire',
                             'token_id': 'aleatoire', 'station_pub': 'cle_de_la_station',
                             'commitment': 'alea_de_la_station', 'station_nonce': 'alea_de_la_station',
                             'ca_fp': 'empreinte_de_l_ac_du_hub'},
        'bases': {'source_password': 'aleatoire'},
        # bytes : cumul des octets reçus, tenu à jour à chaque fenêtre de 10 s (migration 0069,
        # PR 72) : compté à l'instant du relevé, comme qc_seq. Les octets de chaque fenêtre
        # (stream_qc) restent comparés, et la règle du cumul a son essai (verif_station_lectures.py).
        'station_generations': {'caster_session_id': 'numero_de_session_du_caster', 'bytes': 'compte_a_l_instant'},
        # Télémétrie : identifiant d'échantillon tiré par la Station, corps daté (empreinte).
        'station_idempotency': {'idem_key': 'aleatoire', 'body_sha256': 'empreinte_d_un_corps_date'},
        # (session_id : numéro du hub, pris dans une séquence que chaque collecte du caster avance)
        'rover_watch': {'device_id': 'aleatoire', 'session_id': 'numero_de_session_du_hub'},
        # Compteurs à l'instant du relevé : fenêtres de 10 s du contrôle qualité (comptées depuis
        # l'instant où il s'est branché) et événements, dont les « constats du flux » (ci-dessous).
        'station_state': {'qc_seq': 'compte_a_l_instant', 'event_seq': 'compte_a_l_instant'},
        'station_events': {'seq': 'compte_a_l_instant'},
        'rover_devices': {'id': 'aleatoire', 'token_hash': 'prefixe_phc', 'ntrip_user_hash': 'aleatoire'},
    },
    # « Constats du flux » : recalculés chaque minute par la tâche de fond du hub, sur la dernière
    # fenêtre d'une minute du contrôle qualité. Lequel des constats est en base à un instant donné
    # dépend de deux horloges propres à chaque pile (la minute de la tâche de fond, la minute du
    # contrôle qualité). Les fenêtres elles-mêmes sont comparées valeur par valeur (relevé « première
    # fenêtre d'une minute »), et le calcul des constats l'est par le banc du hub (étape 1).
    'lignes_comparees': {'station_events': "type <> 'advice_changed'"},
    'masques_regex': {
        'pairing_requests': {'links': [r'^(st1\.[A-Za-z0-9]{12}\.[A-Za-z0-9]{32}|[A-Za-z0-9]{12})$', '<aleatoire>']},
        'alerts': {'key': [r'^(pairing(?:-auto)?):pr1\.[A-Za-z0-9]{12}$', r'\1:<id>']},
    },
    'cles_json_masquees': {'moderation_log': {'details': ['token_id', 'id']}, 'alerts': {'data': ['id']},
                           'station_idempotency': {'response': ['accepted_at_utc', 'sample_id']}},
}


TOML_TROIS = """mode = "pro"

[station]
name = "Station aux trois recepteurs"

[api]
listen = "127.0.0.1:{api}"
"""

TOML_TROIS_CHAINE = """
[[pipeline]]
id = "{id}"
enabled = false

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"

[pipeline.station]
receiver = "{id}"
llh = [44.61, 4.47, 300.0]

[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {autre}
mountpoint = "{mp}"
password_file = "secrets/c-{mp}"
"""

# (identifiant de la chaîne et modèle du récepteur, nom de base repris de son caster actuel)
TROIS = [('septentrio-mosaic-x5', 'TROIS'), ('um980', 'TROIS2'), ('x20p', 'TROIS4')]
LANCEUR = ICI.parent.parent.parent / 'deploy' / 'station' / 'station-launcher.sh'


class Intercalee:
    """Machine intercalée entre la Station et le hub : elle termine le TLS avec son propre
    certificat (sa propre AC) et relaie chaque requête au vrai hub. `reecrire` : elle remplace aussi
    l'AC annoncée par le hub par la sienne, pour que son certificat soit accepté. Garde la liste des
    requêtes que la Station lui a confiées."""

    def __init__(self, dossier, port_hub, reecrire):
        self.port_hub, self.reecrire, self.appels, self.fin = port_hub, reecrire, [], threading.Event()
        dossier.mkdir(parents=True, exist_ok=True)
        d = str(dossier)

        def run(*a):
            subprocess.run(list(a), check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/ac.key', '-out', f'{d}/ac.pem',
            '-days', '2', '-subj', '/CN=AC de la machine intercalee')
        run('openssl', 'req', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/f.key', '-out', f'{d}/f.csr', '-subj', '/CN=127.0.0.1')
        (dossier / 'ext.cnf').write_text('subjectAltName=IP:127.0.0.1\nbasicConstraints=critical,CA:FALSE\n'
                                         'keyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n')
        run('openssl', 'x509', '-req', '-in', f'{d}/f.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key', '-CAcreateserial',
            '-out', f'{d}/f.pem', '-days', '2', '-extfile', f'{d}/ext.cnf')
        self.ca_pem = (dossier / 'ac.pem').read_text()
        der = ssl.PEM_cert_to_DER_cert(self.ca_pem)
        self.empreinte = hashlib.sha256(der).hexdigest()
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(f'{d}/f.pem', f'{d}/f.key')
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.s.settimeout(0.3)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin.is_set():
            try:
                c, _ = self.s.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    @staticmethod
    def _message(lire):
        """Tête et corps (Content-Length) d'un message HTTP ; None si la connexion se ferme avant."""
        x = b''
        while b'\r\n\r\n' not in x:
            y = lire(65536)
            if not y:
                return None
            x += y
        tete, _, corps = x.partition(b'\r\n\r\n')
        n = 0
        for l in tete.split(b'\r\n')[1:]:
            k, _, v = l.partition(b':')
            if k.strip().lower() == b'content-length':
                n = int(v.strip())
        while len(corps) < n:
            y = lire(65536)
            if not y:
                break
            corps += y
        return tete, corps[:n]

    def _servir(self, c):
        try:
            c.settimeout(20)
            tls = self.ctx.wrap_socket(c, server_side=True)
        except (OSError, ssl.SSLError):
            c.close()
            return
        try:
            while not self.fin.is_set():
                m = self._message(tls.recv)
                if m is None:
                    return
                tete, corps = m
                lignes = tete.split(b'\r\n')
                methode, chemin = lignes[0].split(b' ')[:2]
                self.appels.append(f'{methode.decode()} {chemin.decode()}')
                # Relais au vrai hub, une connexion par requête.
                en_tetes = [l for l in lignes[1:] if l.split(b':')[0].strip().lower() not in (b'connection', b'host')]
                en_tetes += [f'Host: 127.0.0.1:{self.port_hub}'.encode(), b'Connection: close']
                amont = ssl._create_unverified_context().wrap_socket(
                    socket.create_connection(('127.0.0.1', self.port_hub), timeout=20), server_hostname='127.0.0.1')
                amont.sendall(lignes[0] + b'\r\n' + b'\r\n'.join(en_tetes) + b'\r\n\r\n' + corps)
                r = self._message(amont.recv)
                amont.close()
                if r is None:
                    return
                rt, rc = r
                try:
                    j = json.loads(rc)
                except ValueError:
                    j = None
                if isinstance(j, dict) and isinstance(j.get('pairing_url'), str):
                    # Annonce du hub : la machine intercalée s'y présente comme l'adresse d'appairage.
                    j['pairing_url'] = f'https://127.0.0.1:{self.port}'
                    rc = json.dumps(j).encode()
                if self.reecrire:
                    if isinstance(j, dict) and 'ca_pem' in j:
                        avant = str(j.get('ca_fingerprint_sha256') or '')
                        e = self.empreinte
                        if ':' in avant:
                            e = ':'.join(e[i:i + 2] for i in range(0, len(e), 2))
                        if avant.upper() == avant and avant.lower() != avant:
                            e = e.upper()
                        j['ca_pem'], j['ca_fingerprint_sha256'] = self.ca_pem, e
                        rc = json.dumps(j).encode()
                rl = [l for l in rt.split(b'\r\n') if l.split(b':')[0].strip().lower() not in (b'content-length', b'connection')]
                tls.sendall(b'\r\n'.join(rl) + f'\r\nContent-Length: {len(rc)}\r\n\r\n'.encode() + rc)
        except (OSError, ssl.SSLError, ValueError):
            pass
        finally:
            try:
                tls.close()
            except OSError:
                pass

    def fermer(self):
        self.fin.set()
        self.s.close()


class Relais:
    """Relais TCP entre la Station et le caster de sa pile (adresse NTRIP publique du hub,
    HUB_PUBLIC_CASTER_PORT, que l'appairage donne à la Station). Une connexion qui envoie des octets
    est transmise telle quelle au caster, dans les deux sens. Une connexion fermée sans un octet,
    la sonde réseau du diagnostic de la Station (st_diag.c, toutes les 60 s : connexion TCP vide),
    est comptée ici et ne va pas au caster : celui-ci la listait comme un client sans point de
    montage le temps de lire sa fin, et le relevé des 5 s du hub la gardait ou non selon l'instant
    (sessions « client » fermées en plus dans une pile, verif-station-chaine du 17/12/2026). Le
    pilote vérifie et compare que la sonde est bien arrivée (`vides`)."""

    def __init__(self):
        self.amont = None
        self.vides = self.transmises = 0
        self.verrou = threading.Lock()
        self.fin = threading.Event()
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(64)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin.is_set():
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    @staticmethod
    def _pomper(a, b):
        try:
            while True:
                x = a.recv(65536)
                if not x:
                    break
                b.sendall(x)
        except OSError:
            pass
        try:
            b.shutdown(socket.SHUT_WR)
        except OSError:
            pass

    def _servir(self, c):
        u = None
        try:
            premier = c.recv(65536)
            if not premier:
                with self.verrou:
                    self.vides += 1
                return
            u = socket.create_connection(('127.0.0.1', self.amont), timeout=20)
            u.settimeout(None)
            u.sendall(premier)
            with self.verrou:
                self.transmises += 1
            t = threading.Thread(target=self._pomper, args=(u, c), daemon=True)
            t.start()
            self._pomper(c, u)
            t.join()
        except OSError:
            pass
        finally:
            for x in (c, u):
                if x is not None:
                    try:
                        x.close()
                    except OSError:
                        pass

    def fermer(self):
        self.fin.set()
        self.s.close()


def phrase(corps):
    cs = 0
    for b in corps.encode():
        cs ^= b
    return f'${corps}*{cs:02X}\r\n'.encode()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--rust-dir', help='programmes Rust du hub (target/debug) ; absent : hub C des deux côtés')
    ap.add_argument('--c-dir', required=True, help='programmes C du hub (build)')
    ap.add_argument('--caster', required=True)
    ap.add_argument('--station-rust', help='inutile avec --station-c-seule')
    ap.add_argument('--station-c', required=True)
    ap.add_argument('--rover-rust', required=True)
    ap.add_argument('--rover-c', required=True)
    ap.add_argument('--secondes', type=int, default=30, help='durée du flux mesuré (une époque par seconde)')
    ap.add_argument('--temoin', action='store_true', help='pile Rust contre une seconde pile Rust (réglage des masques)')
    ap.add_argument('--station-c-seule', action='store_true',
                    help='la Station C dans les deux piles (sans la Station Rust)')
    args = ap.parse_args()
    if not args.station_c_seule and not args.station_rust:
        ap.error('--station-rust est demandé, sauf avec --station-c-seule')
    if args.station_c_seule and args.temoin:
        ap.error('--temoin et --station-c-seule s\'excluent')
    if args.station_c_seule:
        args.station_rust = args.station_c
        print('Station C seule : la Station C dans les deux piles ; parité de la Station avec le Rust NON VÉRIFIÉE ici')
    os.environ['BANC_DIR'] = os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif4')
    import banc
    import compare_qc_service as qcs
    import verif_cadre as cadre
    import verif_hub_complet as vhc
    import verif_integration as vi
    import verif_station as vs
    cadre.entrer_espace(__file__)
    libelles = json.loads(banc.ECARTS_C.read_text(encoding='utf-8'))['station_chaine']['hub_not_found']

    class RecepteurRover(vs.Ecoute):
        """Faux récepteur du rover : une position NMEA (RMC et GGA, solution fixe) par seconde ;
        garde ce que le rover lui écrit (les corrections RTCM reçues du caster)."""

        def __init__(self, port):
            self.recu = bytearray()
            super().__init__(port)

        def servir(self, c):
            c.settimeout(0.2)
            k, prochain = 0, time.time()
            while not self.fin.is_set():
                if time.time() >= prochain:
                    t = f'1200{k % 60:02d}.00'
                    c.sendall(phrase(f'GNRMC,{t},A,4500.60000,N,00300.60000,E,0.010,,281126,,,R,V')
                              + phrase(f'GNGGA,{t},4500.60000,N,00300.60000,E,4,12,0.60,310.000,M,48.000,M,1.0,0001'))
                    k += 1
                    prochain += 1.0
                try:
                    x = c.recv(65536)
                except socket.timeout:
                    continue
                if not x:
                    return
                self.recu += x

    class RecepteurStation(vs.Ecoute):
        """Faux récepteur de la Station, piloté : le pilote lui confie chaque morceau, envoyé à la
        connexion en cours (la Station se rebranche à chaque relance)."""

        def __init__(self, port):
            self.conn = None
            super().__init__(port)

        def servir(self, c):
            self.conn = c
            c.settimeout(0.5)
            while not self.fin.is_set() and self.conn is c:
                try:
                    if not c.recv(4096):
                        return
                except socket.timeout:
                    continue

        def envoyer(self, octets):
            # Quatre trames à la fois, 5 ms entre deux envois : comme un récepteur sur sa liaison série,
            # pas un paquet d'un coup (le rover écarte des trames quand sa file déborde).
            fr = qcs.trames(octets)
            try:
                for i in range(0, len(fr), 4):
                    if self.conn:
                        self.conn.sendall(b''.join(fr[i:i + 4]))
                    time.sleep(0.005)
            except OSError:
                pass

    class Programme:
        """La Station ou le rover d'une pile, relançable (la Station sort avec le code 76, ou 75
        après une mise à jour, quand elle demande à être relancée)."""

        def __init__(self, nom, cmd, dossier):
            self.nom, self.cmd, self.d, self.proc = nom, [str(c) for c in cmd], dossier, None
            self.env = {'PATH': '/usr/bin:/bin', 'HOME': str(dossier), 'RUST_LOG': 'info',
                        'STATION_BASE_DIR': str(dossier), 'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                        'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}

        def lancer(self):
            self.journal = (self.d / f'{self.nom}.log').open('ab')
            self.proc = subprocess.Popen(self.cmd, cwd=self.d, stdout=self.journal, stderr=subprocess.STDOUT, env=self.env)

        def attendre_fin(self, delai):
            try:
                return self.proc.wait(timeout=delai)
            except subprocess.TimeoutExpired:
                return None

        def arreter(self):
            if self.proc and self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait(timeout=5)
            return self.proc.returncode if self.proc else None

        def texte(self):
            f = self.d / f'{self.nom}.log'
            return f.read_text(errors='replace') if f.exists() else ''

    def attendre_http(port, chemin='/health', delai=30):
        fin = time.time() + delai
        while time.time() < fin:
            if vs.http(port, 'GET', chemin, delai=2)[0]:
                return True
            time.sleep(0.1)
        return False

    d_c = Path(args.c_dir).resolve()
    args.c = str(d_c / vhc.PROGRAMMES['c']['backoffice'])
    # Sans --rust-dir : hub C des deux côtés (seules la Station et le rover diffèrent).
    args.hub_c_partout = not args.rust_dir
    args.rust = str(Path(args.rust_dir).resolve() / 'backoffice') if args.rust_dir else args.c
    args.caster = str(Path(args.caster).resolve())
    args.poller = args.hubctl_rust = args.hubctl_c = None
    args.sans_poller = False
    stations = {'rust': Path(args.station_rust).resolve(),
                'c': Path(args.station_rust if args.temoin else args.station_c).resolve()}
    rovers = {'rust': Path(args.rover_rust).resolve(), 'c': Path(args.rover_rust if args.temoin else args.rover_c).resolve()}
    if args.temoin and args.rust_dir:
        vhc.PROGRAMMES['c'] = vhc.PROGRAMMES['rust']
        args.c_dir, args.c = args.rust_dir, args.rust
    # Les deux piles n'emploient que 127.0.0.1 : aucune adresse de pair posée sur la boucle locale.
    pil = cadre.ouvrir(args, REGLES_BASES, conteneur=False, pairs=False)
    pil.rg_bases['tables_fond'] = list(pil.rg_bases['tables_fond']) + vhc.TABLES_HORLOGE + ['station_advice_state']
    n = args.secondes
    AMORCE, SUITE, RESTE = 60, 330, 900
    tout = vs.simuler(ICI.parent / 'build' / 'mh-gnss', pil.dossier, AMORCE + n + SUITE + RESTE, qcs, par_epoque=True)
    amorce, flux, suite = tout[:AMORCE], tout[AMORCE:AMORCE + n], tout[AMORCE + n:AMORCE + n + SUITE]
    reste = tout[AMORCE + n + SUITE:]
    trames_envoyees = set(qcs.trames(b''.join(tout)))
    piles, ecarts, progs = [], [], []
    fini = False

    def verifier(p, ok, quoi, detail=''):
        p.e.verifs.append((quoi, bool(ok), quoi, '' if ok else str(detail)[:500]))
        if not ok:
            p.defauts.append(f'{quoi} — {str(detail)[:500]}')

    def sans_reponses_du_hub(v):
        """État de la Station : les réponses du hub qu'elle garde (`resources`) portent des mesures
        du contrôle qualité et des numéros de session du caster, propres à l'instant ; n'en reste ici
        que la liste. Les réponses elles-mêmes sont comparées côté hub. Événements reçus du hub :
        sans les « constats du flux » (voir REGLES_BASES) ni les numéros qu'ils décalent."""
        if isinstance(v, dict):
            r = {}
            for k, x in v.items():
                if k == 'resources' and isinstance(x, dict):
                    r[k] = sorted(x)
                elif k == 'events' and isinstance(x, list):
                    r[k] = [dict(sans_reponses_du_hub(ev), seq='<compte>') for ev in x
                            if isinstance(ev, dict) and ev.get('type') != 'advice_changed']
                elif k == 'event_cursor':
                    r[k] = '<compte>'
                else:
                    r[k] = sans_reponses_du_hub(x)
            return r
        if isinstance(v, list):
            return [sans_reponses_du_hub(x) for x in v]
        return v

    def port_neuf(p):
        """Un port libre que cette pile n'a pas déjà donné à un autre rôle (les ports sont remplacés
        par leur rôle dans ce qui est comparé : deux rôles ne partagent pas un numéro)."""
        while True:
            port = vs.port_libre()
            if port not in p.ports.values() and port not in (p.h.port, p.h.port_tls, p.ntrip, p.relais.port):
                return port

    def page(p, chemin, corps=None, delai=40, api=None):
        """Une action sur la page locale de la Station (session ouverte)."""
        return vs.http(api or p.ports['api'], 'POST', chemin, corps if corps is not None else {}, auth=True, delai=delai)

    def sans_code(r):
        if isinstance(r[1], dict) and isinstance(r[1].get('code'), str) and re.fullmatch(r'[0-9A-Z]{4}-[0-9A-Z]{4}', r[1]['code']):
            return (r[0], dict(r[1], code='<code>'))
        return r

    def demandes(p, quand):
        """Les demandes d'appairage vues par le hub : état, qui a décidé, aléa de la Station révélé ou
        non, code calculé ou non."""
        v = p.e.sql(p.h, "SELECT concat_ws(' | ', name, state, coalesce(decided_by, '-'), "
                         "CASE WHEN station_nonce IS NULL THEN 'aléa non révélé' ELSE 'aléa révélé' END, "
                         "CASE WHEN code IS NULL THEN 'sans code' ELSE 'code calculé' END) "
                         "FROM pairing_requests ORDER BY created_at, name")
        p.e.note(f'{quand} : demandes d\'appairage vues par le hub', v.split('\n') if v else [])
        return v.split('\n') if v else []

    def liaison_vue(p):
        r = vs.http(p.ports['api'], 'GET', '/api/status', delai=10)
        hub = r[1].get('hub') if isinstance(r[1], dict) else None
        return hub if isinstance(hub, dict) else {}

    def sortie_caster(p):
        """État de la sortie de la Station vers le caster du hub."""
        r = vs.http(p.ports['api'], 'GET', '/api/status', delai=10)
        try:
            return next(o.get('state') for o in r[1]['pipelines'][0]['outputs'] if o.get('kind') == 'ntrip')
        except (KeyError, IndexError, StopIteration, TypeError):
            return None

    def flux_servi(p, secondes=6):
        """Octets reçus par un client NTRIP neuf du caster du hub pendant `secondes`."""
        c = vhc.Rover(p.ntrip, 'BASE', vhc.gga(45.02, 3.02))
        time.sleep(secondes)
        c.fermer()
        return len(c.recu)

    class Pousseur(threading.Thread):
        """Le faux récepteur des deux Stations continue de parler, une époque par seconde."""

        def __init__(self, morceaux):
            super().__init__(daemon=True)
            self.morceaux, self.fin = morceaux, threading.Event()

        def run(self):
            for m in self.morceaux:
                if self.fin.is_set():
                    return
                for p in piles:
                    p.rx.envoyer(m)
                self.fin.wait(1.0)

    def note(p, nom, valeur):
        ports = dict(p.ports, hub=p.h.port, hub_tls=p.h.port_tls, caster=p.ntrip, caster_public=p.relais.port)
        v = vs.masquer(vs.sans_taille_gzip(sans_reponses_du_hub(json.loads(json.dumps(valeur)))))
        # (clé de publication et identité du hub : tirées par chaque hub ; `backup` : nom de la copie
        # des réglages, daté ; `sentences_sent` : phrases NMEA servies jusqu'à l'instant de la lecture)
        # (`mem_available_mb`, `load1` : mémoire libre et charge de la machine d'essai à l'instant de la
        # lecture ; `gga_sent` : positions envoyées au caster par le rover, une par seconde, jusqu'à cet instant)
        v = cadre.masquer_valeurs(v, cles_en_plus=('backup', 'sentences_sent', 'hub_instance_id', 'mem_available_mb', 'load1',
                                                   'gga_sent'))
        p.e.note(nom, vs.roles(v, ports))

    try:
        for cote in ('rust', 'c'):
            pil.n_essai += 1
            # Adresse NTRIP publique du hub : le relais de cette pile, devant son caster (voir Relais).
            relais = Relais()
            piles.append(vhc.Pile(pil, cadre, banc, cote, args, tls='127.0.0.1', nom='station_rover',
                                  env={'HUB_TLS_SANS': '127.0.0.1', 'HUB_PUBLIC_CASTER_PORT': str(relais.port)}))
            relais.amont = piles[-1].ntrip
            piles[-1].relais = relais
        # Contrôle qualité et relais du hub, comme en service : la Station lit l'état de son flux au
        # hub (`/station/status`), que le contrôle qualité alimente, et n'envoie sa télémétrie qu'ensuite.
        for p in piles:
            p.lancer_services()
        time.sleep(6)   # premier tour des tâches de fond passé des deux côtés (voir verif_hub_complet.py)

        # 1. La Station démarre seule, puis demande à être reliée par sa page locale (HTTPS du hub).
        def station(p):
            d = p.e.racine / 'station'
            d.mkdir()
            p.ports = {k: vs.port_libre() for k in ('api', 'rx', 'tcp', 'rover_rx', 'rover_api', 'rover_nmea')}
            (d / 'station.toml').write_text(TOML_STATION.format(**p.ports))
            p.rx = RecepteurStation(p.ports['rx'])
            p.station = Programme('station', [stations[p.cote], '--config', d / 'station.toml'], d)
            progs.append(p.station)
            p.station.lancer()
            verifier(p, attendre_http(p.ports['api']), 'la Station démarre', p.station.texte()[-300:])
            api = p.ports['api']
            note(p, 'Station : premier mot de passe', vs.http(api, 'POST', '/api/login/setup', {'password': vs.MDP}))
            r = p.e.http(p.h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': pil.st['admin_password']})
            p.jwt = r.g('token')
        vhc.tous(piles, station)

        # 0 a. Demande annulée sur la Station : le hub en est prévenu (essai Rust
        #      `annuler_sur_la_station_previent_le_hub`). L'adresse tapée est celle du back-office.
        def annulation(p):
            r = page(p, '/api/pairing/start', {'url': f'127.0.0.1:{p.h.port}', 'pipeline': 'base'})
            verifier(p, r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'pending',
                     'demande ouverte depuis l\'adresse du back-office (la Station trouve l\'adresse d\'appairage)', r)
            note(p, 'annulation : demande ouverte', sans_code(r))
            r = page(p, '/api/pairing/cancel')
            verifier(p, r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'cancelled', 'annulation sur la Station : « cancelled »', r)
            note(p, 'annulation : réponse de la Station', r)
            vues = demandes(p, 'après l\'annulation')
            verifier(p, len(vues) == 1 and '| cancelled | station |' in vues[0], 'le hub a reçu l\'annulation, décidée par la Station', vues)
            r = page(p, '/api/pairing/poll')
            verifier(p, r[0] == 404 and isinstance(r[1], dict) and r[1].get('code') == 'no_pairing', 'suivi après annulation : 404 no_pairing', r)
            note(p, 'annulation : suivi ensuite', r)
            r = page(p, '/api/pairing/start', {'url': f'http://127.0.0.1:{p.h.port}', 'pipeline': 'base'})
            t0 = time.time()
            r2 = page(p, '/api/pairing/cancel')
            verifier(p, r[0] == 200 and r2[0] == 200 and isinstance(r2[1], dict) and r2[1].get('state') == 'cancelled'
                     and time.time() - t0 < 8, 'seconde demande annulée aussitôt (moins de 8 s)', (r, r2, round(time.time() - t0, 1)))
            note(p, 'annulation : seconde demande puis annulation', (sans_code(r), r2))
            # Rien n'écoute à l'adresse tapée : refus en clair.
            # (port réservé sans écoute, gardé jusqu'à la fin : aucun autre rôle ne reçoit ce numéro)
            p.personne = socket.socket()
            p.personne.bind(('127.0.0.1', 0))
            p.ports['personne'] = p.personne.getsockname()[1]
            r = page(p, '/api/pairing/start', {'url': f'127.0.0.1:{p.ports["personne"]}', 'pipeline': 'base'}, delai=60)
            # Écart déclaré de nom du produit. Le relevé conserve le refus intégral.
            variante = 'c' if args.station_c_seule or (p.cote == 'c' and not args.temoin) else 'rust'
            attendu = f'aucun {libelles[variante]} ne répond à « 127.0.0.1:{p.ports["personne"]} »'
            verifier(p, r[0] == 502 and isinstance(r[1], dict) and r[1].get('code') == 'hub_not_found'
                     and str(r[1].get('error', '')).startswith(attendu),
                     'adresse sans écoute : erreur explicite du Hub et adresse saisie', r)
            note(p, 'adresse où rien n\'écoute', r)
        vhc.tous(piles, annulation)

        # 0 b. Machine intercalée (essais Rust `la_station_ne_revele_rien_a_une_machine_intercalee` et
        #      `la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien`) : entre la Station et le vrai hub.
        def intercalee(p, reecrire, nom):
            m = Intercalee(p.e.racine / f'intercalee-{nom}', p.h.port_tls, reecrire)
            p.ports[f'intercalee_{nom}'] = m.port
            r = page(p, '/api/pairing/start', {'url': f'https://127.0.0.1:{m.port}', 'pipeline': 'base'}, delai=60)
            verifier(p, not (r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'pending'),
                     f'machine intercalée ({nom}) : la Station refuse la demande', r)
            note(p, f'machine intercalée ({nom}) : réponse de la Station', sans_code(r))
            time.sleep(1.0)
            appels = [re.sub(r'pr1\.[A-Za-z0-9]+', '<id>', a) for a in m.appels]
            p.e.note(f'machine intercalée ({nom}) : requêtes que la Station lui a confiées', appels)
            appels = [a for a in appels if a != 'GET /.well-known/rtkc-hub']   # lecture de l'annonce publique
            vues = demandes(p, f'machine intercalée ({nom})')
            if not reecrire:
                verifier(p, appels == ['POST /api/v1/pairing'] and vues and 'aléa non révélé' in vues[-1] and 'sans code' in vues[-1],
                         'certificat étranger à l\'AC annoncée : rien n\'est révélé (une seule requête, aléa gardé)', (appels, vues))
            else:
                verifier(p, 'POST /api/v1/pairing/<id>/reveal' in appels and not any(a.endswith('/confirm') for a in appels),
                         'AC remplacée par la machine intercalée : le code du hub n\'est pas celui de la Station, abandon', (appels, vues))
            note(p, f'machine intercalée ({nom}) : remise à zéro de la page', page(p, '/api/pairing/cancel'))
            m.fermer()
        vhc.tous(piles, lambda p: intercalee(p, False, 'certificat étranger'))
        vhc.tous(piles, lambda p: intercalee(p, True, 'AC remplacée'))

        # 0 c. Hub saturé (essai Rust `hub_sature_la_station_dit_quoi_faire`) : le vrai hub refuse au-delà
        #      de trois demandes en attente par adresse ; la Station dit quoi faire.
        def sature(p):
            ouvertes, refus = [], None
            for k in range(6):
                try:
                    ouvertes.append(cadre.Session(p.e, p.h, f'Pilote {k}'))
                except cadre.Abandon as x:
                    refus = x
                    break
            verifier(p, refus is not None and refus.http == 429, 'le hub refuse une demande de trop (429)', refus)
            p.e.note('demandes ouvertes par le pilote avant le refus du hub', len(ouvertes))
            r = page(p, '/api/pairing/start', {'url': f'https://127.0.0.1:{p.h.port_tls}', 'pipeline': 'base'}, delai=60)
            verifier(p, r[0] == 429 and isinstance(r[1], dict) and r[1].get('code') == 'hub_busy',
                     'hub saturé : la Station répond 429 hub_busy et dit quoi faire', r)
            note(p, 'hub saturé : réponse de la Station', r)
            # L'opérateur refuse tout ce qui attend, puis la page de la Station est remise à zéro.
            ids = p.e.sql(p.h, "SELECT id FROM pairing_requests WHERE state = 'pending' ORDER BY created_at, name")
            for k, ident in enumerate(i for i in ids.split('\n') if i):
                p.e.http(p.h, 'POST', f'/api/v1/pairing/{ident}/refuse', jeton=p.jwt, json={}, masques=('id',),
                         nom=f'hub saturé : refus par l\'opérateur de la demande en attente n° {k + 1}')
            demandes(p, 'après les refus de l\'opérateur')
            note(p, 'hub saturé : remise à zéro de la page', page(p, '/api/pairing/cancel'))
        vhc.tous(piles, sature)

        # 1. La Station demande à être reliée. L'adresse est celle du back-office, copiée du
        #    navigateur (essai Rust `la_station_trouve_le_hub_sans_connaitre_le_port`).
        def demander(p):
            r = page(p, '/api/pairing/start', {'url': f'http://127.0.0.1:{p.h.port}/#/bases/appairages', 'pipeline': 'base'})
            p.code = r[1].get('code') if isinstance(r[1], dict) else None
            verifier(p, r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'pending' and p.code,
                     'page « Relier au hub » : demande ouverte en HTTPS, code affiché', r)
            if isinstance(r[1], dict) and 'code' in r[1]:
                r[1]['code'] = '<code>'
            note(p, "Station : demande d'appairage", r)
        vhc.tous(piles, demander)

        # 2. L'opérateur du hub voit la demande et l'accepte avec le code lu sur la Station.
        def accepter(p):
            e, h = p.e, p.h
            r = e.http(h, 'GET', '/api/v1/pairing', jeton=p.jwt, relever=False)
            vue = next((x for x in r.g('requests') or [] if x.get('name') == 'Station de la chaine' and x.get('state') == 'pending'), {})
            p.e.note('la demande de la Station vue par l\'opérateur du hub',
                     {k: vue.get(k) for k in ('name', 'state', 'proposed', 'pipelines', 'receivers', 'edition')})
            verifier(p, vue.get('state') == 'pending' and vue.get('proposed') == ['BASE'],
                     'le hub montre la demande de la Station et le nom de base proposé', vue)
            r = e.http(h, 'POST', f'/api/v1/pairing/{vue.get("id")}/accept', jeton=p.jwt,
                       json={'mountpoints': ['BASE'], 'code': p.code, 'create': True})
            verifier(p, r.statut == 200, 'acceptation avec le code de la Station : base créée', (r.statut, r.j))
        vhc.tous(piles, accepter)

        # 3. La Station reçoit sa liaison, l'enregistre, confirme, et demande à être relancée (code 76).
        def liaison(p):
            api = p.ports['api']
            r = vs.http(api, 'POST', '/api/pairing/poll', {}, auth=True, delai=30)
            verifier(p, r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'done' and r[1].get('saved') is True,
                     'la Station enregistre sa liaison et confirme au hub', r)
            note(p, 'Station : liaison enregistrée', r)
            fin = p.station.attendre_fin(15)
            # correction::EXIT_RESTART = 76 : relance après un changement de réglages (75 : mise à jour)
            verifier(p, fin == 76, 'la Station sort avec le code 76 (relance demandée à son lanceur)', fin)
            toml = (p.station.d / 'station.toml').read_text()
            verifier(p, '[[hub]]' in toml and f'port = {p.relais.port}' in toml and 'mountpoint = "BASE"' in toml,
                     'réglages réécrits : liaison au hub et sortie vers le caster du hub (adresse publique)', toml[-700:])
            p.station.lancer()   # ce que fait le lanceur
            verifier(p, attendre_http(api), 'la Station relancée répond', p.station.texte()[-300:])
        vhc.tous(piles, liaison)

        # 4. Télémétrie activée par la page des réglages (l'appairage la laisse coupée).
        def telemetrie(p):
            api = p.ports['api']
            r = vs.http(api, 'POST', '/api/settings/apply', {'change': {
                'op': 'hub_set', 'pipeline': 'base', 'url': f'https://127.0.0.1:{p.h.port_tls}', 'telemetry': True}},
                auth=True, delai=30)
            note(p, 'Station : télémétrie activée par la page des réglages', r)
            verifier(p, r[0] in (200, 202), 'réglage « télémétrie » accepté', r)
            fin = p.station.attendre_fin(15)
            verifier(p, fin == 76, 'la Station sort avec le code 76 après le réglage', fin)
            p.station.lancer()
            verifier(p, attendre_http(api), 'la Station relancée répond', p.station.texte()[-300:])
        vhc.tous(piles, telemetrie)

        # 5. Flux d'amorce : la Station ne connecte sa source au caster qu'à la première donnée de
        #    son récepteur. Le pilote pousse les mêmes morceaux aux deux Stations, un par seconde,
        #    jusqu'à ce que la source soit sur le caster des deux côtés ; alors le rover, un client
        #    NTRIP et la passerelle WebSocket du hub s'y branchent, et l'amorce continue jusqu'à ce
        #    qu'ils soient tous servis. Puis un silence, et le flux mesuré.
        def sur(p, genre, combien):
            net = p.caster_adm('net') or {}
            return sum(1 for s in net.values() if isinstance(s, dict) and s.get('type') == genre
                       and s.get('mountpoint') == 'BASE') >= combien

        def clients(p):
            e, h = p.e, p.h
            r = e.http(h, 'POST', '/api/v1/rover/devices', jeton=p.jwt, json={'name': 'rover de la chaine'},
                       masques=('id', 'user', 'password'))
            rv = r.g('token') or ''
            d = p.e.racine / 'rover'
            (d / 'secrets').mkdir(parents=True)
            (d / 'secrets' / 'jeton').write_text(rv + '\n')
            os.chmod(d / 'secrets' / 'jeton', 0o600)
            p.rover_rx = RecepteurRover(p.ports['rover_rx'])
            (d / 'rover.toml').write_text(TOML_ROVER.format(rx=p.ports['rover_rx'], ntrip=p.ntrip, nmea=p.ports['rover_nmea'],
                                                           api=p.ports['rover_api'], hub=h.port, jeton=d / 'secrets' / 'jeton'))
            p.rover = Programme('rover', [rovers[p.cote], '--config', d / 'rover.toml'], d)
            progs.append(p.rover)
            p.rover.lancer()
            verifier(p, attendre_http(p.ports['rover_api'], '/api/v1/status'), 'le rover démarre', p.rover.texte()[-300:])
            p.client = vhc.Rover(p.ntrip, 'BASE', vhc.gga(45.02, 3.02))
            r = e.http(h, 'POST', '/api/v1/rover/ws-ticket', jeton=rv, masques=('ticket',))
            verifier(p, r.statut == 200 and r.g('ticket'), "ticket de la passerelle WebSocket remis à l'appareil", (r.statut, r.j))
            p.ws = banc.ClientWs(h.port, (
                f'GET /api/v1/rover/ntrip/BASE?ticket={r.g("ticket")} HTTP/1.1\r\nHost: 127.0.0.1:{h.port}\r\n'
                'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n'
                'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n').encode())
            verifier(p, p.ws.reponse['statut'] == 101, 'passerelle WebSocket ouverte (101)', p.ws.reponse['statut'])
            p.nmea = vs.Client(p.ports['rover_nmea'])

        k_amorce, phase = 0, 'source'
        while k_amorce < AMORCE:
            for p in piles:
                p.rx.envoyer(amorce[k_amorce])
            k_amorce += 1
            time.sleep(1.0)
            if phase == 'source' and all(sur(p, 'source', 1) for p in piles):
                vhc.tous(piles, clients)
                phase = 'clients'
            elif phase == 'clients' and all(sur(p, 'client', 3) for p in piles) and \
                    all(p.client.recu and p.rover_rx.recu and any(op == 2 for op, _ in list(p.ws.trames)) for p in piles):
                phase = 'prêt'
                break
        for p in piles:
            verifier(p, phase == 'prêt', 'source de la Station sur le caster du hub ; rover, client NTRIP et passerelle servis',
                     f'{phase} après {k_amorce} morceaux d\'amorce')
            p.e.note('morceaux d\'amorce poussés', k_amorce)
        time.sleep(3.0)
        for p in piles:
            p.marque = (len(p.client.recu), sum(len(c) for op, c in list(p.ws.trames) if op == 2), len(p.rover_rx.recu))

        # 6. Le flux mesuré : le récepteur de la Station parle, le flux descend toute la chaîne.
        def lectures(p, quand):
            for chemin, masques, ajuster in (
                    # (last_qc : dernière fenêtre du contrôle qualité, dont le contenu dépend de l'instant
                    # où il s'est branché sur le flux ; le contrôle qualité est comparé à l'étape 2)
                    ('/api/v1/bases/BASE', ('created_at', 'updated_at', 'last_qc', 'last_seen_at', 'last_qc_at'), None),
                    ('/api/v1/sessions', vhc.SESSION, vhc.sessions),
                    ('/api/v1/rover/devices', ('id', 'last_used_at', 'created_at', 'last_seen_at'), None),
                    ('/api/v1/alerts', ('id',), vhc.trier)):
                r = p.e.http(p.h, 'GET', chemin, jeton=p.jwt, masques=masques, nom=f'{quand} : GET {chemin}')
                if chemin == '/api/v1/sessions' and isinstance(r.j, list):
                    # Connexions à l'API d'administration du caster (le relevé /net des 5 s du hub
                    # et ses rechargements) : le caster les liste comme des clients sans point de
                    # montage, que le relevé du hub voit ou non selon l'instant. Écartées par leur
                    # numéro lu dans le journal d'accès du caster, comme verif-hub-complet (voir
                    # verif_hub_complet.Pile.connexions_adm) ; toutes les autres sessions restent comparées.
                    adm, _ = p.connexions_adm()
                    _, v = p.e.releve[-1]
                    if isinstance(v['corps'], list) and len(v['corps']) == len(r.j):
                        v['corps'] = [m for s, m in zip(r.j, v['corps'])
                                      if not (isinstance(s, dict) and s.get('caster_id') in adm)]
                if ajuster:
                    _, v = p.e.releve[-1]
                    v['corps'] = ajuster(v['corps'])
                    v.pop('texte', None)
            note(p, f'{quand} : état de la Station', vs.http(p.ports['api'], 'GET', '/api/status'))
            note(p, f'{quand} : état du rover', vs.http(p.ports['rover_api'], 'GET', '/api/v1/status'))
            note(p, f'{quand} : position du rover', vs.http(p.ports['rover_api'], 'GET', '/api/v1/position'))
        # Le relevé « flux en cours » se fait une fois que la Station de chaque pile a lu la première
        # analyse du contrôle qualité du hub (`/station/status` lu sans refus : ressource « status »
        # de sa liaison) : avant cette première fenêtre d'une minute, le hub répond « pas encore
        # d'analyse » (409 no_observation) et la Station espace ses lectures ; selon l'instant, le
        # relevé tombait avant ou après, d'une pile à l'autre (8 écarts de l'échange « flux en
        # cours : état de la Station »). Le flux continue pendant l'attente (morceaux de la suite,
        # dans l'ordre), puis encore trois secondes après le relevé ; rien de ce qui est relevé
        # ou comparé n'est retiré.
        def analyse_lue(p):
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status')
            if code != 200 or not isinstance(etat, dict):
                return False
            liaisons = [etat.get('hub')] + list(etat.get('hubs') or [])
            return all(isinstance(h, dict) and 'status' in (h.get('resources') or []) for h in liaisons)

        # Le contrôle qualité publie aussi les éphémérides du simulateur. La
        # collecte des sessions peut survenir juste avant ou après cette connexion.
        # Exiger sa présence dans chaque pile avant de comparer la liste complète.
        def ephemerides_visibles(p):
            r = p.e.http(p.h, 'GET', '/api/v1/sessions', jeton=p.jwt, relever=False)
            return r.statut == 200 and isinstance(r.j, list) and any(
                isinstance(s, dict) and s.get('kind') == 'source' and s.get('mountpoint') == 'EPH'
                and s.get('ended_at') is None for s in r.j)

        it_suite = iter(suite)
        for morceau in flux:
            for p in piles:
                p.rx.envoyer(morceau)
            time.sleep(1.0)
        attente = 0
        dernier = None
        while True:
            # Relever les deux piles, même quand la première n’est pas encore prête.
            etats = [(analyse_lue(p), ephemerides_visibles(p)) for p in piles]
            if etats != dernier:
                print(f'Attente avant sessions, morceau {attente} : ' + ', '.join(
                    f'{p.cote} analyse={int(analyse)} EPH={int(eph)}'
                    for p, (analyse, eph) in zip(piles, etats)), flush=True)
                dernier = etats
            if all(analyse and eph for analyse, eph in etats):
                break
            morceau = next(it_suite, None)
            if morceau is None:
                break
            for p in piles:
                p.rx.envoyer(morceau)
            attente += 1
            time.sleep(1.0)
        for p in piles:
            verifier(p, analyse_lue(p), 'la Station a lu la première analyse du contrôle qualité du hub avant le relevé '
                     '« flux en cours »', f'après {attente} morceaux de la suite')
            verifier(p, ephemerides_visibles(p), 'la source EPH du simulateur figure dans les sessions actives')
            p.e.note('morceaux de la suite poussés en attendant la première analyse du contrôle qualité', attente > 0)
        morceau = next(it_suite, None)
        if morceau is not None:
            for p in piles:
                p.rx.envoyer(morceau)
        time.sleep(0.5)
        vhc.tous(piles, lambda p: lectures(p, 'flux en cours'))
        time.sleep(0.5)
        for _ in range(2):
            morceau = next(it_suite, None)
            if morceau is None:
                break
            for p in piles:
                p.rx.envoyer(morceau)
            time.sleep(1.0)
        time.sleep(5)

        # 7. Ce que chacun a reçu.
        recus = {}
        for p in piles:
            # Sonde réseau du diagnostic de la Station (connexion vide vers l'adresse du caster,
            # dès que la Station est reliée au hub, puis toutes les 60 s) : arrivée au relais.
            verifier(p, p.relais.vides >= 1 and p.relais.transmises >= 1,
                     'la sonde réseau du diagnostic de la Station atteint l\'adresse du caster (connexion vide, '
                     'relevée par le relais) ; son flux passe par le même relais',
                     (p.relais.vides, p.relais.transmises))
            p.e.note('sonde réseau du diagnostic de la Station reçue à l\'adresse du caster (connexion vide)',
                     p.relais.vides >= 1)
            p.client.fermer()
            direct = bytes(p.client.recu)[p.marque[0]:]
            passerelle = b''.join(c for op, c in list(p.ws.trames) if op == 2)[p.marque[1]:]
            au_recepteur = bytes(p.rover_rx.recu)[p.marque[2]:]
            nmea = p.nmea.fermer()
            recus[p.cote] = {'le client NTRIP du caster': direct, 'la passerelle WebSocket du hub': passerelle,
                             'le récepteur du rover': au_recepteur}
            servies = qcs.trames(direct)
            verifier(p, len(direct) > sum(len(m) for m in flux) // 2 and b''.join(servies) == direct and set(servies) <= trames_envoyees,
                     'client NTRIP du caster du hub : le flux de la Station, trames du récepteur intactes', len(direct))
            verifier(p, passerelle == direct, "passerelle WebSocket du hub : le même flux, à l'octet près", (len(passerelle), len(direct)))
            verifier(p, au_recepteur == direct, "le rover écrit à son récepteur le même flux, à l'octet près",
                     (len(au_recepteur), len(direct)))
            verifier(p, b'GGA' in nmea and b'RMC' in nmea, 'le rover sert le NMEA de son récepteur (serveur TCP)', len(nmea))
            p.e.note('octets reçus (client NTRIP, passerelle, récepteur du rover)', [len(direct), len(passerelle), len(au_recepteur)])
        for k in recus['rust']:
            if recus['rust'][k] != recus['c'][k]:
                ecarts.append(f'octets reçus par {k} : {len(recus["rust"][k])} côté Rust, {len(recus["c"][k])} côté C')

        # 8. Ce que le hub sait de la Station et du rover. Le flux continue (la Station coupe sa
        #    source après 30 s sans donnée) jusqu'à ce que la télémétrie soit arrivée des deux côtés
        #    et que le contrôle qualité ait rendu sa première fenêtre d'une minute. La Station
        #    n'envoie sa télémétrie qu'une fois l'état de son flux lu au hub : celui-ci répond
        #    « pas encore d'analyse » (409) jusqu'à cette première fenêtre, et la Station espace ses
        #    nouvelles lectures : deux à quatre minutes après le début du flux, selon le tirage.
        def telemetrie_arrivee():
            return all(p.e.scalaire(p.h, "SELECT count(*) FROM telemetry WHERE mountpoint = 'BASE'") >= 1
                       and p.e.scalaire(p.h, "SELECT count(*) FROM stream_sky WHERE mountpoint = 'BASE'") >= 1 for p in piles)
        arrivee = False
        for morceau in it_suite:
            for p in piles:
                p.rx.envoyer(morceau)
            time.sleep(1.0)
            if telemetrie_arrivee():
                arrivee = True
                break
        # (suite épuisée par l'attente de la première analyse : la télémétrie a pu arriver pendant celle-ci)
        arrivee = arrivee or telemetrie_arrivee()
        for p in piles:
            verifier(p, arrivee, 'la télémétrie de la Station arrive au hub, et le contrôle qualité rend une fenêtre d\'une minute',
                     p.station.texte()[-400:])
            # Le flux de la Station vu par le contrôle qualité du hub : signaux mesurés dans la première
            # fenêtre d'une minute. Les valeurs (époques comptées, multitrajet) ne sont pas comparées ici :
            # une époque qui tombe sur la limite d'une fenêtre va d'un côté ou de l'autre selon l'instant
            # (58 époques contre 57 vu en essai) ; elles le sont à l'étape 2, envois calés sur les fenêtres.
            ciel = json.loads(p.e.sql(p.h, "SELECT suite->'sigqc' FROM stream_sky WHERE mountpoint = 'BASE' ORDER BY id LIMIT 1") or 'null')
            p.e.note('signaux mesurés par le contrôle qualité du hub sur le flux de la Station',
                     sorted((ciel or {}).get('mp_rms_m') or {}))
        def vues(p):
            e, h = p.e, p.h
            r = e.http(h, 'GET', '/api/v1/bases/BASE/station-tokens', jeton=p.jwt, masques=('last_used_at', 'created_at', 'expires_at'))
            jetons = r.g('tokens') or []
            verifier(p, len(jetons) == 1 and isinstance(jetons[0].get('last_used_at'), str), 'hub : jeton de la Station utilisé', jetons)
            # (âge du dernier octet et état de la machine d'essai : lus à l'instant de l'échantillon)
            r = e.http(h, 'GET', '/api/v1/bases/BASE/receiver', jeton=p.jwt,
                       masques=('last_byte_age_s', 'uptime_s', 'load_1', 'mem_used_pct', 'cpu_temp_c', 'uplink_bytes', 'sessions'))
            verifier(p, isinstance(r.g('telemetry_at'), str), 'hub : télémétrie de la Station reçue', r.j)
            verifier(p, e.scalaire(h, "SELECT count(*) FROM telemetry WHERE mountpoint = 'BASE'") >= 1, 'hub : télémétrie en base')
            lectures(p, 'après le flux')
        vhc.tous(piles, vues)
        # Fenêtres d'une minute du contrôle qualité (ciel et signaux) : ce dont le hub tire ses
        # « constats du flux ». Affichées pour lecture (leur phase est propre à chaque pile).
        for p in piles:
            ciel = p.e.sql(p.h, "SELECT concat_ws(' ', to_char(at, 'HH24:MI:SS.MS'), suite->'sigqc'->>'epochs', suite->'sigqc'->'mp_rms_m') "
                                "FROM stream_sky WHERE mountpoint = 'BASE' ORDER BY id")
            print(f'ciel ({p.cote}) : ' + ' | '.join(ciel.split('\n')), flush=True)
            for quoi, sql in (('constats', "SELECT concat_ws(' ', to_char(at, 'HH24:MI:SS.MS'), codes) FROM station_advice_state"),
                              ('fenêtres de 10 s', "SELECT concat_ws(' ', count(*), to_char(min(at), 'HH24:MI:SS.MS'), to_char(max(at), 'HH24:MI:SS.MS'), to_char(now(), 'HH24:MI:SS.MS')) FROM stream_qc WHERE mountpoint = 'BASE'")):
                print(f'{quoi} ({p.cote}) : ' + ' | '.join(p.e.sql(p.h, sql).split('\n')), flush=True)
        # Bases des deux piles relevées au même instant, tout encore en marche (rover servi, Station
        # reliée) : relevées l'une après l'autre pendant l'arrêt, une tâche de fond passerait entre les deux.
        vhc.tous(piles, lambda p: p.e.figer_bases())
        for p in piles:
            p.ws.fermer(0)
        pousseur = Pousseur(reste)
        pousseur.start()

        # 9. Mise à jour de la Station par le hub (contrat 17). La version publiée est l'exécutable
        #    de la Station lui-même (sans ses symboles, pour tenir sous la taille permise), annoncé
        #    sous un numéro plus grand : ce qui est vérifié est le chemin complet, du dépôt sur le hub
        #    à la confirmation par la Station relancée.
        # Partir des versions en service. Les deux piles doivent recevoir la même
        # offre, strictement plus récente, même après un changement de distribution.
        versions = []
        for p in piles:
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status')
            version = etat.get('version') if isinstance(etat, dict) else None
            m = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)(?:[-+].+)?', str(version))
            if code != 200 or not m:
                raise RuntimeError(f'numéro de version de la Station illisible ({code}, {version!r})')
            p.version_initiale = version
            versions.append(tuple(map(int, m.groups())))
        majeur, mineur, correctif = max(versions)
        version_proposee = f'{majeur}.{mineur}.{correctif + 1}'

        def publier(p):
            e, h, d = p.e, p.h, p.station.d
            (d / 'installe').mkdir()
            p.installe = d / 'installe' / 'rtkc-station'
            subprocess.run(['strip', '-o', str(p.installe), str(stations[p.cote])], check=True)
            binaire = p.installe.read_bytes()
            p.sha = hashlib.sha256(binaire).hexdigest()
            r = e.http(h, 'POST', '/api/v1/bases/BASE/state', jeton=p.jwt, json={'state': 'active'},
                       masques=('created_at', 'updated_at', 'last_qc', 'last_seen_at', 'last_qc_at', 'clients_now'))
            verifier(p, r.statut == 200, 'la base est mise en service par l\'opérateur', (r.statut, r.j))
            r = e.http(h, 'POST', '/api/v1/updates/releases/upload', jeton=p.jwt, corps=binaire, delai=180,
                       entetes={'X-Version': version_proposee, 'X-Edition': 'station', 'X-Arch': 'x86_64-gnu', 'X-Notes': 'essai de la chaine'},
                       masques=('size', 'sha256', 'signature', 'signing_key', 'published_at_utc', 'hub_instance_id'))
            p.version = r.g('id')
            toml = (d / 'station.toml').read_text()
            verifier(p, r.statut == 200 and r.g('sha256') == p.sha and isinstance(r.g('signing_key'), str)
                     and f'update_signing_key = "{r.g("signing_key")}"' in toml,
                     'version publiée et signée par le hub, avec la clé remise à la Station à l\'appairage', (r.statut, str(r.j)[:300]))
            maintenant = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - 5))
            r = e.http(h, 'POST', '/api/v1/updates/rollouts', jeton=p.jwt,
                       json={'release_id': p.version, 'name': 'essai de la chaine', 'select': {'mountpoints': ['BASE']},
                             'batches': [{'at_utc': maintenant}], 'jitter_min': 0, 'window_min': 60},
                       masques=('at_utc', 'not_before_utc', 'not_after_utc', 'created_at', 'updated_at'))
            p.plan = r.g('id')
            verifier(p, r.statut == 200 and p.plan, 'plan de déploiement créé pour la base de la Station', (r.statut, r.j))
            # La Station passe sous son vrai lanceur, mises à jour permises dès le démarrage.
            p.station.arreter()
            verifier(p, 'update = false' in toml, 'l\'appairage laisse les mises à jour coupées', toml[-300:])
            (d / 'station.toml').write_text(toml.replace('update = false', 'update = true\nupdate_min_uptime_s = 0'))
            p.station.cmd = ['/bin/bash', str(LANCEUR), str(p.installe), '--config', str(d / 'station.toml')]
            p.station.lancer()
            verifier(p, attendre_http(p.ports['api']), 'la Station lancée par son lanceur répond', p.station.texte()[-400:])
        vhc.tous(piles, publier)

        def accord_station(p):
            # La Station C attend par défaut le bouton « Installer ». Exercer la
            # page locale sans modifier la politique des mises à jour suivantes.
            chemin = '/api/vigie/maj'
            offre = None
            limite = time.monotonic() + 60
            while time.monotonic() < limite:
                code, vue = vs.http(p.ports['api'], 'GET', chemin, auth=True)
                offre = vue.get('offer') if code == 200 and isinstance(vue, dict) else None
                if offre is not None:
                    break
                time.sleep(0.5)
            ident = offre.get('update_id') if isinstance(offre, dict) else None
            if type(ident) is not int or ident <= 0 or offre.get('version') != version_proposee:
                verifier(p, False, 'la Station présente la version proposée par le hub', offre)
                return
            # Ici le lanceur vient de démarrer sur le binaire installé. L’offre
            # seule ne doit ni arrêter ce processus ni faire basculer le disque.
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status')
            version = etat.get('version') if isinstance(etat, dict) else None
            b = p.station.d / 'bin'
            presents = [nom for nom in ('current', 'pending.json', version_proposee)
                        if os.path.lexists(b / nom)]
            fin = p.station.proc.poll()
            avant = code == 200 and version == p.version_initiale and fin is None and not presents
            verifier(p, avant, 'avant « Installer », la Station tourne encore sans version installée par le hub',
                     (code, version, fin, presents))
            if not avant:
                return
            code, vue = page(p, chemin, {'action': 'installer', 'update_id': ident})
            prefs = vue.get('prefs') if isinstance(vue, dict) else None
            accord = prefs.get('maj_accord') if isinstance(prefs, dict) else None
            verifier(p, code == 200 and accord == {'update_id': ident, 'version': version_proposee, 'creneau': None},
                     'accord immédiat de la Station pour cette offre', (code, accord))

        def bascule(p):
            d = p.station.d
            limite = time.monotonic() + 240
            if args.station_c_seule or (p.cote == 'c' and not args.temoin):
                accord_station(p)
            fin = p.station.attendre_fin(max(0, limite - time.monotonic()))
            verifier(p, fin == 75, 'la Station télécharge, installe et sort avec le code 75 (relance après mise à jour)',
                     (fin, p.station.texte()[-500:]))
            b = d / 'bin'
            lien = lambda x: os.readlink(b / x) if (b / x).is_symlink() else None
            nouveau = b / version_proposee / 'rtkc-station'
            verifier(p, lien('current') == version_proposee and nouveau.is_file()
                     and hashlib.sha256(nouveau.read_bytes()).hexdigest() == p.sha and os.access(nouveau, os.X_OK),
                     'nouvelle version installée (empreinte de la version publiée) et désignée comme version courante',
                     (lien('current'), sorted(x.name for x in b.iterdir()) if b.is_dir() else None))
            try:
                attente = json.loads((b / 'pending.json').read_text())
            except (OSError, ValueError) as x:
                attente = str(x)
            verifier(p, isinstance(attente, dict) and attente.get('version') == version_proposee and attente.get('sha256') == p.sha,
                     'marqueur de mise à jour à confirmer écrit pour le lanceur', attente)
            p.e.note('mise à jour : dossier des versions après la bascule',
                     {'current': lien('current'), 'previous': re.sub(r'system-.*', 'system-<identifiant>', lien('previous') or ''),
                      'marqueur': {k: ('<valeur>' if k in ('sha256', 'applied_at_utc') else v) for k, v in attente.items()}
                      if isinstance(attente, dict) else attente})
            p.station.lancer()   # ce que fait systemd : le lanceur choisit la version courante
            verifier(p, attendre_http(p.ports['api']), 'la nouvelle version, lancée par le lanceur, répond', p.station.texte()[-400:])
        vhc.tous(piles, bascule)
        vhc.attendre(piles, 'mise à jour confirmée par la Station relancée',
                     lambda p: p.e.sql(p.h, "SELECT state FROM station_updates WHERE mountpoint = 'BASE'") == 'confirmed', 240)

        def apres_mise_a_jour(p):
            e, h, b = p.e, p.h, p.station.d / 'bin'
            temps = ('at_utc', 'not_before_utc', 'not_after_utc', 'created_at', 'updated_at', 'served_at', 'reported_at',
                     'duration_s', 'stream_gap_s', 'published_at_utc', 'published_at', 'size', 'sha256', 'signature',
                     'signing_key', 'hub_instance_id', 'not_before', 'not_after')
            for chemin in (f'/api/v1/updates/rollouts/{p.plan}', '/api/v1/updates/fleet', '/api/v1/updates/releases'):
                e.http(h, 'GET', chemin, jeton=p.jwt, masques=temps, nom=f'après la mise à jour : GET {chemin}')
            e.note('après la mise à jour : états en base du hub', {
                'entrée': e.sql(h, "SELECT concat_ws(' | ', state, coalesce(reason, '-')) FROM station_updates WHERE mountpoint = 'BASE'"),
                'plan': e.sql(h, "SELECT concat_ws(' | ', state, failures) FROM update_rollouts"),
                'version connue': e.sql(h, "SELECT concat_ws(' | ', edition, arch, version, source) FROM station_versions WHERE mountpoint = 'BASE'"),
                'événements de la base': e.sql(h, "SELECT string_agg(type, ' ' ORDER BY seq) FROM station_events "
                                                  "WHERE mountpoint = 'BASE' AND type LIKE 'update%'")})
            verifier(p, not (b / 'pending.json').exists() and (b / 'history').is_dir() and any((b / 'history').iterdir()),
                     'marqueur archivé après la confirmation', sorted(x.name for x in b.iterdir()))
            verifier(p, liaison_vue(p).get('state') == 'ok', 'Station mise à jour : liaison au hub en marche', liaison_vue(p))
            # État de la Station relancée : ce qui porte sur la mise à jour et sur la liaison. Le reste de
            # l'état (compteurs de trames, ressources déjà lues au hub, événements reçus) dépend de la
            # seconde où chaque Station a redémarré, juste avant cette lecture ; il est comparé pendant et
            # après le flux, là où les deux piles sont au même point.
            etat = vs.http(p.ports['api'], 'GET', '/api/status')
            st = etat[1] if isinstance(etat[1], dict) else {}
            note(p, 'après la mise à jour : état de la Station',
                 {'statut': etat[0], 'version': st.get('version'), 'edition': st.get('edition'),
                  'liaison': {k: liaison_vue(p).get(k) for k in ('state', 'last_error', 'last_error_code', 'update', 'url', 'pipeline')}})
            r = e.http(h, 'GET', '/api/v1/station/update', relever=False,
                       jeton=(p.station.d / re.search(r'token_file = "([^"]+)"', (p.station.d / 'station.toml').read_text()).group(1)).read_text().strip())
            verifier(p, r.statut == 204, 'plus rien à proposer à cette Station (204)', r.statut)
        vhc.tous(piles, apres_mise_a_jour)

        # 10. Le hub s'arrête (essai Rust `tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule`).
        def instant(p):
            return p.e.sql(p.h, "SELECT now()::text")

        def utilise_depuis(p, t):
            return p.e.scalaire(p.h, f"SELECT count(*) FROM station_tokens WHERE last_used_at > '{t}'")

        def couper(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
        vhc.tous(piles, couper)
        vhc.attendre(piles, 'la Station voit que le hub ne répond plus', lambda p: liaison_vue(p).get('last_error_code') == 'network', 180)

        def hub_absent(p):
            l = liaison_vue(p)
            verifier(p, l.get('last_error_code') == 'network', 'hub arrêté : erreur « réseau » sur la liaison', l)
            note(p, 'hub arrêté : liaison vue par la Station',
                 {k: l.get(k) for k in ('state', 'last_error_code', 'last_error', 'events_state')})
            servi = flux_servi(p)
            verifier(p, sortie_caster(p) == 'connected' and servi > 0,
                     'hub arrêté : la Station diffuse toujours (sortie vers le caster connectée, client servi)', (sortie_caster(p), servi))
        vhc.tous(piles, hub_absent)

        def retablir(p):
            p.h = p.e.relancer(p.h)
            p.t_retour = instant(p)
        vhc.tous(piles, retablir)
        vhc.attendre(piles, 'la Station se relie seule au retour du hub',
                     lambda p: liaison_vue(p).get('state') == 'ok' and liaison_vue(p).get('last_error_code') is None
                     and utilise_depuis(p, p.t_retour) == 1 and sortie_caster(p) == 'connected', 240)

        def hub_revenu(p):
            l = liaison_vue(p)
            verifier(p, l.get('state') == 'ok' and l.get('last_error') is None and l.get('last_error_code') is None,
                     'hub revenu : liaison rétablie, erreur effacée', l)
            verifier(p, sortie_caster(p) == 'connected', 'hub revenu : sortie vers le caster restée connectée', sortie_caster(p))
            note(p, 'hub revenu : liaison vue par la Station', {k: l.get(k) for k in ('state', 'last_error_code', 'last_error')})
        vhc.tous(piles, hub_revenu)

        # 11. Le hub revient avec le certificat d'une autre AC (essais Rust
        #     `liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser` et
        #     `la_station_refuse_un_certificat_etranger_a_l_ac_enregistree`).
        def autre_ac(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
            tls = p.h.racine / 'tls'
            tls.rename(p.h.racine / 'tls-d-origine')
            p.h = p.e.relancer(p.h)
            p.t_ac = instant(p)
        vhc.tous(piles, autre_ac)
        vhc.attendre(piles, 'la Station refuse le certificat de l\'autre AC',
                     lambda p: liaison_vue(p).get('last_error_code') == 'certificate' and sortie_caster(p) == 'connected', 240)

        def certificat_etranger(p):
            l = liaison_vue(p)
            verifier(p, l.get('state') == 'error' and l.get('last_error_code') == 'certificate'
                     and 'certificat du hub refusé' in str(l.get('last_error')),
                     'autre AC : liaison en erreur « certificat du hub refusé »', l)
            note(p, 'autre AC : liaison vue par la Station', {k: l.get(k) for k in ('state', 'last_error_code', 'last_error')})
            servi = flux_servi(p, 20)
            verifier(p, sortie_caster(p) == 'connected' and servi > 0, 'autre AC : la Station diffuse toujours', (sortie_caster(p), servi))
            verifier(p, utilise_depuis(p, p.t_ac) == 0, 'autre AC : le jeton de la Station n\'a jamais été présenté à ce hub',
                     p.e.sql(p.h, "SELECT last_used_at::text FROM station_tokens"))
        vhc.tous(piles, certificat_etranger)

        def ac_d_origine(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
            shutil.rmtree(p.h.racine / 'tls')
            (p.h.racine / 'tls-d-origine').rename(p.h.racine / 'tls')
            p.h = p.e.relancer(p.h)
        vhc.tous(piles, ac_d_origine)
        vhc.attendre(piles, 'la Station se relie quand le hub retrouve son AC',
                     lambda p: liaison_vue(p).get('state') == 'ok' and liaison_vue(p).get('last_error_code') is None, 300)
        for p in piles:
            verifier(p, liaison_vue(p).get('state') == 'ok', 'AC d\'origine revenue : liaison rétablie', liaison_vue(p))
        pousseur.fin.set()

        # 12. Station à trois récepteurs (essai Rust `trois_recepteurs_une_demarche_trois_bases_sans_saisie`) :
        #     une seule demande, un seul code, trois bases créées, réglages écrits sans rien saisir.
        ids, noms = [i for i, _ in TROIS], [m for _, m in TROIS]

        def trois(p):
            e, h = p.e, p.h
            d = e.racine / 'station3'
            (d / 'secrets').mkdir(parents=True)
            api = p.ports['api3'] = port_neuf(p)
            p.ports['autre_caster'] = port_neuf(p)
            texte = TOML_TROIS.format(api=api)
            for k, (ident, mp) in enumerate(TROIS):
                p.ports[f'rx3_{k}'] = port_neuf(p)
                (d / 'secrets' / f'c-{mp}').write_text('pw\n')
                os.chmod(d / 'secrets' / f'c-{mp}', 0o600)
                texte += TOML_TROIS_CHAINE.format(id=ident, rx=p.ports[f'rx3_{k}'], autre=p.ports['autre_caster'], mp=mp)
            (d / 'station.toml').write_text(texte)
            p.station3 = Programme('station', [stations[p.cote], '--config', d / 'station.toml'], d)
            progs.append(p.station3)
            p.station3.lancer()
            verifier(p, attendre_http(api), 'la Station à trois récepteurs démarre', p.station3.texte()[-300:])
            vs.http(api, 'POST', '/api/login/setup', {'password': vs.MDP})
            r = page(p, '/api/pairing/start', {'url': f'https://127.0.0.1:{h.port_tls}', 'pipelines': ids}, api=api)
            code = r[1].get('code') if isinstance(r[1], dict) else None
            verifier(p, r[0] == 200 and code, 'trois récepteurs : une seule demande, un seul code', r)
            note(p, 'trois récepteurs : demande', sans_code(r))
            r = e.http(h, 'GET', '/api/v1/pairing', jeton=p.jwt, relever=False)
            vue = next((x for x in r.g('requests') or [] if x.get('name') == 'Station aux trois recepteurs'), {})
            e.note('trois récepteurs : la demande vue par l\'opérateur du hub',
                   {k: vue.get(k) for k in ('name', 'state', 'proposed', 'pipelines', 'receivers', 'edition')})
            verifier(p, vue.get('proposed') == noms and vue.get('pipelines') == ids and vue.get('receivers') == ids and vue.get('code') is None,
                     'le hub propose les trois noms repris des casters de la Station, et lit les modèles des récepteurs', vue)
            r = e.http(h, 'POST', f'/api/v1/pairing/{vue.get("id")}/accept', jeton=p.jwt, masques=('id',),
                       json={'mountpoints': noms, 'code': code, 'create': True}, nom='trois récepteurs : acceptation telle quelle')
            verifier(p, r.statut == 200 and r.g('mountpoints') == noms, 'acceptation telle quelle : trois bases', (r.statut, r.j))
            e.note('trois récepteurs : bases et jetons créés par le hub', e.sql(
                h, "SELECT concat_ws(' | ', b.mountpoint, b.state, b.source_password IS NOT NULL, "
                   "(SELECT count(*) FROM station_tokens t WHERE t.mountpoint = b.mountpoint AND t.revoked_at IS NULL)) "
                   "FROM bases b WHERE b.mountpoint LIKE 'TROIS%' ORDER BY 1").split('\n'))
            r = page(p, '/api/pairing/poll', api=api)
            verifier(p, r[0] == 200 and isinstance(r[1], dict) and r[1].get('state') == 'done' and r[1].get('saved') is True,
                     'la Station enregistre ses trois liaisons et confirme', r)
            note(p, 'trois récepteurs : liaisons enregistrées', r)
            fin = p.station3.attendre_fin(15)
            verifier(p, fin == 76, 'la Station à trois récepteurs sort avec le code 76', fin)
            ecrit = (d / 'station.toml').read_text()
            verifier(p, ecrit.count('[[hub]]') == 3 and all(f'mountpoint = "{m}"' in ecrit for m in noms),
                     'réglages réécrits : trois liaisons au hub', ecrit[-900:])
            # Réglages écrits, comparés au mot près : ports remplacés par leur rôle, noms de fichiers
            # tirés au hasard et clé de publication (propre à chaque hub) masqués.
            lisible = re.sub(r'pairing-[0-9a-f]{32}', 'pairing-<identifiant>', ecrit)
            lisible = re.sub(r'ed25519:[A-Za-z0-9+/=]+', 'ed25519:<clé>', lisible)
            note(p, 'trois récepteurs : réglages écrits par la Station', lisible.split('\n'))
            e.note('trois récepteurs : secrets écrits (nom, droits)', sorted(
                (re.sub(r'pairing-[0-9a-f]{32}', 'pairing-<identifiant>', f.name), oct(f.stat().st_mode & 0o777))
                for f in (d / 'secrets').iterdir() if f.name != 'sessions.json'))
        vhc.tous(piles, trois)
        time.sleep(1.0)
        fini = True
    except Exception:
        ecarts.append('pilote interrompu : ' + traceback.format_exc(limit=8))
    finally:
        if 'pousseur' in locals():
            pousseur.fin.set()
        for p in piles:
            if hasattr(p, 'relais'):
                p.relais.fermer()
        for x in progs:
            x.arreter()
        for p in piles:
            for srv in ('rx', 'rover_rx'):
                if hasattr(p, srv):
                    getattr(p, srv).fin.set()
            if not args.temoin and p.cote == 'c':
                for nom in ('station', 'rover', 'station3'):
                    prog = getattr(p, nom, None)
                    if prog and any(m in prog.texte() for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')):
                        p.defauts.append(f"{nom} (C) : rapport d'assainisseur dans son journal")
            try:
                p.arreter_services()
            except Exception:
                pass
            p.e.terminer()
        sortie = ICI.parent / 'build' / 'verif-station-chaine'
        sortie.mkdir(parents=True, exist_ok=True)
        for p in piles:
            shutil.rmtree(sortie / p.cote, ignore_errors=True)
            shutil.copytree(p.e.racine, sortie / p.cote, ignore=shutil.ignore_patterns('archive', 'tls', 'tls-d-origine', 'bin', 'installe', 'updates', '*.rtcm3', '*.key'))
            (sortie / f'releve-{p.cote}.json').write_text(json.dumps(p.e.releve, ensure_ascii=False, indent=1, default=str))
        cadre.fermer(pil)
    if len(piles) == 2:
        ecarts += vi.comparer(piles[0].e, piles[1].e, banc)
    for p in piles:
        for x in p.defauts:
            print(f'DÉFAUT ({p.cote}) {x[:700]}')
    for x in ecarts[:60]:
        print(f'ÉCART {x[:1200]}')
    (ICI.parent / 'build' / 'verif-station-chaine' / 'ecarts.txt').write_text('\n'.join(ecarts) + '\n')
    n_v = len(piles[0].e.verifs) if piles else 0
    n_r = len(piles[0].e.releve) if piles else 0
    print(f'TOTAL (Station, rover et hub{", Station C seule" if args.station_c_seule else ""}) : {n_v} contrôles par pile, {n_r} relevés comparés, {len(ecarts)} écart(s) Rust / C, '
          f'{sum(len(p.defauts) for p in piles)} défaut(s)')
    return 1 if not fini or ecarts or any(p.defauts for p in piles) else 0


if __name__ == '__main__':
    sys.exit(main())
