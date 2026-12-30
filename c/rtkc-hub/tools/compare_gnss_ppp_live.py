#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le service `gnss-ppp live` (Rust, oracle-gnss : vraies fonctions de bin/gnss_ppp.rs et de
survey.rs) contre src/ppp_live.c (C, mh-service-cli), au bit près. Graine fixe.

1. Le service tour par tour (live_debut, live_phase, live_fin). Par scénario, le vrai gnss-sim
   (`files`, même graine, récepteurs différents) simule deux ou trois bases voisines ; leur
   enregistrement RTCM est découpé par époque : corrections IGS SSR (point de montage SSR) d'un
   côté, éphémérides et MSM7 (point de montage de chaque base) de l'autre. Un faux caster NTRIP
   par programme, sur 127.0.0.1, sert ces flux. Chaque phase :
   - l'heure (figée, tools/heure_figee.c pour le Rust) passe à la dernière époque de la phase,
     plus une latence (parfois 15 s : époques en retard sautées) ;
   - un tour de chaque boucle, l'une après l'autre : `live` (réglages, bases suivies, lecteur
     SSR), `rtk_supervisor` (liaisons, flux partagés, ajustement réseau un tour sur quatre),
     `survey::run` (enregistrements, produits du dépôt manuel, calcul par `post`) ; les
     connexions ouvertes pendant un tour sont marquées par lui ;
   - le faux caster livre les données de la phase : corrections SSR, puis flux des liaisons RTK,
     puis flux des bases suivies en PPP (le couplage RTK + PPP d'une époque voit ainsi la
     solution RTK), puis enregistrements ; après chaque livraison, attente du calme (octets lus
     par le programme, plus aucun calcul : temps processeur stable) ;
   - comparés : l'état en mémoire (lecteur SSR et ses compteurs, bases suivies, liaisons, flux
     partagés abonnés, levés en cours), les tables base_ppp_state, base_ppp, base_atmo,
     base_rtk_state, base_rtk_links, base_rtk, base_network(_history), base_hybrid(_state),
     alerts, station_events, notif_log, abs_surveys (sans heures du serveur ; octets d'un levé
     en cours, comptés toutes les 30 s d'horloge réelle, masqués ; durée de calcul masquée), et
     les requêtes reçues par le faux caster.
   Aléas : bases en PPP, en RTK ou les deux, référence imposée, positions déclarées justes,
   décalées ou absentes, repères et points de référence, antennes (ANTEX tirés), réglages PPP
   (cadence, AR, atmosphère, contrainte ionosphérique, journal), réglages changés en cours de
   route (tâches relancées), base retirée, position de référence changée, levés absolus (avant,
   pendant, après les données, antenne, hauteur).
2. Le vrai `gnss-ppp live` des deux côtés (oracle lancé comme gnss-ppp, mh-ppp live) contre leur
   faux caster et leur base : attente du schéma, requêtes du lecteur SSR et des bases, états
   écrits ; arrêt propre du C (SIGTERM, ASan sans fuite).

Écart voulu, table abs_surveys seulement (leve_voulu) : la durée utile d'un levé compte les mesures reçues et
non sa fenêtre, et le résultat enregistré par le C porte cinq champs de plus, dont « mesures_n » (docs/hub-c/adoption-leve.md). La
durée, son avertissement et ces champs sont vérifiés ; tout le reste du levé est comparé au Rust.

    tools/base_jetable.sh python3 -I tools/compare_gnss_ppp_live.py --oracle …/hub-gnss-oracle \\
      --c build/mh-service-san --ppp build/mh-ppp-san --heure build/heure_figee.so

Sortie du Rust (étape 7) : avec --gel, le côté Rust vient du gel (tools/rust_fige.py) : chaque
réponse de l'oracle (live_debut, live_phase, live_fin), après chaque phase les tables de sa base et
les requêtes reçues par son faux caster, et pour le vrai main ses états et ses requêtes.
Enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué sans lui : ni oracle, ni base, ni faux
caster du côté Rust ; la base du C reçoit le schéma de mh-hubctl migrate (rust_fige.migrer_c).
Les bases simulées viennent du vrai gnss-sim à l'enregistrement, de --sim (mh-gnss-sim, le
simulateur du hub C, mêmes fichiers octet pour octet : compare-gnss-sim) au rejeu ; la somme de
chaque fichier simulé par le Rust est dans le gel et ceux du rejeu lui sont comparés, au nom du
logiciel près (compare_gnss_sim.py : le relevé date d'avant son changement).
Valeurs propres au passage (adresse de la base jetable, port du faux caster, dossier temporaire,
programme mh-ppp) remplacées par « <base> », « <port> », « <racine> », « <ppp> ».
"""
import argparse
import calendar
import json
import os
import random
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
import compare_ginan_sync as cs  # noqa: E402
import compare_ppp as cp  # noqa: E402
import compare_ssr as css  # noqa: E402
from compare_gnss_sim import entrees_du_releve  # noqa: E402
from rust_fige import Gel, cle_de, forme, sans_valeurs  # noqa: E402

ENV_FIXE = {'JWT_SECRET': 'x' * 40, 'MAPI_PASSWORD': 'essai', 'RUST_LOG': 'off', 'MH_LOG': 'error'}
T0 = calendar.timegm((2026, 10, 31, 10, 0, 0))     # début du monde simulé (gnss-sim files)
SSR_MP = 'SSRLIVE'
ETAPES = ('ppp', 'rtk', 'leve')


# ----------------------------------------------------------------------------- flux simulés

def trames(data):
    """Trames RTCM 3 d'un enregistrement (type, octets)."""
    out, i = [], 0
    while i + 6 <= len(data):
        if data[i] != 0xD3:
            i += 1
            continue
        n = ((data[i + 1] & 3) << 8) | data[i + 2]
        f = data[i:i + 6 + n]
        t = (data[i + 3] << 4) | (data[i + 4] >> 4) if n >= 2 else 0
        out.append((t, f))
        i += 6 + n
    return out


def ssr_type(t):
    return t == 4076 or 1057 <= t <= 1068 or 1240 <= t <= 1270


def decoupe(data):
    """Enregistrement de `files` : éphémérides, puis par époque les SSR puis les MSM7. Rend
    (éphémérides, [SSR de l'époque k], [MSM de l'époque k])."""
    eph, ssr, msm = b'', [], []
    debut = True
    for t, f in trames(data):
        if ssr_type(t):
            if debut or msm[-1]:
                ssr.append(b'')
                msm.append(b'')
            debut = False
            ssr[-1] += f
        elif debut:
            eph += f
        else:
            msm[-1] += f
    return eph, ssr, msm


def sommes(rep):
    """Somme SHA-256 de chaque fichier d'un dossier simulé."""
    import hashlib
    return {str(f.relative_to(rep)): hashlib.sha256(f.read_bytes()).hexdigest()
            for f in sorted(rep.rglob('*')) if f.is_file()}


def simuler(sim, d, rnd, n_bases, duree, gel=None, scen=0, ecarts=None):
    """Bases voisines simulées (même monde, récepteurs différents). Avec `gel` : sommes des fichiers
    simulés par le Rust gardées (enregistrement), ou comparées à celles du simulateur du rejeu ;
    une différence est notée dans `ecarts`."""
    graine = rnd.randint(1, 10 ** 6)
    lat, lon, h = rnd.uniform(40, 50), rnd.uniform(-2, 8), rnd.uniform(50, 800)
    bases = []
    for k in range(n_bases):
        dl = 0.0 if k == 0 else rnd.uniform(0.005, 0.15)
        opts = [f'lat={lat + dl * rnd.choice([-1, 1]):.5f}', f'lon={lon + rnd.uniform(-0.1, 0.1) * (k > 0):.5f}',
                f'h={h + rnd.uniform(-30, 30) * (k > 0):.1f}', f'rcv_seed={rnd.randint(1, 10 ** 6)}',
                f'marker=B{k}']
        if rnd.random() < 0.4:
            opts.append(f'arp_h={rnd.uniform(0, 2):.4f}')
        rep = d / f'b{k}'
        subprocess.run([str(sim), 'files', str(rep), str(duree), '1', str(graine)] + opts, check=True,
                       capture_output=True, timeout=600)
        if gel and not gel.enregistrer:
            entrees_du_releve([rep])   # au nom du logiciel près
        if gel:
            ici = sommes(rep)
            rust = gel.rust(cle_de('simuler', scen, k, duree, graine, opts), lambda: ici)
            if rust != ici and ecarts is not None:
                ecarts.append(f'base simulée {k} : fichiers différents de ceux du gnss-sim Rust\n'
                              f'  Rust {rust}\n  ici  {ici}')
        eph, ssr, msm = decoupe((rep / 'sim.rtcm').read_bytes())
        vrai = json.loads((rep / 'truth.json').read_text())['ecef']
        bases.append({'eph': eph, 'ssr': ssr, 'msm': msm, 'vrai': vrai, 'rep': rep})
    return bases


# ----------------------------------------------------------------------------- faux caster

def files_tcp():
    """Octets reçus et pas encore lus, par (port local, port distant)."""
    out = {}
    for f in ('/proc/net/tcp', '/proc/net/tcp6'):
        try:
            lignes = Path(f).read_text().splitlines()[1:]
        except OSError:
            continue
        for l in lignes:
            c = l.split()
            out[(int(c[1].split(':')[1], 16), int(c[2].split(':')[1], 16))] = int(c[4].split(':')[1], 16)
    return out


def non_acquittes(s):
    """tcpi_unacked de TCP_INFO : segments envoyés pas encore reçus par l'autre bout."""
    try:
        return struct.unpack_from('I', s.getsockopt(socket.IPPROTO_TCP, socket.TCP_INFO, 104), 24)[0]
    except OSError:
        return 0


def rx_queue(port, caster_port):
    """Octets reçus et pas encore lus par le programme sur sa connexion de port local `port`."""
    return files_tcp().get((port, caster_port), 0)


class Caster:
    """Caster d'essai sur 127.0.0.1. GET d'un point de montage ouvert : 200, puis les données que
    le banc livre à chaque connexion (à partir de son ouverture) ; inconnu : table des sources.
    Chaque connexion est marquée par l'étape en cours à son arrivée."""

    def __init__(self):
        self.lock = threading.Lock()
        self.ouverts = set()
        self.requetes = []
        self.conns = []            # {s, mp, tag, port, debut, livre, ouvert}
        self.flux = {}             # mp → [morceaux]
        self.debut = {}            # mp → premier morceau de la phase
        self.etape = '?'
        self.derniere = 0.0
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(64)
        self.port = self.s.getsockname()[1]
        self.arret = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.arret:
            try:
                c, a = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c, a[1]), daemon=True).start()

    def _servir(self, c, port):
        cn = None
        try:
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 16384:
                x = c.recv(1)
                if not x:
                    return
                d += x
            lignes = d.decode('utf-8', 'surrogateescape').split('\r\n')
            meth, chemin = lignes[0].split(' ')[0], lignes[0].split(' ')[1]
            ent = sorted((k.strip().lower(), v.strip()) for k, v in
                         (l.split(':', 1) for l in lignes[1:] if ':' in l) if k.strip().lower() != 'host')
            mp = chemin.lstrip('/')
            with self.lock:
                self.requetes.append((meth, chemin, tuple(ent)))
                self.derniere = time.monotonic()
            if meth != 'GET' or mp not in self.ouverts:
                c.sendall(b'SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n')
                return
            c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n\r\n')
            with self.lock:
                tag = 'ssr' if mp == SSR_MP else self.etape
                cn = {'s': c, 'mp': mp, 'tag': tag, 'port': port, 'livre': self.debut.get(mp, 0),
                      'ouvert': True}
                self.conns.append(cn)
            try:
                while c.recv(4096):
                    pass
            except OSError:
                pass
        except (OSError, ValueError, IndexError):
            pass
        finally:
            if cn:
                with self.lock:
                    cn['ouvert'] = False
            try:
                c.close()
            except OSError:
                pass

    def marquer(self):
        with self.lock:
            self.debut = {mp: len(f) for mp, f in self.flux.items()}

    def ajouter(self, mp, morceaux):
        with self.lock:
            self.flux.setdefault(mp, []).extend(morceaux)

    def livrer(self, tags):
        """Envoie aux connexions marquées `tags` les morceaux pas encore livrés, un par un : chaque
        morceau n'est envoyé qu'une fois le précédent lu par le programme (une lecture par
        morceau, des deux côtés). Rend les ports des connexions servies."""
        with self.lock:
            cns = [cn for cn in self.conns if cn['ouvert'] and cn['tag'] in tags]
        ports = []
        for cn in cns:
            f = self.flux.get(cn['mp'], [])
            for m in f[cn['livre']:]:
                try:
                    cn['s'].sendall(m)
                except OSError:
                    break
                # reçu par le noyau du programme (segments acquittés), puis lu par lui
                fin = time.monotonic() + 120
                while non_acquittes(cn['s']) and time.monotonic() < fin:
                    time.sleep(0.0002)
                while files_tcp().get((cn['port'], self.port), 0) and time.monotonic() < fin:
                    time.sleep(0.0005)
            cn['livre'] = len(f)
            ports.append(cn['port'])
        return ports

    def bilan(self):
        with self.lock:
            req = sorted(self.requetes)
            self.requetes = []
        return req

    def vider(self):
        with self.lock:
            for cn in self.conns:
                try:
                    cn['s'].shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
            self.conns, self.flux, self.debut = [], {}, {}
            self.requetes = []

    def fermer(self):
        self.arret = True
        self.vider()
        self.s.close()


