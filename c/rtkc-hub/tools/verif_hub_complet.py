#!/usr/bin/env python3
"""Vérification de bout en bout, étape 2 : le hub C COMPLET à la place du hub Rust.

Deux piles tournent côte à côte, dans les mêmes conditions :

  pile Rust : caster + backoffice (tâches de fond comprises) + gnss-qc + gnss-transform + hub-host + rtkc-mcp
  pile C    : caster + mh-backoffice + mh-poller          + mh-qc   + mh-transform   + mh-host  + mh-mcp

Le caster est le VRAI caster du dépôt (le caster C23 de la copie épinglée caster/, construit par
scripts/caster-c23.sh ; le même programme des deux côtés), configuré
comme `deploy/caster/` le configure (sans le mandataire vers un caster extérieur), et piloté par
chaque hub : fichiers générés (sourcetable.dat, source.auth, blocklist), rechargement et lecture
par son API d'administration. Chaque pile a sa copie de la base modèle (PostgreSQL local).

Déroulé, le même des deux côtés et au même instant :
  1. l'administrateur crée deux bases et un relais transformateur par l'API ;
  2. deux sources NTRIP (le pilote) se connectent à chaque caster avec les identifiants générés ;
  3. le contrôle qualité et le relais se connectent au caster ; deux rovers (le pilote) aussi ;
  4. les mêmes flux RTCM simulés (mh-gnss, une seconde par morceau) sont poussés aux deux casters ;
  5. l'agent serveur relève une machine factice ; le serveur MCP est interrogé par un compte IA.

Comparé entre les deux piles : chaque réponse de l'API, les fichiers du caster, les octets reçus
par les rovers (flux direct et flux du relais), les tables du contrôle qualité, l'état des bases,
les sorties du serveur MCP. Tout est sur 127.0.0.1, dans l'espace privé de verif_cadre.py.

    python3 -I tools/verif_hub_complet.py --rust-dir …/target/debug --c-dir build --caster …/caster [--secondes 45]
    python3 -I tools/verif_hub_complet.py --rust-dir … --c-dir build --caster … --figer DOSSIER
    python3 -I tools/verif_hub_complet.py --reference DOSSIER --c-dir build --caster …
    python3 -I tools/verif_hub_complet.py --c-seul --c-dir build --caster …

--c-seul : la pile C seule, sans comparaison. Restent les contrôles propres à cette pile : contrats du hub C
(scores, OSNMA, alerte de sauvegarde, cumuls mensuels), réponses de l'API, du caster et du serveur MCP sans erreur,
octets et trames comptés par le contrôle qualité, étapes menées à leur terme, octets reçus par le rover de la base et
par celui du relais, arrêt propre de chaque programme, rapports d'assainisseur.

Sortie du Rust, étape 4 : --figer écrit, après un passage vert, ce que la pile Rust a donné (relevé,
bases, fichiers du caster, empreinte des octets reçus par les rovers, contrôle qualité) dans DOSSIER
avec son LISEZ-MOI ; --reference relit ce jeu (vérifié par ses sommes) à la place de la pile Rust,
et seule la pile C tourne.
"""
import argparse
import base64
import hashlib
import json
import math
import os
import re
import socket
import subprocess
import sys
import threading
import time
import traceback
from copy import deepcopy
from datetime import datetime, timezone
from pathlib import Path
from types import SimpleNamespace

ICI = Path(__file__).resolve().parent
SCENARIO = 'hub_complet::chaine'
REFERENCE = ICI.parent / 'tests/reference-rust/verif-hub-complet'
ARCHIVE_HISTORIQUE = ICI.parent / 'tests/hub-complet-historique.json'
RACINE = ICI.parents[2]
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]

PROGRAMMES = {
    'rust': {'backoffice': 'backoffice', 'qc': 'gnss-qc', 'transform': 'gnss-transform', 'host': 'hub-host',
             'mcp': 'rtkc-mcp'},
    'c': {'backoffice': 'mh-backoffice-san', 'qc': 'mh-qc-san', 'transform': 'mh-transform-san',
          'host': 'mh-host-san', 'mcp': 'mh-mcp-san'},
}
JETON_HOTE = 'jeton-de-l-agent-serveur-essai'


class Proc:
    """Un programme d'une pile, avec son journal."""

    def __init__(self, nom, cmd, env, cwd):
        self.nom = nom
        self.journal = (cwd / f'{nom}.log').open('ab')
        self.p = subprocess.Popen([str(c) for c in cmd], env=env, cwd=cwd, stdout=self.journal, stderr=subprocess.STDOUT)

    def arreter(self):
        if self.p.poll() is None:
            self.p.terminate()
            try:
                self.p.wait(timeout=20)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait(timeout=5)
        if not self.journal.closed:
            self.journal.close()
        return self.p.returncode

    def texte(self):
        return Path(self.journal.name).read_text(errors='replace')


class Source:
    """Source NTRIP 1 (« SOURCE mot-de-passe /MONTAGE »), comme une base."""

    def __init__(self, port, montage, mdp):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall(f'SOURCE {mdp} /{montage}\r\nSource-Agent: NTRIP verif-hub-complet\r\n\r\n'.encode())
        self.reponse = self.s.recv(256).decode('latin-1')
        self.envoyes = 0

    def pousser(self, octets):
        self.s.sendall(octets)
        self.envoyes += len(octets)

    def fermer(self):
        try:
            self.s.close()
        except OSError:
            pass


class Rover:
    """Client NTRIP 1 (« GET /MONTAGE ») qui annonce sa position (GGA) et garde tout ce qu'il reçoit."""

    def __init__(self, port, montage, gga):
        self.recu = bytearray()
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall(f'GET /{montage} HTTP/1.0\r\nUser-Agent: NTRIP verif-hub-complet\r\n\r\n'.encode())
        tete = b''
        while b'\r\n\r\n' not in tete:
            x = self.s.recv(1)
            if not x:
                break
            tete += x
        self.reponse = tete.decode('latin-1')
        self.s.sendall(gga.encode() + b'\r\n')
        self.s.settimeout(1)
        self.arret = False
        self.fil = threading.Thread(target=self._lire, daemon=True)
        self.fil.start()

    def _lire(self):
        while not self.arret:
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
        self.arret = True
        self.fil.join(timeout=3)
        try:
            self.s.close()
        except OSError:
            pass


def gga(lat, lon):
    """Trame GGA à heure fixe (la position seule compte pour le hub)."""
    def dm(v, pos, neg, n):
        h = pos if v >= 0 else neg
        v = abs(v)
        d = int(v)
        return f'{d:0{n}d}{(v - d) * 60:07.4f},{h}'
    corps = f'GPGGA,120000.00,{dm(lat, "N", "S", 2)},{dm(lon, "E", "W", 3)},4,12,0.8,300.0,M,48.0,M,1.0,0000'
    cs = 0
    for c in corps.encode():
        cs ^= c
    return f'${corps}*{cs:02X}'


CASTER_YAML = '''---
# Caster du hub pour la vérification de bout en bout : deploy/caster/caster.yaml, sur la boucle
# locale, ports tirés, SANS le mandataire vers un caster extérieur (bloc « proxy » retiré : rien
# ne sort de la machine) ni le frontal de confiance.
listen:
  - port:   {ntrip}
    ip:     127.0.0.1
    no_adm: true
  - port:   {adm}
    ip:     127.0.0.1
host_auth_file:   {dossier}/host.auth
blocklist_file:   {gen}/blocklist
source_auth_file: {gen}/source.auth
sourcetable_file: {gen}/sourcetable.dat
access_log: {dossier}/access.log
log:        {dossier}/caster.log
log_level:  INFO
hysteresis_m:     500.0
backlog_socket:   114688
backlog_evbuffer: 16384
admin_user: admin
'''


