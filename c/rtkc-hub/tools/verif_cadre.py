"""Cadre du pilote de vérification de bout en bout (tools/verif_integration.py) : lancement des
hubs dans l'espace réseau privé, client HTTP et HTTPS qui se présente depuis l'adresse d'un pair
d'essai, client Station du contrat 20 (d'après crates/station-core/src/pairing.rs), relevé de
chaque échange pour la comparaison Rust / C, et registre des vérifications des essais Rust.

Rien d'ici ne parle à une machine réelle : tout est sur la boucle locale d'un espace de noms réseau
jetable (`unshare -r -n -m -p`), où les adresses des pairs des essais sont posées sur `lo`.
"""
import base64
import hashlib
import hmac
import json
import os
import re
import secrets
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import banc

ICI = Path(__file__).resolve().parent
BUILD = ICI.parent / 'build'

# Adresses des pairs des essais Rust (documentation RFC 5737 / 3849, réseaux privés, tunnel
# WireGuard, passerelle Docker, frontal) : posées sur `lo` de l'espace privé, pour que le client
# du pilote se présente au hub depuis l'adresse même que l'essai Rust simule.
ADRESSES_V4 = ['203.0.113.7', '203.0.113.9', '192.168.1.20', '192.168.1.50', '192.168.1.64',
               '10.88.0.5', '10.88.0.7', '10.88.0.9', '10.88.0.254', '10.88.1.5',
               '172.17.0.1', '172.31.254.2']
ADRESSES_V6 = ['2001:db8::7']
# Réseaux Docker de l'essai F-01 (« 172.17.0.0/16,172.31.254.0/29 ») : routes directement reliées
# d'une paire veth, lues par le hub dans /proc/net/route quand /.dockerenv existe.
RESEAUX_DOCKER = [('mhd0', '172.17.0.2/16'), ('mhd1', '172.31.254.3/29')]


def env_decalage():
    """Essai de l'indépendance au jour (VERIF_DECALAGE, par exemple « +10d ») : variables qui
    décalent l'horloge murale d'un programme par libfaketime (banc.FAKETIME), le même décalage pour
    le pilote, PostgreSQL, les hubs, mh-poller, hubctl et mh-gnss. Vide hors de cet essai."""
    d = os.environ.get('VERIF_DECALAGE', '')
    if not d:
        return {}
    if not re.fullmatch(r'[+-]\d+[smhdy]?', d):
        sys.exit(f'VERIF_DECALAGE : « {d} » illisible (exemple : +10d)')
    return {'LD_PRELOAD': str(banc.FAKETIME), 'FAKETIME': d, 'FAKETIME_NO_CACHE': '1'}


def asan_decalage(options):
    """Options ASan d'un programme assaini lancé sous libfaketime (ASan veut être chargé le premier)."""
    return options + ':verify_asan_link_order=0' if env_decalage() else options


def entrer_espace(script):
    """Relance `script` (avec ses arguments) dans un espace de noms privé, s'il n'y est pas déjà :
    réseau jetable, montages et processus à part (tout meurt avec le pilote). « -r » : espace
    d'utilisateur, pour un utilisateur ordinaire (aucun droit demandé) ; lancé par root (machine de
    CI), les trois autres espaces suffisent."""
    if os.environ.get('VERIF_ESPACE') == '1':
        return
    droits = [] if os.geteuid() == 0 else ['-r']
    os.execvpe('unshare', ['unshare'] + droits + ['-n', '-m', '-p', '-f', '--kill-child', '--mount-proc', '--',
                           sys.executable, '-I', str(Path(script).resolve())] + sys.argv[1:],
               dict(os.environ, VERIF_ESPACE='1', **env_decalage()))


class Pilote:
    """Ce que partagent les essais d'un passage : banc préparé (PostgreSQL, base modèle migrée par
    mh-hubctl, voir banc.preparer), règles de comparaison, faux conteneur, valeurs tirées une fois
    pour les deux côtés (`ports`)."""


def ouvrir(args, regles_bases, conteneur=True, pairs=True):
    """Dans l'espace privé : réseau, banc neuf, règles. `args.rust` et `args.c` : les deux
    back-offices. `pairs` faux : aucune adresse de pair posée (127.0.0.1 seulement)."""
    import argparse
    pil = Pilote()
    pil.args = args
    pil.ipv6 = preparer_reseau(pairs)
    if banc.BANC_DIR.exists():
        shutil.rmtree(banc.BANC_DIR)
    banc.preparer(argparse.Namespace(rust=args.rust))
    pil.st = banc.etat()
    pil.dossier = banc.BANC_DIR
    pil.rg = banc.regles()
    pil.rg_bases = banc.regles_scenario(pil.rg, regles_bases)
    pil.poller = banc.poller_c(args)
    # Le démontage d'un pilote ne doit pas retirer le point de montage d'un autre.
    pil.conteneur = None
    if conteneur:
        dossier = Path(tempfile.mkdtemp(prefix='hubc-verif-', dir='/var/tmp'))
        pil.conteneur = preparer_conteneur(dossier)
    pil.n_essai = 0
    pil.ports = {}
    # Rejeu d'une référence figée : valeurs « du moment » du gel (verif_integration.VALEURS_DU_MOMENT),
    # tirées à nouveau pour le hub C et ramenées à celles du gel par Essai.equivalences.
    pil.gel = {}
    pg = subprocess.run([str(banc.PG_BIN / 'psql'), '--version'], capture_output=True).stdout.decode().strip()
    print(f'PostgreSQL : {pg} ; IPv6 : {"oui" if pil.ipv6 else "NON (pairs IPv6 non rejoués)"} ; '
          f'tâches de fond du hub C : {pil.poller or "aucune"}', flush=True)
    return pil


def fermer(pil):
    import argparse
    banc.arreter(argparse.Namespace())
    if pil.conteneur:
        # Faux conteneur : démonté (il ne vit de toute façon que dans cet espace), point de montage
        # retiré s'il est vide. Jamais de suppression récursive ici : ses dossiers sont ceux de la machine.
        subprocess.run(['umount', '-l', str(pil.conteneur)], capture_output=True)
        try:
            pil.conteneur.rmdir()
        except OSError:
            pass


def sh(*args, **kw):
    return subprocess.run(list(args), check=True, capture_output=True, timeout=60, **kw).stdout.decode()