def cpu(pid):
    try:
        x = Path(f'/proc/{pid}/stat').read_text()
    except OSError:
        return 0
    r = x[x.rindex(')') + 2:].split()
    return int(r[11]) + int(r[12])


def calme(cotes, ports_par_cote, limite=180.0):
    """Attente : octets livrés lus, aucune connexion nouvelle depuis 0,4 s, temps processeur
    stable sur 0,4 s (dans chaque programme)."""
    fin = time.monotonic() + limite
    while time.monotonic() < fin:
        ok = True
        for cote, ports in zip(cotes, ports_par_cote):
            if any(rx_queue(p, cote.caster.port) for p in ports):
                ok = False
        if ok:
            avant = [cpu(c.pid) for c in cotes]
            time.sleep(0.4)
            apres = [cpu(c.pid) for c in cotes]
            if avant == apres and all(time.monotonic() - c.caster.derniere > 0.4 for c in cotes):
                return True
        else:
            time.sleep(0.05)
    return False


# ----------------------------------------------------------------------------- base de données

def cols(*noms):
    return "concat_ws(',', " + ', '.join(f"COALESCE(({n})::text, '~')" for n in noms) + ')'


def ep(c):
    return f'extract(epoch FROM {c})'


REQUETES = [
    "SELECT 'p', mountpoint, status, COALESCE(detail, '~'), (since = updated_at)::text, COALESCE(at::text, '~'),"
    " concat_ws(',', x, y, z, lat, lon, h, sigma_e, sigma_n, sigma_u, de, dn, du, n_sat, n_obs, n_rejected, fixed,"
    " ratio, rms_code, rms_phase, ztd_wet, epochs, mean_x, mean_y, mean_z, mean_n), COALESCE(ssr_mountpoint, '~'),"
    " COALESCE(ssr_age_s::text, '~'), COALESCE(feed::text, '~'), COALESCE(ar::text, '~')"
    " FROM base_ppp_state ORDER BY mountpoint",
    "SELECT 'l', mountpoint, concat_ws(',', de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, ztd_wet,"
    " x, y, z) FROM base_ppp ORDER BY mountpoint, id",
    "SELECT 'm', mountpoint, concat_ws(',', t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma), slants::text"
    " FROM base_atmo ORDER BY mountpoint",
    "SELECT 's', mountpoint, " + cols('reference', 'baseline_km', 'status', 'detail', 'since = updated_at',
                                      ep('at'), 'x', 'y', 'z', 'de', 'dn', 'du', 'sigma_e', 'sigma_n', 'sigma_u',
                                      'n_sat', 'fixed', 'ratio', 'n_epochs', 'n_fixed', 'mean_x', 'mean_y',
                                      'mean_z', 'mean_n', 'ar') + " FROM base_rtk_state ORDER BY mountpoint",
    "SELECT 'k', mountpoint, reference, " + cols('is_primary', 'baseline_km', 'status', 'detail', ep('at'), 'de',
                                                 'dn', 'du', 'sigma_u', 'n_sat', 'fixed', 'n_epochs', 'n_fixed',
                                                 'antennas') + " FROM base_rtk_links ORDER BY mountpoint, reference",
    "SELECT 'r', mountpoint, " + cols('reference', 'de', 'dn', 'du', 'sigma_e', 'sigma_n', 'sigma_u', 'n_sat',
                                      'fixed', 'ratio', 'x', 'y', 'z', 'ref_x', 'ref_y', 'ref_z')
    + " FROM base_rtk ORDER BY mountpoint, reference, id",
    "SELECT 'w', mountpoint, " + cols('verdict', 'de', 'dn', 'du', 'x', 'y', 'z', 'prior_weight', 'n_links',
                                      'n_obs', 'component_size', 'identifiable', 'max_link_residual')
    + " FROM base_network ORDER BY mountpoint",
    "SELECT 'h', mountpoint, " + cols('verdict', 'de', 'dn', 'du', 'prior_weight')
    + " FROM base_network_history ORDER BY mountpoint, id",
    "SELECT 'y', mountpoint, " + cols(ep('at'), 'mode', 'detail', 'frame', 'x', 'y', 'z', 'sigma_h', 'sigma_u',
                                      'omega_rtk', 'score', 'threshold', 'rtk_reference', 'de', 'dn', 'du',
                                      'n_fused', 'n_single', 'n_inconsistent', 'n_refused', ep('last_fused_at'),
                                      ep('inconsistent_since')) + " FROM base_hybrid_state ORDER BY mountpoint",
    "SELECT 'z', mountpoint, " + cols(ep('at'), 'mode', 'detail', 'de', 'dn', 'du', 'sigma_h', 'sigma_u', 'score',
                                      'omega_rtk') + " FROM base_hybrid ORDER BY mountpoint, id",
    "SELECT 'a', key, level, source, COALESCE(mountpoint, '~'), message, COALESCE(data::text, '~'),"
    " (resolved_at IS NULL)::text FROM alerts ORDER BY key, id",
    "SELECT 'e', mountpoint, seq::text, type, severity, message, COALESCE(data::text, '~') FROM station_events"
    " ORDER BY mountpoint, seq",
    "SELECT 'n', canal, charge FROM notif_log ORDER BY canal, charge",
    "SELECT 'v', id::text, " + cols('mountpoint', 'status', 'detail', 'file',
                                    "CASE WHEN status = 'recording' THEN -1 ELSE bytes END", 'epochs', 'antenna',
                                    'arp_height_m', 'products', 'product_files', 'result', 'next_try_at IS NULL',
                                    'computed_at IS NULL') + " FROM abs_surveys ORDER BY id",
]
NOMS = {'p': 'état PPP', 'l': 'historique PPP', 'm': 'atmosphère', 's': 'état RTK', 'k': 'liaisons',
        'r': 'historique RTK', 'w': 'réseau', 'h': 'historique réseau', 'y': 'état couplé',
        'z': 'historique couplé', 'a': 'alertes', 'e': 'événements', 'n': 'notifications', 'v': 'levés'}
