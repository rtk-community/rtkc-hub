#!/usr/bin/env python3
"""Vérification de bout en bout, étape 3, premier volet : la Station AUTONOME.

La Station C seule, sans hub ni caster d'origine. Deux passages de la même Station tournent côte à côte dans
l'espace réseau privé de verif_cadre.py : il n'y existe AUCUN hub, et rien ne peut sortir de la machine.

    python3 -I tools/verif_station.py autonome --c …/rtkc-station

Trois configurations, la même pour les deux passages (ports à part) :
  - « sans hub » : aucune liaison `[[hub]]` ;
  - « hub injoignable » : une liaison `[[hub]]` vers une adresse où rien n'écoute (jeton et AC
    présents) : la Station doit démarrer et diffuser quand même, sans attendre le hub ;
  - « mode pro » : `mode = "pro"`, sans hub.
Chaque Station lit un faux récepteur (TCP, flux RTCM simulé par mh-gnss, un morceau par seconde)
et sort : un serveur TCP local, un caster NTRIP local, une source NTRIP vers un caster quelconque
(faux caster du pilote sur 127.0.0.1), des fichiers RTCM horaires et du RINEX.

Vérifié sur CHAQUE Station : prête en moins de 15 s ; interface locale qui répond (état, réglages,
premier mot de passe) ; chaque sortie reçoit le flux ; arrêt propre. Comparé entre les deux passages, pour que la
Station rende toujours la même chose : réponses de l'interface, octets de chaque sortie, fichiers écrits.

L'état de l'horloge ne dépend pas de la machine d'essai : la Station C ne date et ne publie ses RINEX
qu'une fois l'heure sûre, et une machine sans serveur de temps la dit « pas sûre ». Le pilote donne
donc l'état lui-même par ST_HORLOGE_ETAT, prévu par la Station pour ses essais (son
c_port/include/station/st_horloge.h, `st_horloge_etat_noyau`) : « synchro » pour les trois
configurations. Une quatrième, « heure pas sûre », sur chaque Station C : rien n'est publié, chaque trame
attend sur disque ; relancée l'heure sûre, la Station publie les mêmes observations que si elle l'avait
toujours été.

La Station n'a pas de sortie NMEA (c'est une sortie du rover) ; le pilote le vérifie en demandant une sortie
« nmea », qu'elle doit refuser.
"""
import argparse
import base64
import gzip
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import traceback
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
MDP = 'mot de passe de la page locale'
PRET_S = 15
# La Station attend une heure sûre avant de se relier au hub ou de dater un RINEX. Une machine d'essai
# sans serveur de temps est à l'heure, mais son noyau ne le dit pas : le dire à sa place.
HORLOGE = {'ST_HORLOGE_ETAT': 'synchro'}


def port_libre():
    """Port du banc : jamais donné deux fois, et jamais pris par le système entre-temps."""
    import banc
    return banc.port_libre()


class Ecoute(threading.Thread):
    """Serveur du pilote sur un port : `servir(connexion)` par connexion."""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.port, self.fin, self.connexions = port, threading.Event(), 0
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', port))
        self.s.listen(8)
        self.s.settimeout(0.2)
        self.start()

    def run(self):
        while not self.fin.is_set():
            try:
                c, _ = self.s.accept()
            except OSError:
                continue
            self.connexions += 1
            threading.Thread(target=self._garde, args=(c,), daemon=True).start()
        self.s.close()

    def _garde(self, c):
        try:
            self.servir(c)
        except OSError:
            pass
        finally:
            c.close()


class Recepteur(Ecoute):
    """Faux récepteur GNSS en TCP : après `go`, un morceau du flux par seconde, puis silence."""

    def __init__(self, port, morceaux):
        self.morceaux, self.go = morceaux, threading.Event()
        super().__init__(port)

    def servir(self, c):
        self.go.wait(60)
        t0 = time.time()
        for k, m in enumerate(self.morceaux):
            time.sleep(max(0.0, t0 + k - time.time()))
            c.sendall(m)
        self.fin.wait(120)