def preparer_reseau(pairs=True):
    """Boucle locale, adresses des pairs, paire veth des réseaux Docker. Rend True si IPv6 est
    disponible (sinon les pairs IPv6 ne peuvent pas être rejoués : écart nommé par le pilote).
    `pairs` faux : boucle locale seule (127.0.0.1), pour un pilote qui n'emploie aucun pair."""
    sh('ip', 'link', 'set', 'lo', 'up')
    if not pairs:
        return False
    for a in ADRESSES_V4:
        sh('ip', 'addr', 'add', f'{a}/32', 'dev', 'lo')
    sh('ip', 'link', 'add', RESEAUX_DOCKER[0][0], 'type', 'veth', 'peer', 'name', RESEAUX_DOCKER[1][0])
    for nom, adr in RESEAUX_DOCKER:
        sh('ip', 'addr', 'add', adr, 'dev', nom)
        sh('ip', 'link', 'set', nom, 'up')
    try:
        for a in ADRESSES_V6:
            sh('ip', '-6', 'addr', 'add', f'{a}/128', 'dev', 'lo', 'nodad')
        with socket.socket(socket.AF_INET6) as s:
            s.bind(('::1', 0))
        return True
    except (subprocess.CalledProcessError, OSError):
        return False


def preparer_conteneur(dossier):
    """Faux conteneur Docker pour F-01 : une racine en mémoire dont chaque dossier est celui de la
    machine (montage lié), plus un fichier /.dockerenv. Le hub qui y est lancé (chroot) voit les
    mêmes fichiers, le même réseau, et se croit dans un conteneur (garde::docker_networks)."""
    dossier.mkdir(parents=True, exist_ok=True)
    sh('mount', '-t', 'tmpfs', 'tmpfs', str(dossier))
    for d in sorted(Path('/').iterdir()):
        cible = dossier / d.name
        if d.is_symlink():
            cible.symlink_to(os.readlink(d))
        elif d.is_dir():
            cible.mkdir()
            sh('mount', '--rbind', str(d), str(cible))
    (dossier / '.dockerenv').write_text('')
    return dossier


# ----------------------------------------------------------------------------- HTTP

class Reponse:
    def __init__(self, brut, cert=None):
        self.statut = brut['statut']
        self.entetes = brut['entetes']
        self.corps = brut['corps']
        self.erreur = brut.get('erreur')
        self.cert = cert
        self.brut = brut
        try:
            self.j = json.loads(self.corps) if self.corps else None
        except ValueError:
            self.j = None

    def h(self, nom):
        """Première valeur d'un en-tête (None s'il est absent), comme `headers().get(nom)`."""
        for k, v in self.entetes:
            if k == nom:
                return v
        return None

    def hs(self, nom):
        return [v for k, v in self.entetes if k == nom]

    def g(self, *chemin):
        """`v["a"]["b"]` de serde_json : None dès qu'une étape manque (jamais d'exception)."""
        v = self.j
        for c in chemin:
            if isinstance(v, dict):
                v = v.get(c)
            elif isinstance(v, list) and isinstance(c, int) and c < len(v):
                v = v[c]
            else:
                return None
        return v


def requete(port, octets, *, hote='127.0.0.1', source=None, tls=None, delai=30):
    """Une requête sur une connexion neuve, depuis l'adresse `source`. `tls` : None (en clair),
    chemin d'une AC (certificat et adresse vérifiés comme le fait la Station), False (certificat
    relevé sans vérification : premier contact de l'appairage)."""
    fam = socket.AF_INET6 if ':' in hote else socket.AF_INET
    s0 = socket.socket(fam, socket.SOCK_STREAM)
    s0.settimeout(delai)
    cert = None
    try:
        if source:
            s0.bind((source, 0))
        s0.connect((hote, port))
        s = s0
        if tls is not None:
            if tls is False:
                ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
                ctx.check_hostname = False
                ctx.verify_mode = ssl.CERT_NONE
            else:
                ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
                ctx.load_verify_locations(cafile=str(tls))
            ctx.minimum_version = ssl.TLSVersion.TLSv1_2
            s = ctx.wrap_socket(s0, server_hostname=hote)
            cert = s.getpeercert(binary_form=True)
        s.sendall(octets)
        r = banc.lire_reponse(s, delai, octets.startswith(b'HEAD '))
        return Reponse(r, cert)
    except ssl.SSLCertVerificationError as e:
        return Reponse({'statut': 0, 'entetes': [], 'corps': b'',
                        'erreur': f'certificat refusé : {e.verify_message}'}, cert)
    except (OSError, ssl.SSLError) as e:
        return Reponse({'statut': 0, 'entetes': [], 'corps': b'', 'erreur': f'réseau : {e}'}, cert)
    finally:
        try:
            s0.close()
        except OSError:
            pass


def b64u(b):
    return base64.urlsafe_b64encode(b).rstrip(b'=').decode()


def jeton_jwt(secret, sub, nom, role, heures):
    """auth::issue_token : HS256, revendications sub, name, role, exp (pas de `gen`)."""
    tete = b64u(json.dumps({'typ': 'JWT', 'alg': 'HS256'}, separators=(',', ':')).encode())
    corps = b64u(json.dumps({'sub': sub, 'name': nom, 'role': role, 'exp': int(time.time()) + heures * 3600},
                            separators=(',', ':')).encode())
    sig = hmac.new(secret.encode(), f'{tete}.{corps}'.encode(), hashlib.sha256).digest()
    return f'{tete}.{corps}.{b64u(sig)}'


def json_serde(v):
    """Texte que serde_json produit pour une valeur `json!` (clés triées, sans blancs)."""
    return json.dumps(v, ensure_ascii=False, separators=(',', ':'), sort_keys=True)


# ----------------------------------------------------------------------------- normalisation