TABLES = ('bases, base_ppp_state, base_ppp, base_positions, base_atmo, base_rtk_state, base_rtk_links, base_rtk,'
          ' base_network, base_network_history, base_hybrid_state, base_hybrid, alerts, station_events,'
          ' station_metadata, notif_log, abs_surveys')
DUREE = re.compile(r'"elapsed_s": [-0-9.e+]+')


def etat_db(url, dossier):
    out = []
    for q in REQUETES:
        lignes = cs.psql(url, q + ';', rows=True)
        if lignes and lignes[-1] and lignes[-1][-1].endswith('\n'):
            lignes[-1][-1] = lignes[-1][-1][:-1]
        for x in lignes:
            if x == ['']:
                continue
            out.append([DUREE.sub('"elapsed_s": X', v).replace(dossier, '<dossier>') for v in x])
    return out


# ----------------------------------------------------------------------------- écart voulu des levés

def resultat_du_leve(ligne):
    """Colonnes d'un levé (texte de cols()) : avant le résultat, le résultat (nombres gardés en texte), après."""
    for m in re.finditer(r'\{', ligne):
        try:
            v, fin = json.JSONDecoder(parse_float=lambda t: ('n', t), parse_int=lambda t: ('n', t)).raw_decode(ligne, m.start())
        except ValueError:
            continue
        if 'itrf2020' in v:
            return ligne[:m.start()], v, ligne[fin:]
    return None