class Pile:
    """Une pile complète (Rust ou C) : caster, back-office, QC, relais, agent serveur."""

    def __init__(self, pil, cadre, banc, cote, args, tls=None, env=None, nom='hub_complet'):
        """`tls` : adresse d'écoute de l'HTTPS des stations ; `env` : variables du back-office en plus
        (« {ntrip} » : port NTRIP du caster de cette pile)."""
        self.pil, self.cote, self.args, self.banc = pil, cote, args, banc
        self.e = cadre.Essai(pil, cote, nom, 'chaine')
        self.procs = []
        self.defauts = self.e.defauts
        # Programmes du hub de cette pile : ceux du C côté « c », et des deux côtés quand le pilote
        # compare deux chaînes qui ne diffèrent que hors du hub (args.hub_c_partout).
        self.prog = 'c' if cote == 'c' or getattr(args, 'hub_c_partout', False) else 'rust'
        d = Path(args.c_dir if self.prog == 'c' else args.rust_dir).resolve()
        self.bin = {k: d / v for k, v in PROGRAMMES[self.prog].items()}
        for k, b in self.bin.items():
            if not b.exists():
                raise RuntimeError(f'{b} absent')
        # 1. Caster : premier démarrage comme deploy/caster/entrypoint.sh (sourcetable de départ,
        #    compte d'administration, blocklist), dans le dossier que le hub régénère ensuite.
        self.rc = self.e.racine / 'hub'
        self.gen = self.rc / 'caster'
        self.dc = self.e.racine / 'caster'
        self.gen.mkdir(parents=True)
        self.dc.mkdir(parents=True)
        st = pil.st
        dep = RACINE / 'deploy' / 'caster'
        (self.gen / 'sourcetable.dat').write_bytes((dep / 'sourcetable.header').read_bytes())
        (self.gen / 'source.auth').write_text(f"admin:admin:{st['mapi_password']}\n")
        (self.gen / 'blocklist').write_bytes((dep / 'blocklist').read_bytes())
        (self.dc / 'host.auth').write_text('# aucun caster amont dans cet essai\n')
        self.ntrip, self.adm = banc.port_libre(), banc.port_libre()
        (self.dc / 'caster.yaml').write_text(CASTER_YAML.format(ntrip=self.ntrip, adm=self.adm, dossier=self.dc, gen=self.gen))
        self.caster = self.lancer('caster', [args.caster, '-c', self.dc / 'caster.yaml'], {'PATH': '/usr/bin:/bin'}, self.dc)
        self.attendre_port(self.ntrip)
        self.attendre_port(self.adm)   # le hub lit l'API d'administration dès son démarrage
        # 2. Back-office, branché sur ce caster.
        self.env_caster = {'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(self.ntrip), 'CASTER_ADM_PORT': str(self.adm)}
        plus = {k: v.replace('{ntrip}', str(self.ntrip)) for k, v in (env or {}).items()}
        self.h = self.e.hub('hub', tls=tls, env={**self.env_caster, 'HOST_AGENT_TOKEN': JETON_HOTE,
                                                 'SOURCETABLE_HEADER': str(dep / 'sourcetable.header'),
                                                 'BLOCKLIST_BASE': str(dep / 'blocklist'), **plus})
        self.services = {
            'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': str(self.rc),
            'DATABASE_URL': banc.url_base(st, self.h.db), 'JWT_SECRET': st['jwt_secret'],
            'MAPI_PASSWORD': st['mapi_password'], **self.env_caster, 'RUST_LOG': 'info', 'MH_LOG': 'info',
            'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
        }

    def connexions_adm(self):
        """Numéros (caster_id) des connexions à l'API d'administration du caster, lus dans son
        journal d'accès (« … <numéro> GET /adm/api/v1/net … »). Le caster liste ces connexions
        HTTP comme des clients sans point de montage ; le relevé des 5 s d'un hub les voit ou non
        selon qu'elles sont ouvertes à cet instant (ses propres rechargements et relevés se
        croisent), et leur nombre avant l'arrivée des sources décale les numéros des sessions.
        Repère fixe : seules les connexions NTRIP (journal d'accès) sont comparées, et par leur rang."""
        f = self.dc / 'access.log'
        adm, ntrip = set(), []
        for l in (f.read_text(errors='replace').splitlines() if f.exists() else []):
            x = l.split()
            if len(x) >= 6 and x[3].isdigit():
                (adm.add(int(x[3])) if x[5].startswith('/adm/') else ntrip.append(int(x[3])))
        return adm, {n: k + 1 for k, n in enumerate(sorted(ntrip))}

    def lancer(self, nom, cmd, env, cwd=None):
        p = Proc(nom, cmd, env, cwd or self.rc)
        self.procs.append(p)
        return p

    @staticmethod
    def attendre_port(port, delai=20):
        """Attend qu'un programme écoute sur 127.0.0.1:port, SANS s'y connecter : la table des
        sockets du noyau (/proc/net/tcp de l'espace réseau privé) suffit. Une connexion d'essai au
        port NTRIP du caster y devenait une session « client » sans point de montage, relevée ou
        non par chaque hub selon l'instant de son premier relevé (instabilité vue le 16/12/2026,
        aussi au témoin Rust contre Rust)."""
        cherche = f'0100007F:{port:04X}'
        fin = time.monotonic() + delai
        while time.monotonic() < fin:
            for f in ('/proc/net/tcp', '/proc/net/tcp6'):
                try:
                    lignes = Path(f).read_text().split('\n')[1:]
                except OSError:
                    continue
                for l in lignes:
                    x = l.split()
                    # x[1] : adresse locale ; x[3] : état (0A = LISTEN)
                    if len(x) > 3 and x[3] == '0A' and (x[1] == cherche or x[1].endswith(f':{port:04X}')
                                                        and set(x[1].split(':')[0]) <= {'0'}):
                        return
            time.sleep(0.1)
        raise RuntimeError(f'rien n\'écoute sur 127.0.0.1:{port}')

    def caster_adm(self, quoi):
        """Lecture de l'API d'administration du caster (comme mapi.rs), pour attendre un état."""
        import verif_cadre as cadre
        from urllib.parse import quote
        mdp = quote(self.pil.st['mapi_password'], safe='')
        r = cadre.requete(self.adm, f'GET /adm/api/v1/{quoi}?user=admin&password={mdp} HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                                    'Connection: close\r\n\r\n'.encode(), delai=10)
        return r.j

    def lancer_services(self):
        self.lancer('qc', [self.bin['qc']], self.services)
        self.lancer('transform', [self.bin['transform']], self.services)

    def lancer_agent(self, compare_host, historique):
        d = self.e.racine / 'hote'
        d.mkdir()
        # statvfs ne doit pas suivre le remplissage du disque de travail entre le gel et le rejeu.
        # Chaque pile reçoit sa propre petite racine synthétique dans l'espace de montage de l'essai.
        disque = d / 'root'
        disque.mkdir()
        subprocess.run(['mount', '-t', 'tmpfs', '-o', 'size=32m,nosuid,nodev,noexec', 'tmpfs', str(disque)],
                       check=True)
        self.disque_essai = disque
        compare_host.arbre_complet(d)
        # Reproduire le taux réellement mesuré par statvfs, y compris les fichiers
        # de l'hôte simulé. Le profil historique doit produire les deux alertes disque.
        etat = os.statvfs(disque)
        cible = (etat.f_blocks * (99 if historique else 25) + 99) // 100
        blocs = cible - (etat.f_blocks - etat.f_bfree)
        with (disque / 'occupation').open('wb') as marque:
            os.posix_fallocate(marque.fileno(), 0, blocs * etat.f_frsize)
        sock = d / 'docker.sock'
        self.docker = compare_host.FauxDocker(sock, compare_host.docker_complet)
        self.docker.start()
        self.lancer('host', [self.bin['host']], {
            'PATH': '/usr/bin:/bin', 'HUB_URL': f'http://127.0.0.1:{self.h.port}', 'HOST_AGENT_TOKEN': JETON_HOTE,
            'HOST_PROC': str(d / 'proc'), 'HOST_SYS': str(d / 'sys'), 'HOST_ROOT': str(d / 'root'),
            'HOST_STATE_DIR': str(d / 'state'), 'DOCKER_SOCK': str(sock), 'HOST_INTERVAL_S': '2',
            'RUST_LOG': 'info', 'NO_COLOR': '1', 'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
            'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'})

    def fichiers_caster(self, secrets):
        """Fichiers que le hub a générés pour le caster, les mots de passe tirés par CE hub remplacés
        par leur nom (ou leur empreinte crypt(3), dont le sel est tiré, par « <empreinte> »)."""
        out = {}
        for nom in ('sourcetable.dat', 'source.auth', 'blocklist'):
            f = self.gen / nom
            t = f.read_text(errors='replace') if f.exists() else None
            if t is not None:
                for k, v in secrets.items():
                    t = t.replace(v, f'<{k}>')
                t = re.sub(r'\$6\$[^$\n]*\$[A-Za-z0-9./]{86}', '<empreinte SHA-512 crypt>', t)
            out[nom] = t
        return out

    def arreter_services(self):
        """Arrête tout sauf le back-office (arrêté par l'essai après le relevé de sa base)."""
        for p in reversed(self.procs):
            code = p.arreter()
            if self.prog == 'c' and p.nom != 'caster' and not self.args.temoin:
                texte = p.texte()
                # hub-host (Rust) et mh-host n'interceptent pas SIGTERM : arrêt par le signal des deux côtés.
                if code != 0 and not (p.nom == 'host' and code == -15):
                    self.defauts.append(f'{p.nom} (C) : arrêt avec le code {code} (voir {p.journal.name})')
                for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                    if motif in texte:
                        self.defauts.append(f'{p.nom} (C) : rapport « {motif} » dans {p.journal.name}')
        if getattr(self, 'docker', None):
            try:
                self.docker.arreter()
            except Exception:
                pass


def tous(piles, f):
    """La même action sur les deux piles, au même instant (un fil par pile)."""
    res, fils = {}, []

    def un(p):
        try:
            res[p.cote] = f(p)
        except Exception:
            res[p.cote] = None
            p.defauts.append('étape interrompue : ' + traceback.format_exc(limit=5))
    for p in piles:
        t = threading.Thread(target=un, args=(p,))
        t.start()
        fils.append(t)
    for t in fils:
        t.join()
    return [res[p.cote] for p in piles]


def attendre(piles, quoi, cond, delai=60):
    """Attend que `cond(pile)` soit vraie sur les deux piles."""
    fin = time.monotonic() + delai
    while time.monotonic() < fin:
        if all(cond(p) for p in piles):
            return True
        time.sleep(0.5)
    for p in piles:
        if not cond(p):
            p.defauts.append(f'attente dépassée ({delai} s) : {quoi}')
    return False


# Tables écrites au fil de l'horloge par les tâches de fond (durées, débits, relevés toutes les 5 s
# ou toutes les minutes) : comparées à part, par ce qui ne dépend pas de l'instant (voir `jouer`).
REGLES_BASES = {
    'colonnes_masquees': {
        'bases': {'source_password': 'aleatoire'},
        'transform_rules': {'target_password': 'aleatoire'},
        # Compte IA du serveur MCP : identifiant et jeton tirés par chaque hub.
        'ai_agents': {'id': 'aleatoire', 'token_hash': 'prefixe_phc'},
    },
    'masques_regex': {
        'users': {'username': [r'^ia-[a-z0-9]{12}$', 'ia-<id>']},
        'moderation_log': {'target': [r'^[A-Za-z0-9]{12}$', '<id>']},
    },
}


def trier(liste):
    return sorted(liste, key=lambda x: json.dumps(x, sort_keys=True, ensure_ascii=False)) if isinstance(liste, list) else liste


def sessions(v):
    """Sessions du caster vues par le hub, sans celles « en cours d'ouverture » (kind « starting » :
    connexion saisie par le relevé des 5 s entre son acceptation et sa requête, donc selon
    l'instant), triées (l'ordre suit l'heure de connexion)."""
    return trier([s for s in v if s.get('kind') != 'starting']) if isinstance(v, list) else v


def sans_numero_de_fenetre(v):
    """`last_qc.id` : numéro de ligne de stream_qc. Les fenêtres de deux bases closes au même
    instant sont écrites par deux tâches concurrentes, dans un ordre qui dépend de l'ordonnancement
    (le contenu des fenêtres, lui, est comparé ligne à ligne plus bas)."""
    for b in (v if isinstance(v, list) else [v]):
        if isinstance(b, dict) and isinstance(b.get('last_qc'), dict) and 'id' in b['last_qc']:
            b['last_qc']['id'] = '<numéro de fenêtre>'
    return v


def etat_du_relais(v):
    """Compteurs du texte d'état d'un relais : instantané écrit à la première lecture du flux qui suit
    chaque minute de l'horloge propre au relais (gnss_transform.rs : `now - last_status > 60_000`),
    donc selon l'instant et le découpage des lectures. Le flux relayé, lui, est comparé à l'octet près."""
    for r in (v if isinstance(v, list) else []):
        if isinstance(r, dict) and isinstance(r.get('status'), str):
            r['status'] = re.sub(r'\d+ (trames relayées|filtrées|réécrites|jeux de transformation)', r'<n> \1', r['status'])
    return v


def tables_par_nom(v):
    if isinstance(v, dict) and isinstance(v.get('db'), dict) and isinstance(v['db'].get('tables'), list):
        v['db']['tables'] = sorted(v['db']['tables'], key=lambda x: str(x.get('table')))
    return v


# Lectures de l'opérateur comparées entre les deux piles : (chemin, clés masquées, mise en ordre).
# Ne sont masquées que des valeurs lues à l'horloge ou comptées au fil de l'eau par le caster et
# relevées toutes les 5 s par chaque hub à un instant qui lui est propre ; la liste a été réglée
# sur un passage témoin (pile Rust contre pile Rust, option --temoin), où tout le reste est égal.
SESSION = ('id', 'caster_id', 'port', 'rtt_us', 'received_bytes', 'sent_bytes', 'duration_s')
LECTURES = [
    ('/api/v1/bases', ('created_at', 'updated_at', 'last_by_type'), sans_numero_de_fenetre),
    ('/api/v1/bases/B1', ('created_at', 'updated_at', 'last_by_type'), sans_numero_de_fenetre),
    ('/api/v1/bases/B2', ('created_at', 'updated_at', 'last_by_type'), sans_numero_de_fenetre),
    # (age_s : secondes écoulées depuis la dernière fenêtre, à l'instant de la lecture)
    ('/api/v1/streams/B1/health', ('age_s',), None),
    ('/api/v1/bases/B1/qc', (), None),
    ('/api/v1/bases/B1/positions', (), None),
    ('/api/v1/transforms', ('id',), etat_du_relais),
    ('/api/v1/sessions', SESSION, sessions),
    ('/api/v1/caster/status', ('metrics', 'npackets', 'hostname'), None),
    ('/api/v1/overview', ('rx_bytes', 'tx_bytes'), None),
    ('/api/v1/alerts', ('id',), trier),
    # (free_bytes, used_pct : espace libre du vrai disque de la machine d'essai, lu par statvfs à
    # l'instant de chaque relevé de l'agent ; comme dans tools/compare_host.py)
    ('/api/v1/host', ('size_bytes', 'bytes', 'free_bytes', 'used_pct'), tables_par_nom),
    ('/api/v1/stats/rtcm', (), None),
    ('/health', (), None),
]
PROJECTIONS = {
    'sessions': "SELECT concat_ws(' | ', kind, mountpoint, user_agent, ip, lat, lon, ended_at IS NOT NULL, vbs_active) "
                "FROM sessions WHERE kind <> 'starting'",
    'rover_sessions': "SELECT concat_ws(' | ', s.mountpoint, r.software, r.last_quality, r.last_nsats, r.last_hdop, r.last_alt, "
                      "r.gga_bad_count, r.fix_losses, r.jumps) FROM rover_sessions r JOIN sessions s ON s.id = r.session_id",
    'gga_points': "SELECT DISTINCT concat_ws(' | ', mountpoint, lat, lon, alt, quality, nsats, hdop) FROM gga_points",
    'rover_flags': "SELECT concat_ws(' | ', code, level, message, closed_at IS NOT NULL) FROM rover_flags",
    'host_metrics': "SELECT DISTINCT concat_ws(' | ', cpu_pct IS NOT NULL, mem_used_pct, swap_used_pct, throttled) FROM host_metrics",
    'error_reports': "SELECT concat_ws(' | ', origin, reporter, software, level, code, message) FROM error_reports "
                     "WHERE code IN ('gnss_qc', 'gnss_transform')",
}

MASQUES_MCP = ('created_at', 'updated_at', 'last_by_type', 'age_s', 'rx_bytes', 'tx_bytes', 'last_seen_at', 'since',
               'first_at', 'last_at', 'at',
               # rapports d'erreur des 24 h : le relais sans source réessaie à son rythme (compteur), et
               # la liste est triée par heure du dernier rapport ; âge d'une base : secondes à la lecture
               'count_24h', 'last_seen_age_s') + SESSION


def sortie_mcp(texte, cadre):
    """Réponses JSON-RPC du serveur MCP, lues comme données : le texte rendu par un outil est le JSON du
    hub (relu), sinon un texte. Mêmes masques que pour l'API ; le numéro d'une session dans un titre
    de la recherche et le `request_id` d'une erreur du hub sont tirés par chaque hub."""
    def textes(v):
        if isinstance(v, dict):
            v = {k: textes(x) for k, x in v.items()}
            for k in ('items', 'error_reports_24h'):
                if isinstance(v.get(k), list):
                    v[k] = trier(v[k])
            if isinstance(v.get('last_qc'), dict) and 'id' in v['last_qc']:
                v['last_qc']['id'] = '<numéro de fenêtre>'
            return v
        if isinstance(v, list):
            return [textes(x) for x in v]
        if isinstance(v, str):
            v = re.sub(r'session n° \d+', 'session n° <n>', v)
            v = re.sub(r'\\?"request_id\\?":\\?"[A-Za-z0-9]{26}\\?"', '"request_id":"<request_id>"', v)
        return v
    out = []
    for l in texte.strip().split('\n'):
        try:
            m = json.loads(l)
        except ValueError:
            out.append({'<ligne illisible>': l})
            continue
        for c in (m.get('result') or {}).get('content') or []:
            if isinstance(c, dict) and isinstance(c.get('text'), str):
                try:
                    c['text'] = json.loads(c['text'])
                except ValueError:
                    pass
        out.append(textes(cadre.masquer_valeurs(m, cles_en_plus=MASQUES_MCP)))
    return out


TABLES_HORLOGE = ['stream_qc', 'stream_sky', 'sessions', 'session_traffic', 'rover_sessions', 'gga_points',
                  'host_metrics', 'base_positions', 'traffic', 'rover_flags', 'telemetry']


# Contrat de ce scénario, qui utilise deux bases suivies et ne configure pas
# de sauvegarde hors machine. Le témoin Rust contre Rust reste inchangé.
SAUVEGARDE = 'host:backup:offsite'
# Message français complet du cas « sauvegarde chiffrée non configurée ».
EMPREINTE_SAUVEGARDE = '202825e8efe2c6dba750653f8be4fd538d5c3c82bc37344dc4dc650a8553f717'
CUMUL = 'pages_publiques.cumul.'


def exiger(condition, point):
    if not condition:
        raise ValueError(point)


def sans_sauvegarde_sql(lignes):
    """La projection de contrôle qualité contient les données SQL de l'alerte."""
    speciales = [l for l in lignes if l.split('\x1f', 1)[0] == SAUVEGARDE]
    exiger(len(speciales) == 1, 'alerte de sauvegarde unique en base')
    champs = speciales[0].split('\x1f')
    exiger(len(champs) == 7 and champs[1:4] == ['warning', 'serveur', '-']
           and champs[5:] == ['-', 'f'], 'état de l’alerte de sauvegarde en base')
    exiger(hashlib.sha256(champs[4].encode()).hexdigest() == EMPREINTE_SAUVEGARDE,
           'message de l’alerte de sauvegarde en base')
    return [l for l in lignes if l != speciales[0]]


def sans_cumuls(lignes, lancement, releve):
    """Un premier cumul vide de 30 jours, moins les marges de 1 h et 5 min.

    La purge a lieu à une seconde inconnue entre le lancement et le relevé.
    Contrôler chaque période UTC possible, minute et mois de rupture compris.
    La sérialisation distingue les booléens et les réels des entiers.
    """
    def cle(v):
        return json.dumps(v, sort_keys=True)

    def mensuels(bas, haut):
        while bas < haut:
            m = datetime.fromtimestamp(bas, timezone.utc)
            suivant = datetime(m.year + (m.month == 12), m.month % 12 + 1, 1, tzinfo=timezone.utc)
            fin = min(haut, int(suivant.timestamp()))
            yield cle({'key': CUMUL + m.strftime('%Y-%m'), 'updated_at': '<horodatage>',
                       'value': {'annee': m.year, 'mois': m.month, 'debut': bas, 'fin': fin,
                                 'sondes': 0, 'sondes_ok': 0, 'volume_octets': 0}})
            bas = fin

    autres, cumuls = [], []
    for ligne in lignes:
        d = json.loads(ligne)
        if d['key'].startswith(CUMUL):
            cumuls.append(cle(d))
        else:
            autres.append(ligne)
    bornes = {((t + 59) // 60 * 60 - 30 * 86400 + 3600, t // 60 * 60 - 300)
              for t in range(lancement, releve + 1)}
    exiger(any(sorted(cumuls) == sorted(mensuels(*p)) for p in bornes), 'cumuls mensuels des pages publiques')
    return autres


def alertes_mcp_historiques(reponses):
    """L'alerte supplémentaire de sauvegarde décale la cinquième alerte au sixième rang.
    Exiger les deux limites et l'identité des cinq premiers résultats, enveloppe comprise.
    """
    exiger(len(reponses) == 8, 'réponse MCP supplémentaire pour les alertes')
    six = deepcopy(reponses[-1])
    alertes = six['result']['content'][0]['text']
    exiger(isinstance(alertes, list) and len(alertes) == 6, 'six alertes MCP attendues')
    alertes.pop()
    exiger(six == reponses[5], 'les cinq premières alertes MCP doivent être identiques')
    return reponses[:5] + [reponses[-1], reponses[6]]


def projection_c(c, lancement, releve):
    """Contrôler les ajouts du Hub C sur une copie, avant la comparaison intégrale.

    Les règles de requêtes de banc/ecarts_c.json s'appliquent aux requêtes HTTP
    nommées du banc. Ici, une même alerte se retrouve dans le SQL, l'API et les
    outils MCP. En contrôler ensemble le contenu, le compte et les limites avant
    de comparer au témoin. Une alerte manquante est elle aussi un écart.
    """
    # Entrées de banc/ecarts_c.json appliquées ici aux deux lectures et à MCP :
    # scores (marque score_etat, c072680), elements (valeur osnma, 121d269)
    # et tables.alerts (clé host:backup:offsite, d29d30d11).
    # Résumé MCP : le texte venu de l'extérieur est rangé sous texte_exterieur et coupé à
    # 300 caractères, « … » compris (ffc6fc0f, docs/hub-c/assistant-ia.md). L'API le garde entier.
    releves = deepcopy(c.releve)
    lectures = dict(releves)

    def score(base, mp):
        exiger(base['mountpoint'] == mp and base.pop('score_etat') == 'actuel'
               and type(base['health_score']) is int, 'score actuel de ' + mp)

    def scores(bases):
        exiger(isinstance(bases, list) and len(bases) == 2, 'deux bases attendues')
        for base, mp in zip(bases, ('B1', 'B2')):
            score(base, mp)

    entiers = set()

    def alerte(liste, brief=False):
        lignes = [x for x in liste if x['key'] == SAUVEGARDE]
        exiger(len(lignes) == 1, 'alerte de sauvegarde unique dans l’API ou MCP')
        attendu = dict(key=SAUVEGARDE, id='<id>', level='warning', source='serveur', mountpoint=None)
        if brief:
            # Le résumé se compare au texte entier déjà vérifié à sa source (empreinte).
            exiger(len(entiers) == 1, 'message entier de la sauvegarde lu dans l’API')
            message, = entiers
            court = message if len(message) <= 300 else message[:299] + '…'
            attendu.update(acked=False, opened_at_utc='<horodatage>', texte_exterieur={'message': court})
            exiger(lignes[0]['acked'] is False, 'acquittement de la sauvegarde dans MCP')
        else:
            message = lignes[0].get('message')
            exiger(isinstance(message, str) and hashlib.sha256(message.encode()).hexdigest() == EMPREINTE_SAUVEGARDE,
                   'message de l’alerte de sauvegarde dans l’API ou MCP')
            entiers.add(message)
            attendu.update(message=message, acked_at=None, acked_by=None, data=None, opened_at='<horodatage>',
                           resolved_at=None)
        exiger(lignes[0] == attendu, 'contenu de l’alerte de sauvegarde dans l’API ou MCP')
        liste.remove(lignes[0])

    for phase in ('flux en cours', 'sources parties'):
        def corps(route):
            return lectures[f'{phase} : GET /api/v1/{route}']['corps']

        scores(corps('bases')['items'])
        for mp in ('B1', 'B2'):
            score(corps('bases/' + mp), mp)
        fonctions = corps('streams/B1/health')['features']
        exiger(fonctions == ['agents', 'fleet_context', 'osnma'], 'fonction OSNMA de la base')
        fonctions.pop()
        alertes = corps('alerts')
        nombres = corps('overview')['alerts_open']
        exiger(type(nombres['warning']) is int and nombres['warning'] == sum(x['level'] == 'warning' for x in alertes),
               'nombre des avertissements de la vue d’ensemble')
        alerte(alertes)
        nombres['warning'] -= 1

    def outil(i):
        return lectures['serveur MCP : réponses'][i]['result']['content'][0]['text']

    scores(outil(1)['bases'])
    scores(outil(2)['items'])
    score(outil(3), 'B1')
    alerte(outil(1)['alerts_open'], brief=True)
    alerte(outil(5))
    hub = dict(c.bases['hub'])
    hub['settings'] = sans_cumuls(hub['settings'], lancement, releve)
    return SimpleNamespace(releve=releves, bases=dict(c.bases, hub=hub))


# Seul ce témoin historique, identifié avant toute conversion, utilise l'ancienne
# numérotation des migrations et le profil « disque presque plein ».
HISTORIQUE = '2a2e1663e01775502d12bbf1c709d51c96464b045c7df6ae20a244973c80f59f'
CAPACITE_ESSAI = 32 * 1024 * 1024
TABLES_AJOUTEES = (
    'base_ppp_mean_settings', 'base_reference_adoptions', 'base_rule_actions', 'base_rules', 'base_sourcetable_presence',
    'base_survey_requests', 'dns_repartition_etat', 'dns_repartition_journal', 'gga_cases',
    'ginan_observation', 'meteo_obs', 'ssr_source_ages', 'traffic_heures', 'traffic_minutes',
)


def migrer_temoin(fige):
    """Garder la preuve du relevé Rust antérieur aux changements de schéma.

    Regeler remplacerait le point de comparaison dont on vérifie la migration.
    Traduire une copie du seul témoin reconnu par empreinte, sans lire les réponses
    du programme testé. Cette traduction est entrée dans le banc en 6952444.

    Première version publique 121d269 (historique antérieur non publié) :
    renumérotation 0153–0157 en 0156–0160, ajout de 0153–0155 (météo),
    0162 (demandes de mesure), 0163 (défaut SSR00HUB0) et 0164 (règles).
    Les quatorze tables ajoutées à l’inventaire de l’hôte proviennent de :
    - 121d269 : meteo_obs, dns_repartition_etat, dns_repartition_journal,
      base_survey_requests, base_rules et base_rule_actions ;
    - 79a7f11 : gga_cases, 075dc5c : base_reference_adoptions ;
    - d97ddb1 : ssr_source_ages, 0bfca3d : ginan_observation ;
    - 59d44e1 : base_sourcetable_presence, f90d0c1 : traffic_heures et traffic_minutes ;
    - c3ca2d0 : base_ppp_mean_settings.
    """
    import donnees_hub

    def ligne(obj):
        return json.dumps(obj, sort_keys=True, ensure_ascii=False)

    attendu = deepcopy(fige)
    hub = attendu.bases['hub']
    versions = []
    for texte in hub['_sqlx_migrations']:
        migration = json.loads(texte)
        if 153 <= migration['version'] <= 157:
            # Ces cinq migrations ont gardé leur contenu, y compris leur empreinte.
            migration['version'] += 3
            texte = ligne(migration)
        versions.append(texte)
    # La migration 161 est déjà traitée par les règles communes du banc.
    migrations = donnees_hub.migrations()
    for version in (153, 154, 155, 162, 163, 164):
        fichier, = migrations.glob(f'{version:04d}_*.sql')
        versions.append(ligne(dict(version=version, description=fichier.stem[5:].replace('_', ' '),
                                   success=True, checksum='\\x' + hashlib.sha384(fichier.read_bytes()).hexdigest(),
                                   execution_time='<duree>', installed_on='<horodatage>')))
    hub['_sqlx_migrations'] = sorted(versions)
    # La migration 0163 change la valeur par défaut des installations neuves.
    reglage, = map(json.loads, hub['ssr_config'])
    exiger(reglage['output_mountpoint'] == 'SSRA00RTK0', 'valeur SSR du témoin initial')
    reglage['output_mountpoint'] = 'SSR00HUB0'
    hub['ssr_config'] = [ligne(reglage)]
    lectures = dict(attendu.releve)
    for phase in ('flux en cours', 'sources parties'):
        hote = lectures[phase + ' : GET /api/v1/host']['corps']
        tables = hote['db']['tables']
        tables.extend(dict(table=nom, rows=-1, bytes='<bytes>') for nom in TABLES_AJOUTEES)
        tables.sort(key=lambda t: t['table'])
        donnees = hote['last']['data']
        volumes = [v for disque in donnees['storage']['disks'] for v in disque['volumes']]
        for v in donnees['disks'] + volumes:
            exiger(v['total_bytes'] == 270553174016, 'capacité historique inattendue')
            v['total_bytes'] = CAPACITE_ESSAI
    return attendu


def conserver_historique(fichier, archive):
    """Au premier remplacement du jeu livré, garder le témoin des tests de migration.

    Le fichier de test se trouve hors de la référence active. Ne jamais le remplacer
    par le résultat d’un nouveau passage, ni accepter une copie altérée.
    """
    if not archive.exists():
        brut = fichier.read_bytes()
        exiger(hashlib.sha256(brut).hexdigest() == HISTORIQUE, 'ancien témoin de migration absent ou altéré')
        with archive.open('xb') as f:
            f.write(brut)
    exiger(hashlib.sha256(archive.read_bytes()).hexdigest() == HISTORIQUE, 'témoin de migration altéré')


def fermer_piles(piles):
    """Conserver les erreurs du passage et tenter chaque arrêt, y compris si un démontage échoue."""
    for p in piles:
        for nom, action in [('arrêt des services', p.arreter_services), ('arrêt du banc', p.e.terminer)]:
            try:
                action()
            except Exception as e:
                p.defauts.append(f'{nom} impossible ({type(e).__name__})')
        if hasattr(p, 'disque_essai'):
            try:
                fin = subprocess.run(['umount', str(p.disque_essai)], capture_output=True, timeout=30)
                if fin.returncode:
                    p.defauts.append(f'démontage du disque d’essai, code {fin.returncode}')
            except (OSError, subprocess.TimeoutExpired) as e:
                p.defauts.append(f'démontage du disque d’essai impossible ({type(e).__name__})')


def defauts_c_seul(releve, comptes, attendus):
    """Ce que la comparaison à une autre pile voyait et que la pile seule doit dire. `releve` : réponses et notes, dans
    l'ordre ; `comptes` : {base: [octets, trames, trames au CRC faux]} du contrôle qualité ; `attendus` : les mêmes,
    d'après ce que le pilote a poussé."""
    r, notes = [], dict(releve)
    r += [f'{nom} : réponse {v.get("statut")}' for nom, v in releve if isinstance(v, dict) and 'statut' in v and v['statut'] != 200]
    for qui in ('sources', 'rovers'):
        rep = notes.get(f'réponse du caster aux {qui}') or {}
        r += [f'réponse du caster aux {qui}, {mp} : {x[:80]!r}' for mp, x in rep.items() if not x.startswith('ICY 200 OK')]
        if len(rep) != 2:
            r.append(f'réponse du caster aux {qui} : {len(rep)} au lieu de 2')
    if notes.get('serveur MCP : code de sortie et erreur standard') != [0, '']:
        r.append(f'serveur MCP : {notes.get("serveur MCP : code de sortie et erreur standard")}')
    mcp = notes.get('serveur MCP : réponses') or []
    # La question de rang 4 porte sur une base qui n'existe pas : seule cette réponse est une erreur.
    erreurs = [k for k, m in enumerate(mcp) if 'result' not in m or m['result'].get('isError')]
    if len(mcp) != 7 or erreurs != [4]:
        r.append(f'serveur MCP : {len(mcp)} réponses, en erreur (rang) : {erreurs}')
    if comptes != attendus:
        r.append(f'contrôle qualité [octets, trames, CRC faux] : {comptes} pour {attendus} poussés')
    return r


def jouer(pil, args, cadre, banc):
    import compare_host
    import compare_qc_service as qcs
    st = pil.st
    n = args.secondes
    mh_gnss = ICI.parent / 'build' / 'mh-gnss'
    d = pil.dossier / 'flux'
    d.mkdir()
    # Un morceau = les trames d'une 1005 à la suivante (dix époques du simulateur), poussé chaque
    # seconde, comme dans tools/compare_qc_service.py.
    flux = {'B1': qcs.simule(str(mh_gnss), d, 'B1', 7, *qcs.REF1, secs=10 * (n + 2)),
            'B2': qcs.simule(str(mh_gnss), d, 'B2', 11, *qcs.REF2, secs=10 * (n + 2))}
    if min(len(f) for f in flux.values()) < n:
        raise RuntimeError('flux simulé trop court')
    refs = {'B1': qcs.REF1, 'B2': qcs.REF2}
    piles, ecarts = [], []
    lancement = int(time.time())
    # --reference : la pile Rust est relue du jeu figé, seule la pile C tourne.
    fige = None
    historique = False
    if args.reference:
        fichier = Path(args.reference) / cadre.nom_fige(SCENARIO)
        if not fichier.is_file():
            raise SystemExit(f'{args.reference} : pas de pile Rust figée')
        brut = fichier.read_bytes()
        fige = cadre.CoteFige(json.loads(brut))
        historique = hashlib.sha256(brut).hexdigest() == HISTORIQUE
        if historique:
            fige = migrer_temoin(fige)
            print('Témoin historique vérifié. Migrations renumérotées, sortie SSR 0163, disque rempli à 99 %.')
        # Le témoin signé précède le marquage explicite du flux d'éphémérides.
        for fichiers in (fige.extra['fx'], dict(fige.releve)['fichiers du caster après la création']):
            lignes = fichiers['sourcetable.dat'].splitlines(keepends=True)
            fichiers['sourcetable.dat'] = ''.join(
                li.replace(';none;B;N;;\n', ';none;B;N;;no-near\n')
                if li.startswith('STR;EPH;Ephemerides du reseau (') else li for li in lignes)
        pil.n_essai += 1
    try:
        for cote in (('c',) if fige or args.c_seul else ('rust', 'c')):
            pil.n_essai += 1
            piles.append(Pile(pil, cadre, banc, cote, args))
        # Les tâches de fond font leur premier tour au démarrage, puis toutes les 5 s, 10 s ou 60 s.
        # mh-poller est un programme à part, lancé par mh-backoffice : son premier tour suit de
        # une à trois secondes celui du Rust. On laisse ce premier tour se faire sur une base
        # vide des deux côtés, et les lectures comparées plus bas sont faites loin du tour de la
        # minute suivant (surveillance des bases), attendu des deux côtés avant de lire.
        t_depart = time.monotonic()
        time.sleep(6)

        # 1. L'administrateur crée deux bases et un relais par l'API.
        def creer(p):
            e, h = p.e, p.h
            r = e.http(h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': st['admin_password']})
            p.jwt = r.g('token')
            p.secrets = {}
            for mp, ref in refs.items():
                x = qcs.ecef(*ref)
                r = e.http(h, 'POST', '/api/v1/bases', jeton=p.jwt, masques=('password', 'created_at', 'updated_at'),
                           json={'mountpoint': mp, 'identifier': f'Base {mp}', 'country': 'FRA', 'lat': ref[0], 'lon': ref[1],
                                 'qc_enabled': True, 'state': 'active', 'ref_x': x[0], 'ref_y': x[1], 'ref_z': x[2]})
                p.secrets[f'mot de passe de {mp}'] = r.g('source_credentials', 'password') or ''
            r = e.http(h, 'POST', '/api/v1/transforms', jeton=p.jwt, masques=('id',),
                       json={'name': 'Relais de B1', 'source_mount': 'B1', 'target_mount': 'B1T',
                             'rules': {'drop_types': [1046]}})
            p.relais = r.g('id')
            p.secrets['mot de passe du relais'] = e.sql(h, "SELECT coalesce(target_password, '') FROM transform_rules LIMIT 1")
        tous(piles, creer)
        attendre(piles, 'identifiants des bases et du relais écrits pour le caster',
                 lambda p: all(f'{mp}:' in (p.gen / 'source.auth').read_text(errors='replace') for mp in ('B1', 'B2', 'B1T')), 30)
        time.sleep(1.0)
        fx = [p.fichiers_caster(p.secrets) for p in piles]
        if fige:
            fx = [fige.extra['fx'], cadre.en_json(fx[0])]
        if len(fx) == 2:
            ecarts += [f'fichiers du caster : {x}' for x in banc.ecarts(*fx)]
        for p in piles:
            p.e.note('fichiers du caster après la création', p.fichiers_caster(p.secrets))

        # 2. Les sources (bases) se connectent au caster avec les identifiants que le hub a générés.
        def sources(p):
            p.src = {mp: Source(p.ntrip, mp, p.secrets[f'mot de passe de {mp}']) for mp in refs}
            p.e.note('réponse du caster aux sources', {mp: s.reponse.strip() for mp, s in p.src.items()})
        tous(piles, sources)

        # 3. Contrôle qualité, relais et agent serveur démarrent ; ils se branchent sur le caster.
        tous(piles, lambda p: (p.lancer_services(), p.lancer_agent(compare_host, historique)))

        # Attente lue dans le journal d'accès du caster, pas dans son API d'administration : une
        # requête du pilote à /adm/api/v1/net y est elle-même une connexion « client » sans point de
        # montage, que le relevé des 5 s de chaque hub voyait ou non selon l'instant (instabilité
        # vue le 16/12/2026, aussi au témoin Rust contre Rust). Le journal ne crée aucune connexion.
        def branches(p):
            lignes = (p.dc / 'access.log').read_text(errors='replace').splitlines() if (p.dc / 'access.log').exists() else []
            req = [' '.join(l.split()[4:6]) for l in lignes]
            p.net = req
            # contrôle qualité sur B1 et B2, relais : lecteur de B1 et source de B1T
            return req.count('GET /B1') >= 2 and 'GET /B2' in req and 'POST /B1T' in req
        attendre(piles, 'contrôle qualité et relais branchés sur le caster', branches, 90)
        # Le journal note la requête dès sa lecture ; la réponse du caster suit aussitôt.
        time.sleep(1.0)
        if os.environ.get('VERIF_VOIR'):
            print(json.dumps(piles[0].net, indent=1)[:3000], flush=True)

        # 4. Deux rovers : l'un sur la base, l'autre sur le flux du relais.
        def rovers(p):
            p.rov = {'B1': Rover(p.ntrip, 'B1', gga(45.01, 3.01)), 'B1T': Rover(p.ntrip, 'B1T', gga(45.02, 3.02))}
            p.e.note('réponse du caster aux rovers', {mp: r.reponse.strip() for mp, r in p.rov.items()})
        tous(piles, rovers)
        time.sleep(1.0)

        # 5. Les mêmes flux, un morceau par seconde, poussés aux deux casters. Chaque programme de
        #    contrôle qualité compte ses fenêtres de 10 s depuis l'instant où il s'est branché sur le
        #    flux (tokio::time::interval) : cet instant diffère de quelques dizaines de millisecondes
        #    d'une pile à l'autre. Pour que chaque fenêtre contienne les mêmes morceaux des deux
        #    côtés, chaque flux est poussé au rythme des fenêtres de SON contrôle qualité : premier
        #    morceau une demi-seconde après une frontière, la même (en rang) des deux côtés.
        attendre(piles, 'première fenêtre du contrôle qualité écrite pour chaque base',
                 lambda p: p.e.scalaire(p.h, "SELECT count(DISTINCT mountpoint) FROM stream_qc WHERE mountpoint IN ('B1', 'B2')") == 2, 40)
        # Traduire une seule fois les dates SQL en échéances monotones. Une remise à l'heure
        # de la machine ne doit ni grouper plusieurs émissions ni en sauter une.
        maintenant, origine = time.time(), time.monotonic()
        plans = {}
        for mp in refs:
            bord = {p.cote: float(p.e.sql(p.h, f"SELECT extract(epoch FROM at) FROM stream_qc WHERE mountpoint = '{mp}' "
                                               "ORDER BY id LIMIT 1")) for p in piles}
            rang = max(math.ceil((maintenant + 2.0 - b) / 10) for b in bord.values())
            for p in piles:
                plans[(p.cote, mp)] = origine + (bord[p.cote] - maintenant) + 10 * rang + 0.5

        def pousser(p, mp):
            for k in range(n):
                time.sleep(max(0.0, plans[(p.cote, mp)] + k - time.monotonic()))
                p.src[mp].pousser(b''.join(flux[mp][k]))
        fils = [threading.Thread(target=pousser, args=(p, mp)) for p in piles for mp in refs]
        for f in fils:
            f.start()
        for f in fils:
            f.join()
        envoye = {mp: b''.join(b''.join(s) for s in flux[mp][:n]) for mp in refs}
        time.sleep(14)
        # Tour de la minute (surveillance des bases) passé des deux côtés : un verdict par base.
        attendre(piles, 'surveillance des bases passée (base_watch)',
                 lambda p: p.e.scalaire(p.h, "SELECT count(*) FROM base_watch WHERE mountpoint IN ('B1', 'B2')") == 2,
                 max(5, t_depart + 80 - time.monotonic()))
        time.sleep(2)

        # 6. Ce que l'opérateur voit, flux en cours.
        def lectures(p, quand):
            for chemin, masques, ajuster in LECTURES:
                r = p.e.http(p.h, 'GET', chemin, jeton=p.jwt, masques=masques, nom=f'{quand} : GET {chemin}')
                if chemin == '/api/v1/sessions' and isinstance(r.j, list):
                    # connexions à l'API d'administration du caster écartées (voir connexions_adm)
                    adm, _ = p.connexions_adm()
                    nom, v = p.e.releve[-1]
                    if isinstance(v['corps'], list) and len(v['corps']) == len(r.j):
                        v['corps'] = [m for s, m in zip(r.j, v['corps'])
                                      if not (isinstance(s, dict) and s.get('caster_id') in adm)]
                if ajuster:
                    nom, v = p.e.releve[-1]
                    v['corps'] = ajuster(v['corps'])
                    v.pop('texte', None)
        tous(piles, lambda p: lectures(p, 'flux en cours'))

        # 7. Fin : rovers puis sources fermés ; le hub le voit.
        tous(piles, lambda p: [r.fermer() for r in p.rov.values()])
        for mp in () if args.c_seul else ('B1', 'B1T'):
            # empreinte (taille, SHA-256) : c'est ce qui est figé du côté Rust
            a, b = ([len(p.rov[mp].recu), hashlib.sha256(bytes(p.rov[mp].recu)).hexdigest()] for p in piles) \
                if not fige else (fige.extra['rovers'][mp], [len(piles[0].rov[mp].recu),
                                                             hashlib.sha256(bytes(piles[0].rov[mp].recu)).hexdigest()])
            if a != b:
                ecarts.append(f'octets reçus par le rover de {mp} : {a[0]} côté Rust, {b[0]} côté C'
                              f'{"" if a[0] != b[0] else " (contenus différents)"}')
            for p in piles:
                p.e.note(f'octets reçus par le rover de {mp}', len(p.rov[mp].recu))
        for p in piles:
            if bytes(p.rov['B1'].recu) != envoye['B1']:
                p.defauts.append(f'rover de B1 ({p.cote}) : {len(p.rov["B1"].recu)} octets reçus pour {len(envoye["B1"])} poussés')
        # Le relais retire les éphémérides Galileo (1046) : son flux est plus court que celui de la base.
        for p in piles:
            if not 0 < len(p.rov['B1T'].recu) < len(p.rov['B1'].recu):
                p.defauts.append(f'rover du relais ({p.cote}) : {len(p.rov["B1T"].recu)} octets pour {len(p.rov["B1"].recu)} sur la base')
            servies = [t for t in qcs.trames(envoye['B1']) if (t[3] << 4) | (t[4] >> 4) != 1046]
            if qcs.trames(bytes(p.rov['B1T'].recu)) != servies:
                p.defauts.append(f'rover du relais ({p.cote}) : pas le flux de la base, éphémérides Galileo en moins')
        # Les deux sources partent à trois secondes d'écart : deux fins au même instant sont
        # signalées par deux tâches concurrentes, dans un ordre qui dépend de l'ordonnancement (le
        # dernier rapport d'erreur de même empreinte remplace le texte du précédent).
        tous(piles, lambda p: p.src['B1'].fermer())
        time.sleep(3)
        tous(piles, lambda p: p.src['B2'].fermer())
        time.sleep(8)
        tous(piles, lambda p: lectures(p, 'sources parties'))

        # 8. Le serveur MCP, avec un compte IA créé par l'administrateur.
        def mcp(p):
            r = p.e.http(p.h, 'POST', '/api/v1/agents', jeton=p.jwt, masques=('id', 'token', 'expires_at', 'created_at'),
                         json={'name': 'essai hub complet', 'missions': 'vérification', 'expires_days': 2})
            # (tools/list n'est pas demandé : la liste des outils de mh-mcp diffère à dessein de celle du
            # Rust pour `propose` et `help`, écart voulu et vérifié par tools/compare_mcp.py)
            lignes = ['{"jsonrpc":"2.0","id":0,"method":"initialize","params":{}}']
            for i, (outil, a) in enumerate((('brief', {}), ('bases', {}), ('base', {'mountpoint': 'B1'}),
                                            ('base', {'mountpoint': 'ABSENTE'}), ('alerts', {'limit': 5}),
                                            ('search', {'q': 'B1'}))):
                lignes.append(json.dumps({'jsonrpc': '2.0', 'id': 10 + i, 'method': 'tools/call',
                                          'params': {'name': outil, 'arguments': a}}))
            if historique:
                lignes.append(json.dumps({'jsonrpc': '2.0', 'id': 16, 'method': 'tools/call',
                                          'params': {'name': 'alerts', 'arguments': {'limit': 6}}}))
            x = subprocess.run([str(p.bin['mcp'])], input=('\n'.join(lignes) + '\n').encode(), capture_output=True, timeout=120,
                               env={'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HUB_URL': f'http://127.0.0.1:{p.h.port}',
                                    'RTKC_TOKEN': r.g('token') or '',
                                    'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                                    'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'})
            p.mcp = (x.returncode, x.stdout.decode(errors='replace'), x.stderr.decode(errors='replace'))
            p.e.note('serveur MCP : code de sortie et erreur standard', [p.mcp[0], p.mcp[2]])
            reponses = sortie_mcp(p.mcp[1], cadre)
            if historique:
                reponses = alertes_mcp_historiques(reponses)
            p.e.note('serveur MCP : réponses', reponses)
        tous(piles, mcp)

        # Tables écrites au fil de l'horloge : comparées par ce qui ne dépend pas de l'instant.
        for p in piles:
            adm, _ = p.connexions_adm()
            hors_adm = f"s.caster_id NOT IN ({', '.join(str(x) for x in sorted(adm)) or 'NULL'})"
            for nom, sql in PROJECTIONS.items():
                if nom in ('sessions', 'rover_sessions'):
                    # connexions à l'API d'administration du caster écartées (voir connexions_adm)
                    sql = (sql.replace('FROM sessions WHERE', 'FROM sessions s WHERE ' + hors_adm + ' AND')
                           if nom == 'sessions' else sql + ' WHERE ' + hors_adm)
                p.e.note(f'table {nom} (contenu stable)', sorted(p.e.sql(p.h, sql).split('\n')))

        # 9. Bases relevées au même instant sur les deux piles, AVANT tout arrêt : arrêter le caster
        #    d'une pile pendant que son back-office tourne encore lui fait ouvrir l'alerte
        #    « caster:down » au relevé suivant, selon le temps écoulé jusqu'au relevé de sa base
        #    (instabilité vue le 16/12/2026, aussi au témoin Rust contre Rust).
        tous(piles, lambda p: p.e.figer_bases())
        if args.c_seul:
            p = piles[0]
            comptes = json.loads(p.e.sql(p.h, "SELECT json_object_agg(mountpoint, n) FROM (SELECT mountpoint, json_build_array("
                                              "sum(bytes), sum(frames), sum(crc_errors)) n FROM stream_qc WHERE mountpoint IN "
                                              "('B1', 'B2') GROUP BY 1) x"))
            p.defauts += defauts_c_seul(p.e.releve, comptes, {mp: [len(x), len(qcs.trames(x)), 0] for mp, x in envoye.items()})
        #    Puis arrêt des services et relevé du contrôle qualité (comme tools/compare_qc_service.py).
        for p in piles:
            p.arreter_services()
        rel = [qcs.releve(st, p.h.db, p.ntrip, p.cote) for p in piles]
        if fige:
            rel = [fige.extra['qc'], cadre.en_json(rel[0])]
        else:
            rel = [cadre.en_json(x) for x in rel]
        qc_rust = rel[0]
        if not args.temoin:
            try:
                rel[-1] = dict(rel[-1], alerts=sans_sauvegarde_sql(rel[-1]['alerts']))
            except (KeyError, TypeError, ValueError, AttributeError) as e:
                ecarts.append(f'contrat du Hub C, contrôle qualité : {e}')
        for k in sorted(set(rel[0]) | set(rel[1])) if len(rel) == 2 else ():
            a, b = rel[0].get(k), rel[1].get(k)
            if a == b or (k == 'stream_qc' and qcs.comparer_fenetres(a, b)):
                continue
            ecarts.append(f'contrôle qualité, {k} : {len(a or [])} lignes côté Rust, {len(b or [])} côté C')
            for x in banc.ecarts(a, b)[:6]:
                ecarts.append(f'  {k} : {x[:500]}')
        bilan = {k: len(v) for k, v in rel[0].items()}
    except Exception:
        ecarts.append('pilote interrompu : ' + traceback.format_exc(limit=8))
        bilan = {}
    finally:
        fermer_piles(piles)
        # Journaux et fichiers de chaque pile gardés pour lecture (le dossier du banc est supprimé).
        import shutil
        sortie = ICI.parent / 'build' / 'verif-hub-complet'
        for p in piles:
            shutil.rmtree(sortie / p.cote, ignore_errors=True)
            shutil.copytree(p.e.racine, sortie / p.cote, ignore=shutil.ignore_patterns('docker.sock', 'proc', 'sys', 'root', 'archive', 'tls'))
    # Comparaison des relevés (réponses de l'API, notes) et des bases, comme à l'étape 1.
    if piles and (len(piles) == 2 or fige or args.c_seul):
        import verif_integration as vi
        # station_generations.caster_session_id : numéro de connexion du caster, remplacé par le rang
        # de la connexion parmi les connexions NTRIP (voir connexions_adm).
        for p in piles:
            _, rang = p.connexions_adm()
            lignes = p.e.bases.get('hub', {}).get('station_generations')
            if lignes:
                out = []
                for l in lignes:
                    d = json.loads(l)
                    if isinstance(d.get('caster_session_id'), int):
                        d['caster_session_id'] = f'<connexion NTRIP n° {rang.get(d["caster_session_id"], "?")}>'
                    out.append(json.dumps(d, sort_keys=True, ensure_ascii=False))
                p.e.bases['hub']['station_generations'] = sorted(out)
        rust, c = (fige, cadre.CoteRelu(piles[0].e)) if len(piles) == 1 else (piles[0].e, piles[1].e)
        if not args.temoin:
            try:
                c = projection_c(c, lancement, int(time.time()))
                print('Contrats du Hub C vérifiés : 13 scores actuels, OSNMA, alerte de sauvegarde et cumuls mensuels')
            except (KeyError, TypeError, ValueError, AttributeError, IndexError) as e:
                ecarts.append(f'contrat du Hub C, API, MCP et réglages : {e}')
        if not args.c_seul:
            ecarts += vi.comparer(rust, c, banc)
    for p in piles:
        for x in p.defauts:
            print(f'DÉFAUT ({p.cote}) {x}')
    for x in ecarts[:60]:
        print(f'ÉCART {x[:1500]}')
    if len(ecarts) > 60:
        print(f'… et {len(ecarts) - 60} autres écarts (tous dans build/verif-hub-complet/ecarts.txt)')
    (ICI.parent / 'build' / 'verif-hub-complet').mkdir(parents=True, exist_ok=True)
    (ICI.parent / 'build' / 'verif-hub-complet' / 'ecarts.txt').write_text('\n'.join(ecarts) + '\n')
    if piles and all(hasattr(p, 'mcp') for p in piles):
        sortie = ICI.parent / 'build' / 'verif-hub-complet'
        sortie.mkdir(parents=True, exist_ok=True)
        for p in piles:
            (sortie / f'mcp-{p.cote}.txt').write_text(p.mcp[1] + '\n--- stderr\n' + p.mcp[2])
            (sortie / f'releve-{p.cote}.json').write_text(json.dumps(p.e.releve, ensure_ascii=False, indent=1))
    n_rep = len(piles[0].e.releve) if piles else 0
    if piles and hasattr(piles[0], 'rov'):
        p = piles[0]
        n_tables = len(p.e.bases.get('hub', {}))
        print(f'flux poussés : {len(envoye["B1"])} et {len(envoye["B2"])} octets ; reçus par le rover de la base : '
              f'{len(p.rov["B1"].recu)} ; par le rover du relais : {len(p.rov["B1T"].recu)} ; '
              f'{n_tables} tables {"relevées" if args.c_seul else "comparées ligne à ligne"}, {len(PROJECTIONS)} par leur contenu stable')
    print(f'TOTAL : {n_rep} relevés {"lus" if args.c_seul else "comparés"} (réponses de l\'API, fichiers du caster, sorties MCP, rovers, tables), '
          f'contrôle qualité {bilan}, {len(ecarts)} écart(s), {sum(len(p.defauts) for p in piles)} défaut(s)')
    code = 1 if ecarts or any(p.defauts for p in piles) or not piles else 0
    if args.figer:
        if code or len(piles) != 2:
            print(f'GEL REFUSÉ : le passage n\'est pas vert, rien n\'est écrit dans {args.figer}')
            return code or 1
        import shutil
        d = Path(args.figer)
        if d.resolve() == REFERENCE.resolve():
            conserver_historique(d / cadre.nom_fige(SCENARIO), ARCHIVE_HISTORIQUE)
        if d.exists():
            shutil.rmtree(d)
        p = piles[0]
        cadre.ecrire_fige(d, SCENARIO, p.e, extra={
            'fx': fx[0], 'qc': qc_rust,
            'rovers': {mp: [len(p.rov[mp].recu), hashlib.sha256(bytes(p.rov[mp].recu)).hexdigest()] for mp in ('B1', 'B1T')}})
        cadre.signer_fige(d, f'make verif-hub-complet-figer RUST=…/target/debug/backoffice (--secondes {args.secondes})',
                          note='Pile Rust complète (backoffice, gnss-qc, gnss-transform, hub-host, rtkc-mcp) avec le '
                               'caster C23 : relevé masqué (API, fichiers du caster, MCP, rovers, tables stables), état '
                               'de la base, fichiers du caster après la création, taille et SHA-256 des octets reçus '
                               'par les deux rovers, contrôle qualité. Relu par make verif-hub-complet (--reference).')
        print(f'GEL : pile Rust figée dans {d}')
    return code


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument('--rust-dir', help='dossier des programmes Rust (target/debug)')
    g.add_argument('--reference', help='pile Rust figée (tests/reference-rust/verif-hub-complet)')
    g.add_argument('--c-seul', action='store_true', help='la pile C seule, jugée par ses propres contrôles')
    ap.add_argument('--figer', help='après un passage vert, écrit la pile Rust dans ce dossier')
    ap.add_argument('--c-dir', required=True, help='dossier des programmes C (build)')
    ap.add_argument('--caster', required=True, help="le vrai caster (caster C23 : scripts/caster-c23.sh donne son chemin)")
    ap.add_argument('--secondes', type=int, default=45, help='durée des flux poussés (45 : le tour de la minute tombe pendant le flux)')
    ap.add_argument('--temoin', action='store_true',
                    help='passage témoin : la pile Rust comparée à une seconde pile Rust (réglage des masques)')
    args = ap.parse_args()
    os.environ['BANC_DIR'] = os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif2')
    import banc
    import verif_cadre as cadre
    cadre.entrer_espace(__file__)
    args.caster = str(Path(args.caster).resolve())
    if args.reference:
        if args.temoin or args.figer:
            sys.exit('--reference : ni --temoin ni --figer')
        args.reference = cadre.charger_reference(Path(args.reference).resolve())
    if args.c_seul and (args.temoin or args.figer):
        sys.exit('--c-seul : ni --temoin ni --figer')
    if args.figer:
        if args.temoin:
            sys.exit('--figer : pas avec --temoin')
        args.figer = str(Path(args.figer).resolve())
    if args.temoin:
        PROGRAMMES['c'] = PROGRAMMES['rust']
        args.c_dir = args.rust_dir
    args.rust = str(Path(args.rust_dir).resolve() / 'backoffice') if args.rust_dir else None
    args.c = str(Path(args.c_dir).resolve() / PROGRAMMES['c']['backoffice'])
    args.poller = args.hubctl_rust = args.hubctl_c = None
    args.sans_poller = False
    pil = cadre.ouvrir(args, REGLES_BASES, conteneur=False)
    pil.rg_bases['tables_fond'] = list(pil.rg_bases['tables_fond']) + TABLES_HORLOGE
    # Écart voulu déclaré (jamais en silence : banc.instantane le dit à chaque passage) : le hub C
    # garde l'heure du dernier rechargement réussi du caster dans `settings`
    # (« caster:dernier_rechargement », commit c46d74640, réglages du caster, décision du
    # propriétaire du 16/12/2026 ; docs/hub-c/caster-reglages.md). Donnée propre au C, sans
    # pendant dans le Rust, qu'aucun paramètre de requête ne peut cacher (c'est une ligne de la base).
    voulus = dict(pil.rg_bases.get('ecarts_voulus', {}))
    voulus['settings'] = "key = 'caster:dernier_rechargement'"
    pil.rg_bases['ecarts_voulus'] = voulus
    code = 1
    try:
        code = jouer(pil, args, cadre, banc)
    finally:
        cadre.fermer(pil)
    return code


if __name__ == '__main__':
    sys.exit(main())