# Valeurs tirées au hasard ou lues à l'horloge par chaque hub, reconnues à leur FORME (la clé et la
# présence restent comparées). Chaque motif est étroit : il ne masque rien d'autre.
MOTIFS_VALEURS = [
    (re.compile(r'pr1\.[A-Za-z0-9]{12}'), 'pr1.<id>'),
    (re.compile(r'st1\.[A-Za-z0-9]{12}\.[A-Za-z0-9]{32}'), '<jeton st1>'),
    (re.compile(r'rv1\.[A-Za-z0-9]{12}\.[A-Za-z0-9]{32}'), '<jeton rv1>'),
    (re.compile(r'^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(\.\d+)?(Z|[+-]\d\d:\d\d)$'), '<horodatage>'),
    (re.compile(r'^-----BEGIN CERTIFICATE-----[A-Za-z0-9+/=\r\n]+-----END CERTIFICATE-----\s*$'), '<certificat PEM>'),
    (re.compile(r'^eyJ[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+$'), '<jeton JWT>'),
]
# Valeurs masquées par CLÉ, seulement si elles ont la forme attendue (sinon elles sont comparées).
MOTIFS_CLES = {
    'code': re.compile(r'^[0-9A-HJKMNP-TV-Z]{4}-[0-9A-HJKMNP-TV-Z]{4}$'),      # code d'appairage
    'hub_nonce': re.compile(r'^[A-Za-z0-9+/]{22}==$'),                         # 16 octets tirés
    'token_id': re.compile(r'^[A-Za-z0-9]{12}$'),
    'source_password': re.compile(r'^[A-Za-z0-9]{16,64}$'),
    'ca_fingerprint_sha256': re.compile(r'^([0-9A-F]{2}:){31}[0-9A-F]{2}$'),
    'update_signing_key': re.compile(r'^ed25519:[A-Za-z0-9+/]{43}=$'),
    'station_pub': re.compile(r'^ed25519:[A-Za-z0-9+/]{43}=$'),               # clé tirée par le pilote
    'commit': re.compile(r'^[0-9a-f]{64}$'),                                   # engagement du pilote
    'station_nonce': re.compile(r'^[A-Za-z0-9+/]{22}==$'),
    'request_id': re.compile(r'^[A-Za-z0-9]{26}$'),
    'hub_instance_id': re.compile(r'^[0-9a-f-]{36}$'),
    'id': re.compile(r'^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$|^[A-Za-z0-9]{16}$'),
}


def masquer_valeurs(v, cle=None, cles_en_plus=()):
    if cle in cles_en_plus and isinstance(v, dict):
        # Objet entier tenu par une clé masquée (heures de réception par type…) : ses clés restent
        # comparées, ses valeurs sont masquées.
        return {k: f'<{cle}>' for k in v}
    if isinstance(v, dict):
        return {k: masquer_valeurs(x, k, cles_en_plus) for k, x in v.items()}
    if isinstance(v, list):
        return [masquer_valeurs(x, cle, cles_en_plus) for x in v]
    if cle in cles_en_plus and v is not None:
        return f'<{cle}>'
    if isinstance(v, str):
        m = MOTIFS_CLES.get(cle)
        if m and m.match(v):
            return f'<{cle}>'
        for motif, rempl in MOTIFS_VALEURS:
            v = motif.sub(rempl, v)
    return v


def normaliser(r, rg, masques=()):
    """Réponse réduite à ce qui se compare entre les deux hubs : code, en-têtes utiles (règles du
    banc), corps (JSON comme donnée, valeurs volatiles masquées par forme ; texte comparé octet
    pour octet quand rien n'y est masqué)."""
    n = banc.normaliser_reponse(r.brut, {}, {}, dict(rg, json_masques=[]))
    if r.erreur:
        # Échec avant toute réponse : seule sa nature se compare (le texte porte un numéro de port).
        n['erreur'] = r.erreur.split(' : ')[0] if r.erreur.startswith('réseau') else r.erreur
    for k in masques:
        # En-tête lu à l'horloge (retry-after…) : sa présence reste comparée.
        if k in n['entetes']:
            n['entetes'][k] = [f'<{k}>'] * len(n['entetes'][k])
    avant = n['corps']
    apres = masquer_valeurs(avant, cles_en_plus=set(masques))
    if apres != avant:
        n.pop('texte', None)
    n['corps'] = apres
    return n


# ----------------------------------------------------------------------------- hubs

class Hub:
    """Un hub (Rust ou C) lancé pour un essai, sur sa copie de la base modèle."""

    def __init__(self, nom, cote, binaire, env, racine, db, port, port_tls, hote_tls, conteneur=None):
        self.nom, self.cote, self.racine, self.db = nom, cote, racine, db
        self.port, self.port_tls, self.hote_tls = port, port_tls, hote_tls
        self.env = {k: v for k, v in env.items() if v is not None}
        self.binaire = binaire
        self.ca = racine / 'tls' / 'ca.pem'
        self.sans_base = False
        self.journal = (racine / f'{nom}.log').open('ab')
        avant = None
        if conteneur:
            def avant():
                os.chroot(conteneur)
                os.chdir(racine)
        self.p = subprocess.Popen([str(binaire)], env=self.env, cwd=racine, stdout=self.journal,
                                  stderr=subprocess.STDOUT, preexec_fn=avant)

    def attendre(self, delai=90):
        fin = time.time() + delai
        pret = False
        while time.time() < fin:
            if self.p.poll() is not None:
                return False
            if not pret:
                r = requete(self.port, b'GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n', delai=5)
                pret = bool(r.statut)
            if pret and self.port_tls:
                # HTTPS des stations : prêt quand la poignée de main aboutit (certificat émis).
                r = requete(self.port_tls, b'GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n',
                            hote='::1' if self.hote_tls == '[::]' else '127.0.0.1', tls=False, delai=5)
                if r.statut:
                    return True
            elif pret:
                return True
            time.sleep(0.1)
        return False

    def arreter(self):
        if self.p.poll() is None:
            self.p.send_signal(signal.SIGTERM)
            try:
                # Un hub à qui on demande l'arrêt laisse finir les requêtes en cours : une Station ou
                # un rover en lecture longue le retient jusqu'à l'échéance de son attente (60 s au
                # plus), dans le Rust comme dans le C (mesuré : 27 s des deux côtés pour 30 s d'attente).
                self.p.wait(timeout=75)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait(timeout=5)
        if not self.journal.closed:
            self.journal.close()
        return self.p.returncode

    def texte_journal(self):
        return Path(self.journal.name).read_text(errors='replace')


class Abandon(Exception):
    """Refus décidé par le client Station (texte de station-core) ; `http` : code du hub s'il y
    en a un (429 : `HubBusy` de station-core)."""

    def __init__(self, message, http=None):
        super().__init__(message)
        self.http = http