def leve_voulu(rust, c):
    """Le levé `c` est-il celui du Rust, à la durée utile et aux champs propres au C près, tous vérifiés ?"""
    try:
        (avant_r, r, apres_r), (avant_c, v, apres_c) = resultat_du_leve(rust), resultat_du_leve(c)
        nombre = lambda x: float(x[1])  # noqa: E731
        n, fenetre_h = nombre(r['solutions']), nombre(r['hours'])
        pas, h = v.pop('step_s'), v.pop('hours')
        r.pop('hours')
        if n < 3:
            # Trop peu de solutions pour un pas : aucune durée, et l'avertissement le dit.
            bon = pas is None and h is None
            message = 'trop peu de solutions, durée utile inconnue : 24 h recommandées'
        else:
            utile = min(fenetre_h, n * nombre(pas) / 3600.0)
            bon = nombre(pas) >= 29.9 and nombre(h) == utile
            message = f'session de {utile:.1f} h : 24 h recommandées'
        r['warnings'] = [message if a.startswith('session de ') else a for a in r['warnings']]
        derniere, retenues = v.pop('check_retained_minus_last_enu'), v.pop('check_retained_enu')
        part = nombre(v.pop('mesures_n')['part_4gal'])
        # Les avertissements en deux langues : les mêmes, dans le même ordre, que ceux de « warnings ».
        textes = v.pop('warnings_text')
        virgules = lambda a: re.sub(r'(\d),(\d)', r'\1.\2', a)  # noqa: E731
        bon = bon and [virgules(t['fr']) for t in textes] == [virgules(a) for a in v['warnings']] and all(t['code'] and t['en'] for t in textes)
        bon = bon and len(derniere) == len(retenues) == 3 and 0.0 <= part <= 1.0
        [nombre(x) for x in retenues]
        if r['solution'].startswith('flottante'):
            bon = bon and not any(nombre(x) for x in derniere)
        return bon and (avant_r, r, apres_r) == (avant_c, v, apres_c)
    except (TypeError, KeyError, ValueError, IndexError, AttributeError):
        return False


def ecart_des_leves(er, ec):
    """Relevé du C où chaque levé voulu est remplacé par celui du Rust, et leur nombre."""
    out, n = [], 0
    for i, y in enumerate(ec):
        x = er[i] if i < len(er) else None
        if x and x != y and x[0] == y[0] == 'v' and x[1] == y[1] and len(x) == len(y) == 3 and leve_voulu(x[2], y[2]):
            y, n = x, n + 1
        out.append(y)
    return out, n


# ----------------------------------------------------------------------------- scénario

