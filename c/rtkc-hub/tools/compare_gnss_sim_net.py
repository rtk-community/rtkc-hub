#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Commandes réseau de `gnss-sim` (Rust : oracle-gnss lancé sous le nom gnss-sim, qui exécute le
vrai main de crates/hub/src/bin/gnss_sim.rs) contre src/gnss_sim_net.c (C, mh-gnss-sim), au bit
près, sur 127.0.0.1 seulement. Graine fixe.

Les deux programmes tournent sous tools/horloge_pas.c (LD_PRELOAD) : même heure de départ, figée
jusqu'à leur première connexion (ou mise à l'écoute), puis avançant par secondes entières. Chaque
programme a ses propres faux serveurs (un faux caster NTRIP, un faux client) ; les cas tournent
en parallèle.

- source : requête de la source (en-têtes), blocs émis un par un (préfixe commun d'au moins
  quatre secondes), messages ; caster qui refuse (401, 409, 404, réponse inconnue, fermeture).
- world : options tirées (constellations, graines, position, mouvement, décalage de la 1005,
  cadence SSR et éphémérides, flux SSR bruités, t0, fichier de vérité) ; blocs de chaque point
  de montage (base et SSR), messages, fichier de vérité ; refus d'un point de montage SSR ;
  options fautives.
- f9p, mosaic : un faux client lit le flux UBX ou SBF ; découpé par seconde (RAWX, MeasEpoch) et
  comparé sur les secondes communes ; options (antenne, température, cadence des éphémérides,
  vérité) ; adresses d'écoute fautives.
- rover : le faux caster sert un flux (brut ou par blocs) et relève les GGA reçues ; profils, durées,
  agent (GNSS_SIM_UA) ; caster qui refuse ou ferme ; sortie, messages et code de sortie.
- vbsd : un faux client envoie des requêtes (sourcetable, /LAT/LON/ALT, NTRIP 1 et 2, chemins
  fautifs, octets non UTF-8) ; le faux caster sert une sourcetable tirée et le flux de la base
  la plus proche en deux salves (avant et après le pass-through) ; comparés : octets reçus par le
  client, requêtes reçues par le caster, messages (port du client masqué).
- arguments fautifs (ports, nombres, profils) : messages et codes de sortie.