class CasterQuelconque(Ecoute):
    """Un caster NTRIP quelconque (pas celui d'un hub) qui reçoit la source de la Station : garde
    l'en-tête de la demande et les octets du flux."""

    def __init__(self, port):
        self.tete, self.corps = b'', bytearray()
        super().__init__(port)

    def servir(self, c):
        c.settimeout(5)
        h = b''
        while b'\r\n\r\n' not in h:
            x = c.recv(4096)
            if not x:
                return
            h += x
        self.tete, _, reste = h.partition(b'\r\n\r\n')
        c.sendall(b'ICY 200 OK\r\n\r\n')
        self.corps += reste
        c.settimeout(0.2)
        while not self.fin.is_set():
            try:
                x = c.recv(65536)
            except socket.timeout:
                continue
            if not x:
                return
            self.corps += x


class Client(threading.Thread):
    """Client d'une sortie locale de la Station (serveur TCP, ou caster local avec `requete`)."""

    def __init__(self, port, requete=None):
        super().__init__(daemon=True)
        self.recu, self.fin, self.erreur = bytearray(), threading.Event(), None
        try:
            self.s = socket.create_connection(('127.0.0.1', port), timeout=5)
            if requete:
                self.s.sendall(requete)
            self.s.settimeout(0.2)
            self.start()
        except OSError as e:
            self.erreur = str(e)

    def run(self):
        while not self.fin.is_set():
            try:
                x = self.s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                return
            if not x:
                return
            self.recu += x

    def fermer(self):
        self.fin.set()
        if self.erreur is None:
            self.join(timeout=3)
            self.s.close()
        return bytes(self.recu)


def http(port, methode, chemin, corps=None, auth=False, delai=10):
    """Requête à l'interface locale de la Station. Rend (code, JSON ou texte)."""
    tete = [f'{methode} {chemin} HTTP/1.1', f'Host: 127.0.0.1:{port}', 'Connection: close']
    octets = b''
    if corps is not None:
        octets = json.dumps(corps).encode()
        tete += ['Content-Type: application/json', f'Origin: http://127.0.0.1:{port}']
    if octets or methode == 'POST':
        tete.append(f'Content-Length: {len(octets)}')
    if auth:
        tete.append('Authorization: Basic ' + base64.b64encode(f'essai:{MDP}'.encode()).decode())
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=delai) as s:
            s.sendall(('\r\n'.join(tete) + '\r\n\r\n').encode() + octets)
            s.settimeout(delai)
            b = b''
            while True:
                x = s.recv(65536)
                if not x:
                    break
                b += x
    except OSError as e:
        return 0, f'réseau : {e}'
    tete_r, _, reste = b.partition(b'\r\n\r\n')
    m = re.match(rb'HTTP/1\.[01] (\d{3})', tete_r)
    if b'chunked' in tete_r.lower():
        out, i = b'', 0
        while i < len(reste):
            j = reste.index(b'\r\n', i)
            n = int(reste[i:j].split(b';')[0] or b'0', 16)
            if n == 0:
                break
            out += reste[j + 2:j + 2 + n]
            i = j + 2 + n + 2
        reste = out
    try:
        return (int(m.group(1)) if m else 0), json.loads(reste)
    except ValueError:
        return (int(m.group(1)) if m else 0), reste.decode('utf-8', 'replace')


TOML = '''{mode}[station]
name = "Station autonome"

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

[[pipeline.output]]
kind = "ntrip_caster"
listen = "127.0.0.1:{local}"
mountpoint = "LOCAL"
user = "rover"
password_file = "secrets/caster"
max_clients = 2

[[pipeline.output]]
kind = "ntrip"
name = "ailleurs"
host = "127.0.0.1"
port = {caster}
mountpoint = "AILLEURS"
version = 1
password_file = "secrets/caster"

[[pipeline.output]]
kind = "file"
dir = "archives"
keep_days = 3

[[pipeline.output]]
kind = "rinex"
dir = "rinex"
{hub}'''

HUB_INJOIGNABLE = '''
[[hub]]
url = "https://127.0.0.1:{ferme}"
pipeline = "base"
ca_file = "secrets/hub-ca.pem"
token_file = "secrets/jeton"
telemetry = true
'''

VOLATIL = re.compile(r'(_ms|_at|_s|_utc)$')