ANTENNES = [None, 'TRM59800.00     NONE', 'LEIAR20         LEIM', 'TRM59800.00     XXXX', 'INCONNUE NONE']


def distant(rnd):
    """Origine de la base : locale, ou distante (caster du banc, {PORT}, avec ou sans identifiants)."""
    r = rnd.random()
    if r < 0.6:
        return "'local', NULL, NULL, NULL, NULL"
    if r < 0.75:
        return "'proxy', NULL, NULL, NULL, NULL"
    return "'remote', '127.0.0.1', {PORT}, " + rnd.choice(["'u', 'p'", "NULL, 'p'", "'u', NULL"])


def scenario(rnd, bases, n_ep):
    sql = ['SET client_min_messages = warning;', f'TRUNCATE {TABLES} RESTART IDENTITY CASCADE;',
           'DELETE FROM ssr_config;', 'DELETE FROM watch_config;']
    ar = rnd.random() < 0.6
    sql.append(
        'INSERT INTO ssr_config (id, output_password, eph_password, ppp_mountpoint, ppp_interval_s,'
        ' ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint, rtk_max_km,'
        ' rtk_neighbours) VALUES (1, \'x\', \'y\', '
        f"{cs.lit(rnd.choice([SSR_MP, ' ' + SSR_MP + ' ']))}, {cs.lit(rnd.choice([1.0, 1.0, 2.0, 5.0]))},"
        f" {cs.lit(rnd.choice([5.0, 10.0, 60.0]))}, {cs.lit(rnd.choice([0.05, 0.5, 5.0]))}, {cs.lit(ar)},"
        f" {cs.lit(rnd.random() < 0.5)}, {cs.lit(rnd.random() < 0.4)}, {cs.lit(rnd.choice([60.0, 60.0, 0.5]))},"
        f" {rnd.choice([1, 2, 3])});")
    if rnd.random() < 0.7:
        sql.append('INSERT INTO watch_config (id, enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade,'
                   ' auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h) VALUES'
                   f" (1, true, {rnd.choice([0.02, 0.05, 0.3])}, 0.5, 10, false, false, false, false, false, 24);")
    noms = []
    for k, b in enumerate(bases):
        mp = ['BASE0', 'B1', 'MÉ"T'][k]
        noms.append(mp)
        ppp = rnd.random() < 0.75
        rtk = rnd.random() < 0.7
        v = b['vrai']
        r = rnd.random()
        if r < 0.6:
            ref = v
        elif r < 0.85:
            ref = [x + rnd.uniform(-0.5, 0.5) for x in v]
        else:
            ref = [None, None, None]
        rcv = {}
        if rnd.random() < 0.6:
            rcv['antenna'] = rnd.choice(ANTENNES[1:])
        sql.append(
            'INSERT INTO bases (mountpoint, origin, remote_host, remote_port, remote_user, remote_password,'
            ' identifier, state, ppp_enabled, rtk_enabled, rtk_reference,'
            ' last_seen_at, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point, receiver, antenna_real,'
            ' arp_height_m) VALUES ('
            f"{cs.lit(mp)}, {distant(rnd)}, {cs.lit('id' + str(k))},"
            f" {cs.lit(rnd.choice(['active'] * 5 + ['degraded']))}, {cs.lit(ppp)}, {cs.lit(rtk)}, NULL,"
            f" now() + interval '1 day', {', '.join(cp.lit3(ref))}, {cs.lit(rnd.choice([None, 'declared', 'ppp']))},"
            f" {cs.lit(rnd.choice([None, None, 'ITRF2020', 'ETRF2000', 'IGS20']))},"
            f" {cs.lit(rnd.choice([None, 'arp', 'apc_l1', 'marker']))},"
            f" {cs.lit(json.dumps(rcv)) if rcv else 'NULL'}::jsonb, {cs.lit(rnd.choice(ANTENNES))},"
            f" {cs.lit(rnd.choice([None, 0.0, 1.234]))});")
    # phases : 3 à 8 époques chacune
    phases, k = [], 0
    while k < n_ep:
        m = min(n_ep - k, rnd.choice([3, 4, 5, 6, 7, 8, 9, 9]))
        phases.append({'ep': (k, k + m), 'retard': rnd.random() < 0.1, 'modif': []})
        k += m
    for i, ph in enumerate(phases):
        if i == 0:
            continue
        r = rnd.random()
        if r < 0.08:
            ph['modif'].append(f'UPDATE ssr_config SET ppp_ar = NOT ppp_ar;')
        elif r < 0.14:
            ph['modif'].append(f'UPDATE bases SET ppp_enabled = false WHERE mountpoint = {cs.lit(rnd.choice(noms))};')
        elif r < 0.2:
            mp = rnd.choice(noms)
            ph['modif'].append(f'UPDATE bases SET ref_x = ref_x + 0.3 WHERE mountpoint = {cs.lit(mp)};')
        elif r < 0.24:
            mp = rnd.choice(noms)
            ph['modif'].append(f'UPDATE bases SET rtk_enabled = NOT rtk_enabled WHERE mountpoint = {cs.lit(mp)};')
        elif r < 0.28:
            ph['modif'].append(f"UPDATE bases SET rtk_reference = {cs.lit(rnd.choice(noms))}"
                               f" WHERE mountpoint = {cs.lit(rnd.choice(noms))};")
    # levés : créés à une phase ; fin à l'heure d'une phase suivante (dont les époques couvrent
    # 9 s : lecture en attente au plus 9 s d'horloge réelle avant ses données, voir service()),
    # ou déjà passée
    leves = []
    for _ in range(rnd.choice([0, 1, 1, 2])):
        if len(phases) < 3:
            break
        p = rnd.randrange(len(phases) - 2)
        fins = [i for i in range(p + 1, len(phases) - 1) if phases[i]['ep'][1] - phases[i]['ep'][0] == 9]
        if not fins:
            continue
        q = rnd.choice(fins)
        lv = {'phase': p, 'mp': rnd.choice(noms), 'antenna': rnd.choice([None, 'TRM59800.00     NONE']),
              'arp': rnd.choice([None, 0.0, 1.5]), 'fin': q}
        if rnd.random() < 0.15:
            lv['fin'] = None
        leves.append(lv)
    return {'sql': '\n'.join(sql), 'noms': noms, 'phases': phases, 'leves': leves}