Différence documentée (non comparée) : un argument qui n'est pas de l'UTF-8 valide (le Rust
s'arrête dans std::env::args, le C le lit comme des octets), comme pour les autres commandes.

Différence documentée en cas de retard ou de changement de l'heure système : pour source,
world, f9p et mosaic, le Rust relit cette heure à chaque tour. Le C fixe l'origine UTC au
démarrage du flux puis avance d'une seconde par époque, sans recalage sur l'heure système.
L'essai de suspension distinct essai_retard_gnss.py vérifie le rattrapage du C.

    python3 -I tools/compare_gnss_sim_net.py --oracle …/hub-gnss-oracle --c build/mh-gnss-sim-san \\
      --horloge build/horloge_pas.so

Sortie du Rust (étape 7) : avec --gel, le relevé du Rust de chaque cas vient du gel
(tools/rust_fige.py), enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué sans lui. Ce que
le Rust émet tant que le banc le laisse tourner (blocs d'un flux, messages, secondes d'un
récepteur) n'a pas une longueur reproductible : le gel en garde un préfixe de longueur fixe, la
longueur minimale que la comparaison exige (`mini` d'un Prefixe ; pour un récepteur, les
`secondes - 4` premières secondes complètes, le nombre de secondes communes exigé). Les deux
côtés passent par la même forme (rust_fige.forme). Deux gels doivent être identiques.
"""
import argparse
import concurrent.futures
import os
import random
import re
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compare_gnss_sim import METIERS_C, agent_du_releve, rtcm_du_releve  # noqa: E402
from rust_fige import Gel, cle_de, forme, taille  # noqa: E402

DEPART_MS = 1793440800000  # 31/10/2026 10:00:00 UTC (début d'heure : t0 du monde simulé)


# ---- RTCM ---------------------------------------------------------------------------------------

def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(payload):
    h = bytes([0xD3, (len(payload) >> 8) & 3, len(payload) & 0xFF]) + payload
    return h + crc24q(h).to_bytes(3, 'big')


def charge(rng, typ, n):
    v = (typ << (n * 8 - 12)) | rng.getrandbits(n * 8 - 12)
    return v.to_bytes(n, 'big')


def salve(rng):
    """Quelques trames d'une base : 1005, 1006, MSM, 1033, déchets entre les trames."""
    out = b''
    for _ in range(rng.randint(2, 7)):
        k = rng.random()
        if k < 0.25:
            out += trame(charge(rng, 1005, 19))
        elif k < 0.4:
            out += trame(charge(rng, 1006, 21))
        elif k < 0.45:
            out += trame(charge(rng, 1005, rng.choice([3, 12, 25])))  # 1005 de longueur fautive
        elif k < 0.85:
            out += trame(charge(rng, rng.choice([1074, 1077, 1087, 1097, 1127]), rng.randint(8, 120)))
        else:
            out += trame(charge(rng, 1033, rng.randint(6, 40)))
        if rng.random() < 0.15:
            out += bytes(rng.getrandbits(8) for _ in range(rng.randint(1, 6)))
    return out


# ---- faux serveurs ------------------------------------------------------------------------------

def lire_entete(c, limite=65536):
    d = b''
    while b'\r\n\r\n' not in d and len(d) < limite:
        x = c.recv(1)
        if not x:
            break
        d += x
    return d


def dechunk(b):
    out, i = [], 0
    while i < len(b):
        j = b.find(b'\r\n', i)
        if j < 0:
            break
        try:
            n = int(b[i:j].split(b';')[0], 16)
        except ValueError:
            out.append(('?', b[i:]))
            break
        if j + 2 + n + 2 > len(b):
            break  # bloc tronqué par l'arrêt
        out.append(b[j + 2:j + 2 + n])
        i = j + 2 + n + 2
    return out


class Caster:
    """Faux caster NTRIP : relève les en-têtes reçus et confie chaque connexion à un gestionnaire."""

    def __init__(self, gestion):
        self.gestion = gestion
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.port = self.s.getsockname()[1]
        self.requetes = []
        self.corps = {}  # chemin -> octets reçus après l'en-tête (sources)
        self.verrou = threading.Lock()
        self.fin = False
        self.fils = []
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            t = threading.Thread(target=self.client, args=(c,), daemon=True)
            self.fils.append(t)
            t.start()

    def client(self, c):
        try:
            h = lire_entete(c)
            with self.verrou:
                self.requetes.append(h)
            ligne = h.split(b'\r\n', 1)[0].split(b' ')
            meth = ligne[0] if ligne else b''
            chemin = ligne[1] if len(ligne) > 1 else b''
            self.gestion(self, c, meth, chemin, h)
        except OSError:
            pass
        finally:
            # Fermeture douce : fin d'écriture, puis lecture de ce qui reste (une fermeture avec des
            # octets non lus enverrait un RST, qui peut effacer chez le client des données reçues).
            try:
                c.shutdown(socket.SHUT_WR)
                c.settimeout(0.5)
                while c.recv(65536):
                    pass
            except OSError:
                pass
            try:
                c.close()
            except OSError:
                pass

    def recevoir(self, c, chemin):
        c.settimeout(0.2)
        while not self.fin:
            try:
                x = c.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                return
            if not x:
                return
            with self.verrou:
                self.corps[chemin] = self.corps.get(chemin, b'') + x

    def blocs(self, chemin):
        with self.verrou:
            return dechunk(self.corps.get(chemin, b''))

    def fermer(self):
        self.fin = True
        try:
            self.s.close()
        except OSError:
            pass


def port_libre(cas, cote):
    """Port d'écoute du programme : propre au cas et au côté, sous la plage des ports éphémères
    (32768 et plus) où le système choisit ceux des connexions sortantes."""
    return 20000 + (2 * cas['_i'] + cote) % 12000


# ---- programmes ---------------------------------------------------------------------------------

class Banc:
    def __init__(self, racine, c, horloge, vg, gel=None):
        self.racine, self.c, self.horloge, self.vg, self.gel = racine, c, horloge, vg, gel

    def lancer(self, cote, args, env_plus=None, dossier=None):
        env = dict(os.environ)
        for k in ('SIM_NO_1230', 'GNSS_SIM_UA', 'RUST_LOG'):
            env.pop(k, None)
        env['MH_HORLOGE_DEPART_MS'] = str(DEPART_MS)
        env['LD_PRELOAD'] = self.horloge
        env['ASAN_OPTIONS'] = 'verify_asan_link_order=0:abort_on_error=0'
        if self.gel is not None:
            env['TOKIO_WORKER_THREADS'] = '1'  # gel : ordre des tâches de l'oracle le plus stable
        env.update(env_plus or {})
        prog = [str(self.racine / 'gnss-sim')] if cote == 0 else self.vg + [self.c]
        sortie = open(Path(dossier) / f'{cote}.out', 'wb+')
        erreur = open(Path(dossier) / f'{cote}.err', 'wb+')
        p = subprocess.Popen(prog + args, stdin=subprocess.DEVNULL, stdout=sortie, stderr=erreur, env=env)
        p.fichiers = (sortie, erreur)
        return p

    def finir(self, p, attendre=None):
        """Code de sortie (None : arrêté par le banc), sortie et messages."""
        code = None
        try:
            code = p.wait(timeout=attendre) if attendre else None
        except subprocess.TimeoutExpired:
            code = 'trop long'
        if p.poll() is None:
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(timeout=20)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        elif code is None:
            code = p.returncode
        res = []
        for f in p.fichiers:
            f.seek(0)
            res.append(f.read())
            f.close()
        return code, res[0], res[1]


def txt(b):
    return b.decode('utf-8', 'surrogateescape')


def attendre(cond, delai):
    fin = time.monotonic() + delai
    while time.monotonic() < fin:
        if cond():
            return True
        time.sleep(0.1)
    return cond()


class Prefixe:
    """Liste comparée sur son préfixe commun, d'au moins `mini` éléments de chaque côté."""

    def __init__(self, v, mini):
        self.v, self.mini = v, mini


# Heure de départ des programmes (horloge_pas) en temps GPS de la semaine (secondes) : origine fixe
# des secondes gardées d'un récepteur. Le lecteur se connecte une seconde plus tôt ou plus tard
# d'un passage à l'autre : la première seconde reçue varie, pas celles qui suivent.
TOW_DEPART = (DEPART_MS // 1000 - 315964800 + 18) % 604800
MARGE_SECONDES = 2


def instant_seconde(c):
    """Temps GPS de la semaine (s) d'une seconde de récepteur : clé SBF (TOW en ms, u32) ou UBX
    (rcvTow de RAWX, f64)."""
    return struct.unpack_from('<I', c)[0] / 1000 if len(c) == 6 else struct.unpack_from('<d', c)[0]


def vers_gel(obs, prefixe_fixe):
    """Relevé d'un cas sous une forme qui se garde (JSON, rust_fige.forme) : un Prefixe devient
    {'prefixe': éléments, 'mini': n} ; avec `prefixe_fixe` (côté Rust gelé), seuls ses `mini`
    premiers éléments sont gardés (s'il en a moins, tous : « trop court » reste signalé) ; les
    secondes d'un récepteur (clés en hexadécimal), réduites aux `_min_sec` secondes qui suivent
    TOW_DEPART + MARGE_SECONDES (fenêtre fixe : la première seconde reçue varie)."""
    out = {}
    for k, v in obs.items():
        if isinstance(v, Prefixe):
            el = list(v.v[:v.mini]) if prefixe_fixe and v.mini else list(v.v)
            out[k] = {'prefixe': el, 'mini': v.mini}
        elif k == 'secondes':
            items = list(v.items())
            if prefixe_fixe:
                debut = TOW_DEPART + MARGE_SECONDES
                fin = debut + obs.get('_min_sec', 1)
                items = sorted((x for x in items if debut <= instant_seconde(x[0]) < fin),
                               key=lambda x: instant_seconde(x[0]))
            out[k] = {'secondes': {c.hex(): x for c, x in items}}
        else:
            out[k] = v
    return forme(out)


def au_nom_du_releve(obs):
    """Le relevé date d'avant le changement de nom du logiciel : le nom écrit par le C dans ses requêtes et ses
    messages 1033 y est ramené, rien d'autre (compare_gnss_sim.py)."""
    out = dict(obs, **({'requetes': [agent_du_releve(r) for r in obs['requetes']]} if 'requetes' in obs else {}))
    for k, v in obs.items():
        if k.startswith('flux ') and isinstance(v, Prefixe):
            out[k] = Prefixe([rtcm_du_releve(b) for b in v.v], v.mini)
    return out


def sans_ensembles(v):
    """Ensembles d'un cas (montages absents de vbsd…) en listes triées, pour sa clé de gel."""
    if isinstance(v, (set, frozenset)):
        return sorted(sans_ensembles(x) for x in v)
    if isinstance(v, dict):
        return {k: sans_ensembles(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [sans_ensembles(x) for x in v]
    return v


def depuis_gel(g):
    out = {}
    for k, v in g.items():
        if isinstance(v, dict) and 'prefixe' in v:
            out[k] = Prefixe(v['prefixe'], v['mini'])
        elif isinstance(v, dict) and 'secondes' in v:
            out[k] = v['secondes']
        else:
            out[k] = v
    return out


VG_ERREUR = re.compile(r'^==\d+== ', re.M)


PEER = re.compile(r'127\.0\.0\.1:\d+')


def lignes_err(b, vg, ports=()):
    """Messages, ports tirés au hasard masqués (ceux de 127.0.0.1 et les ports d'écoute)."""
    t = txt(b)
    if vg:
        t = '\n'.join(x for x in t.split('\n') if not VG_ERREUR.match(x))
    t = PEER.sub('127.0.0.1:P', t)
    for p in ports:
        t = re.sub(r'(?<![0-9])%d(?![0-9])' % p, 'PORT', t)
    return t.split('\n')


# ---- cas ----------------------------------------------------------------------------------------

def aide_sans_metiers_c(lignes):
    """Ligne d'aide du C sans ses métiers propres (compare_gnss_sim.METIERS_C) ; leur absence est un écart."""
    ajout = METIERS_C.decode()
    sortie = []
    for x in lignes:
        if x.startswith('usage : gnss-sim flotte'):
            x = x.replace(ajout, 'avion|metier:', 1) if ajout in x else x + ' [métiers propres au C absents de l\'aide]'
        sortie.append(x)
    return sortie


# Nom introuvable : la raison vient du système (glibc), selon que la machine joint ou non un serveur de
# noms. Ces deux textes, à cette place, sont la même réponse ; toute autre raison reste un écart.
NOM_INTROUVABLE = re.compile(r'(: failed to lookup address information: )'
                             r'(?:Name or service not known|Temporary failure in name resolution)$')


def sans_raison_du_systeme(lignes):
    return [NOM_INTROUVABLE.sub(r'\1<nom introuvable>', x) if isinstance(x, str) else x for x in lignes]


def reponse_source(mode):
    return {
        'ok': b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n',
        'icy': b'ICY 200 OK\r\n\r\n',
        '401': b'HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n',
        '409': b'HTTP/1.1 409 Conflict\r\nContent-Length: 0\r\n\r\n',
        '404': b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n',
        'err': b'ERROR - Bad Password\r\n\r\n',
        'muet': b'',
    }[mode]


def cas_source(banc, cas, cote, dossier, progres=None):
    refus = cas['refus']

    def gestion(k, c, meth, chemin, h):
        rep = reponse_source(refus.get(txt(chemin), 'ok'))
        if rep:
            c.sendall(rep)
        if rep.startswith(b'HTTP/1.1 200') or rep.startswith(b'ICY'):
            k.recevoir(c, txt(chemin))
    k = Caster(gestion)
    p = banc.lancer(cote, [cas['args'][0], '127.0.0.1', str(k.port)] + cas['args'][1:], cas.get('env'), dossier)
    besoin = cas['blocs']
    mounts = cas['mounts']

    def chemins():
        with k.verrou:
            return sorted(k.corps)
    def complet():
        if p.poll() is not None:
            return True
        if progres:
            progres(p, len(k.blocs(mounts[0])))
        return len(chemins()) >= len(mounts) and all(len(k.blocs(m)) >= besoin for m in chemins())

    if besoin:
        attendre(complet, cas.get('delai', 40) * banc.lent)
    else:  # refus attendu : fin du programme (ou trois blocs s'il accepte quand même)
        attendre(lambda: p.poll() is not None or any(len(k.blocs(m)) >= 3 for m in chemins()),
                 cas.get('delai', 40) * banc.lent)
    code, out, err = banc.finir(p)
    k.fermer()
    obs = {'code': code, 'out': out,
           'requetes': [r.replace(f':{k.port}'.encode(), b':PORT') for r in k.requetes]}
    for m in chemins():
        obs['flux ' + m] = Prefixe(k.blocs(m), cas.get('mini', {}).get(m, max(besoin - 1, 2)) if code is None else 0)
    m = lignes_err(err, banc.vg, (k.port,))
    obs['messages'] = Prefixe(m, cas.get('lignes', 1)) if code is None else m
    if 'verite' in cas:
        f = Path(dossier) / 'verite.json'
        obs['vérité'] = f.read_bytes() if f.exists() else None
    return obs


def ubx_secondes(b):
    sec, cle, cur, i = {}, None, b'', 0
    while i + 8 <= len(b):
        if b[i] != 0xB5 or b[i + 1] != 0x62:
            return sec, 'désynchronisé à %d' % i
        n = struct.unpack_from('<H', b, i + 4)[0]
        if i + 8 + n > len(b):
            break
        f = b[i:i + 8 + n]
        if b[i + 2] == 0x02 and b[i + 3] == 0x15:
            if cle is not None:
                sec[cle] = cur
            cle, cur = f[6:16], b''
        cur += f
        i += 8 + n
    return sec, None  # la dernière seconde (peut-être incomplète) est écartée


def sbf_secondes(b):
    sec, cle, cur, i = {}, None, b'', 0
    while i + 8 <= len(b):
        if b[i:i + 2] != b'$@':
            return sec, 'désynchronisé à %d' % i
        bid, n = struct.unpack_from('<HH', b, i + 4)
        if n < 8 or i + n > len(b):
            break
        f = b[i:i + n]
        if bid & 0x1FFF == 4027:
            if cle is not None:
                sec[cle] = cur
            cle, cur = f[8:14], b''
        cur += f
        i += n
    return sec, None


def cas_recepteur(banc, cas, cote, dossier, progres=None, port=None):
    if port is None:
        port = port_libre(cas, cote)
    args = list(cas['args'])
    if cas.get('ecoute', True):
        args[1] = f'127.0.0.1:{port}'
    p = banc.lancer(cote, args, None, dossier)
    recu = bytearray()
    fin_lecture = threading.Event()
    decoupe = sbf_secondes if args[0] == 'mosaic' else ubx_secondes

    def lecteur():
        c = None
        while c is None and not fin_lecture.is_set() and p.poll() is None:
            try:
                c = socket.create_connection(('127.0.0.1', port), timeout=1)
            except OSError:
                time.sleep(0.1)
        if c is None:
            return
        c.settimeout(0.2)
        while not fin_lecture.is_set():
            try:
                x = c.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not x:
                break
            recu.extend(x)
        c.close()
    t = threading.Thread(target=lecteur, daemon=True)
    if cas.get('ecoute', True):
        t.start()
    besoin = cas.get('secondes', 0)

    def complet():
        if p.poll() is not None:
            return True
        n = len(decoupe(bytes(recu))[0])
        if progres:
            progres(p, n)
        return n >= besoin

    attendre(complet, cas.get('delai', 40) * banc.lent)
    fin_lecture.set()
    code, out, err = banc.finir(p)
    if t.is_alive():
        t.join()
    sec, faute = decoupe(bytes(recu))
    obs = {'code': code, 'out': out, 'découpe': faute}
    m = lignes_err(err, banc.vg, (port,))
    obs['messages'] = Prefixe(m, 1) if code is None else m
    obs['secondes'] = sec
    if 'verite' in cas:
        f = Path(dossier) / 'verite.json'
        obs['vérité'] = f.read_bytes() if f.exists() else None
    return obs


def cas_rover(banc, cas, cote, dossier):
    mode = cas['mode']
    rng = random.Random(cas['graine'])
    donnees = bytes(rng.getrandbits(8) for _ in range(cas['octets']))
    gga = []

    def gestion(k, c, meth, chemin, h):
        if mode in ('401', '409', '404', 'err', 'muet', 'icy-st'):
            if mode == 'icy-st':
                rep = b'SOURCETABLE 200 OK\r\n\r\nSTR;X;;;;;;;;0;0;0;0;;;;;0;\r\nENDSOURCETABLE\r\n'
            elif mode == '404':
                rep = b'HTTP/1.1 404 Not Found\r\nContent-Type: gnss/sourcetable\r\n\r\nENDSOURCETABLE\r\n'
            else:
                rep = reponse_source(mode)
            c.sendall(rep)
            return
        if mode == 'chunked':
            c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nTransfer-Encoding: chunked\r\n\r\n')
            i = 0
            while i < len(donnees):
                n = rng.randint(1, 3000)
                c.sendall(b'%x\r\n' % len(donnees[i:i + n]) + donnees[i:i + n] + b'\r\n')
                i += n
        else:
            c.sendall(b'ICY 200 OK\r\n\r\n' if mode == 'icy' else b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
            c.sendall(donnees)
        if mode == 'ferme':
            return
        c.settimeout(0.2)
        tampon = b''
        while not k.fin:
            try:
                x = c.recv(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            if not x:
                break
            tampon += x
            while b'\n' in tampon:
                ligne, tampon = tampon.split(b'\n', 1)
                gga.append(ligne)
        if tampon:
            gga.append(tampon)
    k = Caster(gestion)
    args = ['rover', '127.0.0.1', str(k.port)] + cas['args']
    p = banc.lancer(cote, args, cas.get('env'), dossier)
    code, out, err = banc.finir(p, attendre=(cas['duree'] + 30) * banc.lent)
    k.fermer()
    time.sleep(0.3)
    return {'code': code, 'out': out, 'messages': lignes_err(err, banc.vg, (k.port,)),
            'requetes': [r.replace(f':{k.port}'.encode(), b':PORT') for r in k.requetes],
            'gga': list(gga)}


def sourcetable(rng, lat, lon):
    lignes, noms = [], []
    for i in range(rng.randint(0, 6)):
        nom = rng.choice(['BASE', 'MOUNT', 'Pt', 'É']) + str(i)
        k = rng.random()
        if k < 0.1:
            la, lo = 0.0, 0.0
        else:
            la = lat + rng.uniform(-1.2, 1.2) * rng.choice([0.01, 0.1, 1])
            lo = lon + rng.uniform(-1.2, 1.2) * rng.choice([0.01, 0.1, 1])
        nmea = 1 if rng.random() < 0.15 else 0
        lignes.append(f'STR;{nom};{nom};RTCM 3.3;1005(10),1077(1);2;GPS+GLO;NET;FRA;{la:.4f};{lo:.4f};{nmea};0;sim;none;B;N;0;')
        noms.append(nom)
    if lignes and rng.random() < 0.15:
        lignes.append(lignes[0].replace(lignes[0].split(';')[1], 'JUMEAU', 1))  # égalité de distance
    return lignes, noms


def cas_vbsd(banc, cas, cote, dossier):
    rng_c = random.Random(cas['graine'])
    etat = {'table': [], 'absent': set(), 'chunked': False, 'salves': (b'', b''), 'pt': 0}

    def gestion(k, c, meth, chemin, h):
        ch = txt(chemin)
        if ch == '/':
            corps = ('\r\n'.join(etat['table']) + ('\r\n' if etat['table'] else '') + 'ENDSOURCETABLE\r\n').encode()
            c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/sourcetable\r\n'
                      b'Content-Length: %d\r\n\r\n' % len(corps) + corps)
            return
        if ch.lstrip('/') in etat['absent']:
            c.sendall(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')
            return
        c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n' +
                  (b'Transfer-Encoding: chunked\r\n' if etat['chunked'] else b'') + b'\r\n')

        def envoyer(b):
            if etat['chunked']:
                c.sendall(b'%x\r\n' % len(b) + b + b'\r\n')
            else:
                c.sendall(b)
        s1, s2 = etat['salves']
        time.sleep(0.3)
        envoyer(s1)
        time.sleep(etat['pt'] + 1.5)
        envoyer(s2)
        time.sleep(0.5)
    k = Caster(gestion)
    port = port_libre(cas, cote)
    lat0, lon0 = cas['centre']
    args = ['vbsd', str(port), '127.0.0.1', str(k.port)] + cas['fenetre']
    p = banc.lancer(cote, args, None, dossier)
    attendre(lambda: p.poll() is not None or b'vbsd' in Path(dossier, f'{cote}.err').read_bytes(), 20 * banc.lent)
    recus = []
    for req in cas['requetes']:
        if p.poll() is not None:
            break
        etat.update(req['etat'])
        try:
            c = socket.create_connection(('127.0.0.1', port), timeout=5)
        except OSError as e:
            recus.append(('connexion', str(e)))
            continue
        c.sendall(req['octets'])
        if req.get('ferme_ecriture'):
            c.shutdown(socket.SHUT_WR)
        c.settimeout(0.3)
        d, fin = b'', time.monotonic() + 30 * banc.lent
        gga_envoyee = False
        while time.monotonic() < fin:
            try:
                x = c.recv(65536)
            except socket.timeout:
                if req.get('gga') and d and not gga_envoyee:
                    c.sendall(b'$GPGGA,ignoree*00\r\n')
                    gga_envoyee = True
                # coupé par le client après la première salve (en-tête de réponse et données reçus)
                if req.get('coupe') and b'\r\n\r\n' in d and len(d) > d.index(b'\r\n\r\n') + 4:
                    break
                continue
            except OSError as e:
                d += b'<' + str(e).encode() + b'>'
                break
            if not x:
                break
            d += x
        c.close()
        recus.append(d)
        time.sleep(0.4 if req.get('coupe') else 0.2)
    time.sleep(0.5)
    code, out, err = banc.finir(p)
    k.fermer()
    del rng_c
    return {'code': code, 'out': out, 'reçus': recus,
            'requetes': [PEER.sub('127.0.0.1:P', txt(r).replace(f':{k.port}', ':PORT')) for r in k.requetes],
            'messages': lignes_err(err, banc.vg, (port,))}


def cas_simple(banc, cas, cote, dossier):
    p = banc.lancer(cote, cas['args'], cas.get('env'), dossier)
    code, out, err = banc.finir(p, attendre=60 * banc.lent)
    return {'code': code, 'out': out, 'messages': lignes_err(err, banc.vg)}


FONCTIONS = {'source': cas_source, 'world': cas_source, 'recepteur': cas_recepteur, 'rover': cas_rover,
             'vbsd': cas_vbsd, 'simple': cas_simple}


# ---- tirage des cas -----------------------------------------------------------------------------

def nombre(rng):
    return rng.choice(['%.6f' % rng.uniform(-80, 80), str(rng.randint(-5, 5)), '%.3f' % rng.uniform(0, 500),
                       '1e2', '-0', '45.5'])


def tirer_source(rng):
    mount = rng.choice(['SRC', 'BASE1', 'Mé', 'A_B-C'])
    args = ['source', mount, rng.choice(['pw', 'mot de passe', 'p:w', 'é'])]
    if rng.random() < 0.7:
        args += ['%.6f' % rng.uniform(-89, 89), '%.6f' % rng.uniform(-179, 179), '%.2f' % rng.uniform(-50, 3000)][:rng.randint(1, 3)]
    cas = {'type': 'source', 'args': args, 'mounts': ['/' + mount], 'refus': {}, 'blocs': 5, 'nom': 'source'}
    if rng.random() < 0.3:
        cas['env'] = {'SIM_NO_1230': rng.choice(['1', '0', 'oui'])}
    return cas


def tirer_source_refus(rng, mode):
    cas = {'type': 'source', 'args': ['source', 'REF', 'pw'], 'mounts': [], 'refus': {'/REF': mode}, 'blocs': 0,
           'nom': 'source refusée ' + mode}
    return cas


def tirer_world(rng, long=False):
    kv = []
    systems = rng.choice([None, 'G', 'GE', 'GERC', 'ER', 'EG', 'C', 'GR'])
    if systems:
        kv.append('systems=' + systems)
    for k, f in (('seed', lambda: str(rng.randint(0, 9))), ('rcv_seed', lambda: str(rng.randint(0, 9))),
                 ('lat', lambda: '%.5f' % rng.uniform(-60, 60)), ('lon', lambda: '%.5f' % rng.uniform(-170, 170)),
                 ('h', lambda: '%.1f' % rng.uniform(0, 900)), ('clk_us', lambda: str(rng.choice([0, 12.5, -40, 300]))),
                 ('eph_every', lambda: str(rng.choice([1, 2, 3, 0, 4.7]))),
                 ('ssr_interval', lambda: str(rng.choice([1, 2, 3, 0.5]))),
                 ('offset_enu', lambda: ','.join('%.3f' % rng.uniform(-2, 2) for _ in range(rng.randint(1, 3)))),
                 ('motion', lambda: rng.choice(['circle:20:120', 'circle:', 'step:2:0.5,0,0.1', 'step:3', 'static', 'circle:x:60'])),
                 ('t0', lambda: str(rng.choice([1793437200, 1793440800, 1793430000.5])))):
        if rng.random() < 0.35:
            kv.append(f'{k}={f()}')
    mounts = ['/WBASE']
    n_ssr = rng.choice([0, 0, 1, 1, 2])
    for i in range(n_ssr):
        champs = [f'SSR{i}', 'pw'] + ['%.3f' % rng.uniform(0, 0.5) for _ in range(rng.randint(0, 3))]
        kv.append('ssr=' + ':'.join(champs))
        mounts.append(f'/SSR{i}')
    rng.shuffle(kv)
    cas = {'type': 'world', 'args': ['world', 'WBASE', 'pw'] + kv, 'mounts': mounts, 'refus': {},
           'blocs': 66 if long else 7, 'nom': 'world' + (' long' if long else ''), 'lignes': 3 if long else 2,
           'delai': 120 if long else 50}
    si = 1
    for x in kv:
        if x.startswith('ssr_interval='):
            si = max(1, int(float(x.split('=')[1])))
    cas['mini'] = {m: (cas['blocs'] - 1 if m == '/WBASE' else max(1, (cas['blocs'] - 2) // si)) for m in mounts}
    if rng.random() < 0.4:
        cas['verite'] = True
    return cas


def tirer_recepteur(rng, quoi, long=False):
    kv = []
    for k, f in (('lat', lambda: '%.4f' % rng.uniform(-60, 60)), ('lon', lambda: '%.4f' % rng.uniform(-170, 170)),
                 ('h', lambda: '%.1f' % rng.uniform(0, 900)), ('systems', lambda: rng.choice(['G', 'GE', 'GERC', 'RC', 'E'])),
                 ('seed', lambda: str(rng.randint(0, 9))), ('rcv_seed', lambda: str(rng.randint(0, 9))),
                 ('eph_every', lambda: str(rng.choice([1, 2, 5, 0]))), ('antenna', lambda: rng.choice(['ok', 'short', 'open', 'none'])),
                 ('temp', lambda: str(rng.choice([-12.5, 42, 70.25]))), ('t0', lambda: str(rng.choice([1793437200, 1793440800])))):
        if rng.random() < 0.4:
            kv.append(f'{k}={f()}')
    cas = {'type': 'recepteur', 'args': [quoi, 'ADRESSE'] + kv, 'secondes': 34 if long else 8,
           'nom': quoi + (' long' if long else ''), 'delai': 90 if long else 40}
    if rng.random() < 0.3:
        cas['verite'] = True
    return cas


def tirer_rover(rng, mode=None):
    profil = rng.choice([None, 'statique', 'pieton', 'agricole', 'vehicule', 'drone', 'fige', 'saut'])
    duree = rng.choice([3, 4, 6, 7, 12]) if rng.random() < 0.8 else rng.choice([22, 25])
    args = [rng.choice(['RTCM', 'NEAR', 'Mé']), '%.6f' % rng.uniform(-70, 70), '%.6f' % rng.uniform(-179, 179)]
    if profil or rng.random() < 0.6:
        args.append(rng.choice([str(duree), str(duree) + '.9']))
    else:
        duree = 30
    if profil:
        args.append(profil)
    cas = {'type': 'rover', 'args': args, 'duree': duree, 'mode': mode or rng.choice(['ok', 'ok', 'chunked', 'icy']),
           'octets': rng.choice([0, 100, 5000, 70000]), 'graine': rng.getrandbits(32), 'nom': 'rover ' + (mode or '')}
    if rng.random() < 0.3:
        cas['env'] = {'GNSS_SIM_UA': rng.choice(['MonRover/1.0', 'NTRIP x', ''])}
    return cas


def tirer_vbsd(rng):
    lat0, lon0 = rng.uniform(-60, 60), rng.uniform(-170, 170)
    fen = []
    k = rng.random()
    if k < 0.5:
        fen = [rng.choice(['0', '5', '13', '0.5']), rng.choice(['60', '150', '1e3', '400.25'])]
        if rng.random() < 0.7:
            # pas de pass-through d'une seconde : avec l'horloge à la seconde, la première salve
            # (0,3 s après la réponse) tomberait d'un côté ou de l'autre du pas
            fen.append(rng.choice(['0', '2', '3', '2.7']))
    elif k < 0.6:
        fen = [rng.choice(['nan', 'abc', '-0', 'inf'])]
    pt = 20
    if len(fen) >= 3:
        try:
            pt = int(float(fen[2]))
        except ValueError:
            pt = 20
    reqs = []
    for _ in range(rng.randint(3, 6)):
        table, noms = sourcetable(rng, lat0, lon0)
        absent = set(n for n in noms if rng.random() < 0.15)
        la = lat0 + rng.uniform(-0.6, 0.6)
        lo = lon0 + rng.uniform(-0.6, 0.6)
        kp = rng.random()
        if kp < 0.12:
            chemin = rng.choice(['/', '', '/abc', '/x/', '/?a=b'])
        elif kp < 0.25:
            chemin = rng.choice([f'/{la:.4f}', f'/95/{lo:.3f}', f'/{la:.3f}/x', f'/{la:.3f}/200', '/nan/1', f'/{la:.2f}/{lo:.2f}?x=1'])
        else:
            alt = rng.choice(['', '/123.4', '/abc', '/-5'])
            chemin = f'/{la:.6f}/{lo:.6f}{alt}'
        v2 = rng.random() < 0.6
        ent = (b'Ntrip-Version: Ntrip/2.0\r\n' if v2 else b'') if rng.random() < 0.9 else b'NTRIP-version: x\r\n'
        octets = b'GET ' + chemin.encode() + b' HTTP/1.1\r\nHost: x\r\n' + ent + b'User-Agent: NTRIP essai\r\n\r\n'
        kk = rng.random()
        if kk < 0.04:
            octets = b'GET /\xff\xfe/1 HTTP/1.1\r\n\r\n'
        elif kk < 0.07:
            octets = b''
        elif kk < 0.09:
            octets = b'GET'
        r1, r2 = random.Random(rng.getrandbits(32)), None
        s1 = salve(r1)
        s2 = salve(r1)
        reqs.append({'octets': octets, 'etat': {'table': table, 'absent': absent, 'chunked': rng.random() < 0.3,
                                               'salves': (s1, s2 + (b'' if rng.random() < 0.5 else s1)), 'pt': min(pt, 3)},
                     'gga': rng.random() < 0.3, 'coupe': rng.random() < 0.1,
                     'ferme_ecriture': not octets})
        del r2
    # pass-through au-delà de 3 s : la deuxième salve arrive encore dans la fenêtre (non réécrite)
    return {'type': 'vbsd', 'fenetre': fen, 'centre': (lat0, lon0), 'requetes': reqs, 'graine': rng.getrandbits(32),
            'nom': 'vbsd'}


ERREURS = [
    ['source', '127.0.0.1', '70000', 'M', 'pw'], ['source', '127.0.0.1', '-1', 'M', 'pw'],
    ['source', '127.0.0.1', '1', 'M', 'pw'], ['source', 'h', '+12', 'M'], ['source', '127.0.0.1', '1', 'M', 'pw', 'x'],
    ['world', '127.0.0.1', '1', 'M', 'pw', 'sansegal'], ['world', '127.0.0.1', '1', 'M', 'pw', 'ssr=seul'],
    ['world', '127.0.0.1', '1', 'M', 'pw', 'systems=X'], ['world', '127.0.0.1', '1', 'M', 'pw', 'systems='],
    ['world', '127.0.0.1', '99999', 'M', 'pw'], ['world', '127.0.0.1', '1', 'M', 'pw', 'lat=91', 'eph_every=-3'],
    ['f9p', 'pas-une-adresse'], ['f9p', '127.0.0.1:99999'], ['mosaic', '127.0.0.1:1', 'antenna=cassee'],
    ['mosaic', '127.0.0.1:1', 'x'], ['f9p', '127.0.0.1:1', 'systems=Z'], ['f9p', ':0', 'systems=Q'],
    ['f9p'], ['vbsd', '99999', 'h', '1'], ['vbsd', '1', 'h', '-2'], ['vbsd', 'x', 'h', '1'],
    ['vbsd', '1', 'h'], ['rover', '127.0.0.1', '1', 'M', '45', '2'], ['rover', '127.0.0.1', '1', 'M', 'x', '2'],
    ['rover', '127.0.0.1', '1', 'M', '45', 'nan', '1'], ['rover', '127.0.0.1', '1', 'M', '45', '2', '1', 'inconnu'],
    ['rover', '127.0.0.1', '65536', 'M', '45', '2'], ['rover', '127.0.0.1', '1', 'M', '45'],
    ['rover', 'h', '1', 'M', '45', '2', 'x', 'pieton'], ['rover', '127.0.0.1', '18446744073709551616', 'M', '1', '1'],
    ['source'], ['world', 'h'], [], ['inconnue'],
]


def tirer(n, graine):
    rng = random.Random(graine)
    cas = [{'type': 'simple', 'args': a, 'nom': 'arguments ' + ' '.join(a[:1])} for a in ERREURS]
    cas += [tirer_source_refus(rng, m) for m in ('401', '409', '404', 'err', 'muet', 'icy')]
    cas.append(tirer_world(rng, long=True))
    cas.append(tirer_recepteur(rng, 'f9p', long=True))
    cas.append(tirer_recepteur(rng, 'mosaic', long=True))
    w = tirer_world(rng)
    w['refus'] = {'/SSR0': '401'}
    w['args'].append('ssr=SSR0:pw')
    w['mounts'], w['blocs'], w['nom'] = [], 0, 'world SSR refusé'
    cas.append(w)
    for m in ('401', '409', '404', 'err', 'muet', 'ferme', 'icy-st'):
        cas.append(tirer_rover(rng, m))
    base = len(cas)
    for i in range(max(0, n - base)):
        k = i % 7
        if k == 0:
            cas.append(tirer_source(rng))
        elif k == 1:
            cas.append(tirer_world(rng))
        elif k == 2:
            cas.append(tirer_recepteur(rng, rng.choice(['f9p', 'mosaic'])))
        elif k in (3, 4):
            cas.append(tirer_rover(rng))
        else:
            cas.append(tirer_vbsd(rng))
    return cas[:max(n, 1)] if n < base else cas


# ---- comparaison --------------------------------------------------------------------------------

def comparer(a, b):
    diffs = []
    for k in sorted(set(a) | set(b)):
        x, y = a.get(k), b.get(k)
        if isinstance(x, Prefixe):
            if len(x.v) < x.mini or len(y.v) < y.mini:
                diffs.append(f'{k} : trop court ({len(x.v)} / {len(y.v)}, au moins {x.mini})')
            n = min(len(x.v), len(y.v))
            for i in range(n):
                if x.v[i] != y.v[i]:
                    diffs.append(f'{k}[{i}] : Rust {str(x.v[i])[:300]!s} / C {str(y.v[i])[:300]!s}')
                    break
        elif k == 'secondes':
            communes = sorted(set(x) & set(y))
            if len(communes) < max(1, a.get('_min_sec', 1)):
                diffs.append(f'secondes : {len(communes)} en commun ({len(x)} / {len(y)})')
            for s in communes:
                if x[s] != y[s]:
                    diffs.append(f'seconde {s} : Rust {taille(x[s])} octets / C {taille(y[s])} octets')
                    break
        elif isinstance(x, list) and isinstance(y, list) and len(x) == len(y) and x != y:
            i = next(j for j in range(len(x)) if x[j] != y[j])
            u, v = x[i], y[i]
            if isinstance(u, (bytes, str)) and isinstance(v, (bytes, str)) and type(u) is type(v):
                o = next((j for j in range(min(len(u), len(v))) if u[j] != v[j]), min(len(u), len(v)))
                diffs.append(f'{k}[{i}] à l\'octet {o} (longueurs {len(u)} / {len(v)}) : '
                             f'Rust {u[max(0, o - 40):o + 80]!r} / C {v[max(0, o - 40):o + 80]!r}')
            else:
                diffs.append(f'{k}[{i}] : Rust {str(u)[:400]} / C {str(v)[:400]}')
        elif x != y:
            diffs.append(f'{k} : Rust {str(x)[:400]} / C {str(y)[:400]}')
    return diffs


def un_cas(banc, i, cas, base):
    d = Path(base) / f'cas{i}'
    res = [None, None]
    erreurs = [None, None]

    def cote(k):
        dk = d / str(k)
        dk.mkdir(parents=True, exist_ok=True)
        c = dict(cas)
        c['_i'] = i
        if 'verite' in cas:
            c['args'] = list(cas['args']) + [f'truth={dk / "verite.json"}']
        try:
            res[k] = FONCTIONS[cas['type']](banc, c, k, dk)
        except Exception as e:  # noqa: BLE001 -- le banc rapporte l'erreur du cas
            erreurs[k] = repr(e)
    # rejeu du gel : le Rust n'est pas lancé (son relevé vient du gel, plus bas)
    rejeu = banc.gel is not None and not banc.gel.enregistrer
    if rejeu:
        res[0] = {}
    t = [threading.Thread(target=cote, args=(k,)) for k in ((1,) if rejeu else (0, 1))]
    for x in t:
        x.start()
    for x in t:
        x.join()
    if erreurs[0] or erreurs[1]:
        return [f'banc : {erreurs}'], res
    if cas['type'] == 'recepteur':
        res[0]['_min_sec'] = max(1, cas.get('secondes', 0) - 4)
        res[1]['_min_sec'] = res[0]['_min_sec']
    if banc.gel is not None:
        # les deux côtés sous la forme du gel (C : en entier ; Rust : préfixe fixe, voir plus haut)
        res[1] = depuis_gel(vers_gel(au_nom_du_releve(res[1]), False))
        res[0] = depuis_gel(banc.gel.rust(cle_de('cas', i, sans_ensembles(cas)), lambda: vers_gel(res[0], True)))
    if isinstance(res[1].get('messages'), list):
        res[1]['messages'] = aide_sans_metiers_c(res[1]['messages'])
    for r in res[:2]:
        if isinstance(r.get('messages'), list):
            r['messages'] = sans_raison_du_systeme(r['messages'])
    diffs = comparer(res[0], res[1])
    # cumul de ce qui a été comparé
    st = {}
    for k, x in res[0].items():
        y = res[1].get(k)
        if isinstance(x, Prefixe) and k.startswith('flux'):
            n = min(len(x.v), len(y.v))
            st['blocs'] = st.get('blocs', 0) + n
            st['octets'] = st.get('octets', 0) + sum(taille(b) for b in x.v[:n] if isinstance(b, bytes))
        elif k == 'secondes':
            com = set(x) & set(y)
            st['secondes'] = st.get('secondes', 0) + len(com)
            st['octets'] = st.get('octets', 0) + sum(taille(x[c]) for c in com)
        elif k == 'gga':
            st['gga'] = st.get('gga', 0) + len(x)
        elif k == 'reçus':
            st['requêtes vbsd'] = st.get('requêtes vbsd', 0) + len(x)
            st['octets'] = st.get('octets', 0) + sum(taille(b) for b in x if isinstance(b, bytes))
    res.append(st)
    if banc.vg:
        e = txt(Path(d / '1' / '1.err').read_bytes()) if (d / '1' / '1.err').exists() else ''
        if VG_ERREUR.search(e):
            diffs.append('valgrind : ' + '\n'.join(x for x in e.split('\n') if VG_ERREUR.match(x))[:2000])
        if res[1].get('code') == 99:
            diffs.append('valgrind : code 99')
    return diffs, res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--horloge', required=True)
    ap.add_argument('--cas', type=int, default=120)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--seul', type=int, action='append', default=[])
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    cas = tirer(a.cas, a.graine)
    choisis = a.seul or list(range(len(cas)))
    with tempfile.TemporaryDirectory(prefix='cmp-gnss-sim-net-') as t:
        racine = Path(t)
        (racine / 'gnss-sim').symlink_to(Path(a.oracle).resolve())
        banc = Banc(racine, str(Path(a.c).resolve()), str(Path(a.horloge).resolve()), vg, gel)
        banc.lent = 4 if vg else 1
        echecs, types, cumul = 0, {}, {}
        with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
            fut = {ex.submit(un_cas, banc, i, cas[i], t): i for i in choisis}
            for f in concurrent.futures.as_completed(fut):
                i = fut[f]
                diffs, res = f.result()
                c = cas[i]
                if len(res) > 2:
                    for k2, v2 in res[2].items():
                        cumul[k2] = cumul.get(k2, 0) + v2
                types[c['type']] = types.get(c['type'], 0) + 1
                if diffs:
                    echecs += 1
                    print(f'ÉCART cas {i} ({c["nom"]}) {c.get("args", "")}')
                    for x in diffs[:6]:
                        print('   ', x)
                    sys.stdout.flush()
        print(f'{len(choisis)} cas ({", ".join(f"{k} {v}" for k, v in sorted(types.items()))}), {echecs} écart(s)')
        print('comparés : ' + ', '.join(f'{k} {v}' for k, v in sorted(cumul.items())))
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        return 1 if echecs or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