def masquer(v, cle=None):
    """Instants et durées (clés en _ms, _at, _s, _utc), latences : lus à l'horloge de chaque Station."""
    if isinstance(v, dict):
        # Durées regroupées sous une clé de durée (`phases_ms` de la fermeture des fichiers
        # horaires : {"ecriture": 352, ...}) : chaque valeur est une durée mesurée.
        if cle and VOLATIL.search(cle):
            return {k: masquer(x, cle if not isinstance(x, (dict, list)) else k) for k, x in v.items()}
        return {k: masquer(x, k) for k, x in v.items()}
    if isinstance(v, list):
        return [masquer(x, cle) for x in v]
    if cle and v is not None and not isinstance(v, bool) and (VOLATIL.search(cle) or cle in VOLATILES):
        return f'<{cle}>'
    if cle == 'reports_dropped' and isinstance(v, int) and not isinstance(v, bool) and v >= 1:
        # Rapports d'avertissement non remis au hub. Au démarrage, la Station Rust émet ses trois
        # avertissements « fichier de secret lisible » depuis des tâches différentes, à la même
        # milliseconde ; seuls ceux émis après l'ouverture de sa file de rapports comptent : 1, 2 ou 3
        # selon l'ordre des tâches (1 au calme, 2 ou 3 vus machine chargée, d'un passage à l'autre).
        # La Station C, à un seul fil, en compte toujours 1. Comparé : « au moins un ».
        return 'au moins 1'
    if cle == 'id' and isinstance(v, str) and re.fullmatch(r'[0-9a-f]{12}', v):
        return '<identifiant de session tiré au hasard>'
    if isinstance(v, str):
        # retard entre l'heure des époques (flux simulé, daté de la veille) et l'horloge, au dixième
        v = re.sub(r'(retard de traitement des époques : )[0-9.]+ s', r'\1<n> s', v)
    return v


# `requests` (essais de liaison au hub faits jusqu'ici) : le recul entre deux essais porte un aléa
# (hub.rs `retry_delay` : facteur tiré entre 0,5 et 1), le nombre d'essais en 25 s n'est pas fixe.
# `mem_available_mb`, `load1` : mémoire libre et charge de la machine d'essai, lues par chaque Station à
# son instant (11 962 Mo contre 11 993 Mo vu en essai).
VOLATILES = {'requests', 'mem_available_mb', 'load1'}
DATE = re.compile(rb'\d{8} \d{6} (UTC|LCL)')


def fichiers(d):
    """Fichiers écrits par la Station (archives RTCM, RINEX), comme le banc des chaînes : dates des
    lignes de programme du RINEX masquées, fichiers .gz comparés décompressés."""
    out = {}
    for sous in ('archives', 'rinex'):
        for p in sorted((d / sous).rglob('*')) if (d / sous).exists() else []:
            if not p.is_file():
                continue
            b = p.read_bytes()
            if p.name.endswith('.gz'):
                b = gzip.decompress(b)
            if p.name.endswith('.rtcm') and sous == 'rinex':
                b = b'<tampon RINEX>'   # écrit à chaque tic par le Rust, tout de suite par le C (banc des chaînes)
            else:
                b = DATE.sub(b'<date>', b)
                b = re.sub(rb'^.{20}PGM / RUN BY / DATE', b'<pgm>', b, flags=re.M)
            out[str(p.relative_to(d))] = b
    return out


def trames_en_attente(d):
    """Trames gardées par la Station C tant que l'heure n'est pas sûre (`rinex/.attente-<démarrage>.rtcm`,
    format décrit par c_port/station-rinex/src/st_attente.h de la Station : 16 octets de tête, puis
    longueur sur 4 octets, instant sur 8, trame ; bit de poids fort de la longueur : antenne déclarée,
    pas une trame). None : pas exactement un fichier d'attente, ou un fichier mal formé."""
    f = list((d / 'rinex').glob('.attente-*.rtcm'))
    if len(f) != 1:
        return None
    b, i, out = f[0].read_bytes(), 16, []
    while i < len(b):
        n = int.from_bytes(b[i:i + 4], 'little')
        antenne, n = n >> 31, n & 0x7FFFFFFF
        if not n or i + 12 + n > len(b):
            return None
        if not antenne:
            out.append(b[i + 12:i + 12 + n])
        i += 12 + n
    return out


def observations(f):
    """Époques de tous les RINEX d'observation de `fichiers`, avec leurs mesures, dans l'ordre."""
    out = []
    for nom, b in sorted(f.items()):
        if nom.startswith('rinex/') and b'OBSERVATION DATA' in b and b'END OF HEADER' in b:
            out += b.partition(b'END OF HEADER')[2].split(b'\n>')[1:]
    return sorted(x.rstrip() for x in out)