def heure_phase(ph):
    return (T0 + ph['ep'][1] - 1) * 1000 + (15000 if ph['retard'] else 400)


def fenetre(sc, lv):
    """Début et fin d'un levé (s, ms) : fin à l'heure de sa phase de fin, ou 5 s avant sa création."""
    ph = sc['phases']
    if lv['fin'] is None:
        b = heure_phase(ph[lv['phase']]) - 5000
    else:
        b = heure_phase(ph[lv['fin']])
    return b - 40000, b


    return {'sql': '\n'.join(sql), 'noms': noms, 'phases': phases, 'leves': leves}


def sql_leve(sc, lv):
    a, b = fenetre(sc, lv)
    return ('INSERT INTO abs_surveys (mountpoint, starts_at, ends_at, status, antenna, arp_height_m) VALUES ('
            f"{cs.lit(lv['mp'])}, to_timestamp({a / 1000}), to_timestamp({b / 1000}), 'recording',"
            f" {cs.lit(lv['antenna'])}, {cs.lit(lv['arp'])});")


def coupe(rnd, d):
    out, i = [], 0
    while i < len(d):
        n = rnd.choice([7, 100, 1000, 5000, len(d)])
        out.append(d[i:i + n])
        i += n
    return out


class CasterAbsent:
    """Faux caster du côté Rust au rejeu du gel : il n'existe pas (ses relevés viennent du gel)."""
    port, derniere, etape = 0, 0.0, '?'

    def __init__(self):
        self.ouverts = set()

    def vider(self):
        pass

    def marquer(self):
        pass

    def ajouter(self, mp, morceaux):
        pass

    def livrer(self, tags):
        return []

    def bilan(self):
        return None

    def fermer(self):
        pass


class Cote:
    def __init__(self, prog, url, nom, pid, caster=None):
        self.prog, self.url, self.nom, self.pid = prog, url, nom, pid
        self.caster = caster or Caster()
        self.dossier = ''

    def phase(self, ops):
        r = self.prog.ask('live_phase ' + cg.hx(json.dumps({'ops': ops})))
        if not r.startswith('ok'):
            return [r]
        return [bytes.fromhex(x).decode() if x != '-' else '' for x in r.split(' ')[1:]]


def depot(rep, bases):
    m = Path(rep) / 'products' / 'manuel'
    m.mkdir(parents=True, exist_ok=True)
    shutil.copy(bases[0]['rep'] / 'sim.sp3', m / 'COD0OPSFIN_20263040000_01D_05M_ORB.SP3')
    shutil.copy(bases[0]['rep'] / 'sim.clk', m / 'COD0OPSFIN_20263040000_01D_30S_CLK.CLK')
    shutil.copy(bases[0]['rep'] / 'sim.bia', m / 'COD0OPSFIN_20263040000_01D_01D_OSB.BIA')