class Essai:
    """Un essai Rust rejoué d'un côté (« rust » ou « c »). Garde le relevé des échanges (comparé
    ensuite entre les deux côtés) et le résultat de chaque vérification de l'essai Rust."""

    def __init__(self, pilote, cote, fichier, fonction):
        self.pil, self.cote, self.fichier, self.fonction = pilote, cote, fichier, fonction
        self.st = pilote.st
        self.releve = []      # [(nom, valeur normalisée)] : comparé position par position
        self.verifs = []      # [(clé Rust, réussi, ce qui est vérifié, détail)]
        self.hubs = []
        self.bases = {}       # nom du hub -> instantané de sa base
        self.defauts = []     # défauts propres à ce côté (arrêt non propre, assainisseurs…)
        self.bases_figees = set()  # bases déjà relevées par figer_bases
        # {texte du rejeu: texte du gel} : valeurs exactes que l'essai a tirées à nouveau au rejeu d'une
        # référence figée (instant de télémétrie…), et ce qui en découle exactement (empreinte du corps
        # envoyé) ; remplacées dans le relevé et les bases du hub C avant la comparaison (CoteRelu).
        self.equivalences = {}
        self.n_hub = 0
        self.racine = pilote.dossier / 'essais' / f'{fichier}-{fonction}'[:120] / cote
        if self.racine.exists():
            shutil.rmtree(self.racine)
        self.racine.mkdir(parents=True)

    # ---- vérifications

    def cle(self, k):
        return f'{self.fichier}::{self.fonction}{k}' if k.startswith('#') else f'{self.fichier}::{k}'

    def v(self, k, ok, quoi, detail=''):
        """Vérification `k` de l'essai Rust (« #3 » : 3e de la fonction ; « token#1 » : d'une
        fonction d'aide du même fichier). Un échec n'arrête pas l'essai."""
        self.verifs.append((self.cle(k), bool(ok), quoi, '' if ok else str(detail)[:600]))
        return bool(ok)

    def note(self, nom, valeur):
        """Valeur relevée hors HTTP (code de sortie d'une commande, lecture de la base) : comparée
        entre les deux côtés comme une réponse."""
        self.releve.append((nom, valeur))

    # ---- hubs

    def hub_c(self):
        """Vrai si le hub de ce côté est le hub C : côté « c », ou les deux côtés quand le pilote
        compare deux chaînes qui ne diffèrent que hors du hub (`args.hub_c_partout`, sortie du Rust)."""
        return self.cote == 'c' or getattr(self.pil.args, 'hub_c_partout', False)

    def binaire(self):
        return Path(self.pil.args.c if self.hub_c() else self.pil.args.rust).resolve()

    def _env(self, db, rc, port, bind, tls, port_tls, extra):
        env = banc.env_hub(self.st, db, port, rc)
        env['HUB_BIND'] = f'{bind}:{port}'
        if tls:
            env['HUB_TLS_BIND'] = f'{tls}:{port_tls}'
        if self.hub_c() and self.pil.poller:
            # Tâches de fond du hub C : mh-poller, lancé par mh-backoffice (comme au banc).
            env['MH_POLLER'] = str(self.pil.poller)
        if env_decalage():
            env.update(env_decalage())
            env['ASAN_OPTIONS'] = asan_decalage(env.get('ASAN_OPTIONS', ''))
        # « {port} », « {port_tls} » : ports tirés pour ce hub (adresse annoncée…).
        env.update({k: v.format(port=port, port_tls=port_tls) if isinstance(v, str) else v
                    for k, v in (extra or {}).items()})
        return env

    def hub(self, nom='hub', *, env=None, tls=None, bind='127.0.0.1', sans_base=False, conteneur=False,
            sql=(), doit_demarrer=True):
        """Lance un hub de ce côté sur une copie neuve de la base modèle. `tls` : adresse d'écoute
        de l'HTTPS des stations (« 127.0.0.1 », « 0.0.0.0 », « [::] ») ; `sans_base` : droits du
        rôle du hub retirés après le démarrage (essais Rust « sans base ») ; `conteneur` : lancé
        dans le faux conteneur Docker ; `sql` : posé dans la base avant le démarrage."""
        self.n_hub += 1
        db = f'v{self.pil.n_essai}_{self.cote}_{self.n_hub}'
        banc.psql(self.st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
        banc.psql(self.st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
        banc.COMPTES_VUS.pop(db, None)
        for q in sql:
            banc.psql(self.st, db, q)
        rc = self.racine / nom
        rc.mkdir(parents=True, exist_ok=True)
        port, port_tls = banc.port_libre(), banc.port_libre() if tls else None
        h = Hub(nom, self.cote, self.binaire(), self._env(db, rc, port, bind, tls, port_tls, env), rc, db,
                port, port_tls, tls, self.pil.conteneur if conteneur else None)
        self.hubs.append(h)
        pret = h.attendre()
        if doit_demarrer and not pret:
            raise RuntimeError(f'hub {self.cote}/{nom} non démarré (voir {h.journal.name})')
        if pret and sans_base:
            self.couper_base(h)
        elif pret:
            self.attendre_fond(h, 0)
            self.attendre_caster_down(h)
        return h

    # Avis d'échéance des jetons de station (`notify_expiring_tokens` du Rust, `mh_rover_hourly` de
    # mh-poller) : premier tour de la boucle de fond au démarrage, puis toutes les heures. Le hub
    # répond en HTTP avant d'avoir fini ce premier tour (hub Rust en debug sur la CI) : sans attente,
    # un jeton créé par l'essai juste après le démarrage est avisé par un hub et pas par l'autre,
    # selon la vitesse de chacun. On attend donc ce premier tour, compté par pg_stat_statements.
    AVIS_JETONS = "UPDATE station_tokens SET rotation_notified_at = now()%revoked_at IS NULL%"

    def passes_fond(self, h):
        if self.hub_c() and not self.pil.poller:
            return None
        n = banc.psql(self.st, 'postgres',
                      "SELECT coalesce(sum(s.calls), 0) FROM pg_stat_statements s "
                      "JOIN pg_database d ON d.oid = s.dbid "
                      f"WHERE d.datname = '{h.db}' AND s.query LIKE '{self.AVIS_JETONS}'").strip()
        return int(n or 0)

    def attendre_fond(self, h, avant):
        """Attend que le hub `h` ait fait un tour de fond de plus que `avant` (avis d'échéance)."""
        if self.passes_fond(h) is None:
            return
        t0 = time.monotonic()
        while self.passes_fond(h) <= avant:
            if time.monotonic() - t0 > 60:
                raise RuntimeError(f'hub {self.cote}/{h.nom} : premier tour des tâches de fond absent '
                                   f'après 60 s (voir {h.journal.name})')
            time.sleep(0.1)

    # Alerte `caster:down` (poller.rs `poll_sessions`, poller.c `mh_poll_sessions`) : levée au 2ᵉ
    # échec de la collecte des sessions, qui passe toutes les 5 s depuis le démarrage de chaque hub.
    # Ici le caster est un port fermé : chaque hub la lève environ 5 s après son démarrage. Un essai
    # qui dure à peu près ce temps-là relevait la base d'un hub avant ce 2ᵉ passage et celle de
    # l'autre après, selon la vitesse de chacun (hub Rust en debug, journaux du rover tirés pendant
    # l'essai Rust) : écart « caster:down seulement côté Rust » de temps en temps. On attend donc
    # qu'elle soit levée, comme le banc le fait avant la première requête d'un scénario sans faux
    # caster (banc.py `synchroniser_fond`) : l'alerte reste comparée, à un état de fond établi.
    def attendre_caster_down(self, h):
        if h.env.get('CASTER_ADM_PORT') != str(self.st['port_ferme']):
            return  # vrai caster (verif_hub_complet…) : pas d'alerte attendue
        if self.cote == 'c' and not self.pil.poller:
            return  # hub C sans mh-poller : aucune collecte
        t0 = time.monotonic()
        while not int(banc.psql(self.st, h.db, "SELECT count(*) FROM alerts WHERE key = 'caster:down' "
                                "AND resolved_at IS NULL").strip() or 0):
            if time.monotonic() - t0 > 30:
                raise RuntimeError(f'hub {self.cote}/{h.nom} : caster injoignable, alerte « caster:down » '
                                   f'absente après 30 s (voir {h.journal.name})')
            time.sleep(0.1)

    def relancer(self, h, env=None):
        """Arrête `h` et le relance sur le même dossier et la même base, avec `env` en plus
        (renouvellement du certificat serveur par la même AC)."""
        avant = self.passes_fond(h)
        code = h.arreter()
        self._controle_arret(h, code)
        e = dict(h.env)
        e.update(env or {})
        n = Hub(h.nom, self.cote, h.binaire, e, h.racine, h.db, h.port, h.port_tls, h.hote_tls)
        self.hubs[self.hubs.index(h)] = n
        if not n.attendre():
            raise RuntimeError(f'hub {self.cote}/{h.nom} non relancé (voir {n.journal.name})')
        if avant is not None:
            self.attendre_fond(n, avant)
        return n

    def couper_base(self, h):
        """Essais Rust « sans base de données » : le hub réel exige une base pour démarrer ; ses
        droits lui sont retirés ensuite, toute requête SQL échoue aussitôt (connexions gardées :
        les couper ferait attendre le Rust 10 s par requête, db.rs `acquire_timeout`)."""
        for q in ('REVOKE ALL ON ALL TABLES IN SCHEMA public FROM hub',
                  'REVOKE ALL ON ALL SEQUENCES IN SCHEMA public FROM hub',
                  'REVOKE ALL ON ALL FUNCTIONS IN SCHEMA public FROM hub'):
            banc.psql(self.st, h.db, q)
        h.sans_base = True

    def sql(self, h, q):
        return banc.psql(self.st, h.db, q).rstrip('\n')

    def rust(self):
        """Vrai si le hub de ce côté est le programme Rust (aussi quand le Rust est comparé à
        lui-même)."""
        return banc.ecrit_par_le_rust(self.pil.args, 0 if self.cote == 'rust' else 1)

    def d4(self, h, message):
        """Message d'une alerte tel qu'il se compare entre les deux hubs : celui du Rust est
        réécrit selon l'écart voulu D4 (banc/d4.py : adresse abrégée, numéro de compte), celui du
        C est rendu tel quel. Égalité stricte ensuite."""
        return banc.regle_d4(self.st, h.db).message(message) if self.rust() and message else message

    def scalaire(self, h, q):
        return int(self.sql(h, q))

    def jeton_admin(self, sub=0, nom='essai', role='admin', heures=1):
        return jeton_jwt(self.st['jwt_secret'], sub, nom, role, heures)

    def hubctl(self, h, *args):
        """hubctl du même côté (Rust : à côté du back-office ; C : mh-hubctl), dans
        l'environnement du hub `h`. Rend (code, stdout, stderr)."""
        b = banc.binaire_hubctl(self.pil.args, self.cote)
        p = subprocess.run([str(b)] + list(args), env=h.env, cwd=h.racine, capture_output=True, timeout=120)
        return p.returncode, p.stdout.decode(errors='replace'), p.stderr.decode(errors='replace')

    # ---- HTTP

    def http(self, h, methode, chemin, *, tls=False, ca=None, pair=None, hote=None, entetes=None, json=None,
             corps=None, jeton=None, nom=None, masques=(), port=None, delai=30, relever=True):
        """Requête au hub `h`. `tls` : par l'HTTPS des stations, certificat vérifié avec l'AC de
        ce hub (ou `ca` : autre AC, False : sans vérification) ; `pair` : adresse d'où le client
        se présente ; `jeton` : `Authorization: Bearer`."""
        if hote is None:
            hote = '::1' if pair and ':' in pair else '127.0.0.1'
        if port is None:
            port = h.port_tls if tls else h.port
        nom_hote = f'[{hote}]' if ':' in hote else hote
        tete = [('Host', f'{nom_hote}:{port}'), ('Accept', '*/*')]
        octets = b''
        if json is not None:
            octets = json_serde(json).encode()
            tete.append(('Content-Type', 'application/json'))
        elif corps is not None:
            octets = corps if isinstance(corps, bytes) else corps.encode()
        if jeton:
            tete.append(('Authorization', f'Bearer {jeton}'))
        for k, val in (entetes or {}).items():
            tete = [(a, b) for a, b in tete if a.lower() != k.lower()]
            if val is not None:
                tete.append((k, val))
        if octets or methode in ('POST', 'PUT', 'PATCH'):
            tete.append(('Content-Length', str(len(octets))))
        brut = (f'{methode} {chemin} HTTP/1.1\r\n' + ''.join(f'{k}: {val}\r\n' for k, val in tete)).encode() + b'\r\n' + octets
        mode = None
        if tls:
            mode = h.ca if ca is None else ca
        r = requete(port, brut, hote=hote, source=pair, tls=mode, delai=delai)
        if relever:
            ou = f' depuis {pair}' if pair else ''
            libelle = nom or f'{methode} {masquer_valeurs(chemin)}{" (HTTPS)" if tls else ""}{ou}'
            n = normaliser(r, self.pil.rg, masques)
            # Contrat 08 : le hub C doit annoncer exactement la liste attendue, même en
            # l'absence de fenêtre QC. Seul l'ajout documenté est ensuite retiré du relevé.
            if not self.rust() and methode == 'GET' and chemin == '/api/v1/meta' and r.statut == 200:
                if r.g('station_features') != ['ssr_mode', 'recording']:
                    self.defauts.append('fonctions annoncées dans /meta différentes du contrat')
                elif len(banc.ecart_c_elements(n, {'methode': methode, 'chemin': chemin}, self.pil.rg)) != 1:
                    self.defauts.append('annonce de l’enregistrement non déclarée dans ecarts_c.json')
            if self.rust() and h.db:
                try:
                    banc.noter_comptes(h.db, banc.json.loads(r.brut['corps']))
                except (ValueError, TypeError, KeyError):
                    pass
                banc.reponse_d4(self.st, h.db, n)
            self.releve.append((libelle, n))
        return r

    # ---- fin d'essai

    def _controle_arret(self, h, code):
        if code is None:
            return
        if h.cote == 'c':
            texte = h.texte_journal()
            if code != 0:
                self.defauts.append(f'hub C « {h.nom} » : arrêt avec le code {code} (voir {h.journal.name})')
            for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                if motif in texte:
                    self.defauts.append(f'hub C « {h.nom} » : rapport « {motif} » dans {h.journal.name}')

    def figer_bases(self):
        """Relève dès maintenant l'état des bases, hubs encore en marche : `terminer` ne les relira
        pas. Sert quand deux piles doivent être relevées au même instant, avant tout arrêt (une
        tâche de fond qui passe pendant l'arrêt de l'autre pile ferait un écart d'horloge)."""
        rg = self.pil.rg_bases
        for h in self.hubs:
            if h.db and h.nom not in self.bases:
                self.bases[h.nom] = banc.instantane(self.st, h.db, rg, set(rg['tables_fond']), rust=self.rust(), defauts=self.defauts)
                self.bases_figees.add(h.nom)

    def terminer(self):
        rg = self.pil.rg_bases
        for h in self.hubs:
            if h.nom in self.bases_figees:
                continue
            if h.p.poll() is None or h.db:
                try:
                    self.bases[h.nom] = banc.instantane(self.st, h.db, rg, set(rg['tables_fond']), rust=self.rust(), defauts=self.defauts)
                except RuntimeError as e:
                    self.defauts.append(f'base de « {h.nom} » illisible : {e}')
        for h in self.hubs:
            vivant = h.p.poll() is None
            code = h.arreter()
            if vivant:
                self._controle_arret(h, code)
            try:
                banc.psql(self.st, 'postgres', f'DROP DATABASE IF EXISTS {h.db} WITH (FORCE)')
            except RuntimeError:
                pass


# ----------------------------------------------------------------------------- références figées

# Sortie du Rust, étape 4 (décision du propriétaire du 16/12/2026 : « fige les résultats du Rust et
# supprime-le ») : le côté Rust de chaque essai (relevé des échanges, état des bases, vérifications)
# est écrit une dernière fois dans tests/reference-rust/<preuve>/ (--figer, avec le hub Rust), puis
# relu à la place du hub Rust (--reference). Le côté C est alors comparé à la référence exactement
# comme au hub Rust vivant, après le même passage par JSON.

def en_json(v):
    """La valeur telle qu'elle est relue d'une référence figée (listes au lieu de tuples…) ; une
    valeur que JSON ne sait pas écrire arrête le gel au lieu d'être perdue."""
    def refus(x):
        raise TypeError(f'valeur non JSON dans un relevé : {type(x).__name__}')
    return json.loads(json.dumps(v, ensure_ascii=False, default=refus))


def nom_fige(nom):
    return re.sub(r'[^A-Za-z0-9_.-]', '_', nom)[:150] + '.json'


class CoteFige:
    """Le côté Rust d'un essai, relu d'une référence figée : mêmes champs qu'un Essai."""
    cote = 'rust'

    def __init__(self, d):
        self.releve = d['releve']
        self.bases = d['bases']
        self.verifs = [tuple(v) for v in d['verifs']]
        self.defauts = list(d.get('defauts', []))
        self.extra = d.get('extra', {})


def ramener(v, equiv):
    """`v` (valeur JSON) où chaque texte de `equiv` est remplacé par son équivalent du gel."""
    if isinstance(v, str):
        for de, vers in equiv.items():
            v = v.replace(de, vers)
        return v
    if isinstance(v, list):
        return [ramener(x, equiv) for x in v]
    if isinstance(v, dict):
        return {ramener(k, equiv): ramener(x, equiv) for k, x in v.items()}
    return v


class CoteRelu:
    """Le côté C d'un essai, passé par JSON comme la référence, pour la comparaison ; les valeurs
    tirées à nouveau au rejeu (Essai.equivalences) y sont ramenées à celles du gel."""

    def __init__(self, e):
        eq = getattr(e, 'equivalences', {})
        self.releve, self.bases = ramener(en_json(e.releve), eq), ramener(en_json(e.bases), eq)


def ecrire_fige(dossier, nom, e, extra=None):
    """Écrit le côté Rust `e` d'un essai dans `dossier` (un fichier JSON par essai)."""
    d = {'essai': nom, 'releve': en_json(e.releve), 'bases': en_json(e.bases), 'verifs': en_json(e.verifs),
         'defauts': list(e.defauts), 'extra': en_json(extra or {})}
    Path(dossier).mkdir(parents=True, exist_ok=True)
    (Path(dossier) / nom_fige(nom)).write_text(json.dumps(d, ensure_ascii=False, indent=0, sort_keys=True) + '\n',
                                                 encoding='utf-8')


def lire_fige(dossier, nom):
    """Le côté Rust figé de l'essai `nom` (CoteFige), ou None s'il n'a pas été figé."""
    f = Path(dossier) / nom_fige(nom)
    if not f.exists():
        return None
    return CoteFige(json.loads(f.read_text(encoding='utf-8')))


def charger_reference(dossier):
    """Vérifie le jeu figé (sommes du LISEZ-MOI, tools/reference_rust.py) avant toute lecture."""
    sys.path.insert(0, str(ICI))
    import reference_rust
    return reference_rust.charger(dossier)


def commit_du_rust():
    """Commit du dépôt au moment du gel ; refuse un gel fait avec des sources Rust modifiées."""
    racine = ICI.parents[2]
    sale = subprocess.run(['git', 'status', '--porcelain', '--', 'crates', 'Cargo.toml', 'Cargo.lock'],
                          cwd=racine, capture_output=True, text=True).stdout.strip()
    if sale:
        raise SystemExit(f'gel refusé : sources Rust modifiées dans la copie de travail :\n{sale}')
    return subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=racine, capture_output=True, text=True).stdout.strip()


def signer_fige(dossier, commande, note=''):
    """LISEZ-MOI du jeu figé : commande, commit, date, sommes SHA-256 (tools/reference_rust.py)."""
    sys.path.insert(0, str(ICI))
    import reference_rust
    reference_rust.lisez_moi(dossier, commande, commit_du_rust(), note=note)


# ----------------------------------------------------------------------------- client Station

ALPHABET = '0123456789ABCDEFGHJKMNPQRSTVWXYZ'


def empreinte_ac(ca_pem):
    der = base64.b64decode(''.join(l for l in ca_pem.strip().splitlines() if not l.startswith('-----')))
    return hashlib.sha256(der).hexdigest()


def code_appairage(ca_pem, station_pub, station_nonce, hub_nonce):
    """Code du § 20.2 (formule de `code_independant` des essais Rust, réécrite ici)."""
    d = hashlib.sha256(f'rtkc-pairing-v1\n{empreinte_ac(ca_pem)}\n{station_pub}\n{station_nonce}\n{hub_nonce}'
                       .encode()).digest()
    n = int.from_bytes(d[:5], 'big')
    s = ''.join(ALPHABET[(n >> (35 - 5 * i)) & 31] for i in range(8))
    return f'{s[:4]}-{s[4:]}'


def verifier_feuille(cert_der, ca_pem, hote):
    """Ce que fait la Station à l'ouverture (pairing.rs) : le certificat servi est signé par l'AC
    annoncée, valable maintenant, et porte l'adresse contactée."""
    import datetime
    import ipaddress
    from cryptography import x509
    from cryptography.hazmat.primitives.asymmetric import ec
    feuille = x509.load_der_x509_certificate(cert_der)
    ac = x509.load_pem_x509_certificate(ca_pem.encode())
    try:
        ac.public_key().verify(feuille.signature, feuille.tbs_certificate_bytes,
                               ec.ECDSA(feuille.signature_hash_algorithm))
    except Exception:
        return False
    # (not_valid_before : heure UTC sans fuseau, lisible par toutes les versions de cryptography)
    m = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
    if not (feuille.not_valid_before <= m <= feuille.not_valid_after):
        return False
    try:
        san = feuille.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
    except x509.ExtensionNotFound:
        return False
    return ipaddress.ip_address(hote) in san.get_values_for_type(x509.IPAddress)


class Brute:
    """Station « nue » des essais Rust (`Brute`) : clé Ed25519 et aléa tirés, requêtes du contrat
    20 écrites à la main (ouverture, requêtes signées, âge de l'horodatage choisi)."""

    def __init__(self, e, h):
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        from cryptography.hazmat.primitives import serialization
        self.e, self.h = e, h
        self.cle = Ed25519PrivateKey.generate()
        pub = self.cle.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        self.public = 'ed25519:' + base64.b64encode(pub).decode()
        self.alea = secrets.token_bytes(16)

    @staticmethod
    def autre_cle():
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        return Ed25519PrivateKey.generate()

    def corps_ouverture(self, extra=None):
        corps = {'station_pub': self.public, 'commit': hashlib.sha256(self.alea).hexdigest()}
        corps.update(extra or {})
        return corps

    def ouvrir(self, extra=None, ca=None, nom=None):
        return self.e.http(self.h, 'POST', '/api/v1/pairing', tls=True, ca=ca, json=self.corps_ouverture(extra),
                           masques=('station_pub', 'commit'), nom=nom)

    def corps_revelation(self):
        return {'station_nonce': base64.b64encode(self.alea).decode()}

    def signee(self, cle, methode, chemin, corps=None, age_s=0, nom=None):
        """Requête signée (§ 20.4) : « rtkc-pairing-v1 MÉTHODE CHEMIN T SHA256(corps) »."""
        octets = json_serde(corps).encode() if corps is not None else b''
        t = int(time.time()) - age_s
        msg = f'rtkc-pairing-v1 {methode} {chemin} {t} {hashlib.sha256(octets).hexdigest()}'
        sig = base64.b64encode(cle.sign(msg.encode())).decode()
        return self.e.http(self.h, methode, chemin, tls=True, corps=octets, nom=nom,
                           entetes={'X-Pairing-Time': str(t), 'X-Pairing-Signature': sig,
                                    'Content-Type': 'application/json'})


class Session(Brute):
    """Client d'appairage de la Station (`station_core::pairing::Session`), avec les mêmes
    contrôles et les mêmes refus : AC annoncée cohérente, certificat servi signé par elle pour
    l'adresse contactée, identifiant bien formé, code recalculé égal à celui du hub."""

    def __init__(self, e, h, nom, extra=None):
        super().__init__(e, h)
        corps = {'name': nom[:64]}
        for k, val in (extra or {}).items():
            if k in ('lat', 'lon', 'receivers', 'mountpoints', 'pipelines'):
                corps[k] = val
        r = self.ouvrir(corps, ca=False)
        if r.statut == 0:
            raise Abandon(f'hub injoignable ({r.erreur})')
        if r.statut == 429:
            raise Abandon('trop de demandes en attente sur le hub : attendre quelques minutes ou les '
                          'faire refuser par l\'opérateur', 429)
        if not 200 <= r.statut < 300:
            raise Abandon(f'appairage refusé (HTTP {r.statut})', r.statut)
        ouvert = r.j or {}
        self.ca_pem = self._texte(ouvert, 'ca_pem')
        annoncee = self._texte(ouvert, 'ca_fingerprint_sha256').replace(':', '').lower()
        if empreinte_ac(self.ca_pem) != annoncee:
            raise Abandon("empreinte de l'AC incohérente")
        if not verifier_feuille(r.cert, self.ca_pem, '127.0.0.1'):
            raise Abandon('le certificat du hub ne correspond pas à son AC ou à son adresse')
        self.id = self._texte(ouvert, 'id')
        if not self.id.startswith('pr1.') or len(self.id) > 64 or not re.fullmatch(r'[A-Za-z0-9._-]+', self.id):
            raise Abandon('identifiant de demande invalide')
        self.chemin = f'/api/v1/pairing/{self.id}'
        self.hub_nonce = self._texte(ouvert, 'hub_nonce')
        self.code = code_appairage(self.ca_pem, self.public, base64.b64encode(self.alea).decode(), self.hub_nonce)
        # L'AC reçue à l'ouverture est épinglée pour toute la suite.
        self.ac = e.racine / f'ac-{self.id}.pem'
        self.ac.write_text(self.ca_pem)
        rev = self._requete('POST', '/reveal', self.corps_revelation())
        self.revelation = rev
        if self._texte(rev, 'code') != self.code or self._texte(rev, 'state') not in ('pending', 'accepted'):
            raise Abandon('le code du hub ne correspond pas à cette Station')

    @staticmethod
    def _texte(v, cle):
        x = v.get(cle) if isinstance(v, dict) else None
        if not isinstance(x, str):
            raise Abandon("réponse d'appairage incomplète")
        return x

    def _requete(self, methode, suffixe, corps=None):
        octets = json_serde(corps).encode() if corps is not None else b''
        chemin = self.chemin + suffixe
        t = int(time.time())
        msg = f'rtkc-pairing-v1 {methode} {chemin} {t} {hashlib.sha256(octets).hexdigest()}'
        sig = base64.b64encode(self.cle.sign(msg.encode())).decode()
        r = self.e.http(self.h, methode, chemin, tls=True, ca=self.ac, corps=octets,
                        entetes={'X-Pairing-Time': str(t), 'X-Pairing-Signature': sig,
                                 'Content-Type': 'application/json'})
        if r.statut == 0:
            raise Abandon(r.erreur or 'hub injoignable')
        if r.statut == 429:
            raise Abandon('trop de demandes en attente sur le hub', 429)
        if not 200 <= r.statut < 300:
            raise Abandon(f'appairage refusé (HTTP {r.statut})', r.statut)
        if not isinstance(r.j, dict):
            raise Abandon("réponse d'appairage illisible")
        return r.j

    def poll_meta(self):
        """(état, liaison ou None, décision du hub) ; lève Abandon comme le client Rust."""
        v = self._requete('GET', '')
        etat = self._texte(v, 'state')
        if etat not in ('pending', 'accepted', 'refused', 'expired', 'done', 'cancelled'):
            raise Abandon("état d'appairage inconnu")
        borne = lambda k: v[k][:300] if isinstance(v.get(k), str) else None
        meta = {'decided_by': borne('decided_by') if borne('decided_by') in ('admin', 'auto') else None,
                'reason': borne('reason'), 'decided_at': borne('decided_at'), 'message': borne('message')}
        if etat != 'accepted':
            return etat, None, meta
        if self._texte(v, 'code') != self.code:
            raise Abandon("code d'appairage modifié")
        hub = v.get('hub')
        if not isinstance(hub, dict):
            raise Abandon('liaison absente')
        if self._texte(hub, 'ca_pem') != self.ca_pem:
            raise Abandon('AC modifiée')
        cle = self._texte(hub, 'update_signing_key')
        if not re.fullmatch(r'ed25519:[A-Za-z0-9+/]{43}=', cle):
            raise Abandon('clé de publication invalide')
        jeton, mp = self._texte(hub, 'token'), self._texte(hub, 'mountpoint')
        self._jeton(jeton)
        self._montage(mp)
        bases = []
        for b in (hub.get('bases') if isinstance(hub.get('bases'), list) else [])[:16]:
            m, t = self._texte(b, 'mountpoint'), self._texte(b, 'token')
            self._montage(m)
            self._jeton(t)
            u, p = b.get('source_user'), b.get('source_password')
            source = (u, p) if (isinstance(u, str) and isinstance(p, str) and u and p and len(u) <= 100
                                and len(p) <= 200 and not re.search(r'\s', u + p)) else None
            bases.append({'pipeline': b.get('pipeline') if isinstance(b.get('pipeline'), str) else None,
                          'mountpoint': m, 'token': t, 'source': source})
        if not bases:
            bases.append({'pipeline': None, 'mountpoint': mp, 'token': jeton, 'source': None})
        port = hub.get('caster_port')
        port = port if isinstance(port, int) and 0 < port < 65536 else 2101
        return etat, {'url': f'https://127.0.0.1:{self.h.port_tls}', 'mountpoint': mp, 'token': jeton,
                      'ca_pem': self.ca_pem, 'update_signing_key': cle, 'bases': bases,
                      'caster_port': port}, meta

    def poll(self):
        etat, liaison, _ = self.poll_meta()
        return etat, liaison

    @staticmethod
    def _jeton(t):
        if not t.startswith('st1.') or len(t) > 4096 or re.search(r'\s', t):
            raise Abandon('jeton invalide')

    @staticmethod
    def _montage(mp):
        if not mp or len(mp) > 100 or not re.fullmatch(r'[A-Za-z0-9_-]+', mp):
            raise Abandon('point de montage invalide')

    def cancel(self):
        etat = self._texte(self._requete('POST', '/withdraw', {}), 'state')
        if etat not in ('cancelled', 'refused', 'expired'):
            raise Abandon('annulation non acquittée')
        return etat

    def confirm(self):
        if self._texte(self._requete('POST', '/confirm', {}), 'state') != 'done':
            raise Abandon('confirmation non acquittée')