def simuler(mh_gnss, d, n, qcs, par_epoque=False, t0=1793437200 + 3600 - 100):
    """Flux RTCM simulé (mh-gnss archive : MSM7, éphémérides, 1005), un morceau par seconde poussée,
    dix époques par morceau. Il commence à `t0` (secondes Unix), par défaut 100 s avant une heure
    ronde : la Station clôt alors un fichier RINEX horaire pendant l'essai."""
    sub = d / 'sim-station'
    subprocess.run([str(mh_gnss), 'archive', str(sub), 'B', str(t0), str((1 if par_epoque else 10) * (n + 2)), '1', '7', '8',
                    repr(qcs.REF1[0]), repr(qcs.REF1[1]), repr(qcs.REF1[2]), '0', str(t0 - 86400)],
                   check=True, capture_output=True, env={'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=600)
    if par_epoque:
        shutil.rmtree(sub.parent / 'sim-epoques', ignore_errors=True)
    fr = qcs.trames(b''.join(f.read_bytes() for f in sorted(sub.rglob('*.rtcm3'))))
    morceaux, cur = [], []
    # `par_epoque` : un morceau par époque (il commence à la trame 1077), flux à 1 Hz comme un vrai
    # récepteur ; sinon un morceau par 1005 (dix époques).
    debut = 1077 if par_epoque else 1005
    for f in fr:
        if ((f[3] << 4) | (f[4] >> 4)) == debut and cur:
            morceaux.append(b''.join(cur))
            cur = []
        cur.append(f)
    return morceaux[:n]


def sans_taille_gzip(etat):
    """Écart nommé : `bytes_sent` de la sortie RINEX compte les octets des fichiers .gz écrits. Le
    gzip de zlib (C) et celui de flate2 (Rust) ne rendent pas les mêmes octets compressés (à 0,3 % près
    en taille) ; le contenu décompressé, lui, est comparé et identique."""
    if isinstance(etat, (list, tuple)) and len(etat) == 2 and isinstance(etat[1], dict):
        for p in etat[1].get('pipelines') or []:
            for o in (p.get('outputs') or []) if isinstance(p, dict) else []:
                if isinstance(o, dict) and str(o.get('label', '')).startswith('rinex') and 'bytes_sent' in o:
                    o['bytes_sent'] = '<octets des .gz>' if o['bytes_sent'] else 0
    return etat


# Un compteur d'octets peut avoir exactement la valeur du port de l'API.
# Dans une chaîne, ne remplacer que l'adresse du banc ou une ligne de réglages.
_PORT_LOCAL = re.compile(r'(?m)(127\.0\.0\.1:|\[::1\]:|localhost:|^[ \t]*(?:\w+_)?port[ \t]*=[ \t]*)([0-9]+)\b')


def roles(v, ports):
    """Identifier les ports locaux sans jamais transformer les mesures de la Station."""
    noms = {str(port): f'<port {role}>' for role, port in ports.items()}

    def remplacer(x, cle=''):
        if isinstance(x, dict):
            return {k: remplacer(y, k) for k, y in x.items()}
        if isinstance(x, list):
            return [remplacer(y) for y in x]
        if (cle == 'port' or cle.endswith('_port')) and type(x) in (str, int):
            return noms.get(str(x), x)
        if isinstance(x, str):
            return _PORT_LOCAL.sub(lambda m: m[1] + noms.get(m[2], m[2]), x)
        return x

    return remplacer(v)


class Station:
    def __init__(self, cote, binaire, dossier, variante, ferme):
        self.cote, self.d, self.variante = cote, dossier, variante
        (dossier / 'secrets').mkdir(parents=True)
        os.chmod(dossier / 'secrets', 0o700)
        (dossier / 'secrets' / 'caster').write_text('motdepasse\n')
        self.p = {k: port_libre() for k in ('api', 'rx', 'tcp', 'local', 'caster')}
        hub = ''
        if variante == 'hub injoignable':
            # Liaison comme après un appairage, vers une adresse où rien n'écoute.
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                            '-days', '2', '-subj', '/CN=AC factice', '-keyout', str(dossier / 'secrets' / 'ac.key'),
                            '-out', str(dossier / 'secrets' / 'hub-ca.pem')], check=True, capture_output=True, timeout=60)
            (dossier / 'secrets' / 'jeton').write_text('st1.essai0000001.0123456789abcdefghijklmnopqrstuv\n')
            hub = HUB_INJOIGNABLE.format(ferme=ferme)
        mode = 'mode = "pro"\n\n' if variante == 'mode pro' else ''
        (dossier / 'station.toml').write_text(TOML.format(mode=mode, hub=hub, **self.p))
        self.journal = (dossier / 'station.log').open('wb')
        self.binaire = binaire
        self.heure = 'synchro'
        self.proc = None

    def lancer(self):
        self.t0 = time.time()
        self.proc = subprocess.Popen([str(self.binaire), '--config', str(self.d / 'station.toml')], cwd=self.d,
                                     stdout=self.journal, stderr=subprocess.STDOUT,
                                     env={'PATH': '/usr/bin:/bin', 'HOME': str(self.d), 'RUST_LOG': 'info',
                                          'STATION_BASE_DIR': str(self.d),
                                          'ST_HORLOGE_ETAT': self.heure,
                                          'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                                          'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'})

    def prete(self):
        """Secondes jusqu'à la première réponse de l'interface locale, ou None."""
        while time.time() - self.t0 < PRET_S + 15:
            if self.proc.poll() is not None:
                return None
            code, _ = http(self.p['api'], 'GET', '/health', delai=2)
            if code:
                return time.time() - self.t0
            time.sleep(0.1)
        return None

    def arreter(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        self.journal.close()
        return self.proc.returncode

    def texte_journal(self):
        return (self.d / 'station.log').read_text(errors='replace')


def refus_nmea(binaire, dossier):
    """Une sortie « nmea » n'existe pas pour la Station : `--check` doit la refuser."""
    dossier.mkdir(parents=True)
    (dossier / 'station.toml').write_text('[station]\nname = "x"\n[[pipeline]]\nid = "base"\n[[pipeline.input]]\nkind = "tcp"\n'
                                          'address = "127.0.0.1:1"\n[[pipeline.output]]\nkind = "nmea"\nlisten = "127.0.0.1:10110"\n')
    p = subprocess.run([str(binaire), '--check', '--config', str(dossier / 'station.toml')], cwd=dossier, capture_output=True,
                       timeout=60, env={'PATH': '/usr/bin:/bin', 'HOME': str(dossier), 'RUST_LOG': 'warn'})
    return p.returncode, (p.stdout + p.stderr).decode(errors='replace')


def echecs_comparaison(bilan):
    """Une comparaison peut signaler plusieurs champs différents."""
    return sum(1 for _, cote, _, ok in bilan if cote == 'p1/p2' and not ok)


def autonome(args):
    import compare_qc_service as qcs
    import verif_cadre as cadre
    import banc
    cadre.entrer_espace(__file__)
    cadre.preparer_reseau()
    racine = Path(os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif3'))
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    binaires = {c: Path(args.c).resolve() for c in ('p1', 'p2')}   # deux passages de la même Station
    n = args.secondes
    flux = simuler(ICI.parent / 'build' / 'mh-gnss', racine, n, qcs)
    envoye = b''.join(flux)
    trames_envoyees = set(qcs.trames(envoye))
    ecarts, defauts, bilan = [], [], []

    def verifier(cote, variante, ok, quoi, detail=''):
        bilan.append((variante, cote, quoi, bool(ok)))
        if not ok:
            defauts.append(f'{variante} ({cote}) : {quoi} — {str(detail)[:400]}')

    def comparer(variante, quoi, a, b):
        bilan.append((variante, 'p1/p2', quoi, a == b))
        if a != b:
            for x in (banc.ecarts(a, b) if isinstance(a, (dict, list)) else [f'{str(a)[:300]} ≠ {str(b)[:300]}'])[:8]:
                ecarts.append(f'{variante} : {quoi} : {x[:700]}')

    # La Station n'a pas de sortie NMEA : même refus aux deux passages.
    r = {c: refus_nmea(b, racine / f'nmea-{c}') for c, b in binaires.items()}
    for c, (code, texte) in r.items():
        verifier(c, 'sortie NMEA', code != 0, 'une sortie « nmea » est refusée par --check (elle n\'existe pas pour la Station)', texte[-300:])
    comparer('sortie NMEA', 'code de sortie de --check', r['p1'][0], r['p2'][0])

    ferme, sures = port_libre(), {}
    for variante in ('sans hub', 'hub injoignable', 'mode pro'):
        st = {c: Station(c, b, racine / variante.replace(' ', '-') / c, variante, ferme) for c, b in binaires.items()}
        rx = {c: Recepteur(s.p['rx'], flux) for c, s in st.items()}
        ca = {c: CasterQuelconque(s.p['caster']) for c, s in st.items()}
        for s in st.values():
            s.lancer()
        try:
            for c, s in st.items():
                t = s.prete()
                verifier(c, variante, t is not None and t < PRET_S,
                         f'démarre et répond sur son interface locale en moins de {PRET_S} s, sans hub',
                         f'{t} s ; journal : {s.texte_journal()[-300:]}')
            # Interface locale : premier mot de passe, état, réglages.
            rep = {}
            for c, s in st.items():
                api = s.p['api']
                rep[c] = {
                    'santé': http(api, 'GET', '/health'),
                    'premier mot de passe': http(api, 'POST', '/api/login/setup', {'password': MDP}),
                    'réglages': http(api, 'GET', '/api/settings', auth=True),
                    'réglages sans mot de passe': http(api, 'GET', '/api/settings')[0],
                    'configuration': http(api, 'GET', '/api/config', auth=True),
                    'page d\'accueil': http(api, 'GET', '/', auth=True)[0],
                }
                verifier(c, variante, rep[c]['premier mot de passe'][0] == 200, 'premier mot de passe de la page locale accepté', rep[c]['premier mot de passe'])
                reg = rep[c]['réglages'][1] if isinstance(rep[c]['réglages'][1], dict) else {}
                # Station C : tout est pro d'origine, écart voulu T1 (docs/migration-c/ecarts-station-tout-pro.md).
                attendu = 'pro'
                verifier(c, variante, rep[c]['réglages'][0] == 200 and reg.get('mode') == attendu,
                         f'page des réglages : 200, mode « {attendu} »', (rep[c]['réglages'][0], reg.get('mode')))
                # T3, T6, T7 : casters sans plafond, plus de carte du mode, pas d'ajout automatique
                verifier(c, variante, reg.get('max_outputs') is None and 'mode_setting' not in reg
                         and reg.get('auto_receivers') is False,
                         'tout pro : max_outputs nul, pas de mode_setting, auto_receivers faux (écarts T3, T6, T7)',
                         {k: reg.get(k) for k in ('max_outputs', 'mode_setting', 'auto_receivers')})
            # Clients des sorties locales, puis le flux.
            cl = {c: {'serveur TCP': Client(s.p['tcp']),
                      'caster local': Client(s.p['local'], b'GET /LOCAL HTTP/1.0\r\nUser-Agent: NTRIP verif-station\r\n'
                                                           b'Authorization: Basic ' + base64.b64encode(b'rover:motdepasse') + b'\r\n\r\n')}
                  for c, s in st.items()}
            fin = time.time() + 20
            while time.time() < fin and not all(x.connexions for x in list(rx.values()) + list(ca.values())):
                time.sleep(0.1)
            for c in st:
                verifier(c, variante, rx[c].connexions >= 1, 'la Station s\'est branchée sur le récepteur')
                verifier(c, variante, ca[c].connexions >= 1, 'la Station s\'est connectée au caster quelconque')
            time.sleep(1.0)
            for x in rx.values():
                x.go.set()
            # État lu pendant que le flux coule, entre deux morceaux (après la fin du flux, la Station
            # passe à « aucune donnée du récepteur » au bout de quelques secondes : lire à ce moment-là
            # donnerait l'un ou l'autre selon l'instant).
            time.sleep(n - 3 + 0.5)
            etats = {c: http(s.p['api'], 'GET', '/api/status', auth=True) for c, s in st.items()}
            time.sleep(3 + 4)
            recus = {c: {k: x.fermer() for k, x in cl[c].items()} for c in st}
            for c, s in st.items():
                code = s.arreter()
                texte = s.texte_journal()
                verifier(c, variante, not any(m in texte for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')),
                         'aucun rapport d\'assainisseur', texte[-400:])
                rep[c]['code de sortie à l\'arrêt'] = code
                # Fichiers de secret lisibles par d'autres comptes (mode 644 ici) : la Station le dit.
                n_avert = texte.count('est lisible par d\'autres comptes (chmod 600 conseillé)')
                attendu_avert = 3 if variante == 'hub injoignable' else 2
                verifier(c, variante, n_avert == attendu_avert,
                         f'journal : {attendu_avert} avertissements « fichier de secret lisible par d\'autres comptes »', n_avert)
                tcp = recus[c]['serveur TCP']
                loc = recus[c]['caster local']
                tete_loc, _, corps_loc = loc.partition(b'\r\n\r\n')
                # La Station ne recopie pas le flux tel quel (elle en retire une partie) : chaque trame servie doit être une trame du récepteur, intacte.
                servies = qcs.trames(tcp)
                verifier(c, variante, len(tcp) > len(envoye) // 2 and b''.join(servies) == tcp and set(servies) <= trames_envoyees,
                         'serveur TCP local : plus de la moitié du flux, uniquement des trames du récepteur, intactes',
                         f'{len(tcp)} octets pour {len(envoye)}, {len(servies)} trames')
                verifier(c, variante, tete_loc.startswith(b'ICY 200 OK') and corps_loc == tcp,
                         'caster NTRIP local : accepté, puis le même flux que le serveur TCP, à l\'octet près',
                         f'{len(corps_loc)} octets, début {loc[:30]!r}')
                verifier(c, variante, bytes(ca[c].corps) == tcp and ca[c].tete.startswith(b'SOURCE '),
                         'caster quelconque : source NTRIP acceptée, même flux à l\'octet près',
                         f'{len(ca[c].corps)} octets, {ca[c].tete[:60]!r}')
                f = fichiers(s.d)
                verifier(c, variante, any(k.startswith('archives/') for k in f), 'fichier RTCM horaire écrit', sorted(f))
                verifier(c, variante, any(k.startswith('rinex/') and b'RINEX VERSION' in v for k, v in f.items()), 'RINEX écrit', sorted(f))
                if variante == 'hub injoignable':
                    hub = etats[c][1].get('hub') if isinstance(etats[c][1], dict) else None
                    verifier(c, variante, isinstance(hub, dict) and hub.get('state') in ('retry', 'error'),
                             'l\'état dit la liaison au hub en échec (elle réessaie), la diffusion continue', hub)
            # Les deux passages rendent la même chose.
            for k in ('santé', 'premier mot de passe', 'réglages', 'réglages sans mot de passe', 'configuration', 'page d\'accueil'):
                a, b = rep['p1'][k], rep['p2'][k]
                comparer(variante, f'interface locale : {k}', roles(masquer(json.loads(json.dumps(a))), st['p1'].p),
                         roles(masquer(json.loads(json.dumps(b))), st['p2'].p))
            comparer(variante, 'état (/api/status)',
                     roles(masquer(sans_taille_gzip(json.loads(json.dumps(etats['p1'])))), st['p1'].p),
                     roles(masquer(sans_taille_gzip(json.loads(json.dumps(etats['p2'])))), st['p2'].p))
            (racine / f'etat-{variante.replace(" ", "-")}.json').write_text(json.dumps(etats['p1'], ensure_ascii=False, indent=1))
            for k in ('serveur TCP', 'caster local'):
                comparer(variante, f'octets reçus du {k}', recus['p1'][k], recus['p2'][k])
            comparer(variante, 'demande de la source au caster quelconque', ca['p1'].tete, ca['p2'].tete)
            comparer(variante, 'octets reçus par le caster quelconque', bytes(ca['p1'].corps), bytes(ca['p2'].corps))
            fa, fb = fichiers(st['p1'].d), fichiers(st['p2'].d)
            if variante == 'sans hub':
                sures = {'p1': fa, 'p2': fb}
            comparer(variante, 'liste des fichiers écrits', sorted(fa), sorted(fb))
            for nom in sorted(set(fa) & set(fb)):
                comparer(variante, f'fichier {nom}', fa[nom], fb[nom])
        finally:
            for s in st.values():
                s.arreter()
            for x in list(rx.values()) + list(ca.values()):
                x.fin.set()

    # Heure pas sûre.
    variante, coupe = 'heure pas sûre', n * 3 // 5   # l'heure ronde du flux (10e morceau) tombe pendant l'attente

    def heure_pas_sure(c):
        s = Station(c, binaires[c], racine / 'heure-pas-sure' / c, variante, ferme)
        ca = CasterQuelconque(s.p['caster'])
        ouverts = [ca]

        def diffuser(heure, morceaux, quoi):
            """Lance la Station, lui donne `morceaux` ; rend les octets de sa sortie TCP."""
            s.heure = heure
            rx = Recepteur(s.p['rx'], morceaux)
            ouverts.append(rx)
            s.lancer()
            t = s.prete()
            verifier(c, variante, t is not None and t < PRET_S, f'{quoi} : la Station démarre', s.texte_journal()[-300:])
            tcp = Client(s.p['tcp'])
            fin = time.time() + 20
            while time.time() < fin and not rx.connexions:
                time.sleep(0.1)
            time.sleep(1.0)
            rx.go.set()
            time.sleep(len(morceaux) + 3)
            rx.fin.set()
            rx.join(timeout=5)   # port rendu pour la relance
            return tcp.fermer()
        try:
            servi = diffuser('non', flux[:coupe], 'heure pas sûre')
            gardees, ecrits = trames_en_attente(s.d), fichiers(s.d)
            verifier(c, variante, len(servi) > len(b''.join(flux[:coupe])) // 2 and set(qcs.trames(servi)) <= trames_envoyees,
                     'le flux est diffusé sans attendre l\'heure', len(servi))
            verifier(c, variante, gardees and gardees == qcs.trames(servi),
                     'chaque trame diffusée est gardée en attente pour le RINEX, dans l\'ordre',
                     (None if gardees is None else len(gardees), len(qcs.trames(servi))))
            rinex = [k for k in ecrits if k.startswith('rinex/')]
            verifier(c, variante, len(rinex) == 1 and rinex[0].startswith('rinex/.attente-'), 'aucun RINEX publié ni commencé', rinex)
            code = s.arreter()
            verifier(c, variante, code == 0 and trames_en_attente(s.d) == gardees, 'arrêt propre, trames toujours en attente', code)
            s.journal = (s.d / 'station.log').open('ab')
            diffuser('synchro', flux[coupe:], 'heure devenue sûre')
            verifier(c, variante, not list((s.d / 'rinex').glob('.attente-*')), 'heure devenue sûre : plus rien en attente',
                     sorted(fichiers(s.d)))
            code = s.arreter()
            apres, attendues = observations(fichiers(s.d)), observations(sures.get(c, {}))
            verifier(c, variante, code == 0 and attendues and apres == attendues,
                     'heure devenue sûre : RINEX aux mêmes observations, aux mêmes dates, que si l\'heure l\'avait toujours été',
                     (code, len(apres), len(attendues)))
            texte = s.texte_journal()
            verifier(c, variante, not any(m in texte for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')),
                     'aucun rapport d\'assainisseur', texte[-400:])
        except Exception:
            verifier(c, variante, False, 'étape menée à son terme', traceback.format_exc(limit=5))
        finally:
            s.arreter()
            for x in ouverts:
                x.fin.set()
    fils = [threading.Thread(target=heure_pas_sure, args=(c,)) for c in binaires]
    for f in fils:
        f.start()
    for f in fils:
        f.join()

    sortie = ICI.parent / 'build' / 'verif-station'
    shutil.rmtree(sortie, ignore_errors=True)
    shutil.copytree(racine, sortie, ignore=shutil.ignore_patterns('*.rtcm3', 'sim-*'))
    shutil.rmtree(racine, ignore_errors=True)
    for x in defauts:
        print(f'DÉFAUT {x}')
    for x in ecarts[:60]:
        print(f'ÉCART {x}')
    (sortie / 'ecarts.txt').write_text('\n'.join(ecarts) + '\n')
    n_ok = sum(1 for b in bilan if b[3])
    print(f'Échecs : {echecs_comparaison(bilan)} comparaison(s) entre les passages, '
          f'{len(defauts)} contrôle(s) propre(s) à un passage')
    print(f'TOTAL (Station autonome) : {len(bilan)} contrôles, {n_ok} réussis ; flux de {len(envoye)} octets par variante ; '
          f'{len(ecarts)} écart(s) entre les deux passages, {len(defauts)} défaut(s)')
    return 1 if ecarts or defauts else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    a = sp.add_parser('autonome')
    a.add_argument('--c', required=True, help='rtkc-station')
    a.add_argument('--secondes', type=int, default=20)
    args = ap.parse_args()
    os.environ['BANC_DIR'] = os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif3')
    return autonome(args)


if __name__ == '__main__':
    sys.exit(main())