def service(o, c, args, rnd, n, racine, gel=None):
    """`o` : oracle, ou css.RustFige (gel) ; au rejeu, ni oracle, ni base, ni faux caster du côté
    Rust (pid None : calme() ne regarde que le C)."""
    rejeu = gel is not None and not gel.enregistrer
    ur, uc = css.preparer_bases(o, ['live_rust', 'live_c'], rejeu, args.hubctl)
    if rejeu:
        cotes = [Cote(o, ur, 'Rust', None, CasterAbsent()), Cote(c, uc, 'C', c.p.pid)]
    else:
        cotes = [Cote(o, ur, 'Rust', (o.prog if gel else o).p.pid), Cote(c, uc, 'C', c.p.pid)]
    vivants = [x for x in cotes if x.url != css.BASE_ABSENTE]
    # valeurs propres au passage, du côté Rust (voir plus haut)
    valeurs = {ur: 'base', f'"CASTER_PORT": "{cotes[0].caster.port}"': 'port', str(racine): 'racine',
               str(Path(args.ppp).resolve()): 'ppp'}
    valeurs_c = {uc: 'base', str(racine): 'racine', str(Path(args.ppp).resolve()): 'ppp'}
    if gel:
        o.valeurs = valeurs
    sim = racine / 'gnss-sim'
    ecarts, compte = 0, {}
    for k in range(n):
        d = racine / f's{k}'
        d.mkdir()
        n_ep = rnd.choice([40, 60, 90])
        e = []
        bases = simuler(sim, d, rnd, rnd.choice([2, 2, 3]), n_ep + 2, gel, k, e)
        n_ep = min(n_ep, min(len(b['msm']) for b in bases))
        sc = scenario(rnd, bases, n_ep)
        atx = cg.fichiers_antex(d, rnd) if rnd.random() < 0.6 else None
        antex = atx[rnd.randrange(len(atx))] if atx else None
        systemes = rnd.choice([None, 'G,E', 'G'])
        if args.seul is not None and k not in args.seul:
            rnd.random()
            n -= 1
            shutil.rmtree(d, ignore_errors=True)
            continue
        for cote in cotes:
            cote.caster.vider()
            cote.caster.ouverts = set(sc['noms']) | {SSR_MP}
            cote.dossier = str(d / cote.nom / 'leves')
            if cote in vivants:
                depot(cote.dossier, bases)
                cs.psql(cote.url, sc['sql'].replace('{PORT}', str(cote.caster.port)))
            env = {'DATABASE_URL': cote.url, 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(cote.caster.port),
                   'ALERT_SILENT_AFTER_S': '600', 'SURVEY_DIR': cote.dossier, 'SURVEY_DOWNLOAD': '0',
                   'PPP_ANTEX': antex, 'PPP_SYSTEMS': systemes}
            r = cote.prog.ask('live_debut ' + cg.hx(json.dumps({'env': env, 'exe': str(Path(args.ppp).resolve())})))
            if r != 'ok':
                e.append(f'{cote.nom} : live_debut {r}')
        rnd_phase = random.Random(rnd.random())
        for p, ph in enumerate(sc['phases']):
            for q in ph['modif']:
                for cote in vivants:
                    cs.psql(cote.url, q)
            for lv in sc['leves']:
                if lv['phase'] == p:
                    for cote in vivants:
                        cs.psql(cote.url, sql_leve(sc, lv))
            a, b = ph['ep']
            t_ms = heure_phase(ph)
            rep = {cote.nom: cote.phase([{'op': 'heure', 'ms': t_ms}]) for cote in cotes}
            # données de la phase ; une connexion ouverte pendant la phase les reçoit toutes
            for cote in cotes:
                cote.caster.marquer()
            for kk in range(a, b):
                d_ssr = bases[0]['ssr'][kk]
                m = coupe(rnd_phase, d_ssr)
                for cote in cotes:
                    cote.caster.ajouter(SSR_MP, m)
                for mp, bs in zip(sc['noms'], bases):
                    d_b = (bs['eph'] if kk == a and p % 4 == 0 else b'') + bs['msm'][kk]
                    m = coupe(rnd_phase, d_b)
                    for cote in cotes:
                        cote.caster.ajouter(mp, m)
            # levés en cours d'abord : leur lecture attend (au plus le reste de leur fenêtre, en
            # horloge réelle) les données de la phase
            ports = [cote.caster.livrer(('leve',)) for cote in cotes]
            if not calme(cotes, ports):
                e.append(f'phase {p} : pas de calme après la livraison aux levés')
            for etape in ETAPES:
                for cote in cotes:
                    cote.caster.etape = etape
                    rep[cote.nom] += cote.phase([{'op': etape}])
                if not calme(cotes, [[], []]):
                    e.append(f'phase {p} : pas de calme après {etape}')
            for tags in (('ssr',), ('rtk',), ('ppp',), ('leve', '?')):
                ports = [cote.caster.livrer(tags) for cote in cotes]
                if not calme(cotes, ports):
                    e.append(f'phase {p} : pas de calme après la livraison {tags}')
            for cote in cotes:
                rep[cote.nom] += cote.phase([{'op': 'etat'}])
            ra, rc = rep['Rust'], rep['C']
            if ra != rc or any(x.startswith(('timeout', 'skip')) for x in ra + rc):
                e.append(f'phase {p} : réponses\n  Rust {ra}\n  C    {rc}')
            # côté Rust : tables et requêtes reçues par son faux caster (relevées ensemble)
            er, qa = css.releve_rust(gel, cle_de('live_releve', k, p),
                                     lambda: [etat_db(ur, cotes[0].dossier), cotes[0].caster.bilan()], valeurs)
            ec = forme(sans_valeurs(etat_db(uc, cotes[1].dossier), valeurs_c))
            ec, voulus = ecart_des_leves(er, ec)
            if voulus:
                compte['levés à durée utile (écart voulu)'] = compte.get('levés à durée utile (écart voulu)', 0) + voulus
            qc = forme(cotes[1].caster.bilan())
            for x in er:
                compte[NOMS[x[0]]] = compte.get(NOMS[x[0]], 0) + 1
                if x[0] in 'pkv':
                    cle = NOMS[x[0]] + ':' + (x[2] if x[0] == 'p' else x[3].split(',')[2] if x[0] == 'k'
                                               else x[2].split(',')[1])
                    compte[cle] = compte.get(cle, 0) + 1
            if er != ec:
                diff = [(x, y) for x, y in zip(er, ec) if x != y][:3]
                e.append(f'phase {p} : tables ({len(er)} / {len(ec)} lignes) : {diff}')
            compte['requêtes'] = compte.get('requêtes', 0) + len(qa)
            if qa != qc:
                e.append(f'phase {p} : requêtes au caster\n  Rust {qa[:6]}\n  C    {qc[:6]}')
            compte['phases'] = compte.get('phases', 0) + 1
            if e:
                if rejeu:   # les demandes suivantes, décalées, seraient « absentes du gel » : dire l'écart et s'arrêter
                    sys.exit(f'ÉCART scénario {k} :\n' + '\n'.join(x[:4000] for x in e))
                break
        for cote in cotes:
            r = cote.prog.ask('live_fin -')
            if r != 'ok':
                e.append(f'{cote.nom} : live_fin {r}')
        if e:
            ecarts += 1
            if ecarts <= 5:
                print(f'ÉCART scénario {k} : {json.dumps({x: y for x, y in sc.items() if x != "sql"})[:1500]}\n'
                      + sc['sql'][:1500] + '\n' + '\n'.join(x[:4000] for x in e), flush=True)
        else:
            print(f'scénario {k} : {len(sc["phases"])} phases identiques', flush=True)
        shutil.rmtree(d, ignore_errors=True)
    for cote in cotes:
        cote.caster.fermer()
    print(f'service : {n - ecarts}/{n} scénarios identiques')
    print('cumul (Rust) : ' + ', '.join(f'{k} {v}' for k, v in sorted(compte.items())))
    return ecarts


# ----------------------------------------------------------------------------- vrai main

def vrai_main(o_path, ppp_path, c_vg, racine, gel=None, hubctl=None):
    """`gnss-ppp live` des deux côtés : schéma attendu, lecteur SSR et bases demandés au caster,
    états écrits ; arrêt du C par SIGTERM, propre. Avec `gel` : états et requêtes du Rust relevés
    (enregistrement) ou relus (rejeu : le Rust n'est pas lancé)."""
    noms = ['live_main_rust', 'live_main_c']
    rejeu = gel is not None and not gel.enregistrer
    oracle = None if rejeu else cg.Prog([o_path])
    urls = css.preparer_bases(oracle, noms, rejeu, hubctl)
    if oracle:
        oracle.close()
    e = []
    res = []
    for nom, url, argv in (('Rust', urls[0], [o_path, 'live']), ('C', urls[1], c_vg + [ppp_path, 'live'])):
        if url == css.BASE_ABSENTE:
            res.append(None)
            continue
        cast = Caster()
        cast.ouverts = {SSR_MP, 'BASE0'}
        cast.etape = 'main'
        cs.psql(url, f'SET client_min_messages = warning; TRUNCATE {TABLES} RESTART IDENTITY CASCADE;'
                     ' DELETE FROM ssr_config;'
                     " INSERT INTO ssr_config (id, output_password, eph_password, ppp_mountpoint) VALUES"
                     f" (1, 'x', 'y', '{SSR_MP}');"
                     " INSERT INTO bases (mountpoint, origin, identifier, state, ppp_enabled, rtk_enabled,"
                     " last_seen_at, ref_x, ref_y, ref_z) VALUES ('BASE0', 'local', 'b0', 'active', true, false,"
                     " now(), 4201000.0, 177000.0, 4779000.0);")
        env = dict(os.environ, DATABASE_URL=url, CASTER_HOST='127.0.0.1', CASTER_PORT=str(cast.port),
                   ALERT_SILENT_AFTER_S='600', SURVEY_DIR=str(racine / f'main-{nom}'), SURVEY_DOWNLOAD='0',
                   ASAN_OPTIONS='detect_leaks=1')
        env.pop('PPP_ANTEX', None)
        p = subprocess.Popen(argv, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        fin = time.monotonic() + 60
        while time.monotonic() < fin:
            st = cs.psql(url, "SELECT status FROM base_ppp_state WHERE mountpoint = 'BASE0';").strip()
            if st == 'waiting' and len(cast.requetes) >= 2:
                break
            time.sleep(0.2)
        time.sleep(1.0)
        etat = cs.psql(url, 'SELECT mountpoint, status, detail FROM base_ppp_state ORDER BY 1;')
        req = cast.bilan()
        p.send_signal(signal.SIGTERM)
        try:
            _, err = p.communicate(timeout=60)
        except subprocess.TimeoutExpired:
            p.kill()
            _, err = p.communicate()
        cast.fermer()
        res.append((etat, req, p.returncode, err))
    if gel:
        res[0] = css.releve_rust(gel, cle_de('vrai_main'), lambda: list(res[0][:2]), {}) + [None, None]
    (ea, qa, _, _), (ec, qc, codec, errc) = res
    qc = forme(qc) if gel else qc
    if ea != ec:
        e.append(f'états : Rust {ea!r} C {ec!r}')
    if qa != qc:
        e.append(f'requêtes : Rust {qa} C {qc}')
    if codec != 0:
        e.append(f'C : code {codec}, {errc.decode(errors="replace")[-2000:]}')
    if e:
        print('ÉCART vrai main :\n' + '\n'.join(e))
        return 1
    print(f'vrai main : états {ea.strip()!r}, {len(qa)} requêtes identiques, arrêt du C propre')
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True, help='mh-service-san (commandes live_*)')
    ap.add_argument('--ppp', required=True, help='mh-ppp-san (post des levés, live)')
    ap.add_argument('--heure', required=True, help='tools/heure_figee.c compilé (LD_PRELOAD de l\'oracle)')
    ap.add_argument('--scenarios', type=int, default=12)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--seul', type=int, action='append', help='rejouer ce scénario seulement (répétable)')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    ap.add_argument('--hubctl', help='mh-hubctl (schéma de la base du C au rejeu ; défaut build/mh-hubctl-san)')
    ap.add_argument('--sim', help='mh-gnss-sim : bases simulées au rejeu du gel (sans le Rust)')
    args = ap.parse_args()
    rnd = random.Random(args.graine)
    for k, v in ENV_FIXE.items():
        os.environ[k] = v
    for k in ('http_proxy', 'https_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'all_proxy', 'ALL_PROXY', 'PPP_ANTEX',
              'PPP_SYSTEMS', 'SURVEY_DIR'):
        os.environ.pop(k, None)
    os.environ['DATABASE_URL'] = os.environ.get('MH_PUB_DB_URL', 'postgres://127.0.0.1/x')
    gel = Gel(args.gel) if args.gel else None
    rejeu = gel is not None and not gel.enregistrer
    oracle = str(Path(args.oracle).resolve())
    o = None if rejeu else cg.Prog(['env', 'LD_PRELOAD=' + str(Path(args.heure).resolve()), oracle])
    if gel:
        o = css.RustFige(gel, o)
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q',
          '--fair-sched=yes'] if args.valgrind else []
    c = cg.Prog(vg + [str(Path(args.c).resolve()), 'oracle'])
    ecarts = 0
    with tempfile.TemporaryDirectory() as dd:
        racine = Path(dd)
        # simulateur : le vrai gnss-sim (oracle lancé sous ce nom), ou --sim au rejeu du gel
        if rejeu:
            if not args.sim:
                sys.exit('--sim (mh-gnss-sim) exigé pour rejouer le gel sans le Rust')
            (racine / 'gnss-sim').symlink_to(Path(args.sim).resolve())
        else:
            (racine / 'gnss-sim').symlink_to(oracle)
        ecarts += service(o, c, args, rnd, args.scenarios, racine, gel)
        o.close()
        code = c.close()
        if code != 0:
            ecarts += 1
            print(f'ÉCART : le programme C ne s\'est pas arrêté proprement (valgrind ou ASan), code {code}')
        ecarts += vrai_main(oracle, str(Path(args.ppp).resolve()), vg, racine, gel, args.hubctl)
    defauts = gel.fin() if gel else []
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'TOTAL : {args.scenarios} scénarios du service et le vrai main, {ecarts} écarts')
    sys.exit(1 if ecarts or defauts else 0)


if __name__ == '__main__':
    main()
