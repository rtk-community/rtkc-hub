#!/usr/bin/env python3
"""Banc de comparaison du hub Rust (référence) et du hub C, route par route.

Principe (docs/hub-c/architecture.md, niveau 2) :
  1. une base PostgreSQL jetable (initdb local, sous /var/tmp, boucle locale seulement) ;
  2. une base « modèle » créée UNE fois, migrée par le hub C (mh-hubctl migrate ; BANC_MODELE=rust :
     migrations et premier démarrage du hub Rust, comme avant la sortie du Rust) ;
  3. pour chaque scénario, deux copies identiques du modèle (CREATE DATABASE … TEMPLATE) ;
     le hub Rust sur l'une, le hub C sur l'autre, avec la même configuration ;
  4. chaque requête du scénario part vers les deux hubs ; on compare le code, les en-têtes
     utiles et le corps (JSON comparé comme donnée, valeurs volatiles masquées) ;
  5. après le scénario, on compare l'état des deux bases, table par table.

Aucun secret n'est écrit dans le dépôt : mots de passe et clés sont tirés au hasard à la
préparation et gardés dans le dossier du banc (droits 0600), hors de Git.

Sortie du Rust, étape 5 (docs/hub-c/sortie-du-rust.md) : les deux côtés sont séparés. Le hub Rust
joue chaque scénario SEUL (`enregistrer`) ; chacun de ses relevés est écrit dans la référence figée
(tests/reference-rust/banc, un fichier par scénario, LISEZ-MOI avec les sommes). Le hub C rejoue
ensuite les mêmes scénarios seul (`rejouer`), sans le Rust, et chaque relevé est comparé à celui de
la référence sous la même clé (classe Juge). Les valeurs propres au passage (ports, dossiers, base,
secrets du banc, valeurs tirées au hasard et instants communs fabriqués par le banc) sont
remplacées par leur nom des deux côtés ; le témoin (`rejouer --cote rust`) prouve ce masquage.

Commandes :
  banc.py preparer [--rust BIN]      base jetable + modèle migré par mh-hubctl (BANC_MODELE=rust : par le hub Rust)
  banc.py comparer --rust BIN --c BIN [scénarios…]   (défaut : tous ceux de banc/scenarios) : pas à pas
  banc.py enregistrer --rust BIN --reference DOSSIER [--commit SHA] [scénarios…]   Rust seul, gel
  banc.py rejouer --hub BIN [--cote c|rust] --reference DOSSIER [scénarios…]   un hub contre le gel
  banc.py fond --rust BIN            tables que le hub Rust modifie tout seul (calibrage)
  banc.py migrations --rust BIN --c BIN   le C migre une base vide, le Rust doit l'accepter
  banc.py demarrage --rust BIN --c BIN    premier démarrage sur base vide, comparé et croisé
  banc.py couverture                 requêtes des scénarios par route (pour docs/hub-c/suivi.md)
  banc.py arreter                    arrête PostgreSQL et supprime le dossier du banc

Étapes propres au lot C (VBS) : `fichiers_avant` (fichiers du dossier de chaque hub posés avant son
démarrage, avec leurs droits : faux vbsd), `attendre_stable` (fichier écrit par une tâche de fond :
attendre qu'il ait le même nombre de lignes chez les deux hubs et ne bouge plus).

`fin_apres_demarrage_s` (scénario) : relevé final des bases pas avant N s après le démarrage des
hubs, pour qu'une tâche de fond à heure fixe (constats du flux, 20 s) soit passée chez les deux.

`depart_dans_l_heure_s` (scénario) : à l'enregistrement, le scénario part à cette place dans l'heure
(horloge du passage décalée au plus de 30 min), pour que les bords des fenêtres glissantes tombent
toujours au même endroit des données posées par rapport à l'heure (voir decalage_depart).

Étape `commande` (hubctl) : la même ligne de commande lancée avec le hubctl Rust (à côté de --rust,
ou --hubctl-rust) dans l'environnement du hub Rust et avec mh-hubctl (build/mh-hubctl-san, ou
--hubctl-c) dans celui du hub C ; code de sortie, stdout et stderr comparés (après `masques`),
ainsi que les demandes reçues par les faux contrôleurs locaux. `terminal` : lignes tapées dans un
vrai pseudo-terminal (saisie sans écho de reset-password) ; `env` : variables propres à la
commande ({racine} : dossier du hub, null : variable retirée) ; `code` : code attendu du Rust.

Variables : BANC_DIR (défaut /var/tmp/hubc-banc), PG_BIN (défaut /usr/lib/postgresql/19/bin,
PostgreSQL 19 du dépôt apt.postgresql.org),
BANC_ORACLE (hub-auth-oracle de c/rtkc-hub/oracle : comparaison octet pour octet des QR codes
de mfa::setup avec le Rust, en plus de leur lecture par banc/qr_lecture.py, toujours faite).
Comparer le hub Rust à lui-même (--c égal à --rust) doit donner 0 écart : c'est le contrôle du
banc lui-même (masques ni trop larges ni trop étroits).
"""
import argparse
import datetime as horloge
import json
import os
import re
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
SCENARIOS = ICI / 'scenarios'
REGLES = ICI / 'regles.json'
BANC_DIR = Path(os.environ.get('BANC_DIR', '/var/tmp/hubc-banc'))
PG_BIN = Path(os.environ.get('PG_BIN', '/usr/lib/postgresql/19/bin'))
PG_USER = 'postgres'  # propriétaire de la base jetable quand le banc tourne en root

sys.path.insert(0, str(ICI))
sys.path.insert(1, str(ICI.parent / 'tools'))
import donnees_hub  # noqa: E402  (migrations et fichiers servis : crates/hub, puis c/rtkc-hub)
import d4  # noqa: E402  (écart voulu D4 : identifiants dans les alertes, réécriture stricte du côté Rust)
import versions_station  # noqa: E402  (contrat 17, scénario mises_a_jour)
import conservation  # noqa: E402  (écart voulu : purge à 182 jours du hub C, côté Rust seulement)
import copie_publique  # noqa: E402  (référence figée publiée sous le nouveau nom : copie_publique.json)


# ----------------------------------------------------------------------------- outils

# Ports donnés par `port_libre()` : pris SOUS la plage éphémère du système
# (/proc/sys/net/ipv4/ip_local_port_range), jamais deux fois par ce processus.
#
# Étape 5 bis : avant, `port_libre()` demandait un port au système (bind sur le port 0), le
# rendait, et le programme qui devait l'occuper (hub, faux caster) ne le prenait qu'un peu plus
# tard. Entre les deux, n'importe quel autre bind sur le port 0 de la machine (faux serveur d'un
# autre banc, d'un autre essai, d'un autre agent) pouvait recevoir ce même port : le faux caster
# ne démarrait pas, et le hub parlait à un inconnu (rejeu du C sans Rust du 17/12 : « caster
# injoignable : réponse inattendue du caster : 220 faux-smtp », le faux serveur SMTP d'un autre
# banc). Le système ne donne jamais un port hors de sa plage éphémère, ni pour un bind sur le
# port 0 ni pour une connexion sortante : un port pris sous cette plage reste à nous jusqu'à ce
# que notre programme l'occupe (seul un autre banc tirant le même numéro au hasard, vérifié par
# le bind ci-dessous, pourrait le prendre).
_PORTS_DONNES = set()


def plage_ports_banc(fichier='/proc/sys/net/ipv4/ip_local_port_range'):
    """(premier, dernier) : les 12 000 ports sous la plage éphémère (au-dessus de 1024)."""
    try:
        bas = int(Path(fichier).read_text().split()[0])
    except (OSError, ValueError, IndexError):
        bas = 32768
    return max(1025, bas - 12000), bas - 1


def port_libre():
    import random
    premier, dernier = plage_ports_banc()
    if len(_PORTS_DONNES) > (dernier - premier) // 2:
        _PORTS_DONNES.clear()
    for _ in range(1000):
        p = random.randint(premier, dernier)
        if p in _PORTS_DONNES or p in _PORTS_RESERVES:
            continue
        with socket.socket() as s:
            try:
                s.bind(('127.0.0.1', p))
            except OSError:
                continue
        _PORTS_DONNES.add(p)
        return p
    raise RuntimeError(f'aucun port libre entre {premier} et {dernier}')


def fermer_ecoute(s):
    """Ferme une prise d'écoute en réveillant le fil bloqué dans accept() (shutdown d'abord).
    Un simple close() le laisse bloqué : la prise reste à l'écoute sur son port tant que personne
    ne s'y connecte, et le faux serveur arrêté répond encore (essai_faux_controle.py)."""
    try:
        s.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass
    s.close()


# Port « fermé » du banc (adresse d'administration du caster quand il n'y a pas de faux caster) :
# réservé par une prise liée sans écoute, gardée ouverte tant que le processus vit. Une connexion y
# est refusée, et le système ne le donne plus à `port_libre()`. Sans réservation, un hub lancé plus
# tard pouvait recevoir ce même port : son voisin trouvait alors un hub au lieu d'un port fermé
# (« mapi /net : HTTP 404 Not Found » d'un côté, « error sending request » de l'autre), et la
# comparaison Rust / C dépendait du moment où chacun interrogeait le caster.
_PORTS_RESERVES = {}


def reserver_port_ferme(port=0):
    """Réserve `port` (ou un port libre si 0) sur 127.0.0.1 sans écouter ; rend le numéro.
    Idempotent pour un port déjà réservé par ce processus."""
    if port and port in _PORTS_RESERVES:
        return port
    s = socket.socket()
    try:
        s.bind(('127.0.0.1', port))
    except OSError as e:
        s.close()
        raise RuntimeError(f'port fermé du banc {port} déjà pris par un autre programme : {e}') from e
    n = s.getsockname()[1]
    _PORTS_RESERVES[n] = s
    return n


def en_root():
    return os.geteuid() == 0


def espace_utilisateur():
    """Vrai dans un espace de noms d'utilisateur (« unshare -r » de tools/verif_integration.py) :
    « root » y est l'utilisateur réel, sans compte postgres ni runuser utilisable."""
    try:
        return Path('/proc/self/uid_map').read_text().split() != ['0', '0', '4294967295']
    except OSError:
        return False


# Horloge du passage (référence figée, étape 5) : au rejeu, chaque scénario tourne à l'heure où le
# Rust l'a joué. libfaketime (paquet Debian « libfaketime ») décale l'horloge murale de tout le banc :
# ce programme, PostgreSQL (now()), les hubs, hubctl, les faux serveurs ; le décalage, en secondes
# entières, est lu dans BANC_DIR/horloge (« +0s » hors rejeu). Les données des scénarios posées par
# rapport à l'heure (date_trunc('hour', now()), sessions ouvertes, statistiques par heure du jour)
# donnent alors les mêmes réponses qu'à l'enregistrement, quel que soit le jour du rejeu.
FAKETIME = Path(os.environ.get('BANC_FAKETIME', '/usr/lib/x86_64-linux-gnu/faketime/libfaketimeMT.so.1'))
HORLOGE_ACTIVE = False  # vrai pour enregistrer et rejouer (un seul hub)


def env_asan_horloge():
    """Horloge du passage pour un programme C assaini lancé par le banc (rejeu seulement)."""
    if not HORLOGE_ACTIVE or not env_horloge():
        return {}
    return {**env_horloge(), 'ASAN_OPTIONS': 'detect_leaks=1:verify_asan_link_order=0'}


def fichier_horloge():
    return BANC_DIR / 'horloge'


def env_horloge():
    """Variables qui placent un programme sur l'horloge du passage (vide sans horloge)."""
    if not fichier_horloge().exists():
        return {}
    # Horloge monotone laissée décalée avec l'heure murale (essai du 17/12/2026,
    # banc/essai_faux_controle.py) : FAKETIME_DONT_FAKE_MONOTONIC rend time.sleep() de Python
    # invalide (EINVAL : clock_nanosleep TIMER_ABSTIME converti comme si elle était décalée).
    return {'LD_PRELOAD': str(FAKETIME), 'FAKETIME_TIMESTAMP_FILE': str(fichier_horloge()),
            'FAKETIME_CACHE_DURATION': '1'}


def decalage_horloge():
    try:
        return int(fichier_horloge().read_text().strip().rstrip('s'))
    except (OSError, ValueError):
        return 0


def regler_horloge(st, decalage):
    """Décalage de l'horloge du passage (secondes) ; PostgreSQL redémarré pour le prendre (son
    horloge monotone, décalée avec, repart d'un état cohérent)."""
    if decalage == decalage_horloge():
        return
    # Arrêt AVANT de changer le décalage : un PostgreSQL qui verrait son horloge (monotone comprise)
    # reculer pendant son arrêt attendrait d'y revenir (arrêt bloqué jusqu'au décalage suivant).
    pg_ctl(st, 'stop')
    f = fichier_horloge()
    f.write_text(f'{decalage:+d}s\n')
    os.chmod(f, 0o644)
    time.sleep(1.2)  # FAKETIME_CACHE_DURATION
    pg_ctl(st, 'start')
    time.sleep(1.2)  # FAKETIME_CACHE_DURATION : le banc lui-même relit le décalage


def decalage_depart(reel, decalage, depart_s):
    """Enregistrement d'un scénario qui déclare « depart_dans_l_heure_s » : décalage (secondes
    entières) qui fait partir le scénario à `depart_s` secondes après le début d'une heure, au plus
    près de l'heure réelle (entre -30 et +30 min de `decalage`). Sans déclaration (None) : `decalage`
    tel quel.

    Pourquoi : les données d'un scénario posées par rapport à l'heure (date_trunc('hour', now()))
    et lues dans une fenêtre glissante (« depuis N heures ») ont leurs bords de fenêtre à une place
    qui dépend de la minute de l'enregistrement. Une référence figée à une minute où un bord tombe
    au milieu de données serrées (toutes les 7 s) rend le rejeu dépendant de sa vitesse : quelques
    secondes de retard du hub rejoué font changer un point de seau (écart de `series` au gel du
    18/12/2026 à hh:24:06, référence précédente figée à hh:33:49). Le départ fixé dans l'heure rend
    la place des bords la même à chaque gel. Le rejeu, lui, reprend toujours horloge:debut."""
    if depart_s is None:
        return decalage
    depart = int(depart_s) % 3600
    ajout = (depart - (reel + decalage) % 3600) % 3600
    if ajout > 1800:
        ajout -= 3600
    return decalage + ajout


def texte_horloge_passage():
    """Contenu du fichier d'horloge du passage (« +Ns ») ; « +0s » sans lui."""
    try:
        return fichier_horloge().read_text()
    except OSError:
        return '+0s\n'


def figer_horloge_hub(hubs, J):
    """Étape « horloge_hub »: « figer » (scénario avec « horloge_figeable ») : l'horloge de chaque
    hub (murale et monotone, libfaketime) s'arrête à un instant F, en secondes entières, 2 s après
    l'heure du banc. Tout ce qui dépend du temps écoulé entre deux requêtes (seau de jetons d'un
    quota) ne dépend plus alors de la vitesse du hub ni de la charge de la machine : la même suite
    de requêtes donne les mêmes réponses à chaque passage, chez le Rust comme chez le C (essai du
    17/12/2026 : le seau de la télémétrie d'`inscription`, 50 envois en 0,6 s, rendait 429 ou 401
    selon le centième de seconde). F est en avant de l'heure du hub quand il relit le fichier (au
    plus 1 s après l'écriture, FAKETIME_CACHE_DURATION) : son horloge ne recule jamais. Le banc
    attend F + 0,3 s : chaque hub a relu le fichier. Rend F (noté comme heure du hub pendant les
    requêtes : HEURE_REQUETE)."""
    if not hubs or not all(getattr(h, 'horloge_hub', None) for h in hubs):
        raise RuntimeError('étape horloge_hub : scénario sans « horloge_figeable » ou libfaketime absent '
                           f'({FAKETIME}) : horloge des hubs impossible à figer')
    f_instant = int(time.time()) + 2
    for h in hubs:
        h.horloge_hub.write_text(f'{f_instant}\n')
    time.sleep(max(0.0, f_instant + 0.3 - time.time()))
    J.noter('HEURE_REQUETE', horloge.datetime.fromtimestamp(f_instant, horloge.timezone.utc)
            .strftime('%Y-%m-%dT%H:%M:%SZ'))
    return f_instant


def liberer_horloge_hub(hubs, f_instant):
    """Étape « horloge_hub »: « liberer » : chaque hub reprend l'horloge du passage. Écrit au plus
    tôt à F + 0,3 s : à la relecture, l'horloge du hub saute en avant (de F à l'heure du banc),
    jamais en arrière. Le cache de libfaketime compare les secondes entières. Avec une
    durée de 1 s, il faut franchir deux changements de seconde pour garantir
    une relecture au prochain appel, même juste après une mise en cache."""
    if f_instant is not None:
        time.sleep(max(0.0, f_instant + 0.3 - time.time()))
    for h in hubs:
        if getattr(h, 'horloge_hub', None):
            h.horloge_hub.write_text(texte_horloge_passage())
    time.sleep(2.0)


def nettoyer_shm_faketime(dossier=Path('/dev/shm')):
    """Efface les segments partagés de libfaketime (« faketime_shm_<pid> », « sem.faketime_sem_<pid> »)
    laissés par des programmes arrêtés de force (hubs, hubctl) : ils ne s'effacent qu'à une sortie
    normale. libfaketime 0.9.10 nomme ceux d'un programme par son numéro de processus ; quand un
    numéro revient, un programme lancé sous l'utilisateur postgres (pg_ctl) ne peut ni ouvrir ni
    recréer le segment laissé par root (0600) et s'arrête (« sem_open failed and recreation attempts
    failed: Permission denied ») : le témoin du 17/12/2026 s'est arrêté ainsi au 78e scénario.
    Reproduit le même jour : segment de root posé au numéro du processus suivant (ns_last_pid),
    programme lancé sous postgres avec libfaketime : « shm_open failed: File exists », code 1 ; sans
    le segment : code 0. Les programmes sortis normalement laissent aussi leur sémaphore.
    Seuls les segments d'un processus qui n'existe plus sont effacés. Rend leur nombre."""
    n = 0
    try:
        noms = list(dossier.iterdir())
    except OSError:
        return 0
    for f in noms:
        m = re.fullmatch(r'(?:faketime_shm_|sem\.faketime_sem_)(\d+)', f.name)
        if m and not Path(f'/proc/{m.group(1)}').exists():
            try:
                f.unlink()
                n += 1
            except OSError:
                pass
    return n


def attendre_pg_ctl(cmd, env, delai=120):
    """Le délai réel ne dépend pas des sauts de l'horloge du scénario (libfaketime)."""
    if not hasattr(os, 'pidfd_open'):
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, timeout=delai, env=env)
        return
    import select
    with subprocess.Popen(cmd, stdout=subprocess.DEVNULL, env=env) as proc:
        try:
            fd = os.pidfd_open(proc.pid)
            try:
                attente = select.poll()
                attente.register(fd, select.POLLIN)
                if not attente.poll(delai * 1000):
                    raise subprocess.TimeoutExpired(cmd, delai)
            finally:
                os.close(fd)
        except BaseException:
            proc.kill()
            raise
        if proc.wait():
            raise subprocess.CalledProcessError(proc.returncode, cmd)


def pg_ctl(st, action):
    nettoyer_shm_faketime()
    pgdata = BANC_DIR / 'pg'
    cmd = pg_cmd([str(PG_BIN / 'pg_ctl'), '-D', str(pgdata), '-l', str(pgdata / 'journal.log'),
                    # Plans identiques dans les deux copies : sans autovacuum (ANALYZE lancé à
                    # des instants différents selon la charge) ni lecture parallèle, l'ordre des
                    # lignes vues par avg()/sum() sur float8 est le même pour les deux hubs.
                    '-o', f"-h 127.0.0.1 -p {st['pg_port']} -k {pgdata} -c autovacuum=off "
                          "-c max_parallel_workers_per_gather=0 "
                          # Compteur des requêtes : les pilotes de vérification y lisent la
                          # première passe des tâches de fond de chaque hub (verif_cadre.py).
                          "-c shared_preload_libraries=pg_stat_statements", '-w', '-m', 'fast', action])
    attendre_pg_ctl(cmd, {**os.environ, **env_horloge()})


def pg_cmd(args):
    """Commande PostgreSQL lancée sous l'utilisateur postgres si on est root (initdb refuse root).
    Dans un espace de noms d'utilisateur : sous un espace imbriqué où l'utilisateur réel n'est
    plus « root » (aucun droit en plus, les fichiers gardent leur propriétaire réel)."""
    if en_root():
        if espace_utilisateur():
            return ['unshare', '-U', '--map-user=1000', '--map-group=1000', '--'] + args
        return ['runuser', '-u', PG_USER, '--'] + args
    return args


def etat():
    f = BANC_DIR / 'etat.json'
    if not f.exists():
        sys.exit(f'banc non préparé ({f} absent) : lancer « banc.py preparer » d\'abord')
    st = json.loads(f.read_text())
    reserver_port_ferme(st['port_ferme'])
    return st


def psql(st, db, sql, as_super=True):
    env = dict(os.environ, PGPASSWORD=st['pg_super_password'])
    r = subprocess.run([str(PG_BIN / 'psql'), '-X', '-h', '127.0.0.1', '-p', str(st['pg_port']),
                        '-U', 'postgres', '-d', db, '-v', 'ON_ERROR_STOP=1', '-Atqc', sql],
                       env=env, capture_output=True, timeout=60)
    if r.returncode != 0:
        raise RuntimeError(f'psql {db} : {r.stderr.decode(errors="replace").strip()}')
    return r.stdout.decode()


def url_base(st, db):
    return f"postgres://hub:{st['hub_db_password']}@127.0.0.1:{st['pg_port']}/{db}"


def env_hub(st, db, port, racine):
    """Même configuration pour les deux hubs : seules la base et l'adresse d'écoute changent."""
    ferme = st['port_ferme']
    env = {
        'PATH': '/usr/bin:/bin', 'HOME': str(racine), 'LANG': 'C.UTF-8',
        'DATABASE_URL': url_base(st, db),
        'JWT_SECRET': st['jwt_secret'], 'ADMIN_PASSWORD': st['admin_password'],
        'MAPI_PASSWORD': st['mapi_password'],
        'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(ferme), 'CASTER_ADM_PORT': str(ferme),
        'UPSTREAM_HOST': '127.0.0.1', 'UPSTREAM_PORT': str(ferme),
        'HUB_BIND': f'127.0.0.1:{port}', 'WG_ENABLE': '0', 'VBS_ENABLE': '0', 'VBS_ADMIN': '1',
        'SURVEY_DOWNLOAD': '0', 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ferme}',
        # Prix par défaut du Rust, posés pour les deux hubs : le hub C n'a plus de prix de repli.
        'AI_PRICE_IN_EUR_PER_MTOK': '3', 'AI_PRICE_OUT_EUR_PER_MTOK': '15',
        'HUB_STATION_HTTP': 'loopback', 'RUST_LOG': 'info', 'MH_LOG': 'info',
        # Propres au hub C (ignorées par le Rust) : migrations lues dans le dépôt.
        'MH_MIGRATIONS_DIR': str(donnees_hub.migrations()),
        # Fichiers que le Rust embarque (include_str!) : lus par le hub C au démarrage.
        'MH_STATIC_DIR': str(donnees_hub.statique()),
        'MH_CHARTE_CSS': str(ICI.parent.parent.parent / 'crates' / 'charte' / 'charte.css'),
        'MH_MANUEL_DIR': str(ICI.parent.parent.parent / 'docs' / 'manuel'),
        'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
        'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
        # Propre au hub C : mode démonstration (bases et rovers fictifs) éteint, sans quoi le hub C
        # répondrait autrement que le Rust sur un hub vide.
        'MH_MODE_DEMO': '0',
        'MH_FOND_CARTE_DEFAUT': '0',
        # Traces des rovers : 24 h, le défaut du Rust, posé pour les deux hubs (le hub C n'en garde
        # aucune par défaut, src/conservation.h) ; un scénario qui donne sa valeur la remplace.
        'ROVER_TRACK_HOURS': '24',
    }
    for cle, nom in [('CASTER_CONFIG_DIR', 'caster'), ('HUB_ARCHIVE_DIR', 'archive'),
                     ('HUB_DECIPEDE_DIR', 'decipede'), ('HUB_UPDATES_DIR', 'updates'),
                     ('HUB_TLS_DIR', 'tls'), ('SURVEY_DIR', 'survey'), ('WG_DIR', 'wg'),
                     ('VBS_CONFIG_DIR', 'vbs')]:
        (racine / nom).mkdir(parents=True, exist_ok=True)
        env[cle] = str(racine / nom)
    for cle, nom in [('SOURCETABLE_HEADER', 'header'), ('BLOCKLIST_BASE', 'blocklist')]:
        (racine / nom).write_text('')
        env[cle] = str(racine / nom)
    env.update(st.get('env_extra', {}))
    if HORLOGE_ACTIVE:
        env.update(env_horloge())
        env['ASAN_OPTIONS'] += ':verify_asan_link_order=0'
    return env


CLES_ED25519_PUB = []  # clés publiques des clés tirées pendant le passage (masques du rejeu)


def cle_ed25519(forme):
    """Clé Ed25519 neuve en PKCS#8 : « openssl » (v1, 48 octets) ou « ring » (v2 avec la clé
    publique, 83 octets, gabarit de ring)."""
    import tempfile
    with tempfile.TemporaryDirectory(prefix='hubc3c-cle-') as d:
        k = Path(d) / 'k.der'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'ed25519', '-outform', 'DER', '-out', str(k)],
                       check=True, capture_output=True, timeout=30)
        v1 = k.read_bytes()
        pub = subprocess.run(['openssl', 'pkey', '-inform', 'DER', '-in', str(k), '-pubout', '-outform', 'DER'],
                             check=True, capture_output=True, timeout=30).stdout[-32:]
    CLES_ED25519_PUB.append(pub)
    if forme == 'openssl':
        return v1
    graine = v1[-32:]
    return bytes.fromhex('3051020101300506032b657004220420') + graine + bytes.fromhex('812100') + pub


def materiel_tls(dossier):
    """AC et certificat serveur d'essai (openssl, ECDSA P-256), écrits comme tls.rs les écrit
    (ca-bundle.json, ca.pem, server-bundle.json, profil 2, adresses « 127.0.0.1 ») : le hub Rust
    les reprend sans rien réémettre ; le hub C sert le même certificat. Tiré à chaque passage."""
    import base64
    import datetime
    import hashlib
    import tempfile
    with tempfile.TemporaryDirectory(prefix='hubc3c-tls-') as d:
        d = Path(d)
        run = lambda *a: subprocess.run(list(a), check=True, capture_output=True, timeout=60).stdout
        run('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(d / 'ca.key'))
        run('openssl', 'req', '-x509', '-new', '-key', str(d / 'ca.key'), '-days', '3650', '-subj',
            '/CN=Hub de RTK Community - AC de station', '-addext', 'basicConstraints=critical,CA:TRUE,pathlen:0',
            '-addext', 'keyUsage=critical,keyCertSign,cRLSign,digitalSignature', '-out', str(d / 'ca.pem'))
        run('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(d / 'srv.key'))
        run('openssl', 'req', '-new', '-key', str(d / 'srv.key'), '-subj', '/CN=Hub de RTK Community', '-out', str(d / 'srv.csr'))
        (d / 'ext').write_text('subjectAltName=IP:127.0.0.1\nbasicConstraints=CA:FALSE\n'
                               'keyUsage=digitalSignature\nextendedKeyUsage=serverAuth\n'
                               'authorityKeyIdentifier=keyid\n')
        run('openssl', 'x509', '-req', '-in', str(d / 'srv.csr'), '-CA', str(d / 'ca.pem'), '-CAkey', str(d / 'ca.key'),
            '-CAcreateserial', '-days', '90', '-extfile', str(d / 'ext'), '-out', str(d / 'srv.pem'))
        fin = run('openssl', 'x509', '-in', str(d / 'srv.pem'), '-noout', '-enddate').decode().strip().split('=', 1)[1]
        ca_pem, srv_pem = (d / 'ca.pem').read_text(), (d / 'srv.pem').read_text()
        ca_key, srv_key = (d / 'ca.key').read_text(), (d / 'srv.key').read_text()
    der = base64.b64decode(''.join(ca_pem.strip().split('\n')[1:-1]))
    fp = ':'.join(f'{b:02X}' for b in hashlib.sha256(der).digest())
    not_after = int(datetime.datetime.strptime(fin, '%b %d %H:%M:%S %Y %Z')
                    .replace(tzinfo=datetime.timezone.utc).timestamp())
    dossier.mkdir(parents=True, exist_ok=True)
    (dossier / 'ca-bundle.json').write_text(json.dumps(
        {'version': 1, 'ca_cert_pem': ca_pem, 'ca_key_pem': ca_key, 'created_at': int(time.time())}))
    (dossier / 'ca.pem').write_text(ca_pem)
    (dossier / 'server-bundle.json').write_text(json.dumps(
        {'version': 1, 'cert_pem': srv_pem, 'key_pem': srv_key, 'sans': ['127.0.0.1'], 'not_after': not_after,
         'issued_at': int(time.time()), 'profile': 2, 'ca_fingerprint_sha256': fp}))
    for f in ('ca-bundle.json', 'server-bundle.json'):
        (dossier / f).chmod(0o600)


def certificat_essai():
    """Certificat auto-signé du faux SMTP chiffré (créé une fois dans le dossier du banc, hors de
    Git) : aucun des deux hubs ne doit lui faire confiance."""
    d = BANC_DIR / 'tls-smtp'
    if not (d / 'cert.pem').exists():
        d.mkdir(parents=True, exist_ok=True)
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2',
                        '-subj', '/CN=127.0.0.1', '-addext', 'subjectAltName=IP:127.0.0.1',
                        '-keyout', str(d / 'key.pem'), '-out', str(d / 'cert.pem')],
                       check=True, capture_output=True, timeout=60)
    return d / 'cert.pem', d / 'key.pem'


class FauxNtrip:
    """Faux caster NTRIP (lot C, ops::inspect), commun aux deux hubs (CASTER_PORT, et port des
    bases « remote » : ${PORT_NTRIP}) : pour chaque connexion, lit la requête jusqu'à la ligne
    vide, la garde (comparée requête par requête entre les deux hubs), puis joue le script du
    mountpoint demandé (`ntrip` du scénario : {mp: [étapes]}, « * » par défaut) : {"texte": …},
    {"hex": …}, {"trames": [charges utiles en hexadécimal]} (tramées RTCM3 avec leur CRC),
    {"pause_s": …}, {"tenir": true} (connexion gardée jusqu'à ce que le client ferme), puis
    fermeture."""

    def __init__(self, scripts):
        import threading
        self.scripts = scripts
        self.recus = []
        self.verrou = threading.Lock()
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(('127.0.0.1', 0))
        self.srv.listen(16)
        self.port = self.srv.getsockname()[1]
        self.fin = False
        threading.Thread(target=self._accepter, daemon=True).start()

    @staticmethod
    def trame(hexa):
        p = bytes.fromhex(hexa)
        t = bytes([0xD3, len(p) >> 8, len(p) & 0xFF]) + p
        crc = 0
        for b in t:
            crc ^= b << 16
            for _ in range(8):
                crc <<= 1
                if crc & 0x1000000:
                    crc ^= 0x1864CFB
        crc &= 0xFFFFFF
        return t + bytes([crc >> 16, (crc >> 8) & 0xFF, crc & 0xFF])

    def _accepter(self):
        import threading
        while not self.fin:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            c.settimeout(5)
            tete = b''
            while b'\r\n\r\n' not in tete and len(tete) < 16384:
                x = c.recv(4096)
                if not x:
                    break
                tete += x
            t = tete.split(b'\r\n\r\n')[0].decode('utf-8', 'replace')
            with self.verrou:
                self.recus.append(t)
            chemin = t.split(' ')[1] if len(t.split(' ')) > 1 else '/'
            etapes = self.scripts.get(chemin.lstrip('/'), self.scripts.get('*', []))
            c.settimeout(70)
            for e in etapes:
                if 'texte' in e:
                    c.sendall(e['texte'].encode('utf-8', 'surrogateescape'))
                elif 'hex' in e:
                    c.sendall(bytes.fromhex(e['hex']))
                elif 'trames' in e:
                    c.sendall(b''.join(self.trame(h) for h in e['trames']))
                elif 'pause_s' in e:
                    time.sleep(e['pause_s'])
                elif e.get('tenir'):
                    while c.recv(4096):
                        pass
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def arreter(self):
        self.fin = True
        fermer_ecoute(self.srv)


class FauxWebhook:
    """Faux destinataire des notifications (étape 3d : alerts::dispatch, notify_owners), boucle
    locale, un par hub : garde chaque POST (chemin, type de contenu, corps JSON) et répond
    `statut` (200 par défaut ; « statut_proprio » pour le chemin /proprio)."""

    def __init__(self, options=None):
        import threading
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
        self.options = options if isinstance(options, dict) else {}
        self.recus = []
        verrou = threading.Lock()
        moi = self

        class H(BaseHTTPRequestHandler):
            def do_POST(self):
                n = int(self.headers.get('Content-Length') or 0)
                corps = self.rfile.read(n)
                try:
                    v = json.loads(corps)
                except ValueError:
                    v = {'<illisible>': corps.decode(errors='replace')}
                with verrou:
                    moi.recus.append({'chemin': self.path, 'type': self.headers.get('Content-Type'), 'corps': v})
                st = moi.options.get('statut_proprio' if self.path.startswith('/proprio') else 'statut', 200)
                self.send_response(st)
                self.send_header('Content-Length', '0')
                self.end_headers()

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def url(self, chemin):
        return f'http://127.0.0.1:{self.port}{chemin}'

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


class FauxFournisseurIA:
    """Faux serveur de l’API Messages du fournisseur d’IA (« Demander à l’assistant IA », ai.rs : ask), boucle
    locale, un par hub : garde chaque POST (chemin, en-têtes utiles, corps JSON) et répond, dans
    l'ordre, les réponses du scénario (`reponses` : {statut, corps (objet JSON ou texte brut)}) ;
    au-delà, une réponse correcte. Dans le corps reçu, les dates et âges propres à chaque hub
    (résumé de situation produit à l'instant de la demande) sont masqués."""

    DEFAUT = {'statut': 200, 'corps': {'content': [{'type': 'text', 'text': 'Réponse par défaut.'}],
                                         'usage': {'input_tokens': 10, 'output_tokens': 5},
                                         'model': 'modele-faux'}}

    def __init__(self, options=None, dossier=None):
        import threading
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
        self.options = options if isinstance(options, dict) else {}
        self.dossier = dossier
        self.reponses = list(self.options.get('reponses', []))
        self.recus = []
        self.bruts = []  # corps reçus, octets tels quels (empreinte_contexte_ia)
        verrou = threading.Lock()
        moi = self

        class H(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def do_POST(self):
                n = int(self.headers.get('Content-Length') or 0)
                corps = self.rfile.read(n)
                try:
                    v = json.loads(corps)
                    if isinstance(v, dict) and v.get('messages'):
                        for m in v['messages']:
                            if isinstance(m.get('content'), str):
                                m['content'] = re.sub(
                                    r'("[a-z_]*(?:_at_utc|_at|_age_s)":)("[^"]*"|[-0-9.e]+)', r'\1"<masque>"',
                                    m['content'])
                except ValueError:
                    v = {'<illisible>': corps.decode(errors='replace')}
                with verrou:
                    if moi.dossier:
                        # corps reçu tel quel, pour l'examen d'un écart
                        (moi.dossier / f'fournisseur_ia-{len(moi.recus) + 1}.json').write_bytes(corps)
                    moi.bruts.append(corps)
                    moi.recus.append({'chemin': self.path, 'corps': v,
                                      'entetes': {k: self.headers.get(k) for k in
                                                  ('x-api-key', 'anthropic-version', 'content-type', 'user-agent',
                                                   'accept')}})
                    r = moi.reponses.pop(0) if moi.reponses else FauxFournisseurIA.DEFAUT
                c = r.get('corps', '')
                octets = c.encode() if isinstance(c, str) else json.dumps(c, ensure_ascii=False).encode()
                self.send_response(r.get('statut', 200))
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(octets)))
                self.end_headers()
                self.wfile.write(octets)

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def url(self):
        return f'http://127.0.0.1:{self.port}'

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


class FauxControle:
    """Faux contrôleur local de l'hôte (lot C : local_control.rs), un par hub et par rôle :
    socket Unix dans un dossier privé (0700, socket 0600, même utilisateur que les hubs), une
    ligne JSON reçue, une réponse. `reponses` : {commande: réponse} ; une réponse JSON est
    envoyée suivie de « \\n », {"brut": texte} tel quel, {"silence": true} ferme sans répondre.
    Les demandes reçues sont gardées (comparées d'un hub à l'autre, requête par requête).

    Étape 5 bis : chaque connexion a son propre fil. Avant, un seul fil acceptait ET servait :
    une connexion lente (jusqu'à 5 s d'attente de sa ligne) bloquait les suivantes, qui
    restaient dans la file d'attente du noyau (8 places) ; sous charge, l'appel suivant du hub
    ou de hubctl échouait (« control reply missing », « contrôleur local indisponible ») sans
    que le faux contrôleur l'ait vu. Et l'arrêt fermait la socket d'écoute sans réveiller le
    fil bloqué dans accept() : il survivait au scénario et pouvait servir, avec les réponses de
    l'ancien scénario, une connexion du suivant. `arreter` réveille et attend ce fil."""

    def __init__(self, dossier, nom, reponses):
        import threading
        dossier.mkdir(parents=True, exist_ok=True)
        os.chmod(dossier, 0o700)
        self.chemin = dossier / nom
        self.reponses = dict(reponses or {})
        self.recus = []
        self.verrou = threading.Lock()
        self.fils = []
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.bind(str(self.chemin))
        os.chmod(self.chemin, 0o600)
        self.s.listen(64)
        self.fil = threading.Thread(target=self._accepter, daemon=True)
        self.fil.start()

    def _accepter(self):
        import threading
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            t = threading.Thread(target=self._servir, args=(c,), daemon=True)
            with self.verrou:
                self.fils.append(t)
            t.start()

    def _servir(self, c):
        try:
            c.settimeout(5)
            d = b''
            while b'\n' not in d and len(d) < 8192:
                x = c.recv(512)
                if not x:
                    break
                d += x
            ligne = d.decode('utf-8', 'replace').rstrip('\n')
            with self.verrou:
                self.recus.append(ligne)
            try:
                cmd = json.loads(ligne).get('command')
            except (ValueError, AttributeError):
                cmd = None
            r = self.reponses.get(cmd)
            if isinstance(r, dict) and r.get('silence'):
                pass
            elif isinstance(r, dict) and 'brut' in r:
                c.sendall(r['brut'].encode())
            elif r is not None:
                c.sendall((json.dumps(r, ensure_ascii=False) + '\n').encode())
        except OSError:
            pass
        finally:
            c.close()

    def arreter(self):
        # shutdown() réveille le fil bloqué dans accept() (Linux) ; close() seul ne le fait pas.
        for f in (lambda: self.s.shutdown(socket.SHUT_RDWR), self.s.close):
            try:
                f()
            except OSError:
                pass
        self.fil.join(10)
        with self.verrou:
            fils = list(self.fils)
        for t in fils:
            t.join(10)
        try:
            self.chemin.unlink()
        except OSError:
            pass


class FauxSmtp:
    """Faux serveur SMTP local (boucle locale) : remplace le vrai serveur de courriel. Chaque hub a
    le sien ; il garde l'enveloppe et le message de chaque envoi, pour la comparaison, et le
    dialogue (commandes reçues ; identifiants remplacés par « <identifiants> » s'ils sont ceux
    attendus). Options (scénario, « smtp » : {...}) : « auth » (mécanismes annoncés), « starttls »,
    « smtps » (TLS d'emblée), « auth_refus » (535), « defi » (défi LOGIN non reconnu),
    « reponses » : réponses brutes à la place des réponses normales, par clé « EHLO », « STARTTLS »,
    « AUTH », « MAIL », « RCPT », « DATA », « FIN » (fin du message) ; texte envoyé en UTF-8, ou
    « hex:… » pour des octets quelconques (lecture des réponses de lettre 0.11.26)."""

    def __init__(self, options=None, identifiants=None):
        import threading
        self.options = options if isinstance(options, dict) else {}
        self.identifiants = identifiants
        self.dialogue = []
        self.messages = []
        self.verrou = threading.Lock()
        self.s = socket.socket()
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        self.fini = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        import threading
        while not self.fini:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._session, args=(c,), daemon=True).start()

    def _note(self, t):
        import threading
        d = getattr(threading.current_thread(), 'dialogue', None)
        if d is not None:
            d.append(t)

    def _ident(self, b64):
        """Réponse d'authentification : « <identifiants> » si elle porte ceux attendus."""
        import base64
        try:
            v = base64.b64decode(b64, validate=True).decode()
        except (ValueError, UnicodeDecodeError):
            return b64
        u, m = self.identifiants or ('', '')
        if v in (f'\0{u}\0{m}', u, m):
            return {f'\0{u}\0{m}': '<identifiants>', u: '<utilisateur>', m: '<mot de passe>'}[v]
        return b64

    def _brute(self, cle):
        """Réponse brute du scénario pour `cle` (octets), ou None."""
        v = (self.options.get('reponses') or {}).get(cle)
        if v is None:
            return None
        return bytes.fromhex(v[4:]) if v.startswith('hex:') else v.encode()

    def _session(self, c):
        import ssl
        import threading
        threading.current_thread().dialogue = []
        with self.verrou:
            self.dialogue.append(threading.current_thread().dialogue)
        o = self.options
        if o.get('smtps'):
            try:
                c = self._tls(c)
            except (ssl.SSLError, OSError) as e:
                self._note(f'TLS refusé par le client ({type(e).__name__})')
                c.close()
                return
        f = c.makefile('rb')
        env = {'de': None, 'a': []}
        tls = bool(o.get('smtps'))
        try:
            c.sendall(b'220 faux-smtp\r\n')
            while True:
                ligne = f.readline()
                if not ligne:
                    self._note('(connexion fermée par le client)')
                    return
                cmd = ligne.decode('latin-1').rstrip('\r\n')
                u = cmd.upper()
                if u.startswith('AUTH PLAIN '):
                    self._note('AUTH PLAIN ' + self._ident(cmd[11:]))
                elif u.startswith(('MAIL', 'RCPT', 'EHLO', 'HELO', 'AUTH', 'STARTTLS', 'QUIT', 'DATA')):
                    self._note(cmd)
                if u.startswith(('EHLO', 'HELO')) and self._brute('EHLO') is not None:
                    c.sendall(self._brute('EHLO'))
                elif u.startswith(('EHLO', 'HELO')):
                    lignes = ['faux-smtp']
                    if o.get('auth'):
                        lignes.append('AUTH ' + o['auth'])
                    if o.get('starttls') and not tls:
                        lignes.append('STARTTLS')
                    c.sendall(''.join(f'250{"-" if i < len(lignes) - 1 else " "}{l}\r\n'
                                      for i, l in enumerate(lignes)).encode())
                elif u == 'STARTTLS':
                    c.sendall(self._brute('STARTTLS') or b'220 pr\xc3\xaat\r\n')
                    try:
                        c = self._tls(c)
                        f = c.makefile('rb')
                        tls = True
                    except (ssl.SSLError, OSError) as e:
                        self._note(f'TLS refusé par le client ({type(e).__name__})')
                        return
                elif u.startswith('AUTH') and self._brute('AUTH') is not None:
                    c.sendall(self._brute('AUTH'))
                elif u.startswith('AUTH'):
                    if o.get('auth_refus'):
                        c.sendall(b'535 refus\r\n')
                        continue
                    if u == 'AUTH LOGIN':
                        defi1 = b'VXNlcm5hbWU6' if not o.get('defi') else b'UXVvaT8='
                        c.sendall(b'334 ' + defi1 + b'\r\n')
                        r1 = f.readline().decode('latin-1').rstrip('\r\n')
                        if not r1:
                            self._note('(connexion fermée par le client)')
                            return
                        self._note('réponse : ' + self._ident(r1))
                        c.sendall(b'334 UGFzc3dvcmQ6\r\n')
                        r2 = f.readline().decode('latin-1').rstrip('\r\n')
                        if not r2:
                            self._note('(connexion fermée par le client)')
                            return
                        self._note('réponse : ' + self._ident(r2))
                        if o.get('auth_refus_mdp'):
                            c.sendall(b'535 mot de passe refuse\r\n')
                            continue
                    c.sendall(b'235 ok\r\n')
                elif u.startswith('MAIL FROM:'):
                    env = {'de': cmd[10:], 'a': []}
                    c.sendall(self._brute('MAIL') or b'250 OK\r\n')
                elif u.startswith('RCPT TO:'):
                    # « rcpt_refus » : {adresse entre chevrons: réponse} pour un seul destinataire.
                    refus = (o.get('rcpt_refus') or {}).get(cmd[8:])
                    if refus is None:
                        env['a'].append(cmd[8:])
                    c.sendall(refus.encode() if refus else self._brute('RCPT') or b'250 OK\r\n')
                elif u == 'DATA':
                    rep = self._brute('DATA') or b'354 fin par une ligne avec un point\r\n'
                    c.sendall(rep)
                    if not rep.startswith(b'3'):
                        continue
                    data = b''
                    while not data.endswith(b'\r\n.\r\n') and data != b'.\r\n':
                        l = f.readline()
                        if not l:
                            return
                        data += l
                    corps = data[:-5] if data.endswith(b'\r\n.\r\n') else b''
                    lignes = [x[1:] if x.startswith(b'.') else x for x in corps.split(b'\r\n')]
                    with self.verrou:
                        self.messages.append({'de': env['de'], 'a': list(env['a']), 'data': b'\r\n'.join(lignes)})
                    c.sendall(self._brute('FIN') or b'250 OK\r\n')
                elif u == 'QUIT':
                    c.sendall(b'221 au revoir\r\n')
                    return
                else:
                    c.sendall(b'250 OK\r\n')
        except OSError:
            return
        finally:
            c.close()

    def _tls(self, c):
        import ssl
        cert, cle = certificat_essai()
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(str(cert), str(cle))
        c.settimeout(10)
        return ctx.wrap_socket(c, server_side=True)

    def arreter(self):
        self.fini = True
        fermer_ecoute(self.s)


def materiel_sourcetable():
    """AC et certificat (IP 127.0.0.1) du faux caster SSR en TLS, créés une fois dans le dossier du
    banc (hors de Git). Les deux hubs reçoivent l'AC par SSR_TLS_CA_FILE (ssr::extra_ca)."""
    d = BANC_DIR / 'tls-sourcetable'
    if not (d / 'srv.pem').exists():
        d.mkdir(parents=True, exist_ok=True)
        run = lambda *a: subprocess.run(list(a), check=True, capture_output=True, timeout=60)
        run('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(d / 'ca.key'))
        run('openssl', 'req', '-x509', '-new', '-key', str(d / 'ca.key'), '-days', '30', '-subj', '/CN=AC du banc',
            '-addext', 'basicConstraints=critical,CA:TRUE', '-addext', 'keyUsage=critical,keyCertSign,cRLSign',
            '-out', str(d / 'ca.pem'))
        run('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(d / 'srv.key'))
        run('openssl', 'req', '-new', '-key', str(d / 'srv.key'), '-subj', '/CN=127.0.0.1', '-out', str(d / 'srv.csr'))
        (d / 'ext').write_text('subjectAltName=IP:127.0.0.1\nbasicConstraints=CA:FALSE\n'
                               'keyUsage=digitalSignature\nextendedKeyUsage=serverAuth\n')
        run('openssl', 'x509', '-req', '-in', str(d / 'srv.csr'), '-CA', str(d / 'ca.pem'), '-CAkey', str(d / 'ca.key'),
            '-CAcreateserial', '-days', '30', '-extfile', str(d / 'ext'), '-out', str(d / 'srv.pem'))
    return d


class FauxSourcetable:
    """Faux casters SSR (engine::ssr_sourcetable, ntrip::fetch_sourcetable), communs aux deux hubs :
    un port par comportement (`MODES`), boucle locale. La requête reçue est renvoyée dans la ligne
    STR « ECHO » (identifiant) : elle est ainsi comparée d'un hub à l'autre avec la réponse. Les
    ports sont donnés au scénario par ${PORT_ST_<mode>}."""

    LIGNES = [
        'CAS;caster.exemple.invalid;2101;Essai;Banc;0;FRA;45.0;3.0;0.0.0.0;0;http://exemple.invalid',
        'NET;IGS;IGS;B;N;http://exemple.invalid;none;none;none',
        'STR;SSRA00CNE0;CNES;RTCM 3 SSR;1057(5),1058(5),1059(5);0;GPS;IGS;FRA;43.56;1.48;0;1;gen;none;B;N;3000;',
        'STR;CLK93;Essai;RTCM 3;1060(5), 1066(5) ;0;GPS+GLO;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;BCEP00BKG0;BKG;RTCM 3.3;1019(5),1020(5),1045(5);0;GPS;IGS;DEU;0;0;0;1;gen;none;B;N;3000;',
        'STR;BASE01;Base;RTCM 3.3;1005(10),1077(1),1087(1);2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
        'STR;BASE02;Base;RTCM 3.3;;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
        'STR;CMR01;Base;CMR+;;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
        'STR;SSRA00HUB1;Combiné;IGS SSR;4076(5);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;minus;x;rtcm 3 ssr;;0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;DOUZE;douze champs;RTCM 3;1004;0;GPS;NET;FRA;0;0;0',
        'STR;ONZE;onze champs;RTCM 3;1004;0;GPS;NET;FRA;0;0',
        'STR;PLUS;signe;RTCM 3;+1057(1);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;MOINS;signe;RTCM3;-1057;0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;GRAND;trop grand;RTCM 3;99999(1), 1019 ( 5 );0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;ESPACES;x;R T C M 3;;0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;BASE01;doublon;RTCM 3.3;1004;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
        'STR;Élan;accent;RTCM 3.2;1230;2;GPS;NET;FRA;45;3;0;0;gen;basic;B;N;3000;',
        '   STR;BORDS;blancs;RTCM 3;1042;0;BDS;NET;FRA;0;0;0;1;gen;none;B;N;3000;   ',
        'STR;TAB\tX;tabulation;RTCM 3;1046,1044,1041;0;GAL;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR ;FAUX;pas STR;RTCM 3;1057;0;GPS;NET;FRA;0;0;0;1',
        'STR;OBS;x;RTCM 3.3;1012,1137(1);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
        'STR;VIDE;;;;;;;;;;;;;;;;;',
    ]
    MODES = ['v2', 'longueur', 'v1', 'icy', 'eof', 'r401', 'mdp', 'r404', 'r409', 'r500', 'pris', 'bizarre',
             'ferme', 'muet', 'lent', 'bloc_invalide', 'bloc_court', 'trop_grand', 'ligne_longue',
             'statut_plus', 'statut_accent', 'latin1', 'longueur_courte', 'marqueur', 'tls', 'bloc_long',
             'entetes_casse', 'vide']

    def __init__(self):
        import threading
        self.d = materiel_sourcetable()
        self.ports = {}
        self.socks = []
        self.fini = False
        for m in self.MODES:
            s = socket.socket()
            s.bind(('127.0.0.1', 0))
            s.listen(16)
            self.socks.append(s)
            self.ports[m] = s.getsockname()[1]
            threading.Thread(target=self._accepter, args=(s, m), daemon=True).start()

    def _accepter(self, s, mode):
        import threading
        while not self.fini:
            try:
                c, _ = s.accept()
            except OSError:
                return
            threading.Thread(target=self._session, args=(c, mode), daemon=True).start()

    def _corps(self, requete):
        echo = '|'.join(requete).replace(';', ',')
        lignes = list(self.LIGNES)
        lignes.insert(3, f'STR;ECHO;{echo};RTCM 3 SSR;1057;0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;')
        return ('\r\n'.join(lignes) + '\r\nENDSOURCETABLE\r\n').encode()

    def _session(self, c, mode):
        import ssl
        try:
            c.settimeout(60)
            if mode == 'ferme':
                # Requête lue avant la fermeture : fin de flux (FIN) vue par le client, jamais un
                # RST (qui dépendrait de l'arrivée de la requête avant la fermeture).
                d = b''
                while b'\r\n\r\n' not in d and len(d) < 65536:
                    x = c.recv(4096)
                    if not x:
                        break
                    d += x
                return
            if mode == 'tls':
                ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                ctx.load_cert_chain(str(self.d / 'srv.pem'), str(self.d / 'srv.key'))
                c = ctx.wrap_socket(c, server_side=True)
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 65536:
                x = c.recv(4096)
                if not x:
                    break
                d += x
            requete = d.decode('latin-1').split('\r\n\r\n')[0].split('\r\n')
            requete = [l for l in requete if not l.lower().startswith('host:')] + \
                      [l for l in requete if l.lower().startswith('host:')]
            corps = self._corps(requete)
            if mode == 'bloc_long':
                corps = corps.replace(b'ENDSOURCETABLE', b'FIN')
            envoyer = c.sendall
            if mode in ('v2', 'tls', 'marqueur', 'bloc_long'):
                envoyer(b'HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\nTransfer-Encoding: chunked\r\n\r\n')
                morceaux = [corps[:37], corps[37:400], corps[400:]] if mode != 'marqueur' else [corps]
                for k, m in enumerate(morceaux):
                    ext = ';x=1' if k == 1 else ''
                    envoyer(f'{len(m):X}{ext}\r\n'.encode() + m + b'\r\n')
                if mode == 'marqueur':
                    time.sleep(40)  # pas de bloc final : la lecture s'arrête sur ENDSOURCETABLE
                    return
                if mode == 'bloc_long':
                    envoyer(b'0' * 1100 + b'\r\n')
                else:
                    envoyer(b'0\r\n\r\n')
            elif mode == 'longueur':
                envoyer(b'HTTP/1.1 200 OK\r\ncontent-length: ' + str(len(corps)).encode() + b'\r\n\r\n' + corps + b'reste')
            elif mode == 'longueur_courte':
                envoyer(b'HTTP/1.0 200 OK\r\nContent-Length:  +5000 \r\n\r\n' + corps[:300])
            elif mode == 'v1':
                envoyer(b'SOURCETABLE 200 OK\r\nServer: banc\r\nContent-Type: text/plain\r\n\r\n' + corps + b'STR;APRES;x;RTCM 3 SSR\r\n')
                time.sleep(1)
            elif mode == 'icy':
                envoyer(b'ICY 200 OK\r\n\r\n' + corps)
            elif mode == 'eof':
                envoyer(b'HTTP/1.1 200 OK\r\nX-Rien: 1\r\nContent-Length: abc\r\n\r\n' + corps.replace(b'ENDSOURCETABLE', b'FIN'))
            elif mode == 'vide':
                envoyer(b'HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n')
            elif mode == 'entetes_casse':
                envoyer(b'HTTP/1.1 200 OK\r\n  TRANSFER-ENCODING :  Chunked \r\nsans deux-points\r\n\r\n'
                        + f'{len(corps):x}\r\n'.encode() + corps + b'\r\n0\r\n\r\n')
            elif mode == 'r401':
                envoyer(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
            elif mode == 'mdp':
                envoyer(b'ERROR - Bad Password\r\n')
            elif mode == 'r404':
                envoyer(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')
            elif mode == 'r409':
                envoyer(b'HTTP/1.1 409 Conflict\r\n\r\n')
            elif mode == 'r500':
                envoyer(b'HTTP/1.1 500 Internal Server Error\r\n\r\n')
            elif mode == 'pris':
                envoyer(b'ERROR - Mount Point Taken\r\n')
            elif mode == 'bizarre':
                envoyer(b'BONJOUR \xe9t\xc3\xa9\r\n')
            elif mode == 'muet':
                time.sleep(40)
            elif mode == 'lent':
                envoyer(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\nSTR;LENT;x;RTCM 3')
                time.sleep(40)
            elif mode == 'bloc_invalide':
                envoyer(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nSTR;A\r\n  zz ; ext \r\n')
            elif mode == 'bloc_court':
                envoyer(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n100\r\nSTR;COURT;x;RTCM 3')
            elif mode == 'trop_grand':
                envoyer(b'HTTP/1.1 200 OK\r\nContent-Length: 9000000\r\n\r\n')
            elif mode == 'ligne_longue':
                envoyer(b'HTTP/1.1 200 OK\r\nX-Long: ' + b'a' * 9000)
                time.sleep(1)
            elif mode == 'statut_plus':
                envoyer(b'HTTP/1.1 +20 OK\r\n\r\n')
            elif mode == 'statut_accent':
                envoyer('HTTP/1.1 2é0 OK\r\n\r\n'.encode())
            elif mode == 'latin1':
                envoyer(b'SOURCETABLE 200 OK\r\n\r\nSTR;LAT\xe9;Caf\xe9 \xff\xfe;RTCM 3 SSR;1057;0;GPS;NET;FRA;0;0;0;1;g\xc3;none\r\nENDSOURCETABLE\r\n')
            if isinstance(c, ssl.SSLSocket):
                try:
                    c = c.unwrap()
                except (ssl.SSLError, OSError):
                    pass
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def arreter(self):
        self.fini = True
        for s in self.socks:
            fermer_ecoute(s)


FAUX_CASTER = ICI.parent / 'build' / 'faux-caster'


def lancer_faux_caster(st, rc, reponses, ntrip=False):
    """Faux caster (tools/faux_caster.c, libevent) pour un hub : réponses de l'API
    d'administration prises dans le scénario (`caster` : {"mem": {...}, "metrics": "texte",
    "reload.post": {...}}), requêtes journalisées. `ntrip` : port NTRIP en plus (passerelle
    WebSocket des rovers : fichiers ntrip_<montage>.tete, .donnees, .fin)."""
    d = rc / 'faux-caster'
    d.mkdir()
    for nom, v in reponses.items():
        (d / nom).write_text(v if isinstance(v, str) else json.dumps(v, ensure_ascii=False))
    port = port_libre()
    port_ntrip = port_libre() if ntrip else None
    journal = rc / 'faux-caster.journal'
    log = (rc / 'faux-caster.log').open('wb')
    p = subprocess.Popen([str(FAUX_CASTER), str(port), str(d), str(journal)] + ([str(port_ntrip)] if ntrip else []),
                         env={'MAPI_PASSWORD': st['mapi_password'], 'MAPI_USER': 'admin',
                              'ASAN_OPTIONS': 'detect_leaks=1', **env_asan_horloge()}, stdout=log, stderr=subprocess.STDOUT)
    fin = time.time() + 10
    while time.time() < fin:
        try:
            socket.create_connection(('127.0.0.1', port), timeout=1).close()
            break
        except OSError:
            time.sleep(0.05)
    if p.poll() is not None:
        # port pris par un autre programme (ou autre échec) : la connexion ci-dessus a pu
        # réussir chez cet autre ; on s'arrête plutôt que de comparer ses réponses
        log.close()
        raise RuntimeError(f'faux caster arrêté au démarrage (code {p.returncode}, port {port}) : '
                           f'{(rc / "faux-caster.log").read_text(errors="replace")[-500:]}')
    return {'proc': p, 'port': port, 'journal': journal, 'log': log, 'dossier': rc / 'caster',
            'port_ntrip': port_ntrip}


def arreter_faux_caster(fc):
    fc['proc'].send_signal(signal.SIGTERM)
    try:
        fc['proc'].wait(timeout=10)
    except subprocess.TimeoutExpired:
        fc['proc'].kill()
    fc['log'].close()


def ecritures_caster(fc):
    """Requêtes qui changent l'état du caster (POST : reload, drop), dans l'ordre."""
    if not fc['journal'].exists():
        return []
    return [l for l in fc['journal'].read_text().split('\n') if l.startswith('POST')]


def ecritures_jusqua(fc, passages):
    """Écritures (POST) du journal du faux caster jusqu'au passage `passages` de la collecte
    compris (avant la ligne « GET net » du passage suivant) : un seul hub, comparé au même nombre
    de passages que le Rust à l'enregistrement, comme les deux hubs de la comparaison pas à pas."""
    if not fc['journal'].exists():
        return []
    out, n = [], 0
    for l in fc['journal'].read_text().split('\n'):
        if l.strip() == 'GET net':
            n += 1
            if n > passages:
                break
        elif l.startswith('POST'):
            out.append(l)
    return out


ATTENTE_CASTER_S = float(os.environ.get('BANC_ATTENTE_CASTER', '20'))


def ecritures_caster_requete(hubs, depuis):
    """Écritures vers le caster attribuées à la requête en cours, pour chaque hub : les lignes du
    journal de son faux caster après les `depuis` premières (fin du relevé précédent).

    Les deux hubs répondent SANS attendre la suite vers le caster (bases::spawn_caster_followup :
    tokio::spawn côté Rust, mh_fond_lancer côté C) : régénérer la configuration puis recharger le
    caster prend plusieurs secondes sur une machine chargée. Le banc relevait le journal de chaque
    hub juste avant de LUI envoyer la requête, donc à deux instants différents : un rechargement en
    retard de la requête précédente tombait dans la fenêtre du premier hub servi et avant celle du
    second (« ÉCART requête 48 … Rust ["POST reload"] ≠ C [] », ou l'inverse à la 47). Désormais
    chaque hub repart de la fin du relevé précédent : un retard tombe dans la même requête des deux
    côtés. Et si les deux hubs n'ont pas fait le même nombre d'écritures, on attend celles du hub
    en retard, au plus ATTENTE_CASTER_S (BANC_ATTENTE_CASTER) secondes. Rien n'est relâché : un
    rechargement en trop ou en moins reste un écart, signalé après ce délai ; quand les deux hubs
    sont d'accord (cas ordinaire), aucune attente.
    """
    fin = time.time() + ATTENTE_CASTER_S
    while True:
        out = [ecritures_caster(h.caster)[a:] for h, a in zip(hubs, depuis)]
        if len({len(x) for x in out}) == 1 or time.time() >= fin:
            return out
        time.sleep(0.1)


def echanges_ntrip(fc):
    """Échanges NTRIP vus par le faux caster (passerelle des rovers), dans l'ordre. Le nom
    NTRIP à usage unique d'une session d'appareil (« ws-<24 caractères> », mot de passe « - »)
    est tiré au hasard par chaque hub : vérifié puis remplacé par « <ws-utilisateur> »."""
    import base64
    if not fc['journal'].exists():
        return []
    out = []
    for l in fc['journal'].read_text().split('\n'):
        if not l.startswith('NTRIP'):
            continue

        def nom(m):
            try:
                v = base64.b64decode(m.group(1), validate=True).decode()
            except (ValueError, UnicodeDecodeError):
                return m.group(0)
            if re.fullmatch(r'ws-[2-9A-HJ-NP-Za-km-z]{24}:-', v):
                return 'Authorization: Basic <ws-utilisateur>'
            return m.group(0)
        out.append(re.sub(r'Authorization: Basic ([A-Za-z0-9+/=]+)', nom, l))
    return out


def crypt_sha512(secret, sel):
    """Empreinte SHA-512 crypt (« $6$sel$… », 5 000 tours) par openssl, secret lu sur l'entrée."""
    r = subprocess.run(['openssl', 'passwd', '-6', '-salt', sel, '-stdin'], input=secret.encode(),
                       capture_output=True, timeout=10)
    return r.stdout.decode().strip()


def fichiers_caster(fc, secrets=None):
    """Fichiers de configuration écrits par le hub pour le caster (castercfg.rs). `secrets` :
    {nom: valeur} tirés par CE hub ; dans source.auth, le clair ou son empreinte SHA-512 crypt
    (recalculée par openssl avec le sel du fichier) devient « <secret:nom> » : on vérifie ainsi que
    chaque hub a écrit pour le caster le mot de passe qu'il a rendu."""
    out = {}
    for nom in ('sourcetable.dat', 'source.auth', 'blocklist'):
        f = fc['dossier'] / nom
        out[nom] = f.read_text(errors='replace') if f.exists() else None
    if secrets and out.get('source.auth'):
        lignes = []
        for l in out['source.auth'].split('\n'):
            for k, v in secrets.items():
                if not isinstance(v, str) or not v:
                    continue
                m = re.search(r'\$6\$([./0-9A-Za-z]{1,16})\$[./0-9A-Za-z]+', l)
                if m and crypt_sha512(v, m.group(1)) == m.group(0):
                    l = l.replace(m.group(0), f'$6${m.group(1)}$<secret:{k}>')
                elif l.endswith(':' + v):
                    l = l[:-len(v)] + f'<secret:{k}>'
            lignes.append(l)
        out['source.auth'] = '\n'.join(lignes)
    return out


def courriel_normalise(m, scen):
    """Message comparable : en-têtes (Date masquée), corps décodé (quoted-printable) avec les
    valeurs aléatoires masquées par les règles du scénario, et longueurs des lignes du corps
    codé (même découpage)."""
    import quopri
    tete, _, corps = m['data'].partition(b'\r\n\r\n')
    tete = re.sub(rb'(?m)^Date: [^\r]*', b'Date: <date>', tete).decode('latin-1')
    qp = b'quoted-printable' in tete.encode()
    texte = (quopri.decodestring(corps) if qp else corps).decode('utf-8', 'replace')
    for motif, rempl in scen.get('courriel_masques', []):
        texte = re.sub(motif, rempl, texte)
    return {'enveloppe': [m['de'], m['a']], 'entetes': tete.split('\r\n'), 'corps': texte,
            'lignes': [len(x) for x in corps.split(b'\r\n')]}


class Hub:
    def __init__(self, nom, binaire, env, port, racine, extra_env=None):
        self.nom, self.port = nom, port
        self.racine = racine
        self.journal = (racine / f'{nom}.log').open('wb')
        e = dict(env)
        e.update(extra_env or {})
        # Valeur null dans le scénario : variable retirée (ex. ADMIN_PASSWORD absent).
        e = {k: v for k, v in e.items() if v is not None}
        self.env = e
        self.p = subprocess.Popen([str(binaire)], env=e, cwd=racine, stdout=self.journal,
                                  stderr=subprocess.STDOUT)
        self.ws = {}

    def attendre(self, delai=60):
        fin = time.time() + delai
        while time.time() < fin:
            if self.p.poll() is not None:
                raise RuntimeError(f'hub {self.nom} arrêté au démarrage (code {self.p.returncode}),'
                                   f' voir {self.journal.name}')
            try:
                r = requete_brute(self.port, b'GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n', 5)
                if r['statut']:
                    return
            except OSError:
                pass
            time.sleep(0.1)
        raise RuntimeError(f'hub {self.nom} injoignable')

    def arreter(self):
        if self.p.poll() is None:
            self.p.send_signal(signal.SIGTERM)
            try:
                self.p.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait(timeout=5)
        self.journal.close()
        return self.p.returncode


# ----------------------------------------------------------------------------- HTTP

def lire_reponse(sock, delai, tete_seule=False):
    sock.settimeout(delai)
    data = b''
    while b'\r\n\r\n' not in data:
        c = sock.recv(65536)
        if not c:
            break
        data += c
    if b'\r\n\r\n' not in data:
        return {'statut': 0, 'entetes': [], 'corps': data, 'erreur': 'réponse incomplète'}
    tete, reste = data.split(b'\r\n\r\n', 1)
    lignes = tete.decode('latin-1').split('\r\n')
    m = re.match(r'HTTP/1\.[01] (\d{3})', lignes[0])
    statut = int(m.group(1)) if m else 0
    entetes = []
    for l in lignes[1:]:
        k, _, v = l.partition(':')
        entetes.append((k.strip().lower(), v.strip()))
    h = dict(entetes)
    if tete_seule or statut in (204, 304) or 100 <= statut < 200:
        # Octets déjà reçus après la tête (trames d'un WebSocket arrivées avec la réponse 101) :
        # rendus à part, pour le lecteur de trames.
        return {'statut': statut, 'entetes': entetes, 'corps': b'', 'reste': reste}
    elif 'content-length' in h:
        n = int(h['content-length'])
        while len(reste) < n:
            c = sock.recv(65536)
            if not c:
                break
            reste += c
        corps = reste[:n]
    elif 'chunked' in h.get('transfer-encoding', '').lower():
        corps = b''
        while True:
            while b'\r\n' not in reste:
                c = sock.recv(65536)
                if not c:
                    break
                reste += c
            ligne, _, reste = reste.partition(b'\r\n')
            n = int(ligne.split(b';')[0] or b'0', 16)
            while len(reste) < n + 2:
                c = sock.recv(65536)
                if not c:
                    break
                reste += c
            if n == 0:
                break
            corps += reste[:n]
            reste = reste[n + 2:]
    else:
        corps = reste
        while True:
            try:
                c = sock.recv(65536)
            except socket.timeout:
                break
            if not c:
                break
            corps += c
    return {'statut': statut, 'entetes': entetes, 'corps': corps}


def requete_brute(port, octets, delai=10, ca=None):
    """Requête brute ; `ca` : en HTTPS, certificat du hub vérifié avec cette AC."""
    import ssl
    with socket.create_connection(('127.0.0.1', port), timeout=delai) as s0:
        s = s0
        if ca:
            ctx = ssl.create_default_context(cafile=str(ca))
            s = ctx.wrap_socket(s0, server_hostname='127.0.0.1')
        s.sendall(octets)
        try:
            return lire_reponse(s, delai, octets.startswith(b'HEAD '))
        except (socket.timeout, ConnectionResetError) as e:
            return {'statut': 0, 'entetes': [], 'corps': b'', 'erreur': str(e)}


# ----------------------------------------------------------------------------- WebSocket

import io as _io


class _AvecReste(_io.RawIOBase):
    """Flux brut : octets déjà lus, puis ceux de la socket (lecture par BufferedReader)."""

    def __init__(self, reste, sock):
        super().__init__()
        self.reste, self.sock = bytearray(reste), sock

    def readable(self):
        return True

    def readinto(self, b):
        if self.reste:
            n = min(len(b), len(self.reste))
            b[:n] = self.reste[:n]
            del self.reste[:n]
            return n
        try:
            return self.sock.recv_into(b)
        except OSError:
            return 0


class ClientWs:
    """Client WebSocket minimal (RFC 6455) du banc : poignée de main par une requête brute, puis
    un fil qui relève les trames du serveur. Trames du client masquées (clé fixe : le banc
    compare des réponses, pas l'aléa du client)."""

    def __init__(self, port, octets, delai=10):
        import threading
        self.s = socket.create_connection(('127.0.0.1', port), timeout=delai)
        self.s.sendall(octets)
        self.reponse = lire_reponse(self.s, delai, tete_seule=True)
        self.trames = []
        self.fermee = False
        self.fil = None
        if self.reponse['statut'] == 101:
            self.s.settimeout(None)
            self.fil = threading.Thread(target=self._lire, daemon=True)
            self.fil.start()

    def _lire(self):
        # Trames arrivées avec la réponse 101 d'abord, puis la socket.
        f = _io.BufferedReader(_AvecReste(self.reponse.get('reste', b''), self.s))
        try:
            while True:
                t = f.read(2)
                if len(t) < 2:
                    break
                op, n = t[0] & 15, t[1] & 127
                if n == 126:
                    n = int.from_bytes(f.read(2), 'big')
                elif n == 127:
                    n = int.from_bytes(f.read(8), 'big')
                charge = f.read(n)
                self.trames.append((op, charge))
        except OSError:
            pass
        self.fermee = True

    def envoyer(self, op, charge=b'', fin=True, masque=True, rsv=0):
        cle = b'\x01\x02\x03\x04'
        tete = bytes([(0x80 if fin else 0) | rsv | op])
        n = len(charge)
        m = 0x80 if masque else 0
        if n < 126:
            tete += bytes([m | n])
        elif n < 65536:
            tete += bytes([m | 126]) + n.to_bytes(2, 'big')
        else:
            tete += bytes([m | 127]) + n.to_bytes(8, 'big')
        if masque:
            tete += cle
            charge = bytes(b ^ cle[i % 4] for i, b in enumerate(charge))
        try:
            self.s.sendall(tete + charge)
        except OSError:
            pass

    def fermer(self, attente=2.0):
        if self.fil:
            self.fil.join(attente)
        try:
            self.s.close()
        except OSError:
            pass


def trames_normalisees(ws):
    """Événements reçus : JSON masqué (« at », horodatage de l'envoi) ; les événements « live »
    (toutes les 5 s, au rythme de chaque collecte) comparés comme ensemble de valeurs distinctes,
    les autres dans l'ordre ; pongs et fermeture par le serveur notés."""
    autres, live = [], set()
    for op, charge in ws.trames:
        if op == 1:
            try:
                ev = json.loads(charge)
            except ValueError:
                autres.append({'texte illisible': charge.decode('utf-8', 'replace')})
                continue
            if isinstance(ev, dict) and 'at' in ev:
                ev['at'] = '<at>'
            if isinstance(ev, dict) and isinstance(ev.get('key'), str):
                ev['key'] = re.sub(r'^(base:state:[^:]*:[a-z]+):\d+$', r'\1:<horodatage>', ev['key'])
            if isinstance(ev, dict) and ev.get('type') == 'live':
                live.add(json.dumps(ev, sort_keys=True))
            else:
                autres.append(ev)
        elif op == 10:
            autres.append({'pong': charge.decode('latin-1')})
        else:
            autres.append({'trame': op, 'charge': charge.hex()})
    return {'evenements': autres, 'live': sorted(live), 'fermee_par_le_serveur': ws.fermee}


def code_totp_de(variables, nom):
    """${TOTP_DE:nom} : code TOTP du secret base32 capturé par CE hub (mfa::setup)."""
    import base64
    s = variables.get(nom)
    if not isinstance(s, str):
        return '${TOTP_DE:' + nom + '}'
    return totp(base64.b32decode(s + '=' * (-len(s) % 8)).hex())


# Aléas et clés de Station d'un passage (contrat 20), tirés au premier usage, communs aux deux hubs.
ALEAS = {}
CLES_STATION = {}


def alea(nom, n=32):
    if nom not in ALEAS:
        ALEAS[nom] = secrets.token_bytes(n)
    return ALEAS[nom]


def cle_station(nom):
    """Clé Ed25519 d'une Station d'essai : (fichier PEM privé, « ed25519:<base64> »)."""
    import base64
    import tempfile
    if nom not in CLES_STATION:
        d = Path(tempfile.mkdtemp(prefix='hubc3c-station-'))
        k = d / 'cle.pem'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'ed25519', '-out', str(k)],
                       check=True, capture_output=True, timeout=30)
        pub = subprocess.run(['openssl', 'pkey', '-in', str(k), '-pubout', '-outform', 'DER'],
                             check=True, capture_output=True, timeout=30).stdout[-32:]
        CLES_STATION[nom] = (k, 'ed25519:' + base64.b64encode(pub).decode())
    return CLES_STATION[nom]


def signer_station(nom, message):
    import base64
    k, _ = cle_station(nom)
    m = k.parent / 'msg'
    m.write_bytes(message)
    sig = subprocess.run(['openssl', 'pkeyutl', '-sign', '-inkey', str(k), '-rawin', '-in', str(m)],
                         check=True, capture_output=True, timeout=30).stdout
    return base64.b64encode(sig).decode()


def substituer_aleas(v):
    """${ALEA_B64:nom:n} (n octets tirés au hasard, base64), ${ALEA_SHA:nom[:n]} (SHA-256
    hexadécimal des mêmes octets ; n au premier usage, 32 par défaut), ${CLE_PUB:nom} (clé publique de la Station d'essai `nom`)."""
    import base64
    import hashlib
    v = re.sub(r'\$\{ALEA_B64:([A-Za-z0-9_]+):([0-9]+)\}',
               lambda m: base64.b64encode(alea(m.group(1), int(m.group(2)))).decode(), v)
    v = re.sub(r'\$\{ALEA_SHA:([A-Za-z0-9_]+)(?::([0-9]+))?\}',
               lambda m: hashlib.sha256(alea(m.group(1), int(m.group(2) or 32))).hexdigest(), v)
    return re.sub(r'\$\{CLE_PUB:([A-Za-z0-9_]+)\}', lambda m: cle_station(m.group(1))[1], v)


def substituer(v, variables):
    if isinstance(v, str):
        v = substituer_aleas(v)
        v = re.sub(r'\$\{TOTP_DE:([A-Za-z0-9_]+)\}', lambda m: code_totp_de(variables, m.group(1)), v)
        return re.sub(r'\$\{([A-Za-z0-9_]+)\}', lambda m: str(variables.get(m.group(1), m.group(0))), v)
    if isinstance(v, list):
        return [substituer(x, variables) for x in v]
    if isinstance(v, dict):
        return {k: substituer(x, variables) for k, x in v.items()}
    return v


def construire(req, variables, port):
    """Octets de la requête. `brut` : octets donnés tels quels (cas limites du protocole)."""
    if 'brut' in req:
        return substituer(req['brut'], variables).encode('utf-8', 'surrogateescape')
    methode = req.get('methode', 'GET')
    chemin = substituer(req['chemin'], variables)
    entetes = [('Host', f'127.0.0.1:{port}')]
    corps = b''
    if 'json' in req:
        corps = json.dumps(substituer(req['json'], variables), ensure_ascii=False).encode()
        entetes.append(('Content-Type', 'application/json'))
    elif 'corps' in req:
        corps = substituer(req['corps'], variables).encode()
    elif 'corps_hex' in req:
        # corps binaire (binaire ELF, paquet de firmware) : octets donnés en hexadécimal, ou
        # {"hex": préfixe, "taille": n} complété par des octets fixes jusqu'à n.
        h = substituer(req['corps_hex'], variables)
        if isinstance(h, dict):
            corps = bytes.fromhex(h['hex'])
            corps += bytes((i * 7 + 3) % 256 for i in range(max(0, h.get('taille', 0) - len(corps))))
        else:
            corps = bytes.fromhex(h)
    for k, v in substituer(req.get('entetes', {}), variables).items():
        entetes = [(a, b) for a, b in entetes if a.lower() != k.lower()]
        if v is not None:
            entetes.append((k, v))
    if 'signer' in req:
        # Requête signée par la Station d'essai (contrat 20, § 20.4) : X-Pairing-Time et
        # X-Pairing-Signature sur « rtkc-pairing-v1 MÉTHODE CHEMIN T SHA256(corps) ».
        import hashlib
        o = req['signer']
        t = str(int(time.time()) + int(o.get('decalage_s', 0)))
        signe = substituer(o.get('chemin', chemin.split('?')[0]), variables)
        msg = f"rtkc-pairing-v1 {o.get('methode', methode)} {signe} {t} {hashlib.sha256(corps).hexdigest()}"
        sig = signer_station(o['cle'], msg.encode())
        if o.get('abimer'):
            sig = ('B' if sig[0] == 'A' else 'A') + sig[1:]
        entetes += [('X-Pairing-Time', o.get('temps', t)), ('X-Pairing-Signature', sig)]
    if corps or methode in ('POST', 'PUT', 'PATCH'):
        entetes.append(('Content-Length', str(len(corps))))
    tete = f'{methode} {chemin} HTTP/1.1\r\n' + ''.join(f'{k}: {v}\r\n' for k, v in entetes)
    return tete.encode('utf-8') + b'\r\n' + corps


# ----------------------------------------------------------------------------- normalisation

ECARTS_C = ICI / 'ecarts_c.json'


def regles():
    """Règles du banc (regles.json), plus les ajouts propres au C déclarés dans ecarts_c.json :
    ses tables s'ajoutent à `ecarts_voulus` (lignes mises de côté des deux côtés, le Rust n'en ayant
    pas), ses champs sont retirés des réponses du C seulement (ecart_c_champs)."""
    rg = json.loads(REGLES.read_text())
    ec = json.loads(ECARTS_C.read_text()) if ECARTS_C.exists() else {}
    rg['couverture_vbs'] = ec.get('couverture_vbs', {})
    rg['obstacles'] = ec.get('obstacles', {})
    voulus = rg.setdefault('ecarts_voulus', {})
    for t, es in ec.get('tables', {}).items():
        # Une entrée par table, ou une liste d'entrées (chacune avec sa raison et son commit).
        for e in (es if isinstance(es, list) else [es]):
            voulus[t] = f'({voulus[t]}) OR ({e["ou"]})' if t in voulus else e['ou']
    rg['migrations_requises'] = [e for e in ec.get('tables', {}).get('_sqlx_migrations', ())
                                 if e.get('requise')]
    rg['ecarts_c_champs'] = ec.get('champs', [])
    # Éléments ajoutés par le C à une liste, et valeurs voulues autres (ecart_c_elements, ecart_c_valeurs).
    rg['ecarts_c_elements'] = ec.get('elements', [])
    rg['ecarts_c_valeurs'] = ec.get('valeurs', [])
    # Score d'une base muette : champs ajoutés par le C dans chaque base, score rendu null (ecart_c_scores).
    rg['ecarts_c_scores'] = ec.get('scores', [])
    # Réponses entières et lignes de journal propres au C, limitées aux scénarios nommés
    # (regles_scenario les retient pour le scénario joué).
    rg['ecarts_c_reponses_tous'] = ec.get('reponses', [])
    rg['ecarts_c_journaux_tous'] = ec.get('journaux', {})
    # Requêtes nommées d'un scénario que le hub C traite autrement, voulu (ecart_c_requete).
    rg['ecarts_c_requetes_tous'] = ec.get('requetes', [])
    # Commandes hubctl nommées dont le code de sortie est voulu autre côté C (ecart_c_commande).
    rg['ecarts_c_commandes_tous'] = ec.get('commandes', [])
    rg['ecart_versions_station'] = ec.get('versions_station', {})
    rg['ecart_duree_surveillance'] = ec.get('duree_surveillance', {})
    # Champs ajoutés au corps JSON d'une requête nommée, pour le hub C seulement (ecart_c_corps).
    rg['ecarts_c_corps_tous'] = ec.get('corps_c', [])
    # Réglages propres au C posés dans SA base avant son démarrage (ecart_c_sql_avant).
    rg['ecarts_c_sql_avant'] = ec.get('sql_avant_c', [])
    # Variables propres au C, posées pour lui seul dans des scénarios nommés (ecart_c_environnement).
    rg['ecarts_c_environnement_tous'] = ec.get('environnement_c', [])
    # Migrations changées ou colonnes retirées après le gel de la référence (bases_rejouees).
    rg['ecarts_c_empreintes'] = ec.get('empreintes_migrations', [])
    rg['ecarts_c_colonnes'] = ec.get('colonnes_retirees', [])
    rg['ecarts_c_colonnes_defaut'] = ec.get('colonnes_par_defaut', [])
    # Contexte envoyé au fournisseur d'IA : mêmes ajouts que la réponse déclarée (contexte_ia_c).
    rg['ecarts_c_contexte_ia'] = ec.get('contexte_ia', [])
    # Référence figée publiée sous le nouveau nom (copie_publique.py) : au rejeu seulement.
    rg['copie_publique'] = copie_publique.charger()
    # Lignes que le Rust garde et que le C, voulu, efface, limitées aux scénarios nommés.
    rg['ecart_fin_recu'] = ec.get('fin_recu', {})
    rg['ecarts_c_lignes_rust_tous'] = ec.get('lignes_rust', [])
    # Repère écrit avec chaque position, date et vitesse vides (ecart_c_repere_base, ecart_c_repere_reponse).
    rg['ecart_c_repere'] = ec.get('repere_reference')
    # Textes en base que le C écrit autrement, voulu, limités aux scénarios nommés.
    rg['ecarts_c_textes_rust_tous'] = ec.get('textes_rust', [])
    rg['ecarts_c_lignes_ajoutees_tous'] = ec.get('lignes_ajoutees', [])
    # Contexte et consigne de l'IA que le C écrit autrement ; colonnes et valeurs voulues autres en base :
    # limités aux scénarios nommés (ecart_c_contexte_ia_textes, ecart_c_colonnes_ajoutees, ecart_c_valeurs_base).
    rg['ecarts_c_contexte_ia_textes_tous'] = ec.get('contexte_ia_textes', [])
    rg['ecarts_c_colonnes_ajoutees_tous'] = ec.get('colonnes_ajoutees', [])
    rg['ecarts_c_valeurs_base_tous'] = ec.get('valeurs_base', [])
    rg['ecarts_c_propositions_ia_tous'] = ec.get('propositions_ia', [])
    rg['ecarts_c_jetons_rapides_tous'] = ec.get('jetons_rapides', [])
    rg['ecarts_c_notifications_tous'] = ec.get('notifications', [])
    rg['ecarts_c_ordres_tous'] = ec.get('ordres', [])
    rg['ecarts_c_fichiers_caster'] = ec.get('fichiers_caster', [])
    # Lignes d'un fichier du caster que le C écrit autrement, voulu, limitées aux scénarios nommés.
    rg['ecarts_c_lignes_caster_tous'] = ec.get('lignes_caster', [])
    rg['ecarts_c_cadre_vbs'] = ec.get('cadre_vbs', [])
    # Date du journal annoncée par les calculs PPK du hub C.
    rg['ecarts_c_date_ppk_tous'] = ec.get('date_ppk', [])
    return rg


def dire_copie(rubrique, dits):
    for d in dits:
        print(f'  copie publique (copie_publique.json, {rubrique}) : {d}')


def reference_liaison(demande):
    """Le client historique n'a pas activé l'attente longue. Tous les autres motifs restent exigés."""
    demande['attente_longue'] = False
    if demande.get('proposed') == ['EXIST1'] and demande.get('state') == 'pending':
        motifs = (demande.get('auto_checks') or {}).get('reasons', [])
        if motifs and motifs[0] == MOTIF_OCCUPE:
            del motifs[0]
    if demande.get('state') == 'pending':
        demande['auto_checks']['reasons'].append(PLAFOND_LIAISON)
    return demande


PLAFOND_LIAISON = 'plafond par adresse atteint (2 en 24 h)'
MOTIF_OCCUPE = ("le nom « EXIST1 » est déjà pris : une base existante "
                "ne se relie qu'avec l'accord de l'administrateur")


VALEUR_NOMMEE = re.compile(r'(?<!\\)(":\s*)\$\{(\w+)\}(?=\s*[,}\]])')
VALEUR_RENDUE = re.compile(r'"\\u0001(\w+)"')


def lire_ligne(l):
    """Ligne d'un relevé : une valeur du passage masquée hors chaîne (« "remote_port": ${NOM} »,
    Juge.masquer) n'est plus du JSON ; elle est lue comme une marque, rendue par ecrire_ligne."""
    return json.loads(VALEUR_NOMMEE.sub(r'\1"\\u0001\2"', l))


def ecrire_ligne(x):
    return VALEUR_RENDUE.sub(r'${\1}', json.dumps(x, sort_keys=True, ensure_ascii=False))


def bases_rejouees(rg, scen):
    """Rejeu contre la référence figée : (ajuster_ref, ajuster) des relevés des bases.

    - empreintes_migrations (ecarts_c.json) : une migration changée après le gel garde, dans le relevé
      du hub rejoué, l'empreinte de la référence SI ET SEULEMENT SI elle a exactement l'empreinte
      déclarée ; toute autre empreinte reste un écart ;
    - colonnes_retirees (ecarts_c.json) : colonne retirée par une migration propre au C après le gel ;
      ajoutée au relevé du hub rejoué avec la valeur déclarée (null), que la référence doit porter ;
    - colonnes_par_defaut (ecarts_c.json) : colonne ajoutée par une migration propre au C après le gel ;
      retirée du relevé du hub rejoué SI ET SEULEMENT SI elle a la valeur déclarée (celle par défaut) ;
      toute autre valeur reste un écart ;
    - longueurs_texte (copie_publique.json) : nombre dérivé d'un texte que la publication a réécrit
      dans la référence, mis de côté des deux côtés dans le scénario déclaré."""
    champs = [(t, c) for t, c in copie_publique.champs_non_compares(rg.get('copie_publique'), scen.get('nom', ''))
              if t]

    tables_c = {'_sqlx_migrations'} | {e['table'] for k in ('ecarts_c_colonnes', 'ecarts_c_colonnes_defaut')
                                          for e in rg.get(k, ())} | {t for t, _ in champs}

    def lignes(rel, fonction, quelles):
        # Seules les tables touchées par une déclaration sont relues et réécrites.
        if not isinstance(rel, dict):
            return rel
        out = dict(rel)
        for t, rows in rel.items():
            if t in quelles and isinstance(rows, list):
                out[t] = sorted(fonction(t, rows))
        return out

    def masquer(t, rows):
        out = []
        for l in rows:
            r = lire_ligne(l)
            for t2, c in champs:
                if t2 == t and isinstance(r.get(c), (int, float)) and not isinstance(r.get(c), bool):
                    r[c] = copie_publique.NON_COMPARE
            out.append(ecrire_ligne(r))
        return out

    def ajuster_ref(r):
        # Tables relues des deux côtés, remises dans l'ordre du relevé (lignes triées) : la
        # publication a réécrit des textes de la référence sans la retrier.
        r2 = lignes(r, masquer, tables_c)
        if (r2 and 'pairing_requests' in r2
                and any(e.get('contrat') == 'liaison' and scen.get('nom') in e['scenarios']
                        for e in rg.get('ecarts_c_requetes_tous', ()))):
            r2['pairing_requests'] = sorted(ecrire_ligne(reference_liaison(lire_ligne(l)))
                                           for l in r2['pairing_requests'])
        n = sum(1 for t, rows in (r2 or {}).items() if isinstance(rows, list) for l in rows
                if copie_publique.NON_COMPARE in l)
        if n:
            dire_copie('longueurs_texte', [f'{n} valeur(s) {", ".join(f"{t}.{c}" for t, c in champs)} de la référence '
                                           'non comparée(s) (texte réécrit à la publication)'])
        return r2

    def ajuster(r, v):
        def c_side(t, rows):
            out = []
            for l in masquer(t, rows):
                x = lire_ligne(l)
                if t == '_sqlx_migrations':
                    for e in rg.get('ecarts_c_empreintes', ()):
                        if x.get('version') == e['version'] and x.get('checksum') == '\\x' + e['c']:
                            x['checksum'] = '\\x' + e['rust']
                            print(f'  écart voulu déclaré, migration {e["version"]} : empreinte du C '
                                  f'{e["c"][:12]}… remplacée par celle de la référence {e["rust"][:12]}… '
                                  f'(empreintes_migrations de ecarts_c.json, {e["commit"]})')
                for e in rg.get('ecarts_c_colonnes', ()):
                    if e['table'] == t:
                        for c in e['colonnes']:
                            if c not in x:
                                x[c] = e.get('valeur')
                for e in rg.get('ecarts_c_colonnes_defaut', ()):
                    if e['table'] == t and e['colonne'] in x and x[e['colonne']] is e['valeur']:
                        del x[e['colonne']]
                out.append(ecrire_ligne(x))
            return out
        v2 = lignes(v, c_side, tables_c)
        for e in rg.get('ecarts_c_colonnes', ()):
            n = len((v2 or {}).get(e['table'], ()))
            if n:
                print(f'  écart voulu déclaré, table {e["table"]} : colonnes {", ".join(e["colonnes"])} retirées par le C, '
                      f'remises à {json.dumps(e.get("valeur"))} sur {n} ligne(s) (colonnes_retirees de ecarts_c.json, '
                      f'{e["commit"]})')
        for e in rg.get('ecarts_c_colonnes_defaut', ()):
            n = len((v2 or {}).get(e['table'], ()))
            if n:
                print(f'  écart voulu déclaré, table {e["table"]} : colonne {e["colonne"]} ajoutée par le C, retirée si elle vaut '
                      f'{json.dumps(e["valeur"])} ({n} ligne(s) lue(s), colonnes_par_defaut de ecarts_c.json)')
        return v2
    return ajuster_ref, ajuster


def contexte_ia_c(appels, rg):
    """Appels du hub C au fournisseur d'IA : dans le contexte (JSON du résumé de situation, dans le
    premier message), les ajouts déclarés pour la réponse qui le porte (rubrique « scores » de
    ecarts_c.json, chemin donné par « contexte_ia ») sont retirés comme dans la réponse, texte compris.
    Un contexte qui ne se corrige pas reste tel quel (l'écart le dira). Rend les déclarations dites."""
    dits = []
    for e in rg.get('ecarts_c_contexte_ia', ()):
        req = {'methode': 'GET', 'chemin': e['chemin']}
        n = 0
        for a in appels if isinstance(appels, list) else ():
            try:
                m = a['corps']['messages'][0]
                tete, json_txt = m['content'].split(e['debut'], 1)
                json_txt, queue = json_txt.split(e['fin'], 1)
                obj = json.loads(json_txt)
            except (KeyError, IndexError, TypeError, ValueError, AttributeError):
                continue
            rep = {'corps': obj, 'texte': json_txt}
            if not ecart_c_scores(rep, req, rg) or rep.get('texte') is None:
                continue
            m['content'] = tete + e['debut'] + rep['texte'] + e['fin'] + queue
            n += 1
        if n:
            dits.append(f'{n} contexte(s) envoyé(s) au fournisseur d\'IA : ajouts de « {e["chemin"]} » retirés '
                        f'(contexte_ia de ecarts_c.json, {e["commit"]})')
    return dits


def ecart_c_contexte_ia_textes(appels, rg):
    """Appels du hub Rust au fournisseur d'IA, tels que le hub C doit les écrire (ecarts_c.json, rubrique
    « contexte_ia_textes », scénarios nommés) : la phrase `consigne.rust`, présente une fois dans la
    consigne, devient `consigne.c` ; dans chaque objet nommé par `champs`, les champs déclarés et non nuls
    passent sous la clé `cle` ; dans la liste `rapports.liste`, un élément par `code`, avec la somme des
    `compte`, le code sous la clé `cle`, rien d'autre. Le texte est réécrit comme serde_json ; ensuite tout
    est comparé octet pour octet : le C qui reviendrait à l'ancienne forme est un écart. Un appel sans la
    phrase ou sans contexte lisible, un champ ou des rapports jamais trouvés (déclaration périmée) aussi.
    Rend (appels, écarts)."""
    fautes = []
    if not isinstance(appels, list):
        return appels, fautes

    def ecrire(v):
        return json.dumps(v, ensure_ascii=False, sort_keys=True, separators=(',', ':'))
    for e in rg.get('ecarts_c_contexte_ia_textes', ()):
        ou = f'(contexte_ia_textes de ecarts_c.json, {e["commit"]})'
        cle, l = e['cle'], e['rapports']
        servis = {f'{o}.{k}': 0 for o, ks in e['champs'].items() for k in ks}
        servis[l['liste']] = 0
        sortie = []
        for i, a in enumerate(appels):
            try:
                a = json.loads(json.dumps(a))
                consigne, m = a['corps']['system'], a['corps']['messages'][0]
                tete, reste = m['content'].split(e['debut'], 1)
                txt, queue = reste.split(e['fin'], 1)
                ctx = json.loads(txt)
                if tete or consigne.count(e['consigne']['rust']) != 1 or not isinstance(ctx, dict) or ecrire(ctx) != txt:
                    raise ValueError
                rapports = {}
                for x in ctx.get(l['liste'], ()):
                    rapports[x[l['code']]] = rapports.get(x[l['code']], 0) + x[l['compte']]
            except (KeyError, IndexError, TypeError, ValueError, AttributeError):
                fautes.append(f'appel {i + 1} du Rust au fournisseur d’IA : consigne ou contexte inattendu {ou}')
                sortie.append(appels[i])
                continue
            a['corps']['system'] = consigne.replace(e['consigne']['rust'], e['consigne']['c'])
            for o, ks in e['champs'].items():
                objet = ctx.get(o)
                deplaces = {k: objet.pop(k) for k in ks if objet.get(k) is not None} if isinstance(objet, dict) else {}
                for k in deplaces:
                    servis[f'{o}.{k}'] += 1
                if deplaces:
                    objet[cle] = deplaces
            if rapports:
                servis[l['liste']] += 1
                # même ordre que le C : nombre décroissant, puis code
                ctx[l['liste']] = [{l['compte']: n, cle: {l['code']: c}}
                                   for c, n in sorted(rapports.items(), key=lambda x: (-x[1], x[0]))]
            m['content'] = tete + e['debut'] + ecrire(ctx) + e['fin'] + queue
            sortie.append(a)
        fautes += [f'déclaration sans effet : « {k} » jamais trouvé dans les contextes du Rust {ou}'
                   for k, n in servis.items() if not n]
        print(f'  écart voulu déclaré : {len(sortie)} appel(s) du Rust au fournisseur d\'IA attendus du C avec sa '
              f'consigne et ses textes extérieurs sous « {cle} » {ou}')
        appels = sortie
    return appels, fautes


def empreintes_contexte_ia(bruts, debut, fin):
    """Empreinte SHA-256 du contexte de chaque appel reçu par le faux fournisseur d'IA (`bruts` : corps
    tels quels), le texte entre `debut` et `fin` du premier message ; None si l'appel ne se lit pas."""
    import hashlib
    out = []
    for corps in bruts:
        try:
            txt = json.loads(corps)['messages'][0]['content'].split(debut, 1)[1].split(fin, 1)[0]
            out.append(hashlib.sha256(txt.encode()).hexdigest())
        except (KeyError, IndexError, TypeError, ValueError, AttributeError):
            out.append(None)
    return out


def ecart_c_sql_avant(rg, cote):
    """Requêtes SQL de la rubrique « sql_avant_c » de ecarts_c.json, à poser dans la base du hub C
    seulement, avant son démarrage : réglage d'une fonction PROPRE au C, allumée par défaut, que le
    Rust n'a pas et qui changerait ce qu'il fait dans les scénarios (le banc compare ce que les deux
    hubs ont en commun ; la fonction propre au C a ses propres essais, nommés dans l'entrée). Jamais
    pour le Rust (témoin, gel). Les lignes ainsi posées se déclarent aussi dans « tables »."""
    if cote == 'rust':
        return []
    return [e['sql'] for e in (rg or {}).get('ecarts_c_sql_avant', ())]


def ecart_c_environnement(rg, cote):
    """Variables d'environnement de la rubrique « environnement_c » de ecarts_c.json pour le scénario joué :
    interrupteur d'une fonction que le Rust ouvre toujours et que le C éteint d'origine. Posées pour le hub C
    seulement ; ses réponses restent toutes comparées à celles du Rust."""
    if cote == 'rust':
        return {}
    return {k: v for e in (rg or {}).get('ecarts_c_environnement', ()) for k, v in e['variables'].items()}


def entrees_journaux_c(journaux):
    """Toutes les entrées `journaux` de ecarts_c.json : une par table, ou une liste par table (chacune
    avec ses scénarios, sa raison et son commit)."""
    return [e for es in journaux.values() for e in (es if isinstance(es, list) else [es])]


def journal_c_du_scenario(es, nom):
    """Entrée `journaux` d'une table pour le scénario `nom`, ou None. Plusieurs entrées valent pour le
    même scénario : leurs lignes sont réunies (« ou » de chacune), numéro et lecture de la première."""
    es = [e for e in (es if isinstance(es, list) else [es]) if nom in e.get('scenarios', ())]
    if len(es) <= 1:
        return es[0] if es else None
    return dict(es[0], ou=' OR '.join(f'({e["ou"]})' for e in es), commit=', '.join(e['commit'] for e in es))


def ecarts_c_du_scenario(rg, nom):
    """Entrées `reponses` et `journaux` de ecarts_c.json qui valent pour le scénario `nom`."""
    rg['ecarts_c_reponses'] = [e for e in rg.get('ecarts_c_reponses_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_journaux'] = {t: e for t, e in ((t, journal_c_du_scenario(es, nom))
                                                 for t, es in rg.get('ecarts_c_journaux_tous', {}).items()) if e}
    rg['ecarts_c_requetes'] = [e for e in rg.get('ecarts_c_requetes_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_commandes'] = [e for e in rg.get('ecarts_c_commandes_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_corps'] = [e for e in rg.get('ecarts_c_corps_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_environnement'] = [e for e in rg.get('ecarts_c_environnement_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_lignes_rust'] = [e for e in rg.get('ecarts_c_lignes_rust_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_textes_rust'] = [e for e in rg.get('ecarts_c_textes_rust_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_lignes_ajoutees'] = [e for e in rg.get('ecarts_c_lignes_ajoutees_tous', ())
                                      if nom in e.get('scenarios', ())]
    for r in ('ecarts_c_contexte_ia_textes', 'ecarts_c_colonnes_ajoutees', 'ecarts_c_valeurs_base', 'ecarts_c_propositions_ia',
              'ecarts_c_jetons_rapides'):
        rg[r] = [e for e in rg.get(r + '_tous', ()) if nom in e.get('scenarios', ())]
    rg['ecarts_c_lignes_caster'] = [e for e in rg.get('ecarts_c_lignes_caster_tous', ())
                                    if nom in e.get('scenarios', ())]
    rg['scenario_c'] = nom
    rg['ecarts_c_date_ppk'] = [e for e in rg.get('ecarts_c_date_ppk_tous', ()) if nom in e.get('scenarios', ())]
    return rg


# ---- Requêtes propres au hub C (ecarts_c.json, rubrique « requetes ») ----
# Chaque entrée nomme ses scénarios et ses requêtes (champ « nom » des requêtes du scénario), sa
# raison et la décision qui l'a voulue, et dit ce que fait le hub C à la place, au choix ou ensemble :
#   - « chemin_c » : la requête est envoyée au hub C à cette autre adresse ; sa réponse est comparée
#     à celle du Rust comme une autre (avec les remplacements ci-dessous s'il y en a) ;
#   - « remplacements » : [{rust, c, fois}] : le texte `rust` est EXACTEMENT `fois` fois dans le corps
#     du Rust (ancien comportement vérifié), y est remplacé par `c` (dans l'ordre de la liste), et le
#     résultat doit être le corps du C, octet pour octet (corps JSON : dans chaque chaîne) ;
#   - « rust » et « c » : {statut, contient?, type?} : rien n'est comparé entre les deux réponses ;
#     celle du Rust doit être celle qui est déclarée (ancien comportement), celle du C aussi (nouveau).
#   - « contrat » : la réponse complète du C doit être celle du Rust après une transformation
#     vérifiée et limitée à la requête nommée (voir ecart_c_contrat).
#   - « corps_depot » : chemin d'un fichier du dépôt, corrigé depuis le gel : le corps du C doit être
#     ce fichier, octet pour octet, et celui du Rust en différer (sinon déclaration à retirer). Le
#     reste de la réponse (statut, en-têtes) est comparé comme une autre.
#   - « sql_avant » et « sql_apres » (ensemble, en plus de l'un des précédents) : requêtes SQL posées
#     dans la base du hub C seulement, juste avant et juste après la requête nommée, quand le C exige
#     un état que le scénario figé ne donne pas ; la seconde remet l'état du scénario, et toute la
#     base reste comparée ensuite.
# Jamais appliquée quand c'est le Rust qui rejoue (témoin, pas à pas Rust contre Rust). Une entrée
# dont une requête n'a pas servi pendant le scénario est un écart (déclaration en trop ou périmée).


def ecarts_c_scenarios_inconnus(rg):
    """Écarts : entrée de ecarts_c.json qui nomme un scénario absent de
    banc/scenarios (déclaration qui ne servirait jamais)."""
    noms = {f.stem for f in SCENARIOS.glob('*.json')}
    entrees = list(rg.get('ecarts_c_reponses_tous', ())) + entrees_journaux_c(rg.get('ecarts_c_journaux_tous', {})) \
        + list(rg.get('ecarts_c_requetes_tous', ())) + list(rg.get('ecarts_c_lignes_rust_tous', ())) \
        + list(rg.get('ecarts_c_corps_tous', ())) + list(rg.get('ecarts_c_textes_rust_tous', ())) \
        + list(rg.get('ecarts_c_lignes_ajoutees_tous', ())) + list(rg.get('ecarts_c_contexte_ia_textes_tous', ())) \
        + list(rg.get('ecarts_c_colonnes_ajoutees_tous', ())) + list(rg.get('ecarts_c_valeurs_base_tous', ())) \
        + list(rg.get('ecarts_c_propositions_ia_tous', ())) + list(rg.get('ecarts_c_date_ppk_tous', ())) + list(rg.get('ecarts_c_environnement_tous', ())) + list(rg.get('ecarts_c_jetons_rapides_tous', ())) \
        + list(rg.get('ecarts_c_commandes_tous', ())) + list(rg.get('ecarts_c_lignes_caster_tous', ())) \
        + list(rg.get('ecarts_c_notifications_tous', ())) + list(rg.get('ecarts_c_ordres_tous', ()))
    entrees.append(rg.get('ecart_versions_station', {}))
    entrees.append(rg.get('ecart_duree_surveillance', {}))
    entrees.append(rg.get('ecart_fin_recu', {}))
    entrees += [{'scenarios': [e['scenario']]} for e in rg.get('ecarts_c_cadre_vbs', ())]
    return [f'ecarts_c.json : scénario « {s} » inconnu (déclaration qui ne servirait jamais)'
            for e in entrees for s in e.get('scenarios', ()) if s not in noms]


def nom_requete_c(req, i):
    """Nom d'une requête dans ecarts_c.json : son « nom », sinon « #N » (rang à partir de 1)."""
    return req.get('nom') or f'#{i + 1}'


def ecart_c_requete(req, i, rg):
    """Entrée « requetes » de ecarts_c.json pour la requête de rang `i` du scénario joué, ou None."""
    for e in rg.get('ecarts_c_requetes', ()):
        if nom_requete_c(req, i) in e['requetes']:
            return e
    return None


def ecart_c_requetes_controle(scen, rg):
    """Entrées « requetes » du scénario : chaque requête nommée doit exister dans le scénario, une
    seule fois. Rend les écarts (déclaration fausse)."""
    noms = [nom_requete_c(r, i) for i, r in enumerate(scen.get('requetes', []))]
    out = []
    for e in rg.get('ecarts_c_requetes', ()):
        for n in e['requetes']:
            if noms.count(n) != 1:
                out.append(f'ecarts_c.json, requetes : « {n} » trouvée {noms.count(n)} fois dans le scénario '
                           f'{scen.get("nom")} (une fois attendue)')
        if not any(k in e for k in ('chemin_c', 'remplacements', 'c', 'contrat', 'corps_depot')):
            out.append('ecarts_c.json, requetes : entrée sans chemin_c, remplacements, c, contrat ni corps_depot '
                       f'({e["requetes"]})')
        if 'corps_depot' in e and any(k in e for k in ('c', 'rust', 'remplacements', 'contrat')):
            out.append(f'ecarts_c.json, requetes : « corps_depot » ne se mêle pas à d\'autres attentes ({e["requetes"]})')
        if 'contrat' in e and any(k in e for k in ('c', 'rust', 'remplacements', 'chemin_c')):
            out.append('ecarts_c.json : contrat incompatible avec une autre transformation')
        if ('sql_avant' in e) != ('sql_apres' in e):
            out.append(f'ecarts_c.json, requetes : « sql_avant » et « sql_apres » vont ensemble ({e["requetes"]})')
        if ('c' in e) != ('rust' in e):
            out.append(f'ecarts_c.json, requetes : « c » et « rust » vont ensemble ({e["requetes"]})')
    return out


# ---- Code de sortie propre au hub C (ecarts_c.json, rubrique « commandes ») ----
# Étape `commande` (hubctl) dont le C sort, voulu, avec un autre code que le Rust. Chaque entrée nomme
# ses scénarios et ses commandes (champ « nom »), sa raison et sa décision, et donne les deux codes :
# « rust » (ancien comportement, vérifié) et « c » (nouveau, vérifié). Rien d'autre n'est mis de côté :
# stdout, stderr et appels au contrôleur restent comparés. Jamais appliquée quand c'est le Rust qui
# joue. Refusé (écart) : commande absente ou en double, codes absents ou égaux, commande nommée deux
# fois, entrée qui n'a pas servi pendant le scénario.


def ecart_c_commandes_controle(scen, rg):
    """Écarts : déclarations « commandes » fausses pour ce scénario."""
    noms = [r.get('nom') for r in scen.get('requetes', []) if 'commande' in r]
    vus, out = set(), []
    for e in rg.get('ecarts_c_commandes', ()):
        if type(e.get('rust')) is not int or type(e.get('c')) is not int or e['rust'] == e['c']:
            out.append(f'ecarts_c.json, commandes : codes « rust » et « c » absents ou égaux ({e["commandes"]})')
        for n in e['commandes']:
            if noms.count(n) != 1:
                out.append(f'ecarts_c.json, commandes : « {n} » trouvée {noms.count(n)} fois dans le scénario '
                           f'{scen.get("nom")} (une fois attendue)')
            if n in vus:
                out.append(f'ecarts_c.json, commandes : « {n} » nommée deux fois')
            vus.add(n)
    return out


def ecart_c_commande(a, b, req, rg):
    """(b, écarts, entrée) : `b` (hub C) avec le code du Rust si, et seulement si, les deux codes sont
    ceux de la déclaration ; sinon `b` tel quel et l'écart dit. Entrée None : commande non déclarée."""
    for e in rg.get('ecarts_c_commandes', ()):
        if req.get('nom') not in e['commandes']:
            continue
        out = [f'écart voulu (ecarts_c.json) : le {cote} sort avec {r.get("code")} (déclaré : {e[cle]})'
               for cote, cle, r in (('Rust', 'rust', a), ('C', 'c', b)) if r.get('code') != e[cle]]
        return (b if out else dict(b, code=a['code'])), out, e
    return b, [], None


# ---- Corps propre au hub C (ecarts_c.json, rubrique « corps_c ») ----
# Le hub C exige parfois un champ que le Rust n'a pas (exemple : « current_password » pour changer
# SON courriel). Le scénario figé ne le donne pas : sans lui, le C refuserait la requête et toute la
# suite du scénario divergerait (adresse jamais enregistrée, courriels jamais envoyés), la comparaison
# perdrait sa valeur. Chaque entrée nomme ses scénarios et ses requêtes (champ « nom »), sa raison et
# sa décision, et donne « json » : les champs AJOUTÉS au corps JSON envoyé au hub C, et à lui seul
# (${...} remplacés comme dans le scénario, avec les variables du hub C). La réponse est ensuite
# comparée à celle du Rust comme une autre : rien n'est mis de côté. Jamais appliquée quand c'est le
# Rust qui joue. Refusé (écart) : requête absente ou en double, requête sans corps « json » objet,
# champ déjà présent dans le scénario (on ajoute, on ne remplace jamais), requête nommée par deux
# entrées, entrée qui n'a pas servi pendant le scénario.


def ecart_c_corps(req, i, rg):
    """Entrée « corps_c » de ecarts_c.json pour la requête de rang `i` du scénario joué, ou None."""
    for e in rg.get('ecarts_c_corps', ()):
        if nom_requete_c(req, i) in e['requetes']:
            return e
    return None


def ecart_c_corps_controle(scen, rg):
    """Entrées « corps_c » du scénario : chaque requête nommée existe une seule fois, a un corps
    « json » objet, et aucun champ ajouté n'y est déjà. Rend les écarts (déclaration fausse)."""
    reqs = scen.get('requetes', [])
    noms = [nom_requete_c(r, i) for i, r in enumerate(reqs)]
    out, vus = [], set()
    for e in rg.get('ecarts_c_corps', ()):
        ajout = e.get('json')
        if not isinstance(ajout, dict) or not ajout:
            out.append(f'ecarts_c.json, corps_c : entrée sans champ « json » à ajouter ({e["requetes"]})')
            ajout = {}
        for n in e['requetes']:
            if n in vus:
                out.append(f'ecarts_c.json, corps_c : « {n} » nommée par deux entrées (scénario {scen.get("nom")})')
            vus.add(n)
            if noms.count(n) != 1:
                out.append(f'ecarts_c.json, corps_c : « {n} » trouvée {noms.count(n)} fois dans le scénario '
                           f'{scen.get("nom")} (une fois attendue)')
                continue
            corps = reqs[noms.index(n)].get('json')
            if not isinstance(corps, dict):
                out.append(f'ecarts_c.json, corps_c : « {n} » n\'a pas de corps « json » objet dans le scénario '
                           f'{scen.get("nom")} (rien à compléter)')
                continue
            for k in ajout:
                if k in corps:
                    out.append(f'ecarts_c.json, corps_c : « {n} » a déjà le champ « {k} » dans le scénario '
                               f'{scen.get("nom")} (on ajoute, on ne remplace pas)')
    return out


def requete_corps_c(req, e):
    """La requête telle qu'elle part au hub C : son corps JSON, plus les champs de l'entrée « corps_c »."""
    return dict(req, json={**req['json'], **e['json']})


def ecart_c_corps_dire(e):
    """Phrase dite à chaque passage pour une entrée « corps_c » (noms des champs et valeurs telles
    qu'elles sont déclarées, « ${...} » non remplacé : jamais un secret du passage)."""
    champs = ', '.join(f'{k} = {json.dumps(v, ensure_ascii=False)}' for k, v in e['json'].items())
    return f'champ(s) ajouté(s) au corps envoyé au C seulement : {champs} ({e["decision"]}) : {e["raison"]}'


def _remplacer_partout(v, de, vers):
    """(valeur, nombre) : `de` remplacé par `vers` dans un texte, ou dans chaque chaîne d'un JSON."""
    if isinstance(v, str):
        return v.replace(de, vers), v.count(de)
    if isinstance(v, list):
        out, n = [], 0
        for x in v:
            y, m = _remplacer_partout(x, de, vers)
            out.append(y)
            n += m
        return out, n
    if isinstance(v, dict):
        out, n = {}, 0
        for k, x in v.items():
            y, m = _remplacer_partout(x, de, vers)
            out[k] = y
            n += m
        return out, n
    return v, 0


def ecart_c_remplacer(e, a):
    """Réponse du Rust `a` changée par les remplacements déclarés (copie) ; rend (copie, écarts) :
    un texte trouvé un autre nombre de fois que déclaré dans le corps du Rust est un écart."""
    a = json.loads(json.dumps(a))
    out = []
    for r in e.get('remplacements', ()):
        corps, n = _remplacer_partout(a.get('corps'), r['rust'], r['c'])
        if n != r['fois']:
            out.append(f'écart voulu (ecarts_c.json) : « {r["rust"]} » {n} fois dans la réponse du Rust '
                       f'(déclaré : {r["fois"]})')
        a['corps'] = corps
        if isinstance(a.get('texte'), str):
            a['texte'] = a['texte'].replace(r['rust'], r['c'])
    return a, out


def ecart_c_corps_depot(e, a, racine=ICI.parent.parent.parent):
    """Réponse du Rust `a` avec pour corps le fichier du dépôt nommé par `corps_depot` (copie) ;
    rend (copie, écarts)."""
    fichier = (racine / e['corps_depot']).read_bytes().decode('utf-8')
    out = []
    if a.get('corps') == fichier:
        out.append(f'écart voulu (ecarts_c.json) : le Rust sert déjà « {e["corps_depot"]} » '
                   '(déclaration à retirer)')
    a = {k: v for k, v in a.items() if k != 'texte'}
    a['corps'] = fichier
    return a, out


def ecart_c_verifier(attendu, rep, cote):
    """Écarts entre une réponse et ce qu'une déclaration « rust » ou « c » attend (vide : conforme)."""
    out = []
    if rep.get('statut') != attendu['statut']:
        out.append(f'écart voulu (ecarts_c.json) : le {cote} répond {rep.get("statut")} (déclaré : {attendu["statut"]})')
    corps = rep.get('corps')
    corps = corps if isinstance(corps, str) else json.dumps(corps, ensure_ascii=False)
    if 'contient' in attendu and attendu['contient'] not in corps:
        out.append(f'écart voulu (ecarts_c.json) : la réponse du {cote} ne contient pas « {attendu["contient"]} »')
    if 'type' in attendu and (rep.get('entetes') or {}).get('content-type') != [attendu['type']]:
        out.append(f'écart voulu (ecarts_c.json) : type {(rep.get("entetes") or {}).get("content-type")} '
                   f'chez le {cote} (déclaré : {attendu["type"]})')
    for k, v in attendu.get('entetes', {}).items():
        if (rep.get('entetes') or {}).get(k) != [v]:
            out.append(f'écart voulu (ecarts_c.json) : en-tête {k} {(rep.get("entetes") or {}).get(k)} '
                       f'chez le {cote} (déclaré : {v})')
    if attendu.get('corps_vide') and rep.get('corps') not in ('', None, b''):
        out.append(f'écart voulu (ecarts_c.json) : la réponse du {cote} a un corps (déclaré : aucun)')
    return out


def contrat_ppp(rg):
    return any(e.get('contrat') == 'ppp_atomique' for e in rg.get('ecarts_c_requetes', ()))


def refus_reglage_ppp(rg, req):
    return (contrat_ppp(rg) and req.get('methode') == 'PATCH'
            and req.get('chemin') == '/api/v1/ppp' and req.get('statut') in (400, 401, 403))


def non_convertie(rep, declaration, refus_ppp):
    """Une réponse déclarée ou un refus de réglages requis ne bénéficie jamais de la dispense 501."""
    return (not declaration and not refus_ppp and rep.get('statut') == 501
            and isinstance(rep.get('corps'), dict) and rep['corps'].get('code') == 'not_converted')


INDICATEURS_VBS = {'session_id', 'duration_s', 'vbs_active', 'ttff_s', 'virtual_mountpoint', 'fix_losses', 'fix_pct'}


def durees_vbs(st, db):
    # Le scénario crée 902 une heure après 901. Même horloge que le GET, sans tolérance arbitraire.
    sql = """SELECT json_agg(json_build_array(id, extract(epoch FROM now() - started_at)::bigint)
                 ORDER BY caster_id DESC) FROM sessions WHERE caster_id IN (901, 902) AND ended_at IS NULL"""
    return json.loads(psql(st, db, sql).strip() or '[]')


def ecarts_lecteur_vbs(brut, avant, apres):
    """Valider les deux sessions sur les octets reçus, avant de masquer duration_s."""
    def sans_doublon(paires):
        objet = dict(paires)
        if len(objet) != len(paires):
            raise ValueError
        return objet

    try:
        lignes = json.loads(brut, object_pairs_hook=sans_doublon)
    except ValueError:
        return ['vbs_lecteur : JSON illisible ou clé répétée']
    if not isinstance(lignes, list) or not len(lignes) == len(avant) == len(apres) == 2:
        return ['vbs_lecteur : deux sessions attendues avant, pendant et après la lecture']
    for i, (v, (id1, debut), (id2, fin)) in enumerate(zip(lignes, avant, apres), 1):
        if not (isinstance(v, dict) and set(v) == INDICATEURS_VBS
                and type(v['session_id']) is int and v['session_id'] == id1 == id2
                and type(v['duration_s']) is int and 0 <= debut <= v['duration_s'] <= fin
                and type(v['vbs_active']) is bool
                and (v['virtual_mountpoint'] is None or isinstance(v['virtual_mountpoint'], str))
                and type(v['ttff_s']) in (int, float) and 0 <= v['ttff_s'] < float('inf')
                and type(v['fix_losses']) is int and v['fix_losses'] >= 0
                and type(v['fix_pct']) in (int, float) and 0 <= v['fix_pct'] <= 100):
            return [f'vbs_lecteur : indicateurs ou durée invalides sur la session {i}']
    return []


def _corps_contrat(a, attendu):
    """Réponse du Rust avec le corps `attendu` ; son texte, s'il est comparé, est réécrit comme serde_json.
    Un texte qui n'est pas celui du corps d'origine est un écart. Rend (réponse, écarts)."""
    def ecrire(v):
        return json.dumps(v, ensure_ascii=False, sort_keys=True, separators=(',', ':'))
    r = dict(a, corps=attendu)
    if 'texte' in a:
        if a['texte'] != ecrire(a.get('corps')):
            return a, ['contrat : texte JSON de la réponse du Rust inattendu']
        r['texte'] = ecrire(attendu)
    return r, []


def ecart_c_contrat(e, req, a):
    """Construire le résultat exigé du C à partir du Rust, sans toucher ni à la référence ni au C.

    La comparaison ordinaire contrôle ensuite toute la réponse (statut, en-têtes, valeurs, ordre des
    sessions et texte quand il est présent). Un contrat périmé est un écart même si les hubs concordent.
    """
    contrat = e['contrat']
    nom = req.get('nom')
    if contrat == 'ouvertures' and nom in e['requetes']:
        if a.get('statut') != 429 or req.get('chemin') != '/api/v1/pairing':
            return a, ['ouvertures : refus de référence absent']
        return dict(a, entetes={**a['entetes'], 'retry-after': ['120']}), []
    if a.get('statut') != 200 or nom not in e['requetes']:
        return a, [f'{contrat} : requête déclarée ou succès du Rust absent']
    corps = a.get('corps')
    if contrat == 'liaison':
        if req.get('methode') != 'GET' or not isinstance(corps, dict):
            return a, ['liaison : réponse hors contrat']
        attendu = json.loads(json.dumps(corps))
        if nom == 'réglage (défaut)':
            p = attendu['policy']
            if (p['max_per_day'], p['max_per_ip_per_day']) != (3, 1):
                return a, ['liaison : plafonds de référence inattendus']
            p.update(max_per_day=10, max_per_ip_per_day=3)
        else:
            attendu.update(station_url='https://hub', observations=[], in_service=[], near_pending=[], rover_access=True)
            if nom == 'liste finale':
                attendu['observations'].append(dict(mountpoint='NOUVELLE2', automatic_service=True,
                                                    reason='aucune position 1005 ou 1006 récente'))
            for demande in attendu['requests']:
                if demande['peer_ip'] != '127.0.0.1':
                    return a, ['liaison : adresse de référence inattendue']
                demande['peer_ip'] = '127.0.0.x'
                if demande['state'] == 'pending':
                    demande['wait'] = False
                    demande['existing_bases'] = [None] * len(demande['proposed'])
                    if nom == 'liste finale':
                        demande['auto_checks']['reasons'].append(PLAFOND_LIAISON)
                    if demande['proposed'] == ['EXIST1']:
                        demande.update(suggested_mountpoints=['EXIST1-2'], existing_mountpoint='EXIST1',
                                       existing_base='active', existing_bases=[
                            {'mountpoint': 'EXIST1', 'state': 'active', 'available': True, 'linked': False}])
                        motifs = demande['auto_checks']['reasons']
                        if not motifs or motifs[0] != MOTIF_OCCUPE:
                            return a, ['liaison : motif de référence inattendu']
                        del motifs[0]  # Un nouveau nom libre est proposé. Les autres motifs restent exigés.
        r = dict(a, corps=attendu)
        if 'texte' in a:
            r['texte'] = json.dumps(attendu, ensure_ascii=False, sort_keys=True, separators=(',', ':'))
        return r, []
    if contrat == 'relais_etat':
        if corps != {'ok': True} or a.get('texte') != '{"ok":true}':
            return a, ['relais : réponse de référence inattendue']
        if req.get('methode') == 'PATCH' and req.get('chemin') == '/api/v1/transforms/999999':
            r = dict(a, statut=404, entetes={'content-type': ['application/json'], 'cache-control': ['no-store'],
                     'x-request-id': ['<présent>']}, corps={'code': 'not_found', 'error': 'introuvable',
                     'request_id': '<request_id>', 'retry_after_s': None, 'retryable': False})
            del r['texte']
            return r, []
        return a, ['relais : requête hors contrat']
    if contrat == 'decipede_releve':
        # Position sans origine contrôlée : le Rust la donne comme fixe ; le C laisse la base en relevé. Les
        # champs déclarés, exacts et voisins dans le texte (clés triées), remplacent ceux du Rust ; le reste
        # de la configuration est comparé.
        avant, apres, texte = e['champs_rust'], e['champs_c'], a.get('texte')
        de, vers = (_json_court(dict(sorted(v.items())))[1:-1] for v in (avant, apres))
        if (req.get('methode', 'GET') != 'GET' or not isinstance(corps, dict) or not isinstance(texte, str)
                or texte.count(de) != 1 or any(ecarts(corps.get(k), v) for k, v in avant.items())
                or any(k in corps for k in apres if k not in avant)):
            return a, ['decipede_releve : position fixe déclarée du Rust attendue']
        reste = {k: v for k, v in corps.items() if k not in avant}
        return dict(a, corps={**reste, **apres}, texte=texte.replace(de, vers)), []
    if contrat == 'ia_reponse_vide':
        # Le Rust rend une réponse vide « répondue » ; le C, un échec qui dit sa raison. Modèle, jetons et
        # coût, facturés, restent ceux du Rust.
        if (req.get('methode') != 'POST' or req.get('chemin') != '/api/v1/ai/ask' or not isinstance(corps, dict)
                or corps.get('status') != 'done' or corps.get('answer') != '' or 'error' in corps):
            return a, ['ia_reponse_vide : réponse vide « done » du Rust attendue']
        attendu = {k: v for k, v in corps.items() if k != 'answer'}
        attendu.update(status='failed', error=e['erreur'])
        return _corps_contrat(a, attendu)
    if contrat == 'ia_journal_lecteur':
        # Un lecteur ne reçoit pas les textes du journal de l'assistant : trois champs vidés, et le dit.
        if (req.get('methode') != 'GET' or req.get('chemin') != '/api/v1/ai/requests'
                or (req.get('entetes') or {}).get('Authorization') != 'Bearer ${jeton_l}'):
            return a, ['ia_journal_lecteur : lecture du journal avec le rôle lecteur attendue']
        textes = ('question', 'answer', 'error')
        if not (isinstance(corps, dict) and set(corps) == {'requests'} and isinstance(corps['requests'], list)
                and corps['requests'] and all(isinstance(x, dict) and all(k in x for k in textes)
                                              for x in corps['requests'])):
            return a, ['ia_journal_lecteur : journal complet du Rust attendu']
        lignes = [dict(x) for x in corps['requests']]
        vides = [x for x in lignes if x.get('status') == 'done' and x['answer'] == '']
        if len(vides) != e['reponses_vides']:
            return a, [f'ia_journal_lecteur : {len(vides)} réponse(s) vide(s) chez le Rust '
                       f'(déclaré : {e["reponses_vides"]})']
        # Demandes parties sans réponse lisible (« sans_issue » : {rang depuis la plus ancienne : coût estimé}) :
        # en échec sans coût chez le Rust ; le C garde le coût estimé et dit que le résultat est inconnu.
        for rang, cout in e.get('sans_issue', {}).items():
            x = lignes[-int(rang)] if int(rang) <= len(lignes) else {}
            if x.get('status') != 'failed' or x.get('cost_eur', 0) is not None or x.get('input_tokens', 0) is not None:
                return a, [f'ia_journal_lecteur : demande {rang}, échec sans coût ni jetons attendu chez le Rust']
            x.update(cost_eur=cout, outcome_unknown=True)
        for x in vides:
            x['status'] = 'failed'  # voir ia_reponse_vide
        for x in lignes:
            x.update(dict.fromkeys(textes))
        return _corps_contrat(a, {'requests': lignes, 'text_restricted': True})
    if contrat == 'vbs_lecteur':
        if (req.get('methode') != 'GET' or req.get('chemin') != '/api/v1/vbs/rovers'
                or req.get('entetes', {}).get('Authorization') != 'Bearer ${jeton_l}'):
            return a, ['vbs_lecteur : lecture des rovers avec le rôle lecteur attendue']
        gardes = INDICATEURS_VBS
        prives = {'caster_id', 'class', 'distance_km', 'ip', 'lat', 'lon', 'nsats', 'quality', 'software',
                  'started_at', 'time_vbs_s', 'user_agent'}
        declarations = e.get('champs_absents_lecteur')
        if not (isinstance(declarations, dict) and set(declarations) == prives
                and all(isinstance(v, str) and v.strip() for v in declarations.values())):
            return a, ['vbs_lecteur : les douze champs absents doivent être déclarés et motivés un par un']
        if not (isinstance(corps, list) and len(corps) == 2 and
                all(isinstance(v, dict) and set(v) == gardes | prives for v in corps)):
            return a, ['vbs_lecteur : les deux sessions complètes du Rust sont attendues']
        return dict(a, corps=[{k: v[k] for k in gardes} for v in corps]), []

    if contrat != 'ppp_atomique':
        return a, [f'contrat inconnu dans ecarts_c.json : {contrat}']
    final = nom == 'état PPP final'
    if (req.get('chemin') != '/api/v1/ppp' or req.get('methode') != ('GET' if final else 'PATCH')
            or not isinstance(corps, dict)):
        return a, ['ppp_atomique : route ou réponse inattendue']
    reg = corps.get('settings') if final else corps
    avant = {'ar': True, 'log_interval_s': 5.0, 'rtk_max_km': 500.0, 'ssr_mountpoint': 'SSR00HUB0'}
    if not isinstance(reg, dict) or any(ecarts(reg.get(k), v) for k, v in avant.items()):
        return a, ['ppp_atomique : écritures partielles attendues chez le Rust absentes']
    # Le PATCH « champ inconnu » active ensuite ar et celui du point blanc rétablit le point par défaut.
    cible = dict(reg, log_interval_s=3600.0, rtk_max_km=1.0)
    if nom in ('réglages : entier pour un réel', 'réglages : nulls'):
        cible['ar'] = False
    if not final and nom != 'réglages : mountpoint vide de blancs':
        cible['ssr_mountpoint'] = 'CLK93'
    # Conserver même les autres octets du JSON, notamment ceux des bases sous /corps/bases.
    texte = a.get('texte')
    if not isinstance(texte, str) or texte != _json_court(corps):
        return a, ['ppp_atomique : texte JSON de la réponse du Rust inattendu']
    nouveau = dict(corps, settings=cible) if final else cible
    return dict(a, corps=nouveau, texte=_json_court(nouveau)), []


def ecart_c_base_ppp(rg, ref):
    """Les deux dernières valeurs PPP valides sont attendues en base après les refus."""
    if not contrat_ppp(rg):
        return ref, []
    lignes = ref.get('ssr_config', ())
    if len(lignes) != 1:
        return ref, ['ppp_atomique : ligne unique de réglages attendue chez le Rust']
    r = json.loads(lignes[0])
    if ecarts(r.get('ppp_log_interval_s'), 5) or ecarts(r.get('rtk_max_km'), 500):
        return ref, ['ppp_atomique : réglages finaux inattendus chez le Rust']
    r.update(ppp_log_interval_s=3600, rtk_max_km=1)
    print('  écart voulu déclaré (ppp_atomique, 922cdb9) : ssr_config, ppp_log_interval_s et rtk_max_km')
    return dict(ref, ssr_config=[json.dumps(r, sort_keys=True, ensure_ascii=False)]), []


def ecart_c_dire(e):
    """Phrase dite à chaque passage pour une entrée « requetes »."""
    quoi = []
    if 'contrat' in e:
        quoi.append(e['contrat'])
    if 'sql_avant' in e:
        quoi.append(f'SQL posé dans la base du C pour cette requête : {e["sql_avant"]}')
    if 'chemin_c' in e:
        quoi.append(f'adresse du C : {e["chemin_c"]}')
    for r in e.get('remplacements', ()):
        quoi.append(f'« {r["rust"]} » → « {r["c"]} » ×{r["fois"]}')
    if 'c' in e:
        quoi.append(f'Rust {e["rust"]["statut"]}, C {e["c"]["statut"]}')
    return f'{" ; ".join(quoi)} ({e["decision"]}) : {e["raison"]}'


def ecart_c_reponse(a, b, req, rg):
    """Paire (référence Rust, réponse du C) d'une réponse entière propre au C (ecarts_c.json,
    `reponses`) : mise de côté seulement si la méthode et le chemin sont ceux déclarés, que le Rust
    rend le statut et le code déclarés ET que le C rend le statut et la valeur déclarés. Rend la
    paire remplacée par la même marque des deux côtés, et le commit ; sinon (None, None, None)."""
    for e in rg.get('ecarts_c_reponses', ()):
        if req.get('methode', 'GET') != e['methode'] or not re.search(e['chemin'], req.get('chemin', '')):
            continue
        if not (isinstance(a, dict) and isinstance(b, dict)):
            continue
        ca, cb = a.get('corps'), b.get('corps')
        k = e['c']['pointeur'].strip('/')
        if a.get('statut') == e['rust']['statut'] and isinstance(ca, dict) and ca.get('code') == e['rust']['code'] \
                and b.get('statut') == e['c']['statut'] and isinstance(cb, dict) and k in cb \
                and cb[k] == e['c']['valeur']:
            marque = {'ecart_c': e['commit']}
            return marque, dict(marque), e['commit']
    return None, None, None


def lignes_c_mises_de_cote(st, db, t, e):
    """Numéros (colonne `id` de l'entrée) des lignes du journal `t` mises de côté, croissants."""
    ids = psql(st, db, f'SELECT "{e["id"]}" FROM "{t}" WHERE ({e["ou"]}) ORDER BY 1')
    return [int(x) for x in ids.split('\n') if x.strip()]


def renumeroter(ligne, col, retires):
    """Numéro ramené du nombre de lignes mises de côté avant elle (journal propre au C)."""
    v = ligne.get(col)
    if isinstance(v, int) and not isinstance(v, bool):
        ligne[col] = v - sum(1 for x in retires if x < v)


def ecart_c_journal(st, db, rep, req, rg):
    """Lecture d'un journal déclaré dans ecarts_c.json (`journaux`, réponse du C) : les entrées
    mises de côté en base sont retirées de la liste rendue, les numéros des autres ramenés d'autant.
    Rend la liste des tables appliquées."""
    dits = []
    corps = rep.get('corps')
    for t, e in rg.get('ecarts_c_journaux', {}).items():
        lec = e['lecture']
        if req.get('methode', 'GET') != lec['methode'] or not re.search(lec['chemin'], req.get('chemin', '')):
            continue
        if not isinstance(corps, list):
            continue
        retires = lignes_c_mises_de_cote(st, db, t, e)
        if not retires:
            continue
        neuf = []
        for x in corps:
            if isinstance(x, dict) and x.get(e['id']) in retires:
                continue
            if isinstance(x, dict):
                renumeroter(x, e['id'], retires)
            neuf.append(x)
        rep['corps'] = neuf
        rep.pop('texte', None)
        dits.append(f'{t} : {len(corps) - len(neuf)} entrée(s) de côté, {len(retires)} ligne(s) en base ({e["commit"]})')
    return dits


def methode_chemin(req):
    """Méthode et chemin d'une requête du scénario ; d'une requête brute, ceux de sa première ligne."""
    if 'brut' not in req:
        return req.get('methode', 'GET'), req.get('chemin', '')
    m, cible = (re.split(r'\r?\n', req['brut'], maxsplit=1)[0].split(' ') + [''])[:2]
    return m, re.sub(r'^https?://[^/]*', '', cible)


def ecart_c_champs(rep, req, rg):
    """Réponse du hub C : retire les champs déclarés dans ecarts_c.json (même méthode, chemin et
    valeur ; « requetes » : ces requêtes nommées seulement), et dit lesquels. Le pointeur part de /corps ; un nombre
    désigne un rang de liste."""
    dits = []
    corps = rep.get('corps')
    if not isinstance(corps, dict):
        return dits
    methode, route = methode_chemin(req)
    for e in rg.get('ecarts_c_champs', ()):
        if methode != e['methode'] or not re.search(e['chemin'], route):
            continue
        if 'requetes' in e and req.get('nom') not in e['requetes']:
            continue
        *chemin, k = e['pointeur'].strip('/').split('/')
        ou = corps
        for x in chemin:
            if isinstance(ou, list):
                ou = ou[int(x)] if x.isdigit() and int(x) < len(ou) else None
            else:
                ou = ou.get(x) if isinstance(ou, dict) else None
        if isinstance(ou, dict) and k in ou and ou[k] == e['valeur']:
            del ou[k]
            if 'texte' in rep:
                # Texte comparé octet pour octet (rien de masqué) : le même champ retiré du texte
                # compact ; s'il n'y est pas sous cette forme, le texte n'est plus comparable et
                # l'écart « absent du C » le dira.
                paire = json.dumps(k) + ':' + json.dumps(e['valeur'], ensure_ascii=False, separators=(',', ':'))
                t = rep['texte']
                neuf = t.replace(paire + ',', '', 1) if paire + ',' in t else t.replace(',' + paire, '', 1)
                if neuf == t:
                    rep.pop('texte')
                else:
                    rep['texte'] = neuf
            dits.append(f'{e["pointeur"]} ({e["commit"]})')
    return dits


def ecart_c_elements(rep, req, rg):
    """Réponse du hub C : retire d'une liste (pointeur à un seul niveau sous /corps) l'élément déclaré
    dans ecarts_c.json (`elements` : même méthode, chemin et valeur), une fois, et dit lequel. Le texte
    (comparé octet pour octet) perd le même élément ; s'il n'y est pas sous cette forme, il est retiré
    et l'écart « absent du C » le dira."""
    dits = []
    corps = rep.get('corps')
    if not isinstance(corps, dict):
        return dits
    for e in rg.get('ecarts_c_elements', ()):
        if req.get('methode', 'GET') != e['methode'] or not re.search(e['chemin'], req.get('chemin', '')):
            continue
        k = e['pointeur'].strip('/')
        liste = corps.get(k)
        if not isinstance(liste, list) or e['valeur'] not in liste:
            continue
        avant = json.dumps(liste, ensure_ascii=False, separators=(',', ':'))
        liste.remove(e['valeur'])
        if 'texte' in rep:
            apres = json.dumps(liste, ensure_ascii=False, separators=(',', ':'))
            motif = json.dumps(k) + ':' + avant
            if rep['texte'].count(motif) == 1:
                rep['texte'] = rep['texte'].replace(motif, json.dumps(k) + ':' + apres)
            else:
                rep.pop('texte')
        dits.append(f'{e["pointeur"]} : élément {json.dumps(e["valeur"], ensure_ascii=False)} ({e["commit"]})')
    return dits


def ecart_c_valeurs(a, b, req, scen, rg):
    """Paire (Rust, C) d'une requête nommée dont une valeur diffère, voulu (ecarts_c.json, `valeurs`) :
    si le Rust rend exactement la valeur déclarée « rust » ET le C exactement la valeur « c » au même
    pointeur sous /corps (rang dans une liste admis), le C reprend la valeur du Rust (texte compris) ; tout le reste
    de la réponse reste comparé. Rend (b, dits)."""
    dits = []
    for e in rg.get('ecarts_c_valeurs', ()):
        if scen.get('nom') not in e['scenarios'] or req.get('nom') not in e['requetes']:
            continue
        chemin = e['pointeur'].strip('/').split('/')
        k = chemin[-1]
        ca, cb = a.get('corps'), b.get('corps')
        def dans(v, k):
            if isinstance(v, list):
                return v[int(k)] if k.isdigit() and int(k) < len(v) else None
            return v.get(k) if isinstance(v, dict) else None
        for parent in chemin[:-1]:
            ca, cb = dans(ca, parent), dans(cb, parent)
        if not (isinstance(ca, dict) and isinstance(cb, dict) and k in ca and k in cb
                and ca[k] == e['rust'] and cb[k] == e['c']):
            continue
        b = json.loads(json.dumps(b))
        cible = b['corps']
        for parent in chemin[:-1]:
            cible = dans(cible, parent)
        cible[k] = e['rust']
        if 'texte' in b:
            de = json.dumps(k) + ':' + json.dumps(e['c'], ensure_ascii=False, separators=(',', ':'))
            vers = json.dumps(k) + ':' + json.dumps(e['rust'], ensure_ascii=False, separators=(',', ':'))
            if b['texte'].count(de) == 1:
                b['texte'] = b['texte'].replace(de, vers)
            else:
                b.pop('texte')
        dits.append(f'{e["pointeur"]} : {json.dumps(e["c"], ensure_ascii=False)} chez le C au lieu de '
                    f'{json.dumps(e["rust"], ensure_ascii=False)} ({e["commit"]})')
    return b, dits


def _objets_score(v, marque, sortie):
    """Objets portant la clé `marque`, dans l'ordre où serde les écrit (clés triées, tableaux dans
    l'ordre)."""
    if isinstance(v, dict):
        if marque in v:
            sortie.append(v)
        for k in sorted(v):
            _objets_score(v[k], marque, sortie)
    elif isinstance(v, list):
        for x in v:
            _objets_score(x, marque, sortie)
    return sortie


def _json_court(v):
    """Valeur simple écrite comme serde_json (entier, texte, null, booléen)."""
    return json.dumps(v, ensure_ascii=False, separators=(',', ':'))


def ecart_c_scores(rep, req, rg):
    """Réponse du hub C : score d'une base muette (ecarts_c.json, `scores`). Dans chaque objet qui
    porte la marque déclarée (« score_etat »), les clés ajoutées par le C sont retirées et, si le C a
    mis le score de côté (« dernier_score »), le score rendu (« health_score » ou « score ») reprend
    cette valeur : la réponse redevient celle du Rust, qui rendait le dernier score tel quel. Le texte
    (comparé octet pour octet quand rien n'est masqué) est corrigé de la même façon, objet par objet
    et clé par clé dans l'ordre d'écriture ; s'il ne se corrige pas, il est retiré et l'écart « absent
    du C » le dira. Rend la liste des déclarations appliquées."""
    dits = []
    corps = rep.get('corps')
    if not isinstance(corps, (dict, list)):
        return dits
    for e in rg.get('ecarts_c_scores', ()):
        if req.get('methode', 'GET') != e['methode'] or not any(re.search(c, req.get('chemin', '')) for c in e['chemins']):
            continue
        objets = _objets_score(corps, e['marque'], [])
        if not objets:
            continue
        texte = rep.get('texte')
        curseur = 0
        for o in objets:
            cle_score = next((k for k in e['scores'] if k in o), None)
            restaure = e['dernier'] in o and cle_score is not None
            # Changements de cet objet, dans l'ordre des clés (celui du texte).
            changements = [(k, 'retirer') for k in e['ajoutees'] if k in o]
            if restaure:
                changements.append((cle_score, 'restaurer'))
            for k, quoi in sorted(changements):
                if texte is None:
                    break
                motif = json.dumps(k) + ':' + _json_court(o[k])
                i = texte.find(motif, curseur)
                if i < 0:
                    texte = None
                    break
                if quoi == 'restaurer':
                    neuf = json.dumps(k) + ':' + _json_court(o[e['dernier']])
                    texte = texte[:i] + neuf + texte[i + len(motif):]
                    curseur = i + len(neuf)
                elif texte[i + len(motif):i + len(motif) + 1] == ',':
                    texte = texte[:i] + texte[i + len(motif) + 1:]
                    curseur = i
                elif i > 0 and texte[i - 1] == ',':
                    texte = texte[:i - 1] + texte[i + len(motif):]
                    curseur = i - 1
                else:
                    texte = None
            if restaure:
                o[cle_score] = o[e['dernier']]
            for k in e['ajoutees']:
                o.pop(k, None)
        if texte is None:
            rep.pop('texte', None)
        else:
            rep['texte'] = texte
        dits.append(f'{len(objets)} objet(s) ({e["commit"]})')
    return dits


def masquer_json(v, cles, chemin='', fond=()):
    """Valeurs masquées par clé (`cles` : seulement si non nulles) ; `fond` : clés posées par une
    tâche de fond du Rust pas encore convertie, masquées même nulles (présentes d'un côté)."""
    if isinstance(v, dict):
        return {k: (f'<{k}>' if (k in cles and x is not None) or k in fond
                    else masquer_json(x, cles, chemin + '/' + k, fond))
                for k, x in v.items()}
    if isinstance(v, list):
        return [masquer_json(x, cles, chemin, fond) for x in v]
    return v


def normaliser_reponse(r, scen, req, rg):
    cles = set(rg['json_masques']) | set(scen.get('json_masques', [])) | set(req.get('json_masques', []))
    entetes_utiles = set(rg['entetes_compares']) | set(scen.get('entetes_compares', []))
    entetes_presence = set(rg['entetes_presence'])
    h = {}
    for k, v in r['entetes']:
        if k in entetes_presence:
            h.setdefault(k, []).append('<présent>')
        elif k == 'set-cookie':
            nom, _, reste = v.partition('=')
            _, _, attributs = reste.partition(';')
            h.setdefault(k, []).append(f'{nom}=<valeur>;{attributs}')
        elif k in entetes_utiles:
            # masques_entetes : [motif, remplacement] (identifiant tiré au hasard dans un nom de
            # fichier proposé…).
            for motif, rempl in scen.get('masques_entetes', []):
                v = re.sub(motif, rempl, v)
            h.setdefault(k, []).append(v)
    ct = dict(r['entetes']).get('content-type', '')
    corps = r['corps']
    if req.get('gunzip') and corps:
        # Fichier gzip (portail RINEX) : comparé décompressé (sa date de création change d'un
        # hub à l'autre) ; la compression elle-même est comparée au bit près par l'oracle.
        import gzip
        try:
            corps = gzip.decompress(corps)
        except (OSError, EOFError) as e:
            corps = f'<gzip illisible : {e}>'.encode()
    if scen.get('masques_texte') and corps:
        # Valeurs tirées au hasard dans un texte (clés WireGuard…) : [motif, remplacement].
        t = corps.decode('utf-8', 'surrogateescape')
        for motif, rempl in scen['masques_texte']:
            t = re.sub(motif, rempl, t)
        corps = t.encode('utf-8', 'surrogateescape')
    texte = None
    if 'json' in ct and corps:
        try:
            brut = json.loads(corps)
            donnee = masquer_json(brut, cles, fond=set(scen.get('json_fond', [])))
            # Rien de masqué : le TEXTE est comparé aussi, octet pour octet (ordre des clés,
            # écriture des réels et des échappements de serde_json).
            if donnee == brut:
                texte = corps.decode('utf-8', 'replace')
        except ValueError:
            donnee = {'<json illisible>': corps.decode('utf-8', 'replace')}
    else:
        try:
            donnee = corps.decode('utf-8')
        except UnicodeDecodeError:
            # corps binaire (images…) : comparé octet pour octet
            donnee = {'<octets>': corps.hex()}
    out = {'statut': r['statut'], 'entetes': h, 'corps': donnee}
    if texte is not None:
        out['texte'] = texte
    return sans_ordre(out, req)


def ordre_declare(rg, scenario, nom, req):
    """La requête avec l'« ordre_indifferent » déclaré dans ecarts_c.json (« ordres ») : le scénario, figé
    avec la référence, ne se modifie pas."""
    for e in rg.get('ecarts_c_ordres_tous', ()):
        if scenario in e['scenarios'] and nom in e['requetes']:
            return dict(req, ordre_indifferent=e['champ'])
    return req


def sans_ordre(out, req):
    """Liste dont le Rust lui-même ne fixe pas l'ordre (deux tâches de fond concurrentes, requête sans
    ORDER BY ; justification dans le scénario) : comparée comme un multiensemble. « ordre_indifferent » :
    `true` quand le corps est la liste, ou le nom du champ du corps qui la porte. S'applique aussi à la
    référence figée, enregistrée avec l'ordre rendu ce jour-là."""
    ordre = req.get('ordre_indifferent')
    if not ordre or not isinstance(out, dict):
        return out
    corps = out.get('corps')
    cle = lambda x: json.dumps(x, sort_keys=True, ensure_ascii=False)
    if isinstance(ordre, str):
        if not (isinstance(corps, dict) and isinstance(corps.get(ordre), list)):
            return out
        corps = dict(corps, **{ordre: sorted(corps[ordre], key=cle)})
    elif isinstance(corps, list):
        corps = sorted(corps, key=cle)
    else:
        return out
    return {k: corps if k == 'corps' else v for k, v in out.items() if k != 'texte'}


_QR_LECTURE = None


def qr_lecture():
    """Lecteur de QR code du banc (banc/qr_lecture.py), chargé par son chemin : le banc tourne avec
    `python3 -I`, qui ne cherche pas les modules à côté du script."""
    global _QR_LECTURE
    if _QR_LECTURE is None:
        import importlib.util
        spec = importlib.util.spec_from_file_location('qr_lecture', ICI / 'qr_lecture.py')
        _QR_LECTURE = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(_QR_LECTURE)
    return _QR_LECTURE


# Nom affiché par défaut dans l'application d'authentification : MH_TOTP_ISSUER_DEFAUT du hub C
# (réglage HUB_TOTP_ISSUER, absent du banc), nom fixe du hub Rust.
EMETTEUR_TOTP_DEFAUT = 'Hub de RTK Community'


def verifier_qr(r, req, cote):
    """`verifier_qr` : {"compte": "admin@hub"}, et en option {"emetteur": "Hub essai"} (nom affiché
    attendu ; par défaut EMETTEUR_TOTP_DEFAUT). La réponse de mfa::setup de CHAQUE hub est
    vérifiée. Le secret étant tiré au hasard par chaque hub, les deux images ne peuvent pas être
    comparées entre elles : chaque réponse est vérifiée pour elle-même, par deux oracles.

    1. Toujours, sans rien d'autre que ce dépôt : le QR code est LU (banc/qr_lecture.py, lecteur
       écrit d'après la norme, indépendant du code qui fabrique le QR code) et son contenu doit
       être l'adresse otpauth de la même réponse ; l'adresse doit désigner le bon compte, porter
       le secret rendu et les réglages TOTP du hub ; le dessin doit être celui que promet
       mfa::qr_svg (niveau M, zone calme de 4 modules, 200 points au moins).
    2. En plus, si BANC_ORACLE est donné (hub-auth-oracle) : adresse otpauth recalculée par le
       Rust depuis le secret rendu, QR code SVG recalculé depuis l'adresse, identiques octet pour
       octet (l'équivalence sur des entrées fixées est prouvée par tools/compare_mfa.py).

    Rend (écarts, forme) : `forme` est ce qui doit être pareil d'un hub à l'autre, comparé par
    l'appelant : l'adresse sans le secret. La version et la taille du QR code n'en font pas
    partie : elles dépendent du secret tiré (ses chiffres et ses lettres se codent plus ou moins
    serré), pas du hub."""
    import base64
    import urllib.parse
    try:
        d = json.loads(r['corps'])
        secret, adresse, svg = d['secret'], d['otpauth_uri'], d['qr_svg']
        sec = base64.b32decode(secret + '=' * (-len(secret) % 8))
        if not (isinstance(adresse, str) and isinstance(svg, str)):
            raise TypeError
    except (ValueError, KeyError, TypeError):
        return [f'hub {cote} : réponse de mfa::setup illisible'], None
    out = []
    compte = req['verifier_qr']['compte']
    # nom affiché attendu : celui de la requête (essais), sinon le nom par défaut des deux hubs
    emetteur = req['verifier_qr'].get('emetteur', EMETTEUR_TOTP_DEFAUT)
    # l'adresse : ce qu'une application d'authentification y lit
    u = urllib.parse.urlsplit(adresse)
    q = urllib.parse.parse_qs(u.query, keep_blank_values=True, strict_parsing=False)
    attendu = {'secret': [secret], 'issuer': [emetteur], 'algorithm': ['SHA1'], 'digits': ['6'],
               'period': ['30']}
    if u.scheme != 'otpauth' or u.netloc != 'totp' or u.fragment \
            or urllib.parse.unquote(u.path) != f'/{emetteur}:{compte}':
        out.append(f'hub {cote} : adresse otpauth qui ne désigne pas le compte « {compte} » du hub')
    if q != attendu:
        out.append(f'hub {cote} : adresse otpauth sans le secret rendu ou sans les réglages TOTP attendus')
    if len(sec) != 20:
        out.append(f'hub {cote} : secret de {len(sec)} octets (20 attendus)')
    # le QR code : relu comme par un téléphone
    forme = {'adresse': adresse.replace(secret, '<secret>')}
    try:
        lu = qr_lecture().lire_svg(svg)
    except ValueError as e:
        out.append(f'hub {cote} : QR code illisible ({e})')
    else:
        if lu['contenu'] != adresse.encode():
            out.append(f'hub {cote} : le QR code ne contient pas l\'adresse otpauth de la réponse')
        if lu['niveau'] != 'M' or lu['zone_calme'] != 4 or lu['cote'] < 200:
            out.append(f'hub {cote} : QR code hors du gabarit de mfa::qr_svg (niveau {lu["niveau"]}, zone calme '
                       f'{lu["zone_calme"]}, {lu["cote"]} points)')
    oracle = os.environ.get('BANC_ORACLE')
    if oracle:
        lignes = [f"otpauth {emetteur.encode().hex()} {compte.encode().hex()} {sec.hex()}",
                  f"qr {adresse.encode().hex()}"]
        p = subprocess.run([oracle], input=('\n'.join(lignes) + '\n').encode(), capture_output=True, timeout=120)
        rep = p.stdout.decode().split('\n')
        if len(rep) < 2 or bytes.fromhex(rep[0]).decode() != adresse:
            out.append(f'hub {cote} : adresse otpauth différente de celle du Rust pour le même secret')
        if len(rep) < 2 or rep[1] == 'err' or bytes.fromhex(rep[1]).decode() != svg:
            out.append(f'hub {cote} : QR code SVG différent de celui du Rust pour la même adresse')
    return out, forme


def pointeur(d, ptr):
    v = d
    for p in [x for x in ptr.split('/') if x]:
        v = v[int(p)] if isinstance(v, list) else v.get(p) if isinstance(v, dict) else None
    return v


def verifier_signature(r, req, cote):
    """`verifier_signature` : [{"cle": "/signing_key", "message": "/manifest", "signature":
    "/signature"}, …] (pointeurs JSON dans la réponse ; « cle » peut être une valeur
    « ed25519:… »). Signature Ed25519 de la forme canonique du message (clés triées, sans espace,
    comme updates::canonical) vérifiée par openssl, pour la réponse de CHAQUE hub : sert quand le
    message contient l'heure à la seconde (deux hubs, deux secondes possibles)."""
    import base64
    import tempfile
    try:
        d = json.loads(r['corps'])
    except ValueError:
        return [f'hub {cote} : réponse illisible (signature non vérifiée)']
    out = []
    for v in req['verifier_signature']:
        cle = v['cle'] if v['cle'].startswith('ed25519:') else pointeur(d, v['cle'])
        msg, sig = pointeur(d, v['message']), pointeur(d, v['signature'])
        if not (isinstance(cle, str) and isinstance(sig, str) and cle.startswith('ed25519:')
                and sig.startswith('ed25519:') and msg is not None):
            out.append(f'hub {cote} : clé, message ou signature absents ({v})')
            continue
        texte = json.dumps(msg, sort_keys=True, separators=(',', ':'), ensure_ascii=False).encode()
        with tempfile.TemporaryDirectory(prefix='hubc3c-sig-') as t:
            t = Path(t)
            (t / 'pub.der').write_bytes(bytes.fromhex('302a300506032b6570032100') + base64.b64decode(cle[8:]))
            (t / 'msg').write_bytes(texte)
            (t / 'sig').write_bytes(base64.b64decode(sig[8:]))
            p = subprocess.run(['openssl', 'pkeyutl', '-verify', '-pubin', '-inkey', str(t / 'pub.der'), '-keyform',
                                'DER', '-rawin', '-in', str(t / 'msg'), '-sigfile', str(t / 'sig')],
                               capture_output=True, timeout=30)
        if p.returncode != 0:
            out.append(f'hub {cote} : signature {v["signature"]} invalide pour {v["message"]}')
    return out


def capturer(r, req, variables):
    """`capturer` : {"nom": "/pointeur/json"} ; `capturer_cookie` : {"nom": "nom du cookie"}.
    La valeur lue est propre à chaque hub (chacun garde la sienne)."""
    for nom, cookie in req.get('capturer_cookie', {}).items():
        for k, v in r['entetes']:
            if k == 'set-cookie' and v.startswith(cookie + '='):
                variables[nom] = v.split(';')[0].split('=', 1)[1]
    if req.get('capturer_regex'):
        # {"nom": ["/pointeur", "motif à un groupe"]} : partie d'une valeur (jeton dans une adresse).
        try:
            d = json.loads(r['corps'])
        except ValueError:
            d = None
        for nom, (ptr, motif) in req['capturer_regex'].items():
            v = pointeur(d, ptr) if d is not None else None
            m = re.search(motif, v) if isinstance(v, str) else None
            if m:
                variables[nom] = m.group(1)
    if not req.get('capturer'):
        return
    try:
        d = json.loads(r['corps'])
    except ValueError:
        return
    for nom, ptr in req['capturer'].items():
        v = d
        for p in [x for x in ptr.split('/') if x]:
            v = v[int(p)] if isinstance(v, list) else v.get(p) if isinstance(v, dict) else None
        if v is not None:
            variables[nom] = v


def ecarts(a, b, chemin=''):
    """Liste des différences entre deux valeurs JSON (chemin : valeur Rust ≠ valeur C)."""
    out = []
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(set(a) | set(b)):
            if k not in a:
                out.append(f'{chemin}/{k} : absent du Rust, {json.dumps(b[k], ensure_ascii=False)[:200]} en C')
            elif k not in b:
                out.append(f'{chemin}/{k} : {json.dumps(a[k], ensure_ascii=False)[:200]} en Rust, absent du C')
            else:
                out += ecarts(a[k], b[k], f'{chemin}/{k}')
    elif isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        for i, (x, y) in enumerate(zip(a, b)):
            out += ecarts(x, y, f'{chemin}/{i}')
    elif a != b or type(a) is not type(b):
        out.append(f'{chemin or "/"} : Rust {json.dumps(a, ensure_ascii=False)[:300]} ≠ C '
                   f'{json.dumps(b, ensure_ascii=False)[:300]}')
    return out


# ----------------------------------------------------------------------------- état des bases

def tables(st, db):
    return [l for l in psql(st, db, "SELECT tablename FROM pg_tables WHERE schemaname='public' "
                                   "ORDER BY tablename").split('\n') if l]


def colonnes_horodatage(st, db):
    out = {}
    for l in psql(st, db, "SELECT table_name, column_name FROM information_schema.columns "
                          "WHERE table_schema='public' AND data_type IN "
                          "('timestamp with time zone','timestamp without time zone','date',"
                          "'time without time zone','interval')").split('\n'):
        if l:
            t, c = l.split('|')
            out.setdefault(t, set()).add(c)
    return out


def debut_du_scenario(st, db):
    """Instant de création de la base d'un hub (copie du modèle faite au lancement du scénario),
    en secondes Unix, ramené au début de sa minute."""
    t = psql(st, db, "SELECT extract(epoch FROM (pg_stat_file('base/' || oid || '/PG_VERSION')).modification) "
                     "FROM pg_database WHERE datname = current_database()")
    return float(t) // 60 * 60


def cumuler(lignes, regle, debut):
    """Lignes d'une table tenue « à la minute » par une tâche de fond (règle `lignes_cumulees`).

    Chaque hub range ce qu'il compte dans la ligne de la minute où SON tour de collecte tombe. Un
    changement de minute entre le tour d'un hub et le même tour de l'autre répartit donc les mêmes
    comptes sur des lignes différentes : ligne par ligne, le banc voyait un écart qui n'en est pas
    un. Les lignes des minutes du scénario (depuis `debut`, secondes Unix) sont cumulées par
    `par` : somme des colonnes `somme`, plus grande valeur des colonnes `max`. Tout ce que les
    hubs ont compté reste comparé ; seul le découpage par minute, qui dépend de l'instant, ne
    l'est plus. Les lignes plus anciennes (posées par le scénario) restent comparées une à une.
    Une minute non entière, ou une colonne que la règle ne prévoit pas, est signalée."""
    import datetime
    col, par = regle['minute'], list(regle['par'])
    somme, maxi = list(regle.get('somme', [])), list(regle.get('max', []))
    prevues = {col, *par, *somme, *maxi}
    gardees, cumul = [], {}
    for r in lignes:
        if set(r) != prevues:
            raise RuntimeError(f'lignes_cumulees : colonnes {sorted(r)} au lieu de {sorted(prevues)}')
        quand = datetime.datetime.fromisoformat(r[col])
        if quand.timestamp() < debut:
            gardees.append(r)
            continue
        c = cumul.setdefault(tuple(json.dumps(r[k], sort_keys=True) for k in par), {
            **{k: r[k] for k in par}, **{k: 0 for k in somme}, **{k: None for k in maxi},
            col: r[col], 'lignes_cumulees': 'minutes entières du scénario'})
        for k in somme:
            c[k] += r[k]
        for k in maxi:
            c[k] = r[k] if c[k] is None else max(c[k], r[k])
        if quand.second or quand.microsecond:
            c['lignes_cumulees'] = 'MINUTE NON ENTIÈRE'
    return gardees + list(cumul.values())


def ecrit_par_le_rust(args, k):
    """Vrai si le hub de rang `k` (0 : Rust, 1 : C) est le programme Rust : toujours pour le rang 0,
    et pour le rang 1 quand le banc compare le Rust à lui-même."""
    if getattr(args, 'hub_c_partout', False):
        return False
    return k == 0 or (bool(getattr(args, 'rust', None)) and Path(args.c).resolve() == Path(args.rust).resolve())


# Comptes qu'un hub Rust a nommés dans ses réponses ({base: {nom: numéro}}) : un compte créé puis
# supprimé pendant le scénario n'est plus dans la table `users` quand ses alertes sont relues.
COMPTES_VUS = {}


def noter_comptes(db, v):
    """Retient les comptes qu'une réponse JSON d'un hub Rust nomme (objets qui portent « id »,
    nombre entier, et « username »)."""
    if isinstance(v, list):
        for x in v:
            noter_comptes(db, x)
    elif isinstance(v, dict):
        if isinstance(v.get('username'), str) and type(v.get('id')) is int:
            COMPTES_VUS.setdefault(db, {})[v['username']] = v['id']
        for x in v.values():
            noter_comptes(db, x)


def regle_d4(st, db):
    """Règle de réécriture D4 (banc/d4.py) d'un hub Rust : numéros de ses comptes humains, lus
    dans sa base ; à défaut (compte supprimé depuis), numéro que le hub a lui-même rendu."""
    lignes = psql(st, db, "SELECT json_build_array(username, id)::text FROM users WHERE kind = 'human'")
    return d4.Regle({**COMPTES_VUS.get(db, {}), **dict(json.loads(l) for l in lignes.split('\n') if l)})


def reponse_d4(st, db, rep):
    """Réponse normalisée d'un hub Rust : les alertes que son corps JSON reprend (objets qui
    portent « key » et « message ») sont réécrites selon l'écart voulu D4, sur place. Si rien ne
    change, la réponse reste comparée octet pour octet (« texte »)."""
    corps = rep.get('corps')
    if not isinstance(corps, (dict, list)):
        return
    if not d4.concerne(json.dumps(corps, ensure_ascii=False)):
        return
    neuf = regle_d4(st, db).json(corps)
    if neuf != corps:
        rep['corps'] = neuf
        rep.pop('texte', None)


MARQUE_D4 = '<non comparé : texte réécrit selon l\'écart voulu D4>'


def courriels_d4(st, hubs, ms):
    """Courriels d'alerte de chaque hub (`ms` : une liste par hub) : le texte de ceux du Rust est
    réécrit selon l'écart voulu D4, sur place. Un courriel réécrit n'a plus le même texte que
    celui que le Rust a codé : le découpage de ses lignes codées (« lignes ») ne peut plus se
    comparer, pour ce courriel seulement et des deux côtés ; le codage lui-même reste comparé
    octet pour octet par tools/compare_mail.py et par tous les autres courriels du banc."""
    marque = MARQUE_D4
    for k, h in enumerate(hubs):
        if not h.rust:
            continue
        regle = None
        for j, m in enumerate(ms[k]):
            if not d4.concerne(m['corps']):
                continue
            regle = regle or regle_d4(st, h.db)
            neuf = regle.message(m['corps'])
            if neuf != m['corps']:
                m['corps'], m['lignes'] = neuf, marque
                if len(ms) == 2 and j < len(ms[1 - k]):
                    ms[1 - k][j]['lignes'] = marque


def marquer_d4(ref, v):
    """Rejeu : les courriels que la référence a réécrits (écart voulu D4) ne comparent pas non plus
    le découpage de leurs lignes codées du côté rejoué, comme dans la comparaison pas à pas."""
    if isinstance(ref, list) and isinstance(v, list):
        for j, m in enumerate(ref):
            if isinstance(m, dict) and m.get('lignes') == MARQUE_D4 and j < len(v):
                v[j]['lignes'] = MARQUE_D4
    return v


CADENCE_MAX_S = 120.0


def cadencer(J, i):
    """Un seul hub, horloge du passage : instant de chaque étape du scénario. À l'enregistrement,
    l'heure (horloge du passage) où le Rust l'a commencée, une fois (une requête rejouée jusqu'à un
    statut garde son premier envoi) ; au rejeu, le hub rejoué ne la commence pas plus tôt (au plus
    CADENCE_MAX_S d'attente). Ce qui dépend du temps écoulé entre deux requêtes (seau de jetons d'un
    quota, fenêtre glissante « depuis une heure ») voit alors au moins le même temps que chez le
    Rust. Un rejeu plus lent que l'enregistrement n'est pas rattrapé. Une référence sans ces
    instants (scénario figé avant eux) se rejoue sans cadence."""
    cle = f'r{i}:t'
    if J.mode == 'enregistrer':
        if cle not in J.obs:
            J.valeur(cle, round(time.time(), 3))
        return
    t = J.valeur(cle, None)
    if isinstance(t, (int, float)) and not isinstance(t, bool):
        reste = t - time.time()
        if reste > 0:
            time.sleep(min(reste, CADENCE_MAX_S))


def trier_courriels(ms):
    """Un seul hub (enregistrer, rejouer) : courriels comparés comme un ensemble. L'ordre d'arrivée
    au faux SMTP de deux courriels proches (alerte de sécurité envoyée pendant une requête, lien de
    la requête suivante) dépend de la charge, chez le Rust lui-même (témoin Rust contre Rust du
    17/12/2026) ; en pas à pas les deux hubs passaient en même temps. Chaque courriel reste comparé
    en entier (en-têtes, enveloppe, corps, découpage des lignes)."""
    if not isinstance(ms, list):
        return ms
    return sorted(ms, key=lambda m: json.dumps({k: v for k, v in m.items() if k != 'lignes'}, sort_keys=True,
                                               ensure_ascii=False) if isinstance(m, dict) else str(m))


def courriels_rejoues(ref, v):
    """Rejeu : même ordre que la référence triée, puis marque D4 (marquer_d4) au même rang."""
    return marquer_d4(trier_courriels(ref), trier_courriels(v))


def purge_c(args, k):
    """Vrai si le hub de rang `k` est le Rust et que le hub C en face purge au démarrage (mh-poller) :
    ce que le C doit effacer au plafond de 182 jours est alors retiré du côté Rust (banc/conservation.py)."""
    return ecrit_par_le_rust(args, k) and poller_c(args) is not None


def duree_surveillance(r, premier, dernier):
    """Contrôler la durée réellement publiée, puis comparer au premier constat du même silence.

    Le scénario attend plusieurs cycles. Selon l’instant du dernier passage, deux heures
    de silence peuvent franchir la frontière d’arrondi à 2,1 h. Les preuves chiffrées
    doivent justifier le libellé exact avant que silent_s soit masqué par le scénario.
    """
    if r.get('mountpoint') != 'W_SILENT' or r.get('verdict') != 'silent':
        return
    age = r['evidence']['silent_s']
    if (type(age) not in (int, float) or not 7200 <= age <= dernier < 86400
            or not 7200 <= premier <= dernier or (dernier > premier and age <= premier)):
        raise ValueError('W_SILENT : durée de silence incompatible avec les dates de la base')

    def prefixe(secondes):
        return f'station hors ligne depuis {secondes / 3600:.1f} h : '

    actuel = prefixe(age)
    if not r['summary'].startswith(actuel):
        raise ValueError('W_SILENT : durée affichée incompatible avec silent_s')
    initial = prefixe(premier)
    if initial != actuel:
        print(f'  W_SILENT : durée vérifiée à {age:.3f} s, libellé ramené de {age/3600:.1f} à {premier/3600:.1f} h')
    r['summary'] = initial + r['summary'][len(actuel):]


def controler_migrations(st, db, rg, defauts):
    """Une migration exclue de la comparaison car postérieure au gel peut rester obligatoire."""
    for e in rg.get('migrations_requises', ()):
        n = psql(st, db, f'SELECT count(*) FROM _sqlx_migrations WHERE ({e["ou"]})').strip()
        if n != '1':
            defauts.append(f'_sqlx_migrations : ligne requise absente, altérée ou dupliquée ({e["commit"]})')


def lire_tables(st, db, rg, noms, rust):
    """Toutes les tables du relevé dans la même requête et le même instantané PostgreSQL.

    Ouvrir une connexion par table retardait les premières requêtes métier au-delà
    du passage suivant de la collecte. Les comptes d'exclusions et les numéros de
    journal sont lus avec les données, y compris pour les tables vides.
    """
    lectures = []
    for rang, t in enumerate(noms):
        table = '"' + t.replace('"', '""') + '"'
        filtre = rg.get('lignes_comparees', {}).get(t)
        voulu = rg.get('ecarts_voulus', {}).get(t)
        compte = '0'
        if voulu:
            compte = f'(SELECT count(*) FROM {table} WHERE ({filtre or "true"}) AND ({voulu}))'
            filtre = f'({filtre or "true"}) AND NOT ({voulu})'
        journal = None if rust else rg.get('ecarts_c_journaux', {}).get(t)
        ids = 'ARRAY[]::bigint[]'
        if journal:
            ids = f'ARRAY(SELECT "{journal["id"]}" FROM {table} WHERE ({journal["ou"]}) ORDER BY 1)'
            filtre = f'({filtre or "true"}) AND NOT ({journal["ou"]})'
        where = f' WHERE {filtre}' if filtre else ''
        lignes = f'SELECT row_to_json(banc__t) FROM {table} banc__t{where} ORDER BY banc__t::text'
        lectures.append(f'SELECT json_build_array({rang}, {compte}, {ids}, ARRAY({lignes}))')
    if not lectures:
        return {}
    resultat = {}
    for ligne in psql(st, db, ' UNION ALL '.join(lectures)).split('\n'):
        if not ligne:
            continue
        rang, n, ids, bruts = json.loads(ligne)
        if type(rang) is not int or not 0 <= rang < len(noms) or noms[rang] in resultat:
            raise ValueError('table inattendue ou répétée dans le relevé')
        if type(n) is not int or n < 0 or not isinstance(ids, list) or not isinstance(bruts, list):
            raise ValueError('relevé de table invalide')
        resultat[noms[rang]] = (n, [int(x) for x in ids], bruts)
    if len(resultat) != len(noms):
        raise ValueError('table manquante dans le relevé')
    return resultat


def avant_requetes(rg):
    """Les apports chiffrés du scénario ne peuvent exister avant sa première requête.
    Conserver toutes ces lignes pour la comparaison intégrale de l'état initial."""
    journaux = rg.get('ecarts_c_journaux', {})
    return {**rg, 'ecarts_c_journaux': {t: j for t, j in journaux.items() if 'nombre' not in j}}


def sequences_decipede(lignes):
    """Décipède uniquement, après le relevé des événements (69ddb58)."""
    attendus = {'DEC1': 3, 'DEC2': 1}
    vues = [r for r in lignes if r.get('mountpoint') in attendus]
    if (len(vues) != 2 or {r['mountpoint'] for r in vues} != set(attendus) or
            any(type(r.get('event_seq')) is not int or r['event_seq'] != attendus[r['mountpoint']] for r in vues)):
        raise ValueError('station_state : séquences Décipède inattendues')
    for ligne in vues:
        ligne['event_seq'] = 0


def instantane(st, db, rg, ignorees, secrets=None, rust=False, cons=False, defauts=None):
    """Contenu de chaque table, trié, avec les horodatages et colonnes aléatoires masqués.
    `cons` : la base est celle d'un hub Rust face à un hub C qui purge ; les lignes que le C doit
    effacer au plafond de 182 jours (banc/conservation.py, écart voulu) sont retirées avant la comparaison.
    `rust` : la base est celle d'un hub Rust ; ses alertes (tables `alerts` et `station_events`) sont réécrites selon l'écart voulu D4
    (banc/d4.py : adresse abrégée, numéro de compte), puis comparées telles quelles à celles du C.
    `secrets` : {nom: valeur} tirés au hasard par CE hub et rendus dans ses réponses (mot de passe
    de source…) : une cellule égale à l'un d'eux devient « <secret:nom> » (même valeur des deux
    côtés si chaque hub a écrit en base le secret qu'il a rendu)."""
    if defauts is not None and not rust:
        controler_migrations(st, db, rg, defauts)
    inverse = {v: k for k, v in (secrets or {}).items() if isinstance(v, str) and v}
    horo = colonnes_horodatage(st, db)
    masques = rg['colonnes_masquees']
    res = {}
    noms = [t for t in tables(st, db) if t not in ignorees]
    donnees = lire_tables(st, db, rg, noms, rust)
    for t in noms:
        n, retires, bruts = donnees[t]
        if not rust and t == 'update_releases' and 'preuves_versions' in rg:
            versions_station.controle_sql(bruts, rg['preuves_versions'])
        journaux = {} if rust else rg.get('ecarts_c_journaux', {})
        if t in journaux and 'nombre' in journaux[t] and len(retires) != journaux[t]['nombre']:
            raise ValueError(f'{t} : {len(retires)} ligne(s) supplémentaire(s), attendu {journaux[t]["nombre"]}')
        if t == 'station_state' and journaux.get('station_events', {}).get('scenarios') == ['decipede_firmware']:
            sequences_decipede(bruts)
        if n:
            print(f'  écart voulu déclaré, table {t} ({db}) : {n} ligne(s) mise(s) de côté (ecarts_voulus de regles.json ou tables de ecarts_c.json)')
        if retires:
            journal = rg['ecarts_c_journaux'][t]
            print(f'  écart voulu déclaré, table {t} ({db}) : {len(retires)} ligne(s) du C mise(s) de côté, '
                  f'numéros suivants ramenés d\'autant (journaux de ecarts_c.json, {journal["commit"]})')
        if t == 'base_watch' and rg.get('duree_surveillance'):
            for r in bruts:
                if r.get('mountpoint') == 'W_SILENT' and r.get('verdict') == 'silent':
                    try:
                        date = psql(st, db, "SELECT last_seen_at FROM bases WHERE mountpoint = 'W_SILENT'")
                        debut = horloge.datetime.fromisoformat(date.strip())
                        premier = horloge.datetime.fromisoformat(r['since']) - debut
                        dernier = horloge.datetime.fromisoformat(r['updated_at']) - debut
                        duree_surveillance(r, premier.total_seconds(), dernier.total_seconds())
                    except (KeyError, TypeError, ValueError, AttributeError) as err:
                        if defauts is None:
                            raise
                        defauts.append(f'W_SILENT : durée de silence incohérente ({type(err).__name__})')
        if cons and bruts:
            bruts = conservation.lignes(t, bruts, horloge.datetime.now(horloge.timezone.utc))
        if rust and t in ('alerts', 'station_events') and bruts:
            regle = regle_d4(st, db)
            bruts = [regle.ligne_alerte(r) if t == 'alerts' else regle.ligne_evenement(r) for r in bruts]
        if t in rg.get('lignes_cumulees', {}) and bruts:
            bruts = cumuler(bruts, rg['lignes_cumulees'][t], debut_du_scenario(st, db))
        rows = []
        for r in bruts:
            if retires:
                renumeroter(r, journal['id'], retires)
            for c in rg.get('colonnes_fond', {}).get(t, ()):
                r.pop(c, None)
            for c in horo.get(t, ()):
                if r.get(c) is not None:
                    r[c] = '<horodatage>'
            for c, regle in masques.get(t, {}).items():
                if r.get(c) is not None:
                    v = str(r[c])
                    r[c] = f'<{regle}>' if regle != 'prefixe_phc' else re.sub(r'\$[^$]*\$[^$]*$', '$<sel>$<empreinte>', v)
            for c, (motif, rempl) in rg.get('masques_regex', {}).get(t, {}).items():
                if isinstance(r.get(c), str):
                    r[c] = re.sub(motif, rempl, r[c])
                elif isinstance(r.get(c), (dict, list)):
                    # valeur JSON (jsonb) : chaque texte qu'elle contient
                    r[c] = json.loads(json.dumps(r[c]), object_hook=lambda o: {
                        k: re.sub(motif, rempl, x) if isinstance(x, str) else x for k, x in o.items()})
            for c, cles in rg.get('cles_json_masquees', {}).get(t, {}).items():
                # valeur d'une clé d'un objet jsonb tirée de l'horloge (âge en secondes…)
                if isinstance(r.get(c), dict):
                    for k in cles:
                        if k in r[c]:
                            r[c][k] = '<masque>'
            for c, x in list(r.items()):
                if isinstance(x, str) and x in inverse:
                    r[c] = f'<secret:{inverse[x]}>'
            rows.append(json.dumps(r, sort_keys=True, ensure_ascii=False))
        res[t] = sorted(rows)
    return res


def reference_rinex(rg, scen, base):
    """Traduire seulement le travail dont le reçu Rust correspond aux valeurs déclarées."""
    champs = [e for e in rg.get('ecarts_c_valeurs', ()) if 'travail' in e and scen.get('nom') in e['scenarios']]
    if not champs:
        return base
    lignes = []
    for brut in base['rinex_jobs']:
        ligne = json.loads(brut)
        recu = ligne.get('receipt') or {}
        if all(recu.get(k) == v for k, v in champs[0]['travail'].items()):
            for e in champs:
                k = e['pointeur'].split('/')[-1]
                objet = recu if e['pointeur'].startswith('/receipt/') else ligne
                if objet.get(k) != e['rust']:
                    raise ValueError(f"valeur de référence inattendue pour {k}")
                objet[k] = e['c']
            print("  rinex_jobs, valeurs de couverture vérifiées", champs[0]['commit'])
            brut = json.dumps(ligne, ensure_ascii=False, sort_keys=True)
        lignes.append(brut)
    return dict(base, rinex_jobs=sorted(lignes))


def ecart_c_notifications(rg, scenario, recues):
    """Notifications attendues du C d'après celles du Rust (rubrique « notifications » de ecarts_c.json) :
    chaque message nommé dans « rust » est présent une seule fois, et remplacé par le texte « c », ou retiré
    si « c » est null. Rend (attendues, écarts)."""
    out = [json.loads(x) for x in recues]
    dits = []
    for e in rg.get('ecarts_c_notifications_tous', ()):
        if scenario not in e['scenarios']:
            continue
        for m in e['messages']:
            trouves = [x for x in out if x.get('chemin') == m['chemin'] and x['corps'].get('text') == m['rust']]
            if len(trouves) != 1:
                dits.append(f'ecarts_c.json, notifications : « {m["rust"]} » reçue {len(trouves)} fois du Rust (1 attendue)')
                continue
            if m['c'] is None:
                out.remove(trouves[0])
            else:
                corps = trouves[0]['corps']
                corps['text'] = corps['text'].replace(corps['message'], m['c'])
                corps['message'] = m['c']
        print(f'  écart voulu déclaré, notifications : {len(e["messages"])} message(s) ({e["commit"]})')
    return [json.dumps(x, sort_keys=True, ensure_ascii=False) for x in out], dits


def comparer_fin_recu(regle, scenario, ref, c):
    """Contrôler la seule transition déclarée, puis comparer toutes les autres colonnes."""
    if scenario not in regle.get('scenarios', ()):
        return ref, []
    table = 'station_invitations'
    for cote, base in (('rust', ref), ('c', c)):
        lignes = [json.loads(l) for l in base.get(table, ())]
        trouvees = [x for x in lignes if x.get('id') == regle['id']]
        if len(trouvees) != 1:
            return ref, [f'fin_recu ({cote}) : invitation absente ou répétée']
        ligne = trouvees[0]
        if (ligne.get('station_id') != regle['station_id'] or ligne.get('state') != regle[cote]
                or 'receipt_token' not in ligne or ligne['receipt_token'] is not None
                or ligne.get('receipt_until') is None):
            return ref, [f'fin_recu ({cote}) : état ou reçu inattendu']
    print(f'  fin_recu ({regle["commit"]}) : {regle["id"]}, états vérifiés et reçu effacé')
    def ajuster(texte):
        ligne = json.loads(texte)
        if ligne.get('id') != regle['id']:
            return texte
        return json.dumps(dict(ligne, state=regle['c']), sort_keys=True, ensure_ascii=False)

    return {**ref, table: sorted(map(ajuster, ref[table]))}, []


def compteur_c(base, c):
    """Passer la colonne déclarée (`compteur` d'une entrée d'ecarts_c.json) de `rust` à `c` sur la seule
    ligne désignée par `egal`. False, sans rien changer, si cette ligne unique n'a pas la valeur `rust`."""
    lignes = [json.loads(l) for l in base.get(c['table'], [])]
    vises = [x for x in lignes if all(x.get(k) == v for k, v in c['egal'].items())]
    if len(vises) != 1 or vises[0].get(c['colonne']) != c['rust']:
        return False
    vises[0][c['colonne']] = c['c']
    base[c['table']] = sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in lignes)
    return True


def ecart_c_lignes_rust(rg, base):
    """Lignes que le Rust garde et que le hub C efface, voulu (ecarts_c.json, rubrique « lignes_rust »,
    limitée aux scénarios nommés) : retirées du relevé du Rust (base vivante ou référence figée), et
    dites ; une entrée qui ne retire rien est dite aussi (déclaration périmée ?). `base` : {table:
    [ligne JSON]} ; chaque entrée donne `table` et `egal` ({colonne: valeur}, toutes égales). Le
    `compteur` éventuel des lignes effacées n'est corrigé que si l'une d'elles a été retirée."""
    if not isinstance(base, dict):
        return base
    out = dict(base)
    for e in rg.get('ecarts_c_lignes_rust', ()):
        t = e['table']
        garde, retirees = [], 0
        for l in out.get(t, []):
            try:
                x = json.loads(l)
            except (TypeError, ValueError):
                garde.append(l)
                continue
            if isinstance(x, dict) and all(x.get(k) == v for k, v in e['egal'].items()):
                retirees += 1
            else:
                garde.append(l)
        if retirees:
            print(f'  écart voulu déclaré, table {t} : {retirees} ligne(s) du Rust mise(s) de côté, '
                  f'effacée(s) par le hub C (lignes_rust de ecarts_c.json, {e["commit"]})')
        else:
            print(f'  ÉCART déclaration sans effet, table {t} : aucune ligne du Rust {json.dumps(e["egal"])} '
                  f'(lignes_rust de ecarts_c.json, {e["commit"]})')
        if t in out:
            out[t] = garde
        if retirees and 'compteur' in e and not compteur_c(out, e['compteur']):
            print(f'  ÉCART compteur sans effet, table {e["compteur"]["table"]} '
                  f'(lignes_rust de ecarts_c.json, {e["commit"]})')
    return out


def ecart_c_textes_rust(rg, base):
    """Texte que le hub C écrit autrement en base, voulu (ecarts_c.json, rubrique « textes_rust ») :
    `rust` devient `c` dans la colonne nommée du relevé du Rust, puis tout reste comparé. Le C qui
    reviendrait à l'ancien texte est donc un écart ; une déclaration qui ne sert pas aussi.
    Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []
    for e in rg.get('ecarts_c_textes_rust', ()):
        t, col, n, lignes = e['table'], e['colonne'], 0, []
        for l in out.get(t, []):
            x = json.loads(l)
            if isinstance(x.get(col), str) and e['rust'] in x[col]:
                x[col] = x[col].replace(e['rust'], e['c'])
                l = json.dumps(x, sort_keys=True, ensure_ascii=False)
                n += 1
            lignes.append(l)
        if n:
            out[t] = sorted(lignes)
            print(f'  écart voulu déclaré, table {t} : « {e["rust"]} » du Rust attendu « {e["c"]} » sur {n} ligne(s) '
                  f'(textes_rust de ecarts_c.json, {e["commit"]})')
        else:
            fautes.append(f'déclaration sans effet, table {t} : « {e["rust"]} » absent du Rust (textes_rust de ecarts_c.json)')
    return out, fautes


DATE_PPK = re.compile(r'"date": ?\{"source": ?"journal", ?"start_utc": ?"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)\.000Z"\}, ?')
SANS_EPOQUE_PPK = re.compile(r'aucune époque résolue \(journal du \d{4}-\d\d-\d\d, date lue dans le journal\)')


def sans_date_ppk(texte):
    """Texte sans la date annoncée par un calcul PPK du C (bilan ou erreur), et les dates retirées."""
    dates = DATE_PPK.findall(texte)
    neuf, n = SANS_EPOQUE_PPK.subn('aucune époque résolue : ', DATE_PPK.sub('', texte))
    return neuf, dates, n


def ecart_c_date_ppk(rep, req, rg):
    """Calcul PPK du hub C (ecarts_c.json, `date_ppk`) : la date du journal, lue dans ses propres
    messages et égale à la première mesure du bilan (first_unix), est retirée de la réponse ; dans
    l'erreur « aucune époque résolue », la mention de la date aussi. Toute autre forme (date supposée,
    autre instant) reste un écart. Rend ce qui a été retiré."""
    corps = rep.get('corps')
    if not rg.get('ecarts_c_date_ppk') or not isinstance(corps, dict) or '/api/v1/rover/ppk' not in req.get('chemin', ''):
        return []
    neuf, dates, n = sans_date_ppk(json.dumps(corps, ensure_ascii=False))
    bilan = corps.get('summary')
    if dates:
        debut = bilan.get('first_unix') if isinstance(bilan, dict) else None
        if not isinstance(debut, (int, float)) or \
                horloge.datetime.fromtimestamp(debut, horloge.timezone.utc).strftime('%Y-%m-%dT%H:%M:%S') != dates[0]:
            return []
    if not dates and not n:
        return []
    rep['corps'] = json.loads(neuf)
    if 'texte' in rep:
        rep['texte'] = sans_date_ppk(rep['texte'])[0]
    rg['date_ppk_vue'] = True
    return [f'date du journal ({dates[0] if dates else "dans l’erreur"})']


def ecart_c_date_ppk_base(rg, base):
    """Même date dans la table ppk_jobs du C. Rend (relevé, écarts) : déclaration sans effet, écart."""
    if not rg.get('ecarts_c_date_ppk') or not isinstance(base, dict):
        return base, []
    out = dict(base)
    vues = 0
    lignes = []
    for l in out.get('ppk_jobs', []):
        neuf, dates, n = sans_date_ppk(l)
        vues += len(dates) + n
        lignes.append(neuf)
    out['ppk_jobs'] = sorted(lignes)
    if vues and rg.get('date_ppk_vue'):
        print(f'  écart voulu déclaré, table ppk_jobs : date du journal mise de côté sur {vues} ligne(s) (date_ppk de ecarts_c.json)')
        return out, []
    return out, ['déclaration sans effet : date du journal d’un calcul PPK (date_ppk de ecarts_c.json)']


def ecart_c_fichiers_caster(rg, fichiers):
    """Fin de ligne que le hub C ajoute à un fichier du caster, voulue (ecarts_c.json, rubrique
    « fichiers_caster ») : ajoutée à la seule ligne décrite du relevé du Rust, puis comparée."""
    out = dict(fichiers)
    for e in rg.get('ecarts_c_fichiers_caster', ()):
        texte = out.get(e['fichier'])
        if not isinstance(texte, str):
            continue
        out[e['fichier']], n = re.subn(e['motif'], lambda m: m.group(1) + e['ajout'], texte, flags=re.M)
        if n:
            print(f'  écart voulu déclaré, {e["fichier"]} : « {e["ajout"]} » attendu en fin de {n} ligne(s) '
                  f'(fichiers_caster de ecarts_c.json, {e["commit"]})')
    return out


def ecart_c_lignes_caster(rg, fichiers):
    """Lignes d'un fichier du caster que le hub C écrit autrement, voulu (ecarts_c.json, rubrique
    « lignes_caster ») : dans le relevé du Rust, la ligne entière `rust`, présente une seule fois,
    devient la ligne entière `c`, puis le fichier est comparé octet pour octet. Une ligne absente du
    Rust ou en double est un écart. Rend (fichiers, écarts)."""
    out, fautes = dict(fichiers), []
    for e in rg.get('ecarts_c_lignes_caster', ()):
        f, texte = e['fichier'], out.get(e['fichier'])
        lignes = texte.split('\n') if isinstance(texte, str) else []
        for l in e['lignes']:
            n = lignes.count(l['rust'])
            if n != 1:
                fautes.append(f'déclaration périmée, {f} : « {l["rust"]} » {n} fois chez le Rust, une fois attendue '
                              f'(lignes_caster de ecarts_c.json, {e["commit"]})')
                continue
            lignes[lignes.index(l['rust'])] = l['c']
            out[f] = '\n'.join(lignes)
            print(f'  écart voulu déclaré, {f} : « {l["c"]} » attendu du C '
                  f'(lignes_caster de ecarts_c.json, {e["commit"]})')
    return out, fautes


def ecart_c_cadre_vbs(rg, scenario, fichiers):
    """Repère du hub écrit par le C dans vbs/coordinates.json (ecarts_c.json, rubrique « cadre_vbs ») : ajouté
    aux seules bases désignées du relevé du Rust, qui ne doivent pas en avoir. Rend (relevé, écarts)."""
    nom = 'vbs/coordinates.json'
    for e in rg.get('ecarts_c_cadre_vbs', ()):
        if e['scenario'] != scenario or not e['bases']:
            continue
        doc = json.loads(fichiers.get(nom) or '{}')
        sans = [b for b, v in doc.get('sources', {}).items() if 'reference_frame' not in v]
        if sorted(sans) != sorted(e['bases']):
            return fichiers, [f'{nom} : bases sans repère dans la référence {sans}, déclarées {e["bases"]} (cadre_vbs)']
        for b in sans:
            doc['sources'][b]['reference_frame'] = e['repere']
        print(f'  écart voulu déclaré, {nom} : repère {e["repere"]} attendu pour {", ".join(sans)} '
              f'(cadre_vbs de ecarts_c.json, {e["commit"]})')
        return dict(fichiers, **{nom: json.dumps(doc, sort_keys=True, indent=2, ensure_ascii=False) + '\n'}), []
    return fichiers, []


def ecart_c_cadre_vbs_taille(rg, scenario, requete, a):
    """Taille de coordinates.json rendue par le Rust, avec les lignes de repère que le C y ajoute."""
    for e in rg.get('ecarts_c_cadre_vbs', ()):
        n = e['reponses'].get(requete, 0) if e['scenario'] == scenario else 0
        if n:
            a = json.loads(json.dumps(a))
            ajout = n * len(f'      "reference_frame": "{e["repere"]}",\n')
            a['corps']['files']['coordinates']['bytes'] += ajout
            a.pop('texte', None)
            return a, [f'coordinates.json : {ajout} octets de repère en plus ({e["commit"]})']
    return a, []


def ecart_c_lignes_ajoutees(rg, base):
    """Ligne que le hub C écrit en plus du Rust, voulu (ecarts_c.json, rubrique « lignes_ajoutees ») :
    `ligne` rejoint le relevé du Rust, entière, et son `compteur` passe de `rust` à `c` sur la seule
    ligne désignée par `egal` ; puis tout reste comparé. Une ligne que le Rust a déjà ou un compteur
    d'une autre valeur est un écart. Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []
    for e in rg.get('ecarts_c_lignes_ajoutees', ()):
        t = e['table']
        ligne = json.dumps(e['ligne'], sort_keys=True, ensure_ascii=False)
        if ligne in out.get(t, []) or not compteur_c(out, e['compteur']):
            fautes.append(f'déclaration périmée, table {t} (lignes_ajoutees de ecarts_c.json, {e["commit"]})')
            continue
        out[t] = sorted(out.get(t, []) + [ligne])
        print(f'  écart voulu déclaré, table {t} : 1 ligne en plus attendue du C '
              f'(lignes_ajoutees de ecarts_c.json, {e["commit"]})')
    return out, fautes


def ecart_c_valeurs_base(rg, base):
    """Ligne que le hub C écrit avec d'autres valeurs, voulu (ecarts_c.json, rubrique « valeurs_base ») :
    la seule ligne du Rust désignée par `egal` porte exactement les valeurs `rust` ; elles deviennent `c`,
    puis tout reste comparé. Aucune ligne, plusieurs, ou d'autres valeurs : un écart (déclaration
    périmée). Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []
    for e in rg.get('ecarts_c_valeurs_base', ()):
        t = e['table']
        lignes = [json.loads(l) for l in out.get(t, [])]
        vises = [x for x in lignes if all(k in x and x[k] == v for k, v in e['egal'].items())]
        if len(vises) != 1 or set(e['rust']) != set(e['c']) \
                or any(k not in vises[0] or ecarts(vises[0][k], v) for k, v in e['rust'].items()):
            fautes.append(f'déclaration périmée, table {t} : une ligne {json.dumps(e["egal"])} avec les valeurs du '
                          f'Rust attendue (valeurs_base de ecarts_c.json, {e["commit"]})')
            continue
        vises[0].update(e['c'])
        out[t] = sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in lignes)
        print(f'  écart voulu déclaré, table {t} : ligne {json.dumps(e["egal"])}, {", ".join(e["c"])} attendus '
              f'autrement du C (valeurs_base de ecarts_c.json, {e["commit"]})')
    return out, fautes


def ecart_c_propositions_ia(rg, base):
    """Alerte née de la proposition d'un compte IA (ecarts_c.json, rubrique « propositions_ia ») : le hub C ne
    l'attache plus à la base, qui passe dans ses données ; la Station n'en reçoit donc ni l'ouverture ni la
    fermeture. Le relevé du Rust est réécrit ainsi, puis tout est comparé :
      - alerts : clé qui commence par `prefixe` ; « mountpoint » passe dans « data » ;
      - station_events : lignes « alert_opened » et « alert_closed » de ces alertes retirées ; les numéros
        suivants de la même base se resserrent, et son compteur (station_state.event_seq) aussi ;
      - `messages` : numéro d'événement d'un message approuvé, {proposition, rust, c}, dans
        agent_proposals.result et moderation_log.details.result ;
      - `fermees` : propositions « expired » de la référence dont le hub C ferme aussi l'alerte, laissée
        ouverte par le Rust.
    Une forme inattendue chez le Rust est un écart (déclaration périmée). Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []

    def ecrire(t, lignes):
        out[t] = sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in lignes)
    for e in rg.get('ecarts_c_propositions_ia', ()):
        ou = f'(propositions_ia de ecarts_c.json, {e["commit"]})'
        alertes = [json.loads(l) for l in out.get('alerts', [])]
        siennes = [x for x in alertes if str(x.get('key')).startswith(e['prefixe'])]
        if not siennes or any(not isinstance(x.get('data'), dict) or 'mountpoint' in x['data'] for x in siennes):
            fautes.append(f'déclaration périmée, table alerts : alertes « {e["prefixe"]}… » du Rust attendues {ou}')
            continue
        for x in siennes:
            x['data']['mountpoint'], x['mountpoint'] = x['mountpoint'], None
        fermees = e.get('fermees') or {'propositions': [], 'commit': ''}
        etats = {p['id']: p.get('status') for p in map(json.loads, out.get('agent_proposals', []))}
        for n in fermees['propositions']:
            vises = [x for x in siennes if x['key'] == f'{e["prefixe"]}{n}']
            if len(vises) != 1 or vises[0].get('resolved_at') is not None or etats.get(n) != 'expired':
                fautes.append(f'déclaration périmée, table alerts : alerte ouverte d\'une proposition {n} « expired » attendue '
                              f'dans la référence (propositions_ia, fermees, {fermees["commit"]})')
                continue
            vises[0]['resolved_at'] = '<horodatage>'
            print(f'  écart voulu déclaré : alerte de la proposition {n}, « expired », fermée par le C '
                  f'(propositions_ia, fermees, de ecarts_c.json, {fermees["commit"]})')
        ecrire('alerts', alertes)
        evs = [json.loads(l) for l in out.get('station_events', [])]
        otes = [x for x in evs if x['type'] in ('alert_opened', 'alert_closed')
                and str((x.get('data') or {}).get('alert')).startswith(e['prefixe'])]
        if len(otes) != e['evenements']:
            fautes.append(f'déclaration périmée, table station_events : {len(otes)} événement(s) de ces alertes chez le Rust, '
                          f'{e["evenements"]} attendu(s) {ou}')
            continue
        avant = lambda mp, seq: sum(x['mountpoint'] == mp and x['seq'] < seq for x in otes)  # noqa: E731
        ecrire('station_events', [dict(x, seq=x['seq'] - avant(x['mountpoint'], x['seq'])) for x in evs if x not in otes])
        etats = [json.loads(l) for l in out.get('station_state', [])]
        ecrire('station_state', [dict(x, event_seq=x['event_seq'] - avant(x['mountpoint'], x['event_seq'] + 1)) for x in etats])
        for m in e['messages']:
            for t, vise, res in (('agent_proposals', lambda x: x['id'] == m['proposition'], lambda x: x['result']),
                                 ('moderation_log', lambda x: x['action'] == 'agent_proposal_approved' and x['target'] == str(m['proposition']),
                                  lambda x: x['details']['result'])):
                lignes = [json.loads(l) for l in out.get(t, [])]
                vises = [x for x in lignes if vise(x)]
                if len(vises) != 1 or res(vises[0]) != {'event_seq': m['rust']}:
                    fautes.append(f'déclaration périmée, table {t} : proposition {m["proposition"]}, événement {m["rust"]} du Rust attendu {ou}')
                    continue
                res(vises[0])['event_seq'] = m['c']
                ecrire(t, lignes)
        print(f'  écart voulu déclaré : {len(siennes)} alerte(s) de proposition sans base attachée, {len(otes)} événement(s) de Station '
              f'en moins attendus du C {ou}')
    return out, fautes


def _repere_attendu(e, x):
    """Base `x` du Rust telle que le hub C doit l'écrire (rubrique « repere_reference » de ecarts_c.json)."""
    x = dict(x, **{c: None for c in e['colonnes']})
    if x['ref_x'] is not None and x['ref_frame'] is None:
        x['ref_frame'] = e['repere']
    return x


def ecart_c_repere_base(rg, base):
    """Relevé du Rust : chaque ligne de `bases` reçoit le repère que le C écrit avec une position qui n'en a
    pas, et les colonnes déclarées, vides. Tout reste comparé : un autre repère, un repère sans position, une
    date ou une vitesse non vide chez le C sont des écarts."""
    e = rg.get('ecart_c_repere')
    lignes = (base or {}).get(e['table']) if e else None
    if not lignes:
        return base
    print(f'  écart voulu déclaré, table {e["table"]} : repère écrit, date et vitesse vides attendus du C sur '
          f'{len(lignes)} ligne(s) (repere_reference de ecarts_c.json)')
    return dict(base, **{e['table']: sorted(_repere_texte(e, l) for l in lignes)})


REPERE_TEXTE = re.compile(r'"ref_frame":( ?)(null|"[^"]*"),( ?"ref_point": ?(?:null|"[^"]*"), ?"ref_source": ?(?:null|"[^"]*"), ?)"ref_x": ?(null)?')


def _repere_texte(e, texte):
    """Même règle sur du JSON écrit (clés triées) : lignes de la base, dont des valeurs masquées ne se relisent
    pas, et texte des réponses."""
    def fiche(m):
        b, vide = m[1], {c: f'"{c}":{m[1]}null,{m[1]}' for c in e['colonnes']}
        repere = f'"{e["repere"]}"' if m[2] == 'null' and m[4] is None else m[2]
        return (vide['ref_epoch'] + f'"ref_frame":{b}{repere},' + m[3] + vide['ref_vx'] + vide['ref_vy'] + vide['ref_vz']
                + f'"ref_x":{b}' + (m[4] or ''))
    return REPERE_TEXTE.sub(fiche, texte)


def ecart_c_repere_reponse(rg, a):
    """Réponse du Rust : même règle, dans chaque fiche de base (objet qui a repère, point, X et hauteur d'ARP),
    et dans le texte comparé octet pour octet. Rend (réponse, nombre de fiches)."""
    e = rg.get('ecart_c_repere')
    n = 0

    def suivre(v):
        nonlocal n
        if isinstance(v, list):
            return [suivre(x) for x in v]
        if not isinstance(v, dict):
            return v
        v = {k: suivre(x) for k, x in v.items()}
        if {'ref_frame', 'ref_point', 'ref_x', 'arp_height_m'} <= set(v):
            n += 1
            v = _repere_attendu(e, v)
        return v

    if not e or not isinstance(a.get('corps'), (dict, list)):
        return a, 0
    corps = suivre(a['corps'])
    if not n:
        return a, 0

    a = dict(a, corps=corps)
    if 'texte' in a:
        a['texte'] = _repere_texte(e, a['texte'])
    return a, n


def ecart_c_repere_contexte(rg, appels):
    """Appels du Rust au fournisseur d'IA : fiches de base du résumé réécrites comme dans les réponses."""
    e = rg.get('ecart_c_repere')
    if not e or not isinstance(appels, list):
        return appels
    out = json.loads(json.dumps(appels))
    for a in out:
        for m in (a.get('corps') or {}).get('messages') or ():
            if isinstance(m.get('content'), str):
                m['content'] = _repere_texte(e, m['content'])
    return out


def ecart_c_colonnes_ajoutees(rg, base, bruts=()):
    """Colonnes que le hub C a en plus dans une table commune (ecarts_c.json, rubrique
    « colonnes_ajoutees ») : retirées de chaque ligne de SON relevé, et seulement après contrôle de leur
    valeur. Valeur déclarée d'une colonne : null, un booléen, {"vrai_pour": [id…]} (vrai pour ces lignes,
    qui doivent exister, faux pour les autres), ou {"empreinte": …, "nul_si": {colonne: valeur}} :
      - « contexte_ia » : la N-ième ligne (dans l'ordre des id, lignes « nul_si » non comptées) porte
        l'empreinte SHA-256 du contexte vraiment reçu au N-ième appel par le faux fournisseur d'IA
        (`bruts`), et il y a autant de lignes que d'appels ;
      - « sha256 » : 64 chiffres hexadécimaux (aucun fournisseur n'écoute dans ce scénario).
    Une autre valeur, une colonne absente ou une table vide est un écart. Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []
    for e in rg.get('ecarts_c_colonnes_ajoutees', ()):
        t = e['table']
        ou = f'(colonnes_ajoutees de ecarts_c.json, {e["commit"]})'
        lignes = sorted((json.loads(l) for l in out.get(t, [])), key=lambda x: x.get('id') or 0)
        if not lignes:
            fautes.append(f'déclaration sans effet, table {t} : aucune ligne chez le C {ou}')
        for col, regle in e['colonnes'].items():
            attendues = [None] * len(lignes)
            if isinstance(regle, bool):
                attendues = [regle] * len(lignes)
            elif regle is not None and 'vrai_pour' in regle:
                attendues = [x.get('id') in regle['vrai_pour'] for x in lignes]
                if sum(attendues) != len(regle['vrai_pour']):
                    fautes.append(f'table {t}, {col} : lignes {regle["vrai_pour"]} attendues {ou}')
            elif regle is not None:
                nul_si = regle.get('nul_si')
                portees = [i for i, x in enumerate(lignes)
                           if not (nul_si and all(x.get(k) == v for k, v in nul_si.items()))]
                if regle['empreinte'] == 'contexte_ia':
                    recues = empreintes_contexte_ia(bruts, e['debut'], e['fin'])
                    if len(recues) != len(portees):
                        fautes.append(f'table {t}, {col} : {len(portees)} empreinte(s) pour {len(recues)} contexte(s) '
                                      f'reçu(s) par le fournisseur d’IA {ou}')
                    for i, x in zip(portees, recues + [None] * len(portees)):
                        attendues[i] = x or '<contexte non reçu>'
                elif regle['empreinte'] == 'sha256':
                    for i in portees:
                        v = lignes[i].get(col)
                        attendues[i] = v if isinstance(v, str) and re.fullmatch('[0-9a-f]{64}', v) else '<sha256>'
                else:
                    fautes.append(f'table {t}, {col} : règle inconnue {ou}')
            for x, v in zip(lignes, attendues):
                if col in x and x[col] == v and isinstance(x[col], bool) == isinstance(v, bool):
                    del x[col]
                else:
                    fautes.append(f'table {t}, {col}, ligne {x.get("id")} : {json.dumps(x.get(col, "<absente>"))} chez '
                                  f'le C, {json.dumps(v)} attendu {ou}')
        out[t] = sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in lignes)
        print(f'  écart voulu déclaré, table {t} : colonne(s) {", ".join(e["colonnes"])} propre(s) au C vérifiée(s) '
              f'puis retirée(s) de {len(lignes)} ligne(s) {ou}')
    return out, fautes


FORME_JETON_RAPIDE = re.compile(r'(\$argon2id\$v=19\$m=19456,t=2,p=1),data=[A-Za-z0-9+/]{43}(\$<sel>\$<empreinte>)')


def ecart_c_jetons_rapides(rg, base):
    """Empreinte des jetons de Station, que le hub C écrit avec une somme en plus (ecarts_c.json, rubrique
    « jetons_rapides ») : dans SON relevé, la forme exacte est vérifiée puis ramenée à celle du Rust, pour le
    nombre de lignes déclaré dans chaque scénario, et tout est comparé. Un autre nombre est un écart ; une
    autre forme reste telle quelle, donc un écart aussi. Rend (relevé, écarts)."""
    if not isinstance(base, dict):
        return base, []
    out, fautes = dict(base), []
    for e in rg.get('ecarts_c_jetons_rapides', ()):
        t, col, n = e['table'], e['colonne'], 0
        lignes = [json.loads(l) for l in out.get(t, [])]
        for x in lignes:
            m = FORME_JETON_RAPIDE.fullmatch(str(x.get(col)))
            if m:
                x[col], n = m[1] + m[2], n + 1
        out[t] = sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in lignes)
        voulu = e['scenarios'][rg['scenario_c']]
        if n != voulu:
            fautes.append(f'table {t}, {col} : {n} empreinte(s) rapide(s) chez le C, {voulu} attendue(s) '
                          f'(jetons_rapides de ecarts_c.json, {e["commit"]})')
        print(f'  écart voulu déclaré, table {t} : {n} empreinte(s) rapide(s) de jeton vérifiée(s) puis ramenée(s) à la '
              f'forme du Rust (jetons_rapides de ecarts_c.json, {e["commit"]})')
    return out, fautes


def comparer_bases(a, b):
    out = []
    for t in sorted(set(a) | set(b)):
        x, y = a.get(t, []), b.get(t, [])
        if x == y:
            continue
        sx, sy = set(x), set(y)
        for l in sorted(sx - sy)[:5]:
            out.append(f'table {t} : ligne seulement côté Rust : {l[:4000]}')
        for l in sorted(sy - sx)[:5]:
            out.append(f'table {t} : ligne seulement côté C : {l[:4000]}')
        if sx == sy:
            out.append(f'table {t} : mêmes lignes, nombres différents ({len(x)} ≠ {len(y)})')
    return out


# ----------------------------------------------------------------------------- commandes

def preparer(args):
    if (BANC_DIR / 'etat.json').exists():
        print(f'banc déjà préparé dans {BANC_DIR} (« banc.py arreter » pour repartir de zéro)')
        return
    BANC_DIR.mkdir(parents=True, exist_ok=True)
    os.chmod(BANC_DIR, 0o711)
    pgdata = BANC_DIR / 'pg'
    pgdata.mkdir(exist_ok=True)
    st = {
        'pg_port': port_libre(), 'port_ferme': reserver_port_ferme(),
        'pg_super_password': secrets.token_urlsafe(24),
        'hub_db_password': secrets.token_hex(16),
        'jwt_secret': secrets.token_urlsafe(48),
        'admin_password': secrets.token_urlsafe(18),
        'mapi_password': secrets.token_urlsafe(18),
    }
    pwfile = BANC_DIR / 'pw'
    pwfile.write_text(st['pg_super_password'])
    if en_root() and not espace_utilisateur():
        shutil.chown(pgdata, PG_USER, PG_USER)
        shutil.chown(pwfile, PG_USER, PG_USER)
    os.chmod(pwfile, 0o600)
    subprocess.run(pg_cmd([str(PG_BIN / 'initdb'), '-D', str(pgdata), '-U', 'postgres',
                           '--pwfile', str(pwfile), '--auth=scram-sha-256', '--no-locale',
                           '-E', 'UTF8']), check=True, stdout=subprocess.DEVNULL, timeout=120)
    pwfile.unlink()
    if FAKETIME.exists():
        # Horloge du passage (voir regler_horloge) : sans décalage hors du rejeu.
        fichier_horloge().write_text('+0s\n')
        os.chmod(fichier_horloge(), 0o644)
    pg_ctl(st, 'start')
    (BANC_DIR / 'etat.json').write_text(json.dumps(st))
    os.chmod(BANC_DIR / 'etat.json', 0o600)
    psql(st, 'postgres', f"CREATE ROLE hub LOGIN PASSWORD '{st['hub_db_password']}' CREATEDB")
    psql(st, 'postgres', 'CREATE EXTENSION IF NOT EXISTS pg_stat_statements')
    psql(st, 'postgres', 'CREATE DATABASE modele OWNER hub')
    # Le modèle : une base vide migrée par le hub C (`mh-hubctl migrate`, BANC_HUBCTL ; défaut
    # build/mh-hubctl-san). Chaque hub fait ensuite son propre premier démarrage sur sa copie.
    # Avant la sortie du Rust, le modèle était migré et démarré par le hub Rust ; BANC_MODELE=rust
    # (avec --rust) le refait ainsi, pour prouver que les pilotes donnent le même résultat avec les
    # deux modèles (docs/hub-c/sortie-du-rust.md, étape 4).
    racine = BANC_DIR / 'modele'
    racine.mkdir(exist_ok=True)
    port = port_libre()
    if os.environ.get('BANC_MODELE', 'c') == 'rust':
        h = Hub('rust-modele', args.rust, env_hub(st, 'modele', port, racine), port, racine)
        try:
            h.attendre(120)
            time.sleep(1)
        finally:
            h.arreter()
    else:
        hubctl = Path(os.environ.get('BANC_HUBCTL') or ICI.parent / 'build' / 'mh-hubctl-san')
        if not hubctl.exists():
            sys.exit(f'{hubctl} absent (make build/mh-hubctl-san) : modèle du banc impossible')
        r = subprocess.run([str(hubctl), 'migrate'], env=env_hub(st, 'modele', port, racine), cwd=racine,
                           capture_output=True, timeout=300)
        if r.returncode != 0:
            sys.exit(f'modèle du banc : mh-hubctl migrate en échec ({r.returncode}) : '
                     f'{r.stderr.decode(errors="replace")[-2000:]}')
    n = psql(st, 'modele', 'SELECT count(*) FROM _sqlx_migrations').strip()
    print(f'banc prêt : PostgreSQL sur 127.0.0.1:{st["pg_port"]}, modèle avec {n} migrations ({BANC_DIR})')


def arreter(_args):
    pgdata = BANC_DIR / 'pg'
    if pgdata.exists():
        subprocess.run(pg_cmd([str(PG_BIN / 'pg_ctl'), '-D', str(pgdata), '-m', 'fast', 'stop']),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
    if BANC_DIR.exists():
        shutil.rmtree(BANC_DIR)
    print(f'banc arrêté et supprimé ({BANC_DIR})')


def variables_scenario(st):
    """Valeurs communes aux deux hubs pour un passage : mot de passe admin, secret TOTP d'essai
    (tiré au hasard) et sa forme scellée (par l'outil C, comme mfa::seal)."""
    secret = secrets.token_hex(20)
    outil = ICI.parent / 'build' / 'mh-outil'
    scelle = ''
    if outil.exists():
        r = subprocess.run([str(outil), 'sceller', secret], env={'JWT_SECRET': st['jwt_secret']},
                           capture_output=True, timeout=10)
        scelle = r.stdout.decode().strip()
    return {'ADMIN_PASSWORD': st['admin_password'], 'TOTP_SECRET_HEX': secret,
            'TOTP_PENDING': scelle, 'NOUVEAU_MDP': 'nouveau-' + secrets.token_hex(8),
            'JETON_REINIT': secrets.token_urlsafe(30),
            # Instant figé pour tout le passage (corps rejoués à l'identique) ; voir maintenant_vars.
            'MAINTENANT_FIGE': maintenant_vars()['MAINTENANT'],
            'MAINTENANT_FIGE_PLUS_1J': maintenant_vars()['MAINTENANT_PLUS_1J']}


def totp(secret_hex, decalage=0):
    import hmac
    import hashlib
    import struct
    pas = int(time.time()) // 30 + decalage
    h = hmac.new(bytes.fromhex(secret_hex), struct.pack('>Q', pas), hashlib.sha1).digest()
    o = h[-1] & 15
    return '%06d' % ((struct.unpack('>I', h[o:o + 4])[0] & 0x7fffffff) % 1000000)


def req_utilise_totp(req):
    return 'TOTP_' in json.dumps(req, ensure_ascii=False)


def eviter_frontiere_totp(marge=4.0):
    """Attend le début du pas de 30 s suivant s'il en reste moins de `marge` secondes."""
    reste = 30.0 - time.time() % 30.0
    if reste < marge:
        time.sleep(reste + 0.3)


def attendre_debut_totp(scen):
    """Le premier nom donné à un pas est gardé par le juge jusqu'au relevé SQL.
    Pour les scénarios courts qui utilisent un code, commencer avec la marge de
    mfa_setup_url avant la première requête, même si le code ne sert que plus tard.
    La garde de chaque envoi reste active, de même que la comparaison du pas exact.
    """
    marge = scen.get('totp_marge_s')
    if marge is None and any(req_utilise_totp(r) for r in scen['requetes']):
        # La comparaison finale conserve le numéro exact du pas de 30 s. Un
        # démarrage trop tardif avait déplacé mfa_setup_url sur le pas suivant.
        marge = 25
    if marge:
        eviter_frontiere_totp(float(marge))


def totp_vars(communs):
    s = communs['TOTP_SECRET_HEX']
    return {'TOTP_CODE': totp(s), 'TOTP_CODE_SUIVANT': totp(s, 1), **maintenant_vars()}


def maintenant_vars():
    """${MAINTENANT}, ${MAINTENANT_PLUS_10S}, ${MAINTENANT_MOINS_59M}, ${MAINTENANT_MOINS_2H} :
    instant UTC à la milliseconde (« AAAA-MM-JJTHH:MM:SS.mmmZ »), tiré UNE fois par requête et
    commun aux deux hubs (même corps, même empreinte)."""
    import datetime
    n = datetime.datetime.now(datetime.timezone.utc)
    f = lambda d: (n + datetime.timedelta(seconds=d)).strftime('%Y-%m-%dT%H:%M:%S.') + \
        f'{(n + datetime.timedelta(seconds=d)).microsecond // 1000:03d}Z'
    return {'MAINTENANT': f(0), 'MAINTENANT_PLUS_10S': f(10), 'MAINTENANT_MOINS_59M': f(-3540),
            'MAINTENANT_MOINS_2H': f(-7200), 'MAINTENANT_PLUS_1J': f(86400), 'MAINTENANT_PLUS_8J': f(8 * 86400)}


def poller_c(args):
    """mh-poller du hub C (--poller, défaut build/mh-poller-san s'il existe) ; aucun quand le
    banc compare le Rust à lui-même ou avec --sans-poller."""
    if getattr(args, 'sans_poller', False) or (getattr(args, 'rust', None) and not getattr(args, 'hub_c_partout', False)
                                                and Path(args.c).resolve() == Path(args.rust).resolve()):
        return None
    p = getattr(args, 'poller', None) or ICI.parent / 'build' / 'mh-poller-san'
    return Path(p).resolve() if Path(p).exists() else None


def lancer_paire(st, args, n, scen, rg=None):
    racine = BANC_DIR / 'essais' / scen['nom']
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    hubs = []
    dbs = []
    # « ntrip » : objet = faux caster NTRIP de l'inspection ; true = mode NTRIP du faux caster
    # (passerelle des rovers, plus bas).
    ntrip = FauxNtrip(scen['ntrip']) if isinstance(scen.get('ntrip'), dict) else None
    # Côtés lancés : les deux hubs (comparaison pas à pas, `comparer`) ou un seul (`enregistrer`,
    # `rejouer` : args.cotes, voir Juge).
    cotes = getattr(args, 'cotes', None) or (('rust', args.rust), ('c', args.c))
    try:
        for k_cote, (cote, binaire) in enumerate(cotes):
            db = f'seul_{cote}_{n}' if getattr(args, 'cotes', None) else f'{cote}_{n}'
            psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
            COMPTES_VUS.pop(db, None)
            dbs.append(db)
            for q in scen.get('sql_avant', []):
                # Données posées AVANT le démarrage des hubs (tâches de fond qui tournent dès le
                # démarrage : purge, contrôle de vie privée).
                psql(st, db, q)
            for q in ecart_c_sql_avant(rg, cote):
                psql(st, db, q)
            port = port_libre()
            rc = racine / cote
            rc.mkdir()
            for nom, v in (scen.get('fichiers_avant') or {}).items():
                # Fichiers posés dans le dossier du hub AVANT son démarrage (programme externe
                # appelé par les tâches de fond dès le premier tour : faux vbsd de VBSD_BIN…).
                f = rc / nom
                f.parent.mkdir(parents=True, exist_ok=True)
                f.write_text(v['texte'] if isinstance(v, dict) else v)
                os.chmod(f, int(v.get('mode', '644'), 8) if isinstance(v, dict) else 0o644)
            # « {racine} » : dossier de CE hub (fichiers d'état de l'hôte propres à chaque hub).
            extra = {k: str(v).replace('{racine}', str(rc)).replace('{port_ferme}', str(st['port_ferme'])) for k, v in (scen.get('env') or {}).items()}
            extra.update(ecart_c_environnement(rg, cote))
            if cote == 'c' and 'preuves_versions' in rg:
                extra.update(versions_station.environnement())
                print('  contrat 17 (versions_station de ecarts_c.json) : édition unique, contacts et double signature')
            controles = {}
            for role, var in (('maintenance', 'HOST_MAINTENANCE_SOCKET'), ('bascule', 'FAILOVER_CONTROL_SOCKET')):
                if role in (scen.get('controle') or {}):
                    controles[role] = FauxControle(rc / 'ctl', role + '.sock', scen['controle'][role])
                    extra[var] = str(controles[role].chemin)
            smtp = None
            if scen.get('smtp'):
                o = scen['smtp'] if isinstance(scen['smtp'], dict) else {}
                # identifiants tirés pour ce passage (caractères à encoder dans l'URL)
                ids = (f'util@{secrets.token_hex(3)}', f'm:d p%/{secrets.token_hex(4)}')
                smtp = FauxSmtp(o, ids)
                from urllib.parse import quote
                url = o.get('url', 'smtp://127.0.0.1:{port}')
                extra['SMTP_URL'] = url.format(port=smtp.port, utilisateur=quote(ids[0], safe=''),
                                               mot_de_passe=quote(ids[1], safe=''))
                extra.setdefault('SMTP_FROM', 'Hub de RTK Community <hub@exemple.invalid>')
            crochet = None
            if scen.get('webhook'):
                # Notifications : ALERT_WEBHOOK_URL vers le faux destinataire de CE hub ;
                # ${WEBHOOK_PROPRIO} (étape sql) : son adresse /proprio (webhook d'un propriétaire).
                crochet = FauxWebhook(scen['webhook'])
                extra['ALERT_WEBHOOK_URL'] = crochet.url('/global')
                # Le faux destinataire écoute sur 127.0.0.1 : le webhook d'un compte y est permis.
                extra['ALERT_WEBHOOK_PRIVE'] = '1'
            fournisseur_ia = None
            if scen.get('fournisseur_ia'):
                # « Demander à l’assistant IA » : ANTHROPIC_API_URL vers le faux serveur de CE hub.
                fournisseur_ia = FauxFournisseurIA(scen['fournisseur_ia'], rc)
                extra['ANTHROPIC_API_URL'] = fournisseur_ia.url()
            fc = None
            if 'caster' in scen:
                fc = lancer_faux_caster(st, rc, scen['caster'], bool(scen.get('ntrip')))
                extra['CASTER_HOST'] = '127.0.0.1'
                extra['CASTER_ADM_PORT'] = str(fc['port'])
                if scen.get('ntrip'):
                    # Passerelle WebSocket des rovers : client NTRIP vers le faux caster.
                    extra['CASTER_PORT'] = str(fc['port_ntrip'])
            if scen.get('sourcetable'):
                # Faux casters SSR en TLS : AC du banc ajoutée aux autorités (ssr::extra_ca).
                extra['SSR_TLS_CA_FILE'] = str(materiel_sourcetable() / 'ca.pem')
            port_tls = None
            if scen.get('tls'):
                # HTTPS des stations (HUB_TLS_BIND) : même AC et même certificat pour les deux hubs.
                if k_cote == 0:
                    materiel_tls(racine / 'tls-commun')
                shutil.copytree(racine / 'tls-commun', rc / 'tls', dirs_exist_ok=True)
                port_tls = port_libre()
                extra['HUB_TLS_BIND'] = f'127.0.0.1:{port_tls}'
                extra['HUB_TLS_SANS'] = '127.0.0.1'
            if ntrip:
                # Flux NTRIP du caster (inspection) : faux caster NTRIP commun aux deux hubs.
                extra['CASTER_HOST'] = '127.0.0.1'
                extra['CASTER_PORT'] = str(ntrip.port)
            if cote == 'c' and poller_c(args):
                # Tâches de fond du hub C : mh-poller, lancé par mh-backoffice (comme spawn_all).
                extra['MH_POLLER'] = str(poller_c(args))
            e_hub = env_hub(st, db, port, rc)
            if cote == 'c' and scen['nom'] == 'appairage':
                # Le scénario accepte une Station automatiquement. Simuler le contrôle des
                # comptes dans le répertoire jetable, comme dans l'essai de liaison.
                (rc / 'caster' / 'caster.yaml').write_text('rover_auth_file: ./rover.auth\n')
            horloge_hub = None
            if scen.get('horloge_figeable') and FAKETIME.exists():
                # Horloge propre à CE hub (et à son mh-poller, à ses hubctl : même environnement),
                # que l'étape « horloge_hub » fige puis libère (voir figer_horloge_hub). Elle suit
                # celle du passage tant qu'elle n'est pas figée. FAKETIME_FMT : instant figé écrit
                # en secondes Unix (pas d'heure locale).
                horloge_hub = rc / 'horloge-hub'
                horloge_hub.write_text(texte_horloge_passage())
                os.chmod(horloge_hub, 0o644)
                e_hub.update({'LD_PRELOAD': str(FAKETIME), 'FAKETIME_TIMESTAMP_FILE': str(horloge_hub),
                              'FAKETIME_CACHE_DURATION': '1', 'FAKETIME_FMT': '%s'})
                if 'verify_asan_link_order' not in e_hub.get('ASAN_OPTIONS', ''):
                    e_hub['ASAN_OPTIONS'] = e_hub.get('ASAN_OPTIONS', '') + ':verify_asan_link_order=0'
            h = Hub(cote, Path(binaire).resolve(), e_hub, port, rc, extra)
            h.db = db
            h.horloge_hub = horloge_hub
            if getattr(args, 'cotes', None):
                # Un seul côté : le Rust (référence ou témoin) se relève comme face à un hub C qui
                # purge (mh-poller), puisque c'est le hub C qui rejouera la référence.
                h.rust = h.purge = cote == 'rust'
            else:
                h.rust, h.purge = ecrit_par_le_rust(args, k_cote), purge_c(args, k_cote)
            h.smtp = smtp
            h.crochet = crochet
            h.fournisseur_ia = fournisseur_ia
            h.controles = controles
            h.caster = fc
            h.port_tls = port_tls
            h.ntrip = ntrip
            h.ids_smtp = smtp.identifiants if smtp else None
            h.ca_tls = rc / 'tls' / 'ca.pem' if port_tls else None
            hubs.append(h)
    except BaseException:
        for h in hubs:
            h.arreter()
        if ntrip:
            ntrip.arreter()
        raise
    return racine, hubs, dbs


def binaire_hubctl(args, cote):
    """hubctl Rust (à côté du back-office --rust, ou --hubctl-rust) ; mh-hubctl du hub C
    (build/mh-hubctl-san, ou --hubctl-c). Quand le banc compare le Rust à lui-même, le hubctl Rust
    des deux côtés ; mh-hubctl des deux côtés avec `hub_c_partout`."""
    rust = cote == 'rust' or (getattr(args, 'rust', None) and Path(args.c).resolve() == Path(args.rust).resolve())
    if rust and not getattr(args, 'hub_c_partout', False):
        return Path(getattr(args, 'hubctl_rust', None) or Path(args.rust).resolve().parent / 'hubctl').resolve()
    return Path(getattr(args, 'hubctl_c', None) or ICI.parent / 'build' / 'mh-hubctl-san').resolve()


def lancer_hubctl(args, h, req, variables):
    """Étape `commande` : hubctl dans l'environnement du hub `h` (sa base, son dossier du caster,
    ses contrôleurs locaux), plus `env` ; `terminal` : lignes tapées dans un pseudo-terminal
    (stdin), stdout et stderr restant des tuyaux. Rend code, stdout, stderr (texte)."""
    import pty
    env = dict(h.env)
    env.pop('MH_POLLER', None)
    for k, v in (req.get('env') or {}).items():
        if v is None:
            env.pop(k, None)
        else:
            env[k] = substituer(str(v), variables).replace('{racine}', str(h.racine))
    argv = [str(binaire_hubctl(args, h.nom))] + [substituer(a, variables) for a in req['commande']]
    if not getattr(h, 'rust', False) and h.nom != 'rust':
        # (h.rust : hub Rust, en comparaison pas à pas, en témoin et au gel ; jamais le hub C rejoué.)
        # Renommage rtkc (docs/renommage-rtkc.md) : le C reçoit ses variables sous leur nouveau
        # nom RTKC_* (son nom principal) ; l'ancien nom RTKC_*, que lit encore le Rust, est
        # essayé à part (tests/test_hubctl.c, avec son avertissement).
        for k in [k for k in env if k.startswith('RTKC_')]:
            env['RTKC_' + k[len('RTKC_'):]] = env.pop(k)
    maitre = esclave = None
    if 'terminal' in req:
        maitre, esclave = pty.openpty()
        entree = esclave
    else:
        entree = subprocess.DEVNULL
    try:
        p = subprocess.Popen(argv, env=env, cwd=h.racine, stdin=entree, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE)
        if maitre is not None:
            os.close(esclave)
            esclave = None
            for ligne in req['terminal']:
                # « \udcff » dans le scénario : l'octet 0xff tel quel (saisie qui n'est pas de l'UTF-8)
                os.write(maitre, substituer(ligne, variables).encode('utf-8', 'surrogateescape'))
        out, err = p.communicate(timeout=req.get('delai', 120))
    finally:
        if esclave is not None:
            os.close(esclave)
        if maitre is not None:
            os.close(maitre)
    o, e = out.decode(errors='replace'), err.decode(errors='replace')
    return {'code': p.returncode, 'stdout': o, 'stderr': e, '_brut': e}


def regles_scenario(rg, scen):
    """Règles du scénario ajoutées aux règles communes (chaque ajout justifié dans le scénario) :
    `lignes_comparees`, `masques_regex`, `colonnes_masquees`, `colonnes_fond`,
    `cles_json_masquees` (par table : {colonne jsonb: [clés dont la valeur est masquée]})."""
    rg = ecarts_c_du_scenario(json.loads(json.dumps(rg)), scen.get('nom', ''))
    if scen.get('nom') == 'mises_a_jour' and 'mises_a_jour' in rg.get('ecart_versions_station', {}).get('scenarios', ()):
        rg['preuves_versions'] = {}
    rg['duree_surveillance'] = scen.get('nom') in rg.get('ecart_duree_surveillance', {}).get('scenarios', ())
    for cle in ('lignes_comparees', 'lignes_cumulees', 'masques_regex', 'colonnes_masquees', 'colonnes_fond',
                'cles_json_masquees'):
        for t, v in scen.get(cle, {}).items():
            if isinstance(v, dict):
                rg.setdefault(cle, {}).setdefault(t, {}).update(v)
            else:
                rg.setdefault(cle, {})[t] = v
    return rg


def secrets_de(scen, variables):
    return {k: variables.get(k) for k in scen.get('secrets', []) if isinstance(variables.get(k), str)}


def oublier_station():
    """Aléas et clés de Station d'un passage effacés (dossiers temporaires retirés)."""
    ALEAS.clear()
    CLES_ED25519_PUB.clear()
    for k, _ in CLES_STATION.values():
        shutil.rmtree(k.parent, ignore_errors=True)
    CLES_STATION.clear()


def attendre_seconde(seconde):
    """Attend que l'horloge soit à la seconde `seconde` de la minute (--seconde-depart). Sert à
    contrôler le banc lui-même : rejouer un scénario avec un changement de minute placé à un
    endroit choisi (entre le tour d'un hub et le même tour de l'autre, par exemple)."""
    if seconde is not None:
        time.sleep((seconde - time.time()) % 60.0)


def passages_collecte(h):
    """Passages de la collecte des sessions (5 s) vus par le faux caster de ce hub : une
    requête « GET net » par passage."""
    try:
        return sum(1 for l in Path(h.caster['journal']).read_text().splitlines() if l.strip() == 'GET net')
    except (OSError, TypeError, KeyError):
        return None


def attendre_pause(hubs, fin, cible=None, marge=3.5, pas=0.1):
    """Pause d'un scénario jusqu'à l'heure `fin`. Au rejeu, `cible` est le nombre de passages de la
    collecte relevé sur le Rust à la fin de cette pause : si le hub rejoué l'a atteint, la pause
    s'arrête `marge` secondes après, avant le passage suivant (toutes les 5 s). Sans cela, un hub
    démarré une seconde plus tôt ou plus tard finissait la pause de l'autre côté d'un passage, et
    les numéros de sessions, que chaque passage consomme, différaient (scénario collecte). Ce qui
    est comparé ne change pas."""
    atteint = None
    while (t := time.time()) < fin:
        if cible is not None and len(hubs) == 1 and getattr(hubs[0], 'caster', None):
            if atteint is None and (passages_collecte(hubs[0]) or 0) >= cible:
                atteint = t
            if atteint is not None and t - atteint >= marge:
                return
        time.sleep(min(pas, max(0.0, fin - t)))


def synchroniser_fond(hubs, prets, delai=40.0, cible=None):
    """Fin de scénario au même point des tâches de fond des deux hubs, avant d'en relever les
    bases. Les deux pollers tournent chacun à son rythme (5 s, 10 s, 60 s depuis leur propre
    démarrage) : relevées au hasard, les bases peuvent différer d'un passage (alerte
    `caster:down` levée au 2ᵉ échec, sessions sans heure de début renouvelées). Avec un faux
    caster, on attend que les deux collectes aient fait le même nombre de passages et qu'aucun
    nouveau passage ne soit attendu dans la seconde ; sans faux caster, on laisse passer au
    moins deux passages de chaque côté, et l'on s'arrête loin d'un passage de l'un ou l'autre.

    Un seul hub (référence figée) : il attend au moins deux passages et le calme, comme ci-dessus ;
    au rejeu, `cible` est le nombre de passages relevé sur le Rust au même point : on attend que
    le hub rejoué l'atteigne. Rend le nombre de passages (None sans faux caster)."""
    fin = time.time() + delai
    ok_cas = all(getattr(h, 'caster', None) for h in hubs)
    while time.time() < fin:
        t = time.time()
        assez = all(t - p >= 7.5 for p in prets)
        phases = [(t - p) % 5.0 for p in prets]
        loin = all(1.2 <= x <= 4.0 for x in phases)
        if ok_cas:
            n = [passages_collecte(h) for h in hubs]
            if len(n) == 1:
                pret = n[0] is not None and n[0] >= max(2, cible or 0)
            else:
                pret = None not in n and n[0] == n[1] and n[0] >= 2
            if pret:
                time.sleep(0.8)
                if [passages_collecte(h) for h in hubs] == n:
                    return n[0]
        elif assez and loin:
            return None
        time.sleep(0.1)
    return passages_collecte(hubs[0]) if ok_cas else None


# ----------------------------------------------------------------------------- référence figée

class Juge:
    """Qui compare quoi, à chaque point de mesure d'un scénario.

    - `paire` (banc.py comparer) : les deux hubs tournent ensemble ; chaque point compare le
      relevé du Rust (rang 0) à celui du C (rang 1), comme toujours.
    - `enregistrer` (banc.py enregistrer) : un seul hub, le Rust ; chaque relevé est écrit dans la
      référence, sous une clé stable (« r12 », « bases:apres », « courriels »…).
    - `rejouer` (banc.py rejouer) : un seul hub (le C, ou le Rust pour le témoin) ; chaque relevé
      est comparé à celui de la référence sous la même clé. Une clé de la référence jamais
      rejouée, ou une clé absente de la référence, est un écart.

    Dans les deux derniers modes, les valeurs propres au passage (ports, dossiers, base, secrets
    du banc, valeurs tirées au hasard et instants communs que le banc a lui-même fabriqués) sont
    remplacées dans chaque relevé par leur nom, « ${NOM} », de la même façon des deux côtés
    (masquer). Rien d'autre n'est masqué en plus des règles du banc (regles.json, scénarios)."""

    def __init__(self, mode, ref=None):
        self.mode = mode
        self.ref = ref or {}
        self.obs = {}
        self.vus = set()
        self.valeurs = {}
        self._motif = (0, None)
        self.sources = []   # fonctions qui rendent {nom: valeur} tirées pendant le passage
        self.defauts = []   # défauts de la référence elle-même (absente, scénario changé…)

    @property
    def seul(self):
        return self.mode != 'paire'

    def noter(self, nom, v):
        """Valeur propre au passage, à remplacer par « ${nom} » dans les relevés."""
        if self.seul and v is not None and v != '':
            self.valeurs.setdefault(str(v), nom)

    def masquer(self, v):
        if not self.valeurs:
            return v
        if self._motif[0] != len(self.valeurs):
            vals = sorted((x for x in self.valeurs if len(x) >= 4), key=lambda x: (-len(x), x))
            self._motif = (len(self.valeurs), re.compile(
                '(?<![A-Za-z0-9])(?:' + '|'.join(re.escape(x) for x in vals) + ')(?![A-Za-z0-9])') if vals else None)
        motif = self._motif[1]
        if motif is None:
            return v
        noms = self.valeurs

        def m(x):
            if isinstance(x, str):
                return motif.sub(lambda g: '${' + noms[g.group(0)] + '}', x)
            if isinstance(x, list):
                return [m(y) for y in x]
            if isinstance(x, dict):
                return {k: m(y) for k, y in x.items()}
            if isinstance(x, int) and not isinstance(x, bool) and str(x) in noms:
                return '${' + noms[str(x)] + '}'
            return x
        return m(v)

    def paire(self, cle, vals, ajuster=None, ajuster_ref=None):
        """(référence, relevé) au point `cle`. `vals` : un relevé par hub lancé. `ajuster(ref, v)`
        (rejeu) : rend le relevé comparable à la référence (écart voulu appliqué au Rust).
        `ajuster_ref(ref)` (rejeu) : référence rendue comparable (copie publique : copie_publique.py),
        sur une copie ; la référence figée elle-même ne change pas."""
        if self.mode == 'paire':
            return vals[0], vals[1]
        for src in self.sources:
            for nom, x in src().items():
                if isinstance(x, (str, int)) and not isinstance(x, bool):
                    self.noter(nom, x)
        v = self.masquer(vals[0])
        self.vus.add(cle)
        if self.mode == 'enregistrer':
            self.obs[cle] = v
            return v, v
        self.obs[cle] = v
        if cle not in self.ref:
            return '<absent de la référence figée>', v
        r = self.ref[cle]
        if ajuster_ref:
            r = ajuster_ref(json.loads(json.dumps(r)))
        if ajuster:
            v = ajuster(r, v)
        return r, v

    def valeur(self, cle, v):
        """Paramètre du déroulement relevé sur le Rust (nombre de passages d'une tâche de fond…) :
        écrit à l'enregistrement, relu au rejeu (None si absent)."""
        self.vus.add(cle)
        if self.mode == 'enregistrer':
            self.obs[cle] = v
            return v
        if self.mode == 'rejouer':
            return self.ref.get(cle)
        return v

    def non_rejoues(self):
        return sorted(set(self.ref) - self.vus) if self.mode == 'rejouer' else []


REF_FICHIER = '{}.json.gz'


def somme_fichier(f):
    import hashlib
    return hashlib.sha256(Path(f).read_bytes()).hexdigest()


def juge_pour(args, scen, f):
    """Juge du scénario selon la commande : `comparer` (paire), `enregistrer`, `rejouer` (référence
    figée du scénario, lue dans args.reference/scenarios). Au rejeu, un scénario ou des règles du
    banc changés depuis le gel sont un défaut : la référence ne décrit plus ce qui est joué."""
    import gzip
    mode = getattr(args, 'mode', 'paire')
    if mode != 'rejouer':
        return Juge(mode)
    fr = Path(args.reference) / 'scenarios' / REF_FICHIER.format(scen['nom'])
    if not fr.exists():
        j = Juge('rejouer')
        j.defauts.append(f'référence figée : scénario absent ({fr.name})')
        return j
    d = json.loads(gzip.decompress(fr.read_bytes()).decode('utf-8'))
    j = Juge('rejouer', d['releves'])
    if d.get('sha256_scenario') != somme_fichier(f):
        j.defauts.append(f'référence figée : le scénario {f.name} a changé depuis le gel (SHA-256 différente)')
    if d.get('sha256_regles') != somme_fichier(REGLES):
        j.defauts.append('référence figée : banc/regles.json a changé depuis le gel (SHA-256 différente)')
    return j


def aleas_du_passage():
    """Valeurs tirées au hasard pendant le passage, sous les formes où les hubs les rendent."""
    import base64
    import hashlib
    out = {}
    for nom, b in ALEAS.items():
        out[f'ALEA_B64:{nom}'] = base64.b64encode(b).decode()
        out[f'ALEA_SHA:{nom}'] = hashlib.sha256(b).hexdigest()
    for nom, (_, pub) in CLES_STATION.items():
        out[f'CLE_PUB:{nom}'] = pub
        out[f'CLE_PUB_B64:{nom}'] = pub.split(':', 1)[1]
    for j, pub in enumerate(CLES_ED25519_PUB):
        out[f'CLE_ED25519_{j}'] = base64.b64encode(pub).decode()
    return out


def noter_passage(juge, st, racine, hubs):
    """Valeurs propres au passage (un seul hub) : dossiers, base, ports des hubs et des faux
    serveurs, secrets du banc, matériel TLS tiré pour le scénario."""
    if not juge.seul:
        return
    from urllib.parse import quote
    for h in hubs:
        # Mots de passe des montages internes (ssr_config.*_password : random_token(16) du premier
        # démarrage de CHAQUE hub ; la base modèle du banc, migrée par mh-hubctl, n'en a pas) :
        # masqués en clair, et dans source.auth par leur empreinte (fichiers_caster, secrets).
        h.secrets_internes = {'banc_mapi': st['mapi_password']}  # compte « admin » de l'API du caster
        ligne = psql(st, h.db, 'SELECT json_build_object(\'ssr_sortie\', output_password, \'ssr_eph\', eph_password, '
                               '\'ssr_ginan\', ginan_password)::text FROM ssr_config WHERE id = 1').strip()
        for nom, v in (json.loads(ligne) if ligne else {}).items():
            if isinstance(v, str) and v:
                h.secrets_internes[nom] = v
                juge.noter('MDP_' + nom.upper(), v)
        # Identifiant de l'instance (hub_instance.instance_id : UUID tiré par la migration 0016,
        # donc dans la base modèle : commun aux deux hubs d'un passage, propre à chaque banc préparé).
        juge.noter('HUB_INSTANCE', psql(st, h.db, 'SELECT instance_id FROM hub_instance').strip())
        juge.noter('RACINE_HUB', str(h.racine))
        juge.noter('BASE_HUB', h.db)
        juge.noter('PORT_HUB', h.port)
        juge.noter('PORT_TLS', h.port_tls)
        if h.smtp:
            juge.noter('PORT_SMTP', h.smtp.port)
            for nom, v in zip(('SMTP_UTILISATEUR', 'SMTP_MOT_DE_PASSE'), h.ids_smtp or ()):
                juge.noter(nom, v)
                juge.noter(nom + '_URL', quote(v, safe=''))
        if h.crochet:
            juge.noter('PORT_WEBHOOK', h.crochet.port)
        if h.fournisseur_ia:
            juge.noter('PORT_FOURNISSEUR_IA', h.fournisseur_ia.port)
        if h.caster:
            juge.noter('PORT_CASTER', h.caster['port'])
            juge.noter('PORT_CASTER_NTRIP', h.caster['port_ntrip'])
        if h.ntrip:
            juge.noter('PORT_NTRIP_INSPECTION', h.ntrip.port)
    juge.noter('RACINE_SCENARIO', str(racine))
    juge.noter('BANC_DIR', str(BANC_DIR))
    for k in ('pg_port', 'port_ferme', 'pg_super_password', 'hub_db_password', 'jwt_secret', 'admin_password',
              'mapi_password'):
        juge.noter('BANC_' + k.upper(), st[k])
    tls = racine / 'tls-commun'
    if (tls / 'server-bundle.json').exists():
        ca = json.loads((tls / 'ca-bundle.json').read_text())
        srv = json.loads((tls / 'server-bundle.json').read_text())
        for nom, v in (('TLS_AC_PEM', ca['ca_cert_pem']), ('TLS_AC_CLE', ca['ca_key_pem']),
                       ('TLS_AC_CREE', ca['created_at']), ('TLS_CERT_PEM', srv['cert_pem']),
                       ('TLS_CERT_CLE', srv['key_pem']), ('TLS_CERT_FIN', srv['not_after']),
                       ('TLS_CERT_EMIS', srv['issued_at']), ('TLS_AC_EMPREINTE', srv['ca_fingerprint_sha256']),
                       ('TLS_AC_EMPREINTE_HEX', srv['ca_fingerprint_sha256'].replace(':', '').lower())):
            juge.noter(nom, v)
    juge.sources.append(aleas_du_passage)


def bases_masquees(juge, b):
    """Instantané des bases avec les valeurs du passage masquées, lignes triées à nouveau."""
    if not juge.seul:
        return b
    return {t: sorted(juge.masquer(lignes)) for t, lignes in b.items()}


class FileRequetes:
    """Requêtes d'un scénario, avec rejeu de la requête courante (`jusqua_statut`)."""

    def __init__(self, requetes):
        self.requetes = requetes
        self.i = 0
        self.essais = 0
        self.encore = False

    def __iter__(self):
        while self.i < len(self.requetes):
            self.encore = False
            yield self.i, self.requetes[self.i]
            if self.encore:
                continue
            self.i += 1
            self.essais = 0

    def rejouer(self, max_essais):
        self.essais += 1
        self.encore = self.essais < max_essais
        return self.encore


class CouvertureVbs:
    """Comparer deux grilles exactes. Tout le reste suit les contrôles ordinaires."""

    noms = {'vbs_couverture', 'surveillance_vbs', 'vbs_routes'}

    def __init__(self, nom, declaration, obstacles=None):
        self.attendus = declaration.get('scenarios', {}).get(nom, {}) if nom in self.noms else {}
        self.obstacle = declaration.get('obstacle', {}) if nom == 'vbs_routes' else {}
        # Même remplacement pour un scénario sans grille (ecarts_c.json, « obstacles »).
        self.obstacle = self.obstacle or (obstacles or {}).get(nom, {}).get('fichiers', {})
        self.utilises = set()
        self.defauts = []
        self.temoin = {}
        if self.attendus:
            import gzip
            chemin = ICI.parent / 'tests/reference-rust/banc/scenarios' / (nom + '.json.gz')
            self.temoin = json.loads(gzip.decompress(chemin.read_bytes()))['releves']

    def fichiers(self, indice, donnees):
        # Le C utilise un nom temporaire aléatoire. Le dossier doit faire échouer
        # le renommage, avec le même EISDIR et la même réponse 502 qu'au gel.
        cle = f'fichiers:{indice}'
        if cle not in self.obstacle:
            return donnees
        if self.obstacle[cle]['avant'] != donnees:
            self.defauts.append(f'obstacle : préparation différente pour {cle}')
            return donnees
        self.utilises.add(cle)
        return self.obstacle[cle]['apres']

    def verifier(self, cle, modele, rust, c):
        self.utilises.add(cle)
        # L'égalité Python assimile True à 1. Comparer les types JSON également.
        def forme(x):
            return json.dumps(x, sort_keys=True, allow_nan=False)
        for cote, valeur, attendu in [('Rust', rust, modele), ('C', c, self.attendus[cle])]:
            if forme(valeur) != forme(attendu):
                self.defauts.append(f'couverture VBS : {cle} diffère du témoin {cote}')
                return False
        return True

    def ajuster(self, cle, a, b):
        if cle in ('fichiers_hubs', 'bases:apres'):
            champ = 'appels' if cle == 'fichiers_hubs' else 'vbs_coverage'
            if champ in self.attendus and all(isinstance(obj, dict) and champ in obj for obj in (a, b)):
                if self.verifier(champ, self.temoin[cle][champ], a[champ], b[champ]):
                    b = {**b, champ: a[champ]}
        elif cle in self.attendus and all(isinstance(obj, dict) and obj.get('statut') == 200 and
                                         isinstance(obj.get('corps'), dict) for obj in (a, b)):
            modele = self.temoin[cle]['corps']
            champs = ('tiles', 'computed_at') if isinstance(modele.get('tiles'), list) else ('coverage',)

            def extraire(obj):
                return {k: obj[k] for k in champs if k in obj}

            x, y = extraire(a['corps']), extraire(b['corps'])
            if self.verifier(cle, extraire(modele), x, y):
                b = {**b, 'corps': {**b['corps'], **x}}
                # La réponse vide figée possède aussi sa forme textuelle. Le C
                # conserve la carte horodatée, normalisée avant comparaison.
                if (cle == 'r22' and x == {'tiles': [], 'computed_at': None} and
                        y.get('tiles') and 'texte' not in b and 'texte' in a and
                        a['texte'] == self.temoin[cle].get('texte')):
                    a = {k: v for k, v in a.items() if k != 'texte'}
        return a, b

    def bilan(self):
        manque = sorted((set(self.attendus) | set(self.obstacle)) - self.utilises)
        return self.defauts + [f'couverture ou obstacle : déclaration inutilisée {k}' for k in manque]


def un_scenario(st, args, n, f, rg):
    oublier_station()
    scen = json.loads(f.read_text())
    scen.setdefault('nom', f.stem)
    rg = regles_scenario(rg, scen)
    J = juge_pour(args, scen, f)
    attendre_seconde(getattr(args, 'seconde_depart', None))
    if J.seul and HORLOGE_ACTIVE:
        # Heure de départ du scénario chez le Rust ; au rejeu, l'horloge du passage y est remise.
        reel = int(time.time()) - decalage_horloge()
        if J.mode == 'rejouer' and isinstance(J.ref.get('horloge:debut'), int):
            # Pas d'avance au départ : les tâches de fond sont comparées au nombre de passages
            # depuis le démarrage du hub (essai du 17/12/2026 : 20 s d'avance décalent la coupe des
            # écritures vers le caster, chez le Rust comme chez le C).
            regler_horloge(st, J.ref['horloge:debut'] - reel)
        else:
            # --decalage (contrôle de l'horloge elle-même) : enregistrement à une autre heure ;
            # « depart_dans_l_heure_s » du scénario : départ à cette place dans l'heure.
            regler_horloge(st, decalage_depart(reel, int(getattr(args, 'decalage', 0) or 0),
                                               scen.get('depart_dans_l_heure_s')))
        J.valeur('horloge:debut', reel + decalage_horloge())
    racine, hubs, dbs = lancer_paire(st, args, n, scen, rg)
    rapport = {'nom': scen['nom'], 'requetes': 0, 'identiques': 0, 'ecarts': list(J.defauts),
               'routes': scen.get('routes', [])}
    # Requêtes propres au hub C déclarées (ecarts_c.json, « requetes ») : dites à chaque passage,
    # jamais appliquées quand c'est le Rust qui joue ; une requête déclarée qui n'a pas servi est un écart.
    ecarts_c_actifs = not hubs[-1].rust
    couverture = CouvertureVbs(scen['nom'], rg.get('couverture_vbs', {}) if ecarts_c_actifs else {},
                              rg.get('obstacles', {}) if ecarts_c_actifs else {})
    ecarts_c_servis = set()
    corps_c_servis = set()
    commandes_c_servies = set()
    if ecarts_c_actifs:
        rapport['ecarts'] += ecart_c_commandes_controle(scen, rg)
        for e in rg.get('ecarts_c_commandes', ()):
            print(f'  écart voulu déclaré (ecarts_c.json, commandes : {", ".join(e["commandes"])}) : '
                  f'code du Rust {e["rust"]}, du C {e["c"]} ({e["decision"]}) : {e["raison"]}')
        rapport['ecarts'] += ecart_c_requetes_controle(scen, rg)
        rapport['ecarts'] += ecart_c_corps_controle(scen, rg)
        for e in rg.get('ecarts_c_corps', ()):
            print(f'  écart voulu déclaré (ecarts_c.json, corps_c : {", ".join(e["requetes"])}) : {ecart_c_corps_dire(e)}')
        for e in rg.get('ecarts_c_requetes', ()):
            print(f'  écart voulu déclaré (ecarts_c.json, requetes : {", ".join(e["requetes"])}) : {ecart_c_dire(e)}')
        for e in rg.get('ecarts_c_environnement', ()):
            print(f'  réglage propre au C (ecarts_c.json, environnement_c) : {e["variables"]} ({e["decision"]}) : {e["raison"]}')
        for e in rg.get('ecarts_c_sql_avant', ()):
            print(f'  réglage propre au C posé avant le démarrage (ecarts_c.json, sql_avant_c) : {e["sql"]} ({e["decision"]})')
    faux_st = None
    try:
        prets = []
        for h in hubs:
            h.attendre()
            prets.append(time.time())
        noter_passage(J, st, racine, hubs)
        nsync = [0]
        dernier_fond = [None]  # passages de la collecte au dernier point de synchronisation

        def sync():
            # Point de synchronisation des tâches de fond (voir synchroniser_fond) : nombre de
            # passages relevé sur le Rust, attendu du hub rejoué.
            cle = f'fond:{nsync[0]}'
            nsync[0] += 1
            dernier_fond[0] = J.valeur(cle, synchroniser_fond(hubs, prets,
                                                              cible=J.ref.get(cle) if J.mode == 'rejouer' else None))
        ignorees = (set(rg['tables_fond']) | set(scen.get('tables_ignorees', []))) - set(scen.get('tables_comparees', []))
        avant = [bases_masquees(J, instantane(st, h.db, avant_requetes(rg), ignorees, rust=h.rust, cons=h.purge, defauts=rapport['ecarts'])) for h in hubs]
        # Données posées avant le démarrage (sql_avant) : les tâches de fond de chaque hub y
        # travaillent dès le démarrage, à quelques instants d'écart ; seule la fin est comparée.
        aj_ref, aj = bases_rejouees(rg, scen)
        pre = [] if scen.get('sql_avant') else comparer_bases(*J.paire('bases:avant', avant, ajuster=aj,
                                                                        ajuster_ref=aj_ref))
        if pre:
            rapport['ecarts'] += ['avant le scénario : ' + e for e in pre]
        communs = variables_scenario(st)
        if J.seul and HORLOGE_ACTIVE:
            # Instant figé du passage (corps rejoués à l'identique, dont le hub garde l'empreinte :
            # station_invitation_batches.body_sha256) : au rejeu, celui du Rust, l'horloge du passage
            # étant remise à son heure.
            for k in ('MAINTENANT_FIGE', 'MAINTENANT_FIGE_PLUS_1J'):
                communs[k] = J.valeur('instant:' + k, communs[k]) or communs[k]
        J.sources.append(lambda: communs)
        communs['PORT_FERME'] = str(st['port_ferme'])
        if getattr(hubs[0], 'ntrip', None):
            communs['PORT_NTRIP'] = str(hubs[0].ntrip.port)
        if scen.get('sourcetable'):
            # Faux casters SSR communs aux deux hubs (un port par comportement) et port fermé.
            faux_st = FauxSourcetable()
            communs.update({f'PORT_ST_{m}': str(p) for m, p in faux_st.ports.items()})
        variables = [dict(communs) for _ in hubs]
        tirages = {}
        J.sources.append(lambda: tirages)
        if 'PORT_NTRIP' in communs:
            # port hors bornes écrit par un scénario (« ${PORT_NTRIP} + 65536 », inspection)
            tirages['PORT_NTRIP_PLUS_65536'] = str(int(communs['PORT_NTRIP']) + 65536)
        if not all(getattr(h, 'caster', None) for h in hubs):
            # Sans faux caster, l'alerte `caster:down` est levée au 2ᵉ échec de collecte de
            # chaque hub : on la laisse s'établir des deux côtés avant la première requête.
            sync()
        attendre_debut_totp(scen)
        debut = time.time()
        file_req = FileRequetes(scen['requetes'])
        fin_caster = None  # écritures vers le caster déjà attribuées, par hub
        instant_fige = None  # horloge des hubs figée (étape horloge_hub)
        for i, req in file_req:
            if J.seul and HORLOGE_ACTIVE:
                cadencer(J, i)
            if 'pause_jusqua_s' in req:
                # Attente jusqu'à N s après le démarrage des hubs (tâches de fond : 5 s, 60 s),
                # puis les deux collectes au même nombre de passages (voir synchroniser_fond).
                attendre_pause(hubs, debut + req['pause_jusqua_s'],
                               J.ref.get(f'fond:{nsync[0]}') if J.mode == 'rejouer' else None)
                sync()
                continue
            if 'attendre_stable' in req:
                # Tâche de fond qui écrit un fichier dans le dossier de chaque hub (journal des
                # appels du faux vbsd…) : attente que les deux fichiers aient le même nombre de
                # lignes (au moins `lignes_min`) et ne bougent plus pendant `calme_s` secondes.
                o = req['attendre_stable']
                fin = time.time() + o.get('delai', 90)
                stable_depuis, dernier = None, None
                # Un seul hub : le nombre de lignes relevé sur le Rust est attendu au rejeu.
                repere = f'stable:{i}'
                cible = J.ref.get(repere) if J.mode == 'rejouer' else None
                attendus = couverture.attendus.get(repere)
                if attendus is not None:
                    cible = attendus
                n = []
                while time.time() < fin:
                    n = []
                    for h in hubs:
                        f = h.racine / o['fichier']
                        n.append(len(f.read_text(errors='replace').splitlines()) if f.is_file() else 0)
                    if len(n) == 2:
                        pareil = (n == [couverture.temoin[repere], attendus] if attendus is not None
                                  else n[0] == n[1])
                    else:
                        pareil = cible is None or n[0] == cible
                    if pareil and n[0] >= o.get('lignes_min', 1):
                        if n != dernier:
                            stable_depuis, dernier = time.time(), n
                        elif time.time() - stable_depuis >= o.get('calme_s', 3.0):
                            break
                    else:
                        stable_depuis, dernier = None, None
                    time.sleep(0.2)
                temoin = J.valeur(repere, n[0] if n else None)
                if attendus is not None:
                    couverture.verifier(repere, couverture.temoin[repere], temoin, n[-1])
                continue
            if 'pause_s' in req:
                # Attente fixe (ex. deux changements de clé dans deux secondes différentes).
                time.sleep(req['pause_s'])
                continue
            if 'horloge_hub' in req:
                # Horloge des hubs figée puis libérée (voir figer_horloge_hub).
                if req['horloge_hub'] == 'figer':
                    instant_fige = figer_horloge_hub(hubs, J)
                elif req['horloge_hub'] == 'liberer':
                    liberer_horloge_hub(hubs, instant_fige)
                    instant_fige = None
                else:
                    raise RuntimeError(f'étape horloge_hub inconnue : {req["horloge_hub"]!r}')
                continue
            if 'caster_fichiers' in req:
                # Réponses du faux caster changées en cours de scénario (les deux hubs).
                for h in hubs:
                    for nom, v in req['caster_fichiers'].items():
                        f = h.caster['dossier'].parent / 'faux-caster' / nom
                        if v is None:
                            f.unlink(missing_ok=True)
                        else:
                            f.write_text(v if isinstance(v, str) else json.dumps(v, ensure_ascii=False))
                continue
            if 'controle_reponses' in req:
                # Réponses des faux contrôleurs locaux changées en cours de scénario (deux hubs).
                for h in hubs:
                    for role, rr in req['controle_reponses'].items():
                        h.controles[role].reponses.update(rr)
                continue
            if 'fichiers_hub' in req:
                # Fichiers du dossier de chaque hub (WG_DIR…) : texte écrit, null supprimé,
                # {"dossier": true} : dossier créé (pour faire échouer une écriture).
                t_ms = int(time.time() * 1000)
                ms = {'MAINTENANT_MS': t_ms, 'MAINTENANT_MS_MOINS_5S': t_ms - 5500,
                      'MAINTENANT_MS_MOINS_20S': t_ms - 20500, 'MAINTENANT_MS_PLUS_1H': t_ms + 3600000}
                tirages.update({k: str(v) for k, v in ms.items()})
                for h in hubs:
                    fichiers = req['fichiers_hub']
                    if not h.rust:
                        fichiers = couverture.fichiers(i, fichiers)
                    # Respecter aussi les suppressions demandées avant de poser l'obstacle.
                    operations = list(fichiers.items())
                    if fichiers != req['fichiers_hub']:
                        operations[:0] = [(nom, None) for nom, valeur in req['fichiers_hub'].items()
                                          if valeur is None and nom in fichiers and fichiers[nom] is not None]
                    for nom, v in operations:
                        f = h.racine / nom
                        if v is None:
                            if f.is_dir():
                                shutil.rmtree(f)
                            else:
                                f.unlink(missing_ok=True)
                        elif isinstance(v, dict) and v.get('dossier'):
                            if f.is_file():
                                f.unlink()
                            f.mkdir(parents=True, exist_ok=True)
                            if 'mode' in v:
                                os.chmod(f, int(v['mode'], 8))
                        elif isinstance(v, dict) and 'texte' in v:
                            # Texte avec ${...} (instants communs : ${MAINTENANT_MS_MOINS_5S}…) et
                            # droits (« 600 ») : fichiers d'état privés de l'hôte.
                            f.parent.mkdir(parents=True, exist_ok=True)
                            f.unlink(missing_ok=True)
                            f.write_text(substituer(v['texte'], {**communs, **ms}))
                            os.chmod(f, int(v.get('mode', '644'), 8))
                        else:
                            f.parent.mkdir(parents=True, exist_ok=True)
                            f.write_text(v)
                continue
            if 'cle_ed25519' in req:
                # Clé Ed25519 tirée au hasard (openssl) et écrite à l'identique dans le dossier de
                # chaque hub : forme « ring » (PKCS#8 v2 que ring écrit et seule qu'il relit) ou
                # « openssl » (PKCS#8 v1, refusée par ring). Jamais de clé dans le dépôt.
                o = req['cle_ed25519']
                octets = cle_ed25519(o.get('forme', 'ring'))
                for h in hubs:
                    f = h.racine / o['fichier']
                    f.parent.mkdir(parents=True, exist_ok=True)
                    f.unlink(missing_ok=True)
                    f.write_bytes(octets)
                    f.chmod(0o600)
                continue
            if 'archive_rtcm' in req:
                # Archive RTCM 3 simulée d'une base (mh-gnss archive : port C de gnss-engine),
                # recopiée à l'identique dans HUB_ARCHIVE_DIR de chaque hub. Début : l'heure
                # courante + `debut_h` (heures entières) + `decalage_s` ; `instants` : variables
                # communes (RFC 3339 et secondes Unix) à N secondes du début.
                o = req['archive_rtcm']
                t0 = (int(time.time()) // 3600 + int(o.get('debut_h', -3))) * 3600 + int(o.get('decalage_s', 0))
                tirages[f'ARCHIVE_DEBUT_{i}'] = str(t0)
                commune = racine / 'archive-commune'
                gz = t0 + int(o['gz_apres_s']) if 'gz_apres_s' in o else 0
                subprocess.run([str(ICI.parent / 'build' / 'mh-gnss'), 'archive', str(commune), o['base'], str(t0),
                                str(o.get('secondes', 3600)), str(o.get('pas', 1)), str(o.get('graine', 7)),
                                str(o.get('graine_rcv', 1)), str(o.get('lat', 45.0)), str(o.get('lon', 3.0)),
                                str(o.get('h', 300.0)), str(gz), communs.setdefault('_REF_SIM', str(
                                    (int(time.time()) // 86400 - 1) * 86400))], check=True, timeout=600,
                               env={'ASAN_OPTIONS': 'detect_leaks=1', **env_asan_horloge()})
                for h in hubs:
                    shutil.copytree(commune, h.racine / 'archive', dirs_exist_ok=True)
                import datetime
                for nom, dt in (o.get('instants') or {}).items():
                    t = t0 + float(dt)
                    communs[nom] = datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime(
                        '%Y-%m-%dT%H:%M:%S') + (f'{t - int(t):.3f}'[1:] if t != int(t) else '') + 'Z'
                    communs[nom + '_S'] = str(int(t))
                for v in variables:
                    v.update(communs)
                continue
            if 'journal_rover' in req:
                # Journal RTCM 3 simulé d'un rover (mh-gnss rover), commun aux deux hubs : son contenu
                # en hexadécimal dans la variable `nom` (corps_hex d'une requête).
                o = req['journal_rover']
                t0 = (int(time.time()) // 3600 + int(o.get('debut_h', -3))) * 3600 + int(o.get('decalage_s', 0))
                tirages[f'ROVER_DEBUT_{i}'] = str(t0)
                f = racine / f"rover-{o['nom']}.rtcm3"
                subprocess.run([str(ICI.parent / 'build' / 'mh-gnss'), 'rover', str(f), str(t0),
                                str(o.get('secondes', 300)), str(o.get('pas', 1)), str(o.get('graine', 7)),
                                str(o.get('graine_rcv', 9)), str(o.get('lat', 45.0)), str(o.get('lon', 3.0)),
                                str(o.get('h', 300.0)), str(o.get('cercle', 0)), str(o.get('saut', 0)),
                                communs.setdefault('_REF_SIM', str((int(time.time()) // 86400 - 1) * 86400))],
                               check=True, timeout=600, env={'ASAN_OPTIONS': 'detect_leaks=1', **env_asan_horloge()})
                communs[o['nom']] = f.read_bytes().hex()
                for v in variables:
                    v.update(communs)
                continue
            if 'attendre_sql' in req:
                # Attente d'un état des deux bases (travaux détachés : RINEX, PPK) : la requête rend
                # `egal` dans chaque base, ou échec après `delai_s`.
                o = req['attendre_sql']
                fin = time.time() + o.get('delai_s', 120)
                while time.time() < fin:
                    if all(psql(st, db, o['sql']).strip() == str(o['egal']) for db in dbs):
                        break
                    time.sleep(0.5)
                else:
                    rapport['ecarts'].append(f'requête {i + 1} : attente non satisfaite ({o["sql"]})')
                continue
            if 'ws_envoyer' in req:
                for h in hubs:
                    ws = h.ws.get(req['ws_envoyer'])
                    if ws:
                        ws.envoyer(req.get('op', 1), bytes.fromhex(req['hex']) if 'hex' in req
                                   else req.get('texte', '').encode(), req.get('fin', True),
                                   req.get('masque', True), req.get('rsv', 0))
                time.sleep(req.get('attente_s', 0.3))
                continue
            if 'ws_fermer' in req:
                time.sleep(req.get('attente_s', 1.0))
                reps = []
                for h in hubs:
                    ws = h.ws.pop(req['ws_fermer'], None)
                    if ws is None:
                        reps.append(None)
                        continue
                    if req.get('fermeture_client', True):
                        ws.envoyer(8, (1000).to_bytes(2, 'big'))
                    ws.fermer()
                    t = trames_normalisees(ws)
                    reps.append({k: v for k, v in t.items() if k in req.get('comparer', t.keys())})
                rapport['requetes'] += 1
                a, b = J.paire(f'r{i}', reps)
                e = ecarts(a, b)
                nom = req.get('nom', 'WebSocket : événements reçus')
                if e:
                    rapport['ecarts'] += [f'requête {i + 1} « {nom} » : {x}' for x in e]
                else:
                    rapport['identiques'] += 1
                if args.verbeux:
                    print(f'  [{i + 1}] {nom} : {json.dumps(a, ensure_ascii=False)[:300]}'
                          f'{" ÉCART" if e else ""}')
                continue
            if 'dns_sceller' in req:
                # Coffre des accès DNS (dns_vault.rs) : texte scellé par le C (mh-outil, même
                # JWT_SECRET que les hubs), commun aux deux hubs (${nom} dans une étape sql) : le hub
                # Rust doit ouvrir ce que le C a scellé.
                o = req['dns_sceller']
                r = subprocess.run([str(ICI.parent / 'build' / 'mh-outil'), 'sceller-dns', o['identite'], o['clair']],
                                   env={'JWT_SECRET': st['jwt_secret']}, capture_output=True, timeout=10)
                communs[o['nom']] = r.stdout.decode().strip()
                continue
            if 'dns_ouvrir' in req:
                # Inverse : chaque ligne scellée par CHAQUE hub (sql : identité, scellé) ouverte par le
                # C (mh-outil) ; le résultat (clair en hexadécimal, ou « illisible ») est comparé
                # d'un hub à l'autre et à `attendu` (hexadécimal du clair) : le C ouvre ce que le Rust
                # a scellé. Compté comme une requête.
                o = req['dns_ouvrir']
                reps = []
                for db in dbs:
                    lignes = []
                    for l in psql(st, db, o['sql']).split('\n'):
                        if not l:
                            continue
                        ident, scelle = l.split('|', 1)
                        r = subprocess.run([str(ICI.parent / 'build' / 'mh-outil'), 'ouvrir-dns', ident, scelle],
                                           env={'JWT_SECRET': st['jwt_secret']}, capture_output=True, timeout=10)
                        lignes.append(r.stdout.decode().strip() if r.returncode == 0 else 'illisible')
                    reps.append(lignes)
                rapport['requetes'] += 1
                a, b = J.paire(f'r{i}', reps)
                e = ecarts(a, b)
                for x in (a, b) if J.seul else (a,):
                    if 'attendu' in o and x != o['attendu']:
                        e.append(f'coffre : {x} ≠ attendu {o["attendu"]}')
                nom = req.get('nom', 'coffre DNS ouvert par le C')
                if e:
                    rapport['ecarts'] += [f'requête {i + 1} « {nom} » : {x}' for x in e]
                else:
                    rapport['identiques'] += 1
                if args.verbeux:
                    print(f'  [{i + 1}] {nom} : {a}{" ÉCART" if e else ""}')
                continue
            if 'commande' in req:
                reps = []
                for k, h in enumerate(hubs):
                    avant_ctl = {r: len(x.recus) for r, x in getattr(h, 'controles', {}).items()}
                    r = lancer_hubctl(args, h, req, variables[k])
                    for nom_v, motif in req.get('capturer_stdout', {}).items():
                        m = re.search(motif, r['stdout'])
                        if m:
                            variables[k][nom_v] = m.group(1)
                    for motif, rempl in req.get('masques', []):
                        r['stdout'] = re.sub(motif, rempl, r['stdout'])
                        r['stderr'] = re.sub(motif, rempl, r['stderr'])
                    r['stdout'] = r['stdout'].replace(str(h.racine), '{racine}')
                    r['stderr'] = r['stderr'].replace(str(h.racine), '{racine}')
                    if req.get('stderr_premiere_ligne'):
                        # Écart connu et écrit dans le scénario (chaîne des causes de reqwest).
                        r['stderr'] = r['stderr'].split('\n', 1)[0]
                    if avant_ctl:
                        r['controle'] = {x: h.controles[x].recus[avant_ctl[x]:] for x in h.controles}
                    for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                        if motif in r.get('_brut', ''):
                            rapport['ecarts'].append(f'requête {i + 1} : rapport « {motif} » de mh-hubctl')
                    r.pop('_brut', None)
                    reps.append(r)
                rapport['requetes'] += 1
                rapport['commandes'] = rapport.get('commandes', 0) + 1
                nom = req.get('nom', 'hubctl ' + ' '.join(req['commande']))
                a, b = J.paire(f'r{i}', reps)
                code_c, voulue, faux = b['code'], None, []
                if ecarts_c_actifs:
                    b, faux, voulue = ecart_c_commande(a, b, req, rg)
                    if voulue:
                        commandes_c_servies.add(req['nom'])
                e = faux + ecarts(a, b)
                if 'code' in req and a['code'] != req['code']:
                    rapport['ecarts'].append(f'requête {i + 1} « {nom} » : scénario à revoir, '
                                             f'le Rust sort avec {a["code"]} (attendu {req["code"]})')
                if e:
                    rapport['ecarts'] += [f'requête {i + 1} « {nom} » : {x}' for x in e]
                elif voulue:
                    # Conforme à sa déclaration : ni identique ni écart (compté à part, et dit).
                    rapport['ecarts_voulus'] = rapport.get('ecarts_voulus', 0) + 1
                else:
                    rapport['identiques'] += 1
                if args.verbeux:
                    print(f'  [{i + 1}] {nom} : code {a["code"]} / {code_c}'
                          f'{" ÉCART" if e else " (écart voulu déclaré)" if voulue else ""}')
                    if os.environ.get('BANC_CORPS'):
                        print('      ' + json.dumps(a, ensure_ascii=False)[:600])
                continue
            if 'sql' in req:
                # Préparation identique des deux bases (jamais de secret écrit dans le scénario :
                # ${...} est remplacé par les valeurs tirées pour ce passage).
                for h, db in zip(hubs, dbs):
                    propres = {'WEBHOOK_PROPRIO': h.crochet.url('/proprio')} if getattr(h, 'crochet', None) else {}
                    sql = req['sql']
                    if not h.rust and 'preuves_versions' in rg:
                        sql = versions_station.preparation(sql)
                    psql(st, db, substituer(sql, {**communs, **totp_vars(communs), **propres}))
                continue
            if req_utilise_totp(req):
                # Code TOTP : les deux hubs reçoivent leur requête dans le même pas de 30 s
                # (sinon `users.totp_last_step` diffère d'un pas, course du banc lui-même).
                eviter_frontiere_totp()
            tv = totp_vars(communs)  # ${MAINTENANT…} tiré UNE fois, commun aux deux hubs
            tirages.update(tv)
            # Pas TOTP de l'instant (users.totp_last_step : pas du code accepté, ±1).
            pas = int(time.time()) // 30
            tirages.update({'TOTP_PAS_PRECEDENT': str(pas - 1), 'TOTP_PAS': str(pas), 'TOTP_PAS_SUIVANT': str(pas + 1)})
            for v in variables:
                v.update(tv)
            reps = []
            formes_qr = []
            t_envoi = int(time.time())
            avant_caster = []
            voulu_c = ecart_c_requete(req, i, rg) if ecarts_c_actifs else None
            corps_c = ecart_c_corps(req, i, rg) if ecarts_c_actifs else None
            if corps_c and not isinstance(req.get('json'), dict):
                corps_c = None  # déclaration fausse, déjà dite par ecart_c_corps_controle
            for k, h in enumerate(hubs):
                # Vérifier aussi les écritures transitoires qu'un PATCH ultérieur pourrait masquer.
                lecteur_vbs = not h.rust and voulu_c and voulu_c.get('contrat') == 'vbs_lecteur'
                if lecteur_vbs:
                    avant_vbs = durees_vbs(st, h.db)
                refus_ppp = not h.rust and refus_reglage_ppp(rg, req)
                if refus_ppp:
                    sql_ppp = 'SELECT row_to_json(s) FROM ssr_config s'
                    avant_ppp = psql(st, h.db, sql_ppp)
                if voulu_c and 'chemin_c' in voulu_c and not h.rust:
                    # Même requête, envoyée au hub C à l'adresse déclarée (ecarts_c.json).
                    req_h = dict(req, chemin=voulu_c['chemin_c'])
                else:
                    req_h = req
                if corps_c and not h.rust:
                    # Champs que seul le hub C exige, ajoutés à SON corps (ecarts_c.json, corps_c).
                    req_h = requete_corps_c(req_h, corps_c)
                    corps_c_servis.add(nom_requete_c(req, i))
                    print(f'  écart voulu déclaré, requête {i + 1} : champ(s) {", ".join(corps_c["json"])} '
                          f'ajouté(s) au corps envoyé au C (corps_c de ecarts_c.json)')
                sql_c = voulu_c if voulu_c and 'sql_avant' in voulu_c and not h.rust else None
                if sql_c:
                    psql(st, h.db, sql_c['sql_avant'])
                avant_caster.append(len(ecritures_caster(h.caster)) if getattr(h, 'caster', None) else 0)
                avant_ntrip = len(h.ntrip.recus) if getattr(h, 'ntrip', None) else 0
                avant_ctl = {k: len(x.recus) for k, x in getattr(h, 'controles', {}).items()}
                if 'ws_ouvrir' in req:
                    # Poignée de main WebSocket : réponse comparée comme une autre, puis le
                    # client reste ouvert (événements relevés jusqu'à « ws_fermer »).
                    ws = ClientWs(h.port, construire(req_h, variables[k], h.port), req.get('delai', 10))
                    r = ws.reponse
                    if r['statut'] == 101:
                        h.ws[req['ws_ouvrir']] = ws
                    else:
                        ws.fermer(0)
                else:
                    if req.get('tls'):
                        r = requete_brute(h.port_tls, construire(req_h, variables[k], h.port_tls),
                                          req.get('delai', 10), h.ca_tls)
                    else:
                        octets = construire(req_h, variables[k], h.port)
                        if (not h.rust and 'preuves_versions' in rg and req_h.get('chemin') == versions_station.DEPOT
                                and req_h.get('statut') in (200, 409)):
                            def envoyer(d):
                                return requete_brute(h.port, construire(d, variables[k], h.port), req.get('delai', 10))
                            signee = versions_station.depot(req_h, i, octets.partition(b'\r\n\r\n')[2],
                                                           rg['preuves_versions'], envoyer)
                            octets = construire(signee, variables[k], h.port)
                        if J.seul:
                            # empreinte du corps envoyé (rendue ou gardée par le hub : body_sha256…)
                            import hashlib
                            tirages[f'SHA256_CORPS_{i}'] = hashlib.sha256(octets.partition(b'\r\n\r\n')[2]).hexdigest()
                        r = requete_brute(h.port, octets, req.get('delai', 10))
                if getattr(h, 'caster', None) and req.get('attente_caster_s'):
                    # Suite vers le caster détachée de la réponse (bases::spawn_caster_followup) :
                    # on lui laisse le temps de finir avant de relever ce qu'elle a envoyé.
                    time.sleep(req['attente_caster_s'])
                if sql_c:
                    psql(st, h.db, sql_c['sql_apres'])
                if lecteur_vbs:
                    rapport['ecarts'] += ecarts_lecteur_vbs(r['corps'], avant_vbs, durees_vbs(st, h.db))
                if refus_ppp and (not avant_ppp.strip() or psql(st, h.db, sql_ppp) != avant_ppp):
                    rapport['ecarts'].append(f'requête {i + 1} : réglages PPP modifiés malgré le refus du C')
                capturer(r, req, variables[k])
                for nom, motif in req.get('capturer_courriel', {}).items():
                    if h.smtp and h.smtp.messages:
                        m = re.search(motif, courriel_normalise(h.smtp.messages[-1], {})['corps'])
                        if m:
                            variables[k][nom] = m.group(1)
                if 'verifier_signature' in req and r['statut'] == 200:
                    rapport['ecarts'] += [f'requête {i + 1} : {e}' for e in verifier_signature(r, req, h.nom)]
                    rapport['signatures_verifiees'] = rapport.get('signatures_verifiees', 0) + 1
                if 'verifier_qr' in req and r['statut'] == 200:
                    e_qr, forme = verifier_qr(r, req, h.nom)
                    rapport['ecarts'] += [f'requête {i + 1} : {e}' for e in e_qr]
                    rapport['qr_verifies'] = rapport.get('qr_verifies', 0) + 1
                    formes_qr.append(forme)
                if not h.rust and 'preuves_versions' in rg:
                    r = versions_station.controle_http(i, r, rg['preuves_versions'])
                reps.append(normaliser_reponse(r, scen, req, rg))
                if not h.rust:
                    for d in ecart_c_champs(reps[-1], req, rg):
                        print(f'  écart voulu déclaré, requête {i + 1} : champ {d} propre au C mis de côté (ecarts_c.json)')
                    for d in ecart_c_date_ppk(reps[-1], req, rg):
                        print(f'  écart voulu déclaré, requête {i + 1} : {d} propre au C mise de côté (ecarts_c.json)')
                    for d in ecart_c_elements(reps[-1], req, rg):
                        print(f'  écart voulu déclaré, requête {i + 1} : liste {d} propre au C mis de côté (ecarts_c.json)')
                    for d in ecart_c_scores(reps[-1], req, rg):
                        print(f'  écart voulu déclaré, requête {i + 1} : score des bases muettes, {d} (ecarts_c.json)')
                    for d in ecart_c_journal(st, h.db, reps[-1], req, rg):
                        print(f'  écart voulu déclaré, requête {i + 1} : journal {d} (ecarts_c.json)')
                if h.rust:
                    try:
                        noter_comptes(h.db, json.loads(r['corps']))
                    except (ValueError, TypeError):
                        pass
                    reponse_d4(st, h.db, reps[-1])
                if h.purge and isinstance(reps[-1].get('corps'), (dict, list)):
                    try:
                        brut = json.loads(r['corps'])
                    except (ValueError, TypeError):
                        brut = None
                    cibles = conservation.alertes(brut, horloge.datetime.now(horloge.timezone.utc))
                    if cibles:
                        # sous la forme que le banc compare (mêmes masques que normaliser_reponse)
                        cles = set(rg['json_masques']) | set(scen.get('json_masques', [])) | \
                            set(req.get('json_masques', []))
                        fond = set(scen.get('json_fond', []))
                        neuf, reste = conservation.retirer(reps[-1]['corps'],
                                                           [masquer_json(x, cles, fond=fond) for x in cibles])
                        if reste:
                            rapport['ecarts'].append(f'requête {i + 1} : alerte à retirer côté Rust introuvable')
                        reps[-1]['corps'] = neuf
                        reps[-1].pop('texte', None)
                if getattr(h, 'ntrip', None):
                    # Requêtes reçues par le faux caster NTRIP PENDANT cette requête (en-tête entier).
                    reps[-1]['ntrip'] = h.ntrip.recus[avant_ntrip:]
                if avant_ctl:
                    # Demandes reçues par les faux contrôleurs locaux PENDANT cette requête.
                    reps[-1]['controle'] = {k: x.recus[avant_ctl[k]:] for k, x in h.controles.items()}
            # Clé de la réponse dans la référence figée ; requête rejouée jusqu'à un statut
            # (`jusqua_statut`) : les envois d'avant le statut attendu sous « rI:avant ».
            cle = f'r{i}'
            if J.seul and 'jusqua_statut' in req and reps[0]['statut'] != req['jusqua_statut']:
                cle += ':avant'
            if J.seul and all(getattr(h, 'caster', None) for h in hubs):
                # Un seul hub : ses écritures vers le caster sont relevées dans l'ordre. La suite
                # vers le caster est détachée de la réponse (voir ecritures_caster_requete) :
                # l'enregistrement note où en était le journal du Rust après cette requête ; le
                # rejeu attend que le hub rejoué ait fait au moins autant d'écritures (au plus
                # ATTENTE_CASTER_S) et compare celles de la même place dans l'ordre. Toutes sont
                # en plus comparées une à une en fin de scénario.
                h = hubs[0]
                deja = fin_caster or 0
                if J.mode == 'rejouer':
                    cible = J.ref.get(cle + ':caster_cumul')
                    if cible is None:
                        cible = len(ecritures_caster(h.caster))
                    fin_att = time.time() + ATTENTE_CASTER_S
                    while len(ecritures_caster(h.caster)) < cible and time.time() < fin_att:
                        time.sleep(0.1)
                    tout = ecritures_caster(h.caster)
                else:
                    tout = ecritures_caster(h.caster)
                    cible = len(tout)
                J.valeur(cle + ':caster_cumul', cible)
                reps[0]['caster_post'] = tout[deja:cible]
                fin_caster = cible
            elif all(getattr(h, 'caster', None) for h in hubs):
                # Requêtes POST (reload, drop) faites PAR CETTE requête : comparées une à une. Chaque
                # hub repart de la fin du relevé précédent (voir ecritures_caster_requete).
                depuis = fin_caster if fin_caster is not None else avant_caster
                posts = ecritures_caster_requete(hubs, depuis)
                for k, x in enumerate(posts):
                    reps[k]['caster_post'] = x
                fin_caster = [a + len(x) for a, x in zip(depuis, posts)]
            if J.seul:
                # Heure du hub à la seconde, pendant la requête (« AAAA-MM-JJTHH:MM:SSZ ») : dans la
                # comparaison pas à pas, les deux hubs répondaient dans la même seconde.
                for s in range(t_envoi, int(time.time()) + 1):
                    J.noter('HEURE_REQUETE', horloge.datetime.fromtimestamp(s, horloge.timezone.utc)
                            .strftime('%Y-%m-%dT%H:%M:%SZ'))
            if J.seul and formes_qr:
                formes_qr = list(J.paire(cle + ':qr', formes_qr))
            if len(formes_qr) == 2 and formes_qr[0] != formes_qr[1]:
                # Secret mis à part, les deux hubs rendent la même adresse.
                rapport['ecarts'].append(f'requête {i + 1} : adresse otpauth (hors secret) différente entre les '
                                         f'deux hubs : {formes_qr[0]} / {formes_qr[1]}')
            rapport['requetes'] += 1
            nom = req.get('nom', f"{req.get('methode', 'GET')} {req.get('chemin', '(brut)')}")
            ordonne = ordre_declare(rg, scen.get('nom', ''), nom, req)
            a, b = (sans_ordre(x, ordonne) for x in J.paire(cle, reps))
            if not hubs[-1].rust and 'preuves_versions' in rg and J.mode != 'enregistrer':
                a = versions_station.reference(i, a)
            if req.get('chemin') in ('/api/v1/vbs', '/api/v1/vbs/coverage'):
                a, b = couverture.ajuster(cle, a, b)
            ref_brute = a
            if not hubs[-1].rust:
                ma, mb, commit = ecart_c_reponse(a, b, req, rg)
                if commit:
                    print(f'  écart voulu déclaré, requête {i + 1} : réponse entière propre au C mise de côté '
                          f'(Rust {a["statut"]}, C {b["statut"]} ; reponses de ecarts_c.json, {commit})')
                    a, b = ma, mb
            pre_e = []
            if not hubs[-1].rust:
                a, fiches = ecart_c_repere_reponse(rg, a)
                if fiches:
                    print(f'  écart voulu déclaré, requête {i + 1} : repère écrit, date et vitesse vides attendus du C dans '
                          f'{fiches} fiche(s) (repere_reference de ecarts_c.json)')
                b, dits = ecart_c_valeurs(a, b, req, scen, rg)
                for d in dits:
                    print(f'  écart voulu déclaré, requête {i + 1} : valeur {d} (valeurs de ecarts_c.json)')
            if voulu_c:
                ecarts_c_servis.add(nom_requete_c(req, i))
                if 'c' in voulu_c:
                    # Ni comparée ni identique : chaque réponse vérifiée contre sa déclaration.
                    pre_e = ecart_c_verifier(voulu_c['rust'], a, 'Rust') + ecart_c_verifier(voulu_c['c'], b, 'C')
                elif 'contrat' in voulu_c:
                    a, pre_e = ecart_c_contrat(voulu_c, req, a)
                elif voulu_c.get('remplacements'):
                    a, pre_e = ecart_c_remplacer(voulu_c, a)
                elif 'corps_depot' in voulu_c:
                    a, pre_e = ecart_c_corps_depot(voulu_c, a)
            if J.mode == 'rejouer':
                cp = rg.get('copie_publique')
                for rubrique, ajuster_a in (
                        ('rinex', lambda x: copie_publique.reponse_rinex(x, cp)),
                        ('octets_fichiers', lambda x: copie_publique.octets_fichiers(
                            x, J.ref.get('fichiers_hubs'), cp, req.get('methode', 'GET'), req.get('chemin')))):
                    a, dits = ajuster_a(a)
                    if dits and 'texte' not in a:
                        # texte de la référence retiré avec le corps refait : celui du C aussi (le corps
                        # reste comparé valeur par valeur)
                        b = dict(b)
                        b.pop('texte', None)
                    dire_copie(rubrique, [f'requête {i + 1} : {d}' for d in dits])
                if not hubs[-1].rust:
                    a, dits = ecart_c_cadre_vbs_taille(rg, scen['nom'], req.get('nom'), a)
                    if dits:
                        b = dict(b)
                        b.pop('texte', None)
                    for d in dits:
                        print(f'  écart voulu déclaré, requête {i + 1} : {d}')
                if copie_publique.requete_manuel(cp, scen.get('nom', ''), req.get('nom')):
                    ma, mb = copie_publique.manuel(a.get('corps')), copie_publique.manuel(b.get('corps'))
                    if ma is not None and mb is not None:
                        a, b = dict(a, corps=ma), dict(b, corps=mb)
                        dire_copie('manuel', [f'requête {i + 1} : sommaire et texte du manuel mis de côté des deux '
                                              'côtés, reste de la page comparé'])
                    else:
                        pre_e.append('copie publique, manuel : page sans un seul <nav> et un seul <main> '
                                     '(déclaration à revoir)')
                for t_c, champ in copie_publique.champs_non_compares(cp, scen.get('nom', '')):
                    if t_c is None:
                        ca, na = copie_publique.masquer_champ(a.get('corps'), champ)
                        cb, nb = copie_publique.masquer_champ(b.get('corps'), champ)
                        if na or nb:
                            a, b = dict(a, corps=ca), dict(b, corps=cb)
                            a.pop('texte', None)
                            b.pop('texte', None)
                            dire_copie('longueurs_texte', [f'requête {i + 1} : {na} valeur(s) « {champ} » de la '
                                                           f'référence et {nb} du hub rejoué non comparées'])
            e = pre_e + (ecarts(a, b) if not (voulu_c and 'c' in voulu_c) else [])
            # `statut` : code attendu de la RÉFÉRENCE (Rust). Sert à vérifier le scénario lui-même :
            # deux hubs d'accord sur une erreur imprévue ne prouvent rien.
            if 'jusqua_statut' in req and reps[0]['statut'] != req['jusqua_statut'] \
                    and file_req.rejouer(req.get('max_essais', 60)):
                # Quota à seau de jetons : la même requête est rejouée aux deux hubs (chaque paire
                # comparée) jusqu'à ce que le Rust rende le statut attendu ; le nombre d'envois
                # nécessaires dépend du temps écoulé (remplissage du seau), pas du hub.
                pass
            elif 'jusqua_statut' in req and reps[0]['statut'] != req['jusqua_statut']:
                rapport['ecarts'].append(f'requête {i + 1} « {req.get("nom", "")} » : scénario à revoir, '
                                         f'le Rust ne rend jamais {req["jusqua_statut"]}')
            if 'statut' in req and ref_brute['statut'] != req['statut']:
                rapport['ecarts'].append(f'requête {i + 1} « {req.get("nom", "")} » : scénario à revoir, '
                                         f'le Rust répond {ref_brute["statut"]} (attendu {req["statut"]})')
            if e and non_convertie(b, voulu_c, refus_ppp):
                # Route pas encore convertie en C : ni identique ni écart (compté à part).
                rapport['non_converties'] = rapport.get('non_converties', 0) + 1
                if args.verbeux:
                    print(f'  [{i + 1}] {nom} : route non convertie en C (501)')
                continue
            if e:
                rapport['ecarts'] += [f'requête {i + 1} « {nom} » : {x}' for x in e]
            elif voulu_c and ('c' in voulu_c or 'contrat' in voulu_c):
                # Conforme à sa déclaration : ni identique ni écart (compté à part, et dit).
                rapport['ecarts_voulus'] = rapport.get('ecarts_voulus', 0) + 1
            else:
                rapport['identiques'] += 1
            if args.verbeux:
                print(f'  [{i + 1}] {nom} : {a.get("statut", "écart C déclaré")} / {b.get("statut", "écart C déclaré")}'
                      f'{" ÉCART" if e else " (écart voulu déclaré)" if voulu_c else ""}')
                if os.environ.get('BANC_CORPS'):
                    # BANC_CORPS=1 : corps de la réponse du Rust (relecture d'un scénario).
                    print('      ' + json.dumps(a.get('corps'), ensure_ascii=False)[:600])
        if ecarts_c_actifs:
            for e_c in rg.get('ecarts_c_requetes', ()):
                for n_c in e_c['requetes']:
                    if n_c not in ecarts_c_servis:
                        rapport['ecarts'].append(f'ecarts_c.json, requetes : la déclaration de « {n_c} » n\'a pas '
                                                 f'servi (requête jamais jouée) : déclaration en trop ou périmée')
            for e_c in rg.get('ecarts_c_commandes', ()):
                for n_c in e_c['commandes']:
                    if n_c not in commandes_c_servies:
                        rapport['ecarts'].append(f'ecarts_c.json, commandes : la déclaration de « {n_c} » n\'a pas '
                                                 f'servi (commande jamais jouée) : déclaration en trop ou périmée')
            for e_c in rg.get('ecarts_c_corps', ()):
                for n_c in e_c['requetes']:
                    if n_c not in corps_c_servis:
                        rapport['ecarts'].append(f'ecarts_c.json, corps_c : la déclaration de « {n_c} » n\'a pas '
                                                 f'servi (requête jamais jouée) : déclaration en trop ou périmée')
        time.sleep(scen.get('attente_s', 0.3))
        if scen.get('fin_apres_demarrage_s'):
            # Relevé final pas avant N s après le démarrage du dernier hub : une tâche de fond à
            # heure fixe (constats du flux, `advice_watch` : 20 s après le démarrage, puis chaque
            # minute) est alors passée chez les deux, quelle que soit la charge de la machine.
            reste = max(prets) + scen['fin_apres_demarrage_s'] - time.time()
            if reste > 0:
                time.sleep(reste)
        sync()
        if scen.get('smtp'):
            if J.mode == 'rejouer':
                # Un seul hub : attendre qu'il ait remis au faux SMTP autant de courriels que le Rust
                # (au plus ATTENTE_CASTER_S) ; une session SMTP encore ouverte n'est pas comptée.
                fin_att = time.time() + ATTENTE_CASTER_S
                while len(hubs[0].smtp.messages) < len(J.ref.get('courriels') or ()) and time.time() < fin_att:
                    time.sleep(0.1)
            ms = [[courriel_normalise(m, scen) for m in h.smtp.messages] for h in hubs]
            courriels_d4(st, hubs, ms)
            masques_c = [x[1] for x in scen.get('courriel_masques', [])]

            def courriels_ref(r):
                r2, dits = copie_publique.courriels(r, rg.get('copie_publique'), masques_c)
                dire_copie('courriels', dits)
                return r2
            ms = J.paire('courriels', ms, ajuster=courriels_rejoues if J.seul else marquer_d4,
                         ajuster_ref=courriels_ref)
            if J.seul:
                ms = [trier_courriels(x) for x in ms]
            rapport['courriels'] = len(ms[0])
            if len(ms[0]) != len(ms[1]):
                rapport['ecarts'].append(f'courriels : {len(ms[0])} envoyés par le Rust, {len(ms[1])} par le C')
            for j, (x, y) in enumerate(zip(*ms)):
                rapport['ecarts'] += [f'courriel {j + 1} : {e}' for e in ecarts(x, y)]
            if isinstance(scen['smtp'], dict):
                # dialogue SMTP comparé (commandes, authentification, STARTTLS, QUIT)
                time.sleep(1.0)
                dx, dy = J.paire('dialogue_smtp', [list(h.smtp.dialogue) for h in hubs])
                rapport['dialogue'] = len(dx)
                rapport['ecarts'] += [f'dialogue SMTP : {e}' for e in ecarts(dx, dy)]
        if scen.get('webhook'):
            # Notifications reçues : comparées comme ensembles (l'ordre d'arrivée dépend du passage
            # de la boucle de 10 s où chaque alerte tombe).
            time.sleep(1.0)
            wx, wy = J.paire('notifications', [sorted(json.dumps(x, sort_keys=True, ensure_ascii=False)
                                                      for x in h.crochet.recus) for h in hubs])
            if not hubs[-1].rust:
                wx, dits = ecart_c_notifications(rg, scen.get('nom', ''), wx)
                rapport['ecarts'] += dits
            wx, wy = sorted(wx), sorted(wy)
            rapport['notifications'] = len(wx)
            rapport['ecarts'] += [f'notifications : {e}' for e in ecarts(wx, wy)]
            if len(wx) != len(wy):
                rapport['ecarts'].append(f'notifications : {len(wx)} du Rust, {len(wy)} du C')
        if scen.get('fournisseur_ia'):
            # Appels à l'API Messages : comparés un à un, dans l'ordre (les demandes sont faites
            # l'une après l'autre).
            ax, ay = J.paire('fournisseur_ia', [list(h.fournisseur_ia.recus) for h in hubs])
            if not hubs[-1].rust:
                for d in contexte_ia_c(ay, rg):
                    print(f'  écart voulu déclaré : {d}')
            if J.mode == 'rejouer':
                ax, nx = copie_publique.appels_ia(ax, rg.get('copie_publique'), scen.get('nom', ''))
                ay, ny = copie_publique.appels_ia(ay, rg.get('copie_publique'), scen.get('nom', ''))
                if nx or ny:
                    dire_copie('ordre_egalites', [f'rapports d\'erreur à nombre égal remis dans l\'ordre de leur texte '
                                                  f'({nx} contexte(s) de la référence, {ny} du hub rejoué)'])
            if not hubs[-1].rust and J.mode != 'enregistrer':
                ax, erreurs_ia = ecart_c_contexte_ia_textes(ax, rg)
                # La fiche de la base est aussi dans le résumé envoyé : même règle que pour les réponses.
                ax = ecart_c_repere_contexte(rg, ax)
                rapport['ecarts'] += erreurs_ia
            rapport['fournisseur_ia'] = len(ax)
            rapport['ecarts'] += [f'appels au fournisseur d’IA : {e}' for e in ecarts(ax, ay)]
            if len(ax) != len(ay):
                rapport['ecarts'].append(f'appels au fournisseur d’IA : {len(ax)} du Rust, {len(ay)} du C')
        if 'caster' in scen:
            # Toutes les requêtes POST reçues par chaque faux caster (démarrage, requêtes du
            # scénario, tâches de fond : rechargement retenté par le poller) : comparées une à une
            # quand le hub C a son poller ; sinon seulement comptées.
            if J.mode == 'rejouer' and isinstance(J.ref.get('caster_post'), list):
                # écritures détachées encore en route : au plus ATTENTE_CASTER_S
                fin_att = time.time() + ATTENTE_CASTER_S
                while len(ecritures_caster(hubs[0].caster)) < len(J.ref['caster_post']) and time.time() < fin_att:
                    time.sleep(0.1)
            if J.seul and isinstance(dernier_fond[0], int):
                x, y = J.paire('caster_post', [ecritures_jusqua(h.caster, dernier_fond[0]) for h in hubs])
            else:
                x, y = J.paire('caster_post', [ecritures_caster(h.caster) for h in hubs])
            rapport['caster'] = len(x)
            if J.seul or poller_c(args):
                rapport['caster_compare'] = True
                rapport['ecarts'] += [f'requêtes POST au caster : {e}' for e in ecarts(x, y)]
                if len(x) != len(y):
                    rapport['ecarts'].append(f'requêtes POST au caster : {len(x)} du Rust, {len(y)} du C')
            fx, fy = J.paire('caster_fichiers', [fichiers_caster(h.caster, {**secrets_de(scen, variables[k]),
                                                                           **getattr(h, 'secrets_internes', {})})
                                                 for k, h in enumerate(hubs)])
            if J.mode == 'rejouer':
                tires = []
                for t_m, cols in scen.get('colonnes_masquees', {}).items():
                    for col in cols:
                        try:
                            brut = psql(st, hubs[-1].db, f'SELECT coalesce(json_agg("{col}"), \'[]\')::text '
                                                         f'FROM "{t_m}"').strip()
                            tires += [x for x in json.loads(brut or '[]') if isinstance(x, str)]
                        except (RuntimeError, ValueError):
                            pass
                fx, dits = copie_publique.fichiers_caster(fx, rg.get('copie_publique'), scen, tires)
                dire_copie('source_auth', dits)
            if J.mode != 'rejouer' or args.cote == 'c':
                fx = ecart_c_fichiers_caster(rg, fx)
                fx, erreurs_lc = ecart_c_lignes_caster(rg, fx)
                rapport['ecarts'] += erreurs_lc
            rapport['ecarts'] += [f'fichiers du caster : {e}' for e in ecarts(fx, fy)]
            if scen.get('ntrip'):
                # Requêtes NTRIP de la passerelle, GGA relayées et fermetures, dans l'ordre.
                nx, ny = J.paire('ntrip', [echanges_ntrip(h.caster) for h in hubs])
                rapport['ntrip'] = len(nx)
                rapport['ecarts'] += [f'échanges NTRIP : {e}' for e in ecarts(nx, ny)]
                if len(nx) != len(ny):
                    rapport['ecarts'].append(f'échanges NTRIP : {len(nx)} du Rust, {len(ny)} du C')
        if scen.get('fichiers_compares'):
            # Fichiers écrits par chaque hub dans son dossier (WG_DIR/peers.conf…), comparés après
            # masquage (`masques_fichiers` : [motif, remplacement]) des valeurs tirées au hasard.
            fx = []
            for h in hubs:
                d = {}
                for nom in scen['fichiers_compares']:
                    chemin = versions_station.fichier(nom) if not h.rust and 'preuves_versions' in rg else nom
                    f = h.racine / chemin
                    t = f.read_text(errors='replace') if f.is_file() else None
                    for motif, rempl in scen.get('masques_fichiers', []):
                        if t is not None:
                            t = re.sub(motif, rempl, t)
                    d[nom] = t
                fx.append(d)
            x, y = couverture.ajuster('fichiers_hubs', *J.paire('fichiers_hubs', fx))
            if not hubs[-1].rust:
                x, fautes = ecart_c_cadre_vbs(rg, scen['nom'], x)
                rapport['ecarts'] += fautes
            rapport['ecarts'] += [f'fichiers des hubs : {e}' for e in ecarts(x, y)]
        if getattr(args, 'mutation_c', None):
            psql(st, dbs[-1], args.mutation_c)
        apres = [bases_masquees(J, instantane(st, h.db, rg, ignorees, secrets_de(scen, variables[k]), rust=h.rust,
                                              cons=h.purge, defauts=rapport['ecarts']))
                 for k, h in enumerate(hubs)]
        aj_ref, aj = bases_rejouees(rg, scen)
        ref_apres, c_apres = J.paire('bases:apres', apres, ajuster=aj, ajuster_ref=aj_ref)
        if any(not h.rust for h in hubs) and J.mode != 'enregistrer':
            if 'preuves_versions' in rg:
                ref_apres = versions_station.reference_sql(ref_apres)
            ref_apres, erreurs_recu = comparer_fin_recu(rg.get('ecart_fin_recu', {}), scen['nom'],
                                                         ref_apres, c_apres)
            rapport['ecarts'] += erreurs_recu
            ref_apres = ecart_c_lignes_rust(rg, ref_apres)
            ref_apres = ecart_c_repere_base(rg, ref_apres)
            ref_apres, erreurs_txt = ecart_c_textes_rust(rg, ref_apres)
            rapport['ecarts'] += erreurs_txt
            c_apres, erreurs_ppk = ecart_c_date_ppk_base(rg, c_apres)
            rapport['ecarts'] += erreurs_ppk
            ref_apres, erreurs_aj = ecart_c_lignes_ajoutees(rg, ref_apres)
            rapport['ecarts'] += erreurs_aj
            ref_apres, erreurs_prop = ecart_c_propositions_ia(rg, ref_apres)
            rapport['ecarts'] += erreurs_prop
            ref_apres, erreurs_val = ecart_c_valeurs_base(rg, ref_apres)
            ia_c = getattr(hubs[-1], 'fournisseur_ia', None)
            c_apres, erreurs_col = ecart_c_colonnes_ajoutees(rg, c_apres, ia_c.bruts if ia_c else ())
            c_apres, erreurs_jet = ecart_c_jetons_rapides(rg, c_apres)
            rapport['ecarts'] += erreurs_val + erreurs_col + erreurs_jet
            ref_apres = reference_rinex(rg, scen, ref_apres)
            ref_apres, erreurs_ppp = ecart_c_base_ppp(rg, ref_apres)
            rapport['ecarts'] += erreurs_ppp
        ref_apres, c_apres = couverture.ajuster('bases:apres', ref_apres, c_apres)
        rapport['ecarts'] += couverture.bilan()
        rapport['ecarts'] += comparer_bases(ref_apres, c_apres)
        rapport['ecarts'] += [f'référence figée : relevé « {c} » jamais rejoué' for c in J.non_rejoues()]
        if J.mode == 'enregistrer':
            rapport['releves'] = J.obs
    finally:
        if faux_st:
            faux_st.arreter()
        for h in hubs:
            for ws in getattr(h, 'ws', {}).values():
                ws.fermer(0)
            code = h.arreter()
            if getattr(h, 'smtp', None):
                h.smtp.arreter()
            if getattr(h, 'crochet', None):
                h.crochet.arreter()
            if getattr(h, 'fournisseur_ia', None):
                h.fournisseur_ia.arreter()
            for fc_ in getattr(h, 'controles', {}).values():
                fc_.arreter()
            if getattr(h, 'caster', None):
                arreter_faux_caster(h.caster)
            # Hub C : arrêt propre (code 0) et aucun rapport des assainisseurs dans son journal.
            if h.nom == 'c':
                texte = Path(h.journal.name).read_text(errors='replace')
                if code != 0:
                    rapport['ecarts'].append(f'hub C : arrêt avec le code {code} (voir {h.journal.name})')
                for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                    if motif in texte:
                        rapport['ecarts'].append(f'hub C : rapport « {motif} » dans {h.journal.name}')
        if hubs and getattr(hubs[0], 'ntrip', None):
            hubs[0].ntrip.arreter()
        for db in dbs:
            try:
                psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            except RuntimeError as e:
                print(f'  (base {db} non supprimée : {e})')
    return rapport


def comparer(args):
    st = etat()
    rg = regles()
    fichiers = [Path(s) for s in args.scenarios] or sorted(SCENARIOS.glob('*.json'))
    total_req = total_id = 0
    rapports = []
    mode = getattr(args, 'mode', 'paire')
    # Déclarations propres au C (ecarts_c.json) qui nomment un scénario inexistant : jamais utilisables.
    for d in ecarts_c_scenarios_inconnus(rg):
        rapports.append({'nom': '(ecarts_c.json)', 'requetes': 0, 'identiques': 0, 'routes': [], 'ecarts': [d]})
    if mode == 'rejouer' and not args.scenarios:
        # Tous les scénarios : chaque scénario figé doit encore exister (et inversement, voir juge_pour).
        figes = {p.name[:-len(REF_FICHIER.format(''))] for p in (Path(args.reference) / 'scenarios').glob('*.json.gz')}
        for nom in sorted(figes - {f.stem for f in fichiers}):
            rapports.append({'nom': nom, 'requetes': 0, 'identiques': 0, 'routes': [],
                             'ecarts': [f'référence figée : scénario {nom} figé mais absent de banc/scenarios']})
            print(f'== {nom}\n  ÉCART {rapports[-1]["ecarts"][0]}')
    for n, f in enumerate(fichiers):
        if not f.exists():
            f = SCENARIOS / (str(f) + '.json')
        print(f'== {f.stem}', flush=True)
        try:
            r = un_scenario(st, args, n, f, rg)
        finally:
            oublier_station()
        if mode == 'enregistrer':
            releves = r.pop('releves', None)
            if r['ecarts'] or releves is None:
                print(f'  NON FIGÉ : {len(r["ecarts"])} défaut(s) au passage du Rust')
            else:
                ecrire_reference(args.reference, f, releves)
        rapports.append(r)
        total_req += r['requetes']
        total_id += r['identiques']
        for e in r['ecarts']:
            print(f'  ÉCART {e}')
        nc = r.get('non_converties', 0)
        if 'caster' in r:
            if r.get('caster_compare'):
                print(f'  faux caster : {r["caster"]} requêtes POST reçues, toutes comparées une à une (tâches de fond comprises), fichiers du caster comparés')
            else:
                print(f'  faux caster : {r["caster"]} requêtes POST reçues (celles des requêtes du scénario comparées une à une), fichiers du caster comparés')
        if r.get('ntrip'):
            print(f'  {r["ntrip"]} échanges NTRIP (passerelle des rovers) vus par le faux caster de chaque hub, comparés')
        if r.get('notifications'):
            print(f'  {r["notifications"]} notifications (webhook global et des propriétaires) reçues par chaque hub, comparées')
        if r.get('courriels'):
            print(f'  {r["courriels"]} courriels reçus par le faux serveur SMTP de chaque hub, comparés')
        if r.get('commandes'):
            print(f'  {r["commandes"]} commandes hubctl lancées des deux côtés (code, stdout, stderr comparés)')
        if r.get('signatures_verifiees'):
            print(f'  {r["signatures_verifiees"]} réponses dont les signatures Ed25519 ont été vérifiées (openssl)')
        if r.get('qr_verifies'):
            print(f'  {r["qr_verifies"]} réponses de mfa::setup vérifiées : QR code relu par le lecteur du banc, '
                  f'adresse otpauth contrôlée'
                  + (', et les deux recalculés par l\'oracle Rust' if os.environ.get('BANC_ORACLE') else
                     ' (oracle Rust BANC_ORACLE absent : comparaison octet pour octet non faite)'))
        ev = r.get('ecarts_voulus', 0)
        print(f'  {r["identiques"]}/{r["requetes"]} réponses identiques'
              f'{f", {nc} vers des routes non converties" if nc else ""}'
              f'{f", {ev} écart(s) voulu(s) du C conformes à leur déclaration (ecarts_c.json)" if ev else ""}, '
              f'{"base identique" if not any(e.startswith("table") for e in r["ecarts"]) else "BASE DIFFÉRENTE"}')
    if args.json:
        Path(args.json).write_text(json.dumps(rapports, ensure_ascii=False, indent=1))
    nb = sum(len(r['ecarts']) for r in rapports)
    if mode == 'enregistrer':
        print(f'ENREGISTREMENT : {len(rapports)} scénarios, {total_req} relevés de requêtes, {nb} défauts'
              f'{"" if not nb else " (scénarios en défaut non figés)"}')
        if getattr(args, 'commit', None):
            sys.path.insert(0, str(ICI.parent / 'tools'))
            import reference_rust
            reference_rust.lisez_moi(Path(args.reference), args.commande, args.commit, note=NOTE_REFERENCE)
        return 1 if nb else 0
    quoi = 'Rust / C pas à pas' if mode == 'paire' else f'{args.cotes[0][0]} rejoué contre la référence figée'
    print(f'TOTAL ({quoi}) : {len(rapports)} scénarios, {total_req} requêtes, {total_id} identiques, {nb} écarts')
    return 1 if nb else 0


NOTE_REFERENCE = (
    'Banc de comparaison (banc/banc.py), un fichier par scénario (scenarios/<nom>.json.gz, JSON '
    'compressé) : chaque relevé du hub Rust joué seul (réponses normalisées, commandes hubctl, '
    'courriels, notifications, écritures et fichiers du caster, échanges NTRIP, fichiers des hubs, '
    'état des bases avant et après), sous une clé stable, avec les SHA-256 du scénario et de '
    'banc/regles.json au moment du gel. Valeurs propres au passage (ports, dossiers, base, secrets '
    'du banc, valeurs tirées au hasard et instants communs) remplacées par « ${NOM} » (Juge.masquer). '
    'Relu par make banc (banc.py rejouer --cote c).')


def ecrire_reference(dossier, f, releves):
    """Écrit la référence figée d'un scénario (JSON compressé, sans date dans l'en-tête gzip)."""
    import gzip
    d = Path(dossier) / 'scenarios'
    d.mkdir(parents=True, exist_ok=True)
    corps = json.dumps({'scenario': f.stem, 'sha256_scenario': somme_fichier(f), 'sha256_regles': somme_fichier(REGLES),
                        'releves': releves}, ensure_ascii=False, indent=0) + '\n'
    (d / REF_FICHIER.format(f.stem)).write_bytes(gzip.compress(corps.encode('utf-8'), compresslevel=9, mtime=0))


def sur_horloge_du_passage():
    """Relance ce programme sous libfaketime (horloge du passage), une fois ; sans libfaketime ou
    banc préparé sans horloge : arrêt clair (la référence figée ne se rejoue pas à une autre heure)."""
    global HORLOGE_ACTIVE
    if not FAKETIME.exists() or not fichier_horloge().exists():
        sys.exit(f'horloge du passage impossible : {FAKETIME} absent (paquet libfaketime) ou banc préparé sans '
                 f'elle ({fichier_horloge()}) : « banc.py arreter » puis « banc.py preparer »')
    if str(FAKETIME) not in os.environ.get('LD_PRELOAD', ''):
        os.execve(sys.executable, [sys.executable, '-I'] + sys.argv, {**os.environ, **env_horloge()})
    HORLOGE_ACTIVE = True


def enregistrer(args):
    """Le hub Rust joue chaque scénario seul ; ses relevés deviennent la référence figée."""
    sur_horloge_du_passage()
    args.mode = 'enregistrer'
    args.cotes = (('rust', args.rust),)
    args.c = args.rust
    args.json = getattr(args, 'json', None)
    return comparer(args)


def rejouer(args):
    """Un hub (le C, ou le Rust pour le témoin) rejoue chaque scénario contre la référence figée."""
    sur_horloge_du_passage()
    args.mode = 'rejouer'
    args.cotes = ((args.cote, args.hub),)
    args.c = args.hub
    args.rust = args.hub if args.cote == 'rust' else None
    sys.path.insert(0, str(ICI.parent / 'tools'))
    import reference_rust
    args.reference = str(reference_rust.charger(Path(args.reference)))
    try:
        return comparer(args)
    finally:
        regler_horloge(etat(), 0)


def fond(args):
    """Calibrage : démarre le hub Rust seul, attend, et liste les tables qu'il a modifiées."""
    st = etat()
    rg = regles()
    args.c = args.rust
    scen = {'nom': 'fond', 'requetes': []}
    racine, hubs, dbs = lancer_paire(st, args, 99, scen)
    try:
        for h in hubs:
            h.attendre()
        a = instantane(st, dbs[0], rg, set())
        time.sleep(args.duree)
        b = instantane(st, dbs[0], rg, set())
        modele = instantane(st, 'modele', rg, set())
        for t in sorted(set(a) | set(modele)):
            if modele.get(t) != a.get(t) or a.get(t) != b.get(t):
                print(f'{t} : modifiée par le hub Rust sans requête'
                      f'{" (déjà dans tables_fond)" if t in rg["tables_fond"] else ""}')
    finally:
        for h in hubs:
            h.arreter()
        for db in dbs:
            psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def schema(st, db):
    env = dict(os.environ, PGPASSWORD=st['pg_super_password'])
    r = subprocess.run([str(PG_BIN / 'pg_dump'), '-h', '127.0.0.1', '-p', str(st['pg_port']),
                        '-U', 'postgres', '--schema-only', '--no-owner', db],
                       env=env, capture_output=True, timeout=120, check=True)
    # \restrict : jeton aléatoire de pg_dump, différent à chaque appel.
    return [l for l in r.stdout.decode().split('\n')
            if not l.startswith(('--', '\\restrict', '\\unrestrict')) and 'pg_dump' not in l]


def migrations(args):
    """Cohabitation des migrations : le hub C migre une base vide ; le hub Rust doit l'accepter
    telle quelle (mêmes empreintes dans _sqlx_migrations) et le schéma doit être identique à
    celui du modèle migré par le Rust."""
    st = etat()
    racine = BANC_DIR / 'essais' / 'migrations'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    psql(st, 'postgres', 'DROP DATABASE IF EXISTS mig_c WITH (FORCE)')
    psql(st, 'postgres', 'CREATE DATABASE mig_c OWNER hub')
    ecarts_ = []
    try:
        for cote, binaire in (('c', args.c), ('rust', args.rust)):
            port = port_libre()
            rc = racine / cote
            rc.mkdir()
            h = Hub(cote, Path(binaire).resolve(), env_hub(st, 'mig_c', port, rc), port, rc)
            try:
                h.attendre(120)
            finally:
                code = h.arreter()
            if cote == 'c' and code != 0:
                ecarts_.append(f'hub C : arrêt avec le code {code}')
        q = ("SELECT version, description, success, encode(checksum, 'hex') FROM _sqlx_migrations "
             "ORDER BY version")
        a, b = psql(st, 'modele', q), psql(st, 'mig_c', q)
        if a != b:
            ecarts_.append('_sqlx_migrations différente entre le modèle (Rust) et la base migrée par le C')
        sa, sb = schema(st, 'modele'), schema(st, 'mig_c')
        if sa != sb:
            import difflib
            d = list(difflib.unified_diff(sa, sb, 'modele (Rust)', 'mig_c (C)', lineterm='', n=1))
            ecarts_.append('schéma différent :\n' + '\n'.join(d[:60]))
        n = a.count('\n')
        print(f'{n} migrations appliquées par le C, acceptées par le Rust ; '
              f'{"schéma et suivi identiques" if not ecarts_ else "ÉCARTS"}')
    finally:
        psql(st, 'postgres', 'DROP DATABASE IF EXISTS mig_c WITH (FORCE)')
    for e in ecarts_:
        print('ÉCART', e)
    return 1 if ecarts_ else 0


DEMARRAGES = [
    ('admin_password', {}),
    ('banc_et_montages', {'BENCH_NAME': 'banc-essai', 'BENCH_MOUNTS_DECLARED': 'BANC1, BANC2',
                          'BENCH_MOUNTS_HIDDEN': 'CACHE1'}),
    ('mot_de_passe_genere', {'ADMIN_PASSWORD': None}),
]


def demarrage(args):
    """Premier démarrage (db::bootstrap) : chaque hub démarre sur une base VIDE (migrations puis
    premier démarrage) ; on compare les deux bases. Puis le hub Rust redémarre sur la base faite
    par le C (il doit l'accepter sans rien recréer) et la connexion « admin » doit y marcher ;
    le C redémarre aussi sur la base du Rust (idempotence)."""
    st = etat()
    rg = regles()
    ecarts_ = []
    for nom, extra in DEMARRAGES:
        racine = BANC_DIR / 'essais' / f'demarrage-{nom}'
        if racine.exists():
            shutil.rmtree(racine)
        racine.mkdir(parents=True)
        dbs = {'rust': 'dem_rust', 'c': 'dem_c'}
        for db in dbs.values():
            psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            psql(st, 'postgres', f'CREATE DATABASE {db} OWNER hub')
        journaux = {}
        try:
            def tourner(cote, binaire, db, etiquette):
                port = port_libre()
                rc = racine / etiquette
                rc.mkdir()
                env_cote = dict(extra)
                if cote == 'c' and poller_c(args):
                    # Tâches de fond du hub C (mh-poller), comme dans « comparer » : la
                    # surveillance y tourne depuis l'étape 3d.
                    env_cote['MH_POLLER'] = str(poller_c(args))
                h = Hub(cote, Path(binaire).resolve(), env_hub(st, db, port, rc), port, rc, env_cote)
                try:
                    h.attendre(120)
                    time.sleep(0.5)
                    # Premier passage de la boucle de la minute (surveillance : base_watch) : le
                    # hub Rust le fait dans son processus, le hub C dans mh-poller, lancé après
                    # lui et plus lent sous les assainisseurs. On attend qu'il ait eu lieu (une
                    # ligne de base_watch par base, 30 s au plus) au lieu d'un délai fixe : la
                    # comparaison qui suit ne dépend plus de l'heure d'arrivée du passage, et un
                    # passage qui n'a jamais lieu reste un écart.
                    fin = time.monotonic() + 30
                    while time.monotonic() < fin and psql(
                            st, db, 'SELECT (SELECT count(*) FROM base_watch) < (SELECT count(*) FROM bases)'
                    ).strip() == 't':
                        time.sleep(0.2)
                    return h, None
                except RuntimeError as e:
                    return h, str(e)
            for cote, binaire in (('rust', args.rust), ('c', args.c)):
                h, err = tourner(cote, binaire, dbs[cote], cote)
                code = h.arreter()
                journaux[cote] = Path(h.journal.name).read_text(errors='replace')
                if err:
                    ecarts_.append(f'{nom} : {err}')
                if cote == 'c' and code != 0:
                    ecarts_.append(f'{nom} : hub C arrêté avec le code {code}')
            ignorees = set(rg['tables_fond']) | set(rg.get('tables_fond_demarrage', []))
            a = instantane(st, dbs['rust'], rg, ignorees, rust=True, cons=purge_c(args, 0))
            b = instantane(st, dbs['c'], rg, ignorees, rust=ecrit_par_le_rust(args, 1), defauts=ecarts_)
            ecarts_ += [f'{nom} : {e}' for e in comparer_bases(a, b)]
            # Mot de passe généré. Hub Rust : affiché une fois sur la sortie d'erreur. Hub C, écart
            # voulu (audit de conservation, G3, décision D5 du 08/12/2026) : jamais affiché ni
            # journalisé, écrit dans un fichier privé (0600) dont le journal ne donne que le chemin.
            motif = re.compile(r'compte « admin » créé ; mot de passe généré, affiché une seule fois : (\S+)\n'
                               r'\(à changer dans « Mon compte » ; oublié : docker compose exec backoffice '
                               r'hubctl reset-password admin\)')
            mots = {c: motif.findall(journaux[c]) for c in journaux}
            fichier_c = racine / 'c' / 'tls' / 'admin-premier-mot-de-passe'
            if 'ADMIN_PASSWORD' in extra:
                m = mots.get('rust', [])
                if len(m) != 1 or not re.fullmatch(r'[A-HJ-NP-Za-km-z2-9]{20}', m[0]):
                    ecarts_.append(f'{nom} : hub rust : message du mot de passe généré absent ou mal formé')
                if mots.get('c'):
                    ecarts_.append(f'{nom} : hub c : mot de passe généré affiché sur la sortie d\'erreur')
                if not fichier_c.is_file() or fichier_c.is_symlink():
                    ecarts_.append(f'{nom} : hub c : fichier du mot de passe généré absent ({fichier_c})')
                else:
                    contenu = fichier_c.read_text(errors='replace')
                    if (fichier_c.lstat().st_mode & 0o7777) != 0o600:
                        ecarts_.append(f'{nom} : hub c : fichier du mot de passe généré pas en 0600')
                    if not re.fullmatch(r'[A-HJ-NP-Za-km-z2-9]{20}\n', contenu):
                        ecarts_.append(f'{nom} : hub c : fichier du mot de passe généré mal formé')
                    elif contenu.strip() in journaux.get('c', ''):
                        ecarts_.append(f'{nom} : hub c : mot de passe généré présent dans le journal')
                    if str(fichier_c) not in journaux.get('c', ''):
                        ecarts_.append(f'{nom} : hub c : le journal ne donne pas le chemin du fichier')
            else:
                if any(mots.values()):
                    ecarts_.append(f'{nom} : mot de passe généré alors que ADMIN_PASSWORD est donné')
                if fichier_c.exists():
                    ecarts_.append(f'{nom} : hub c : fichier de mot de passe écrit alors que ADMIN_PASSWORD est donné')
            # Croisement : le Rust sur la base du C (et réciproquement), connexion « admin ».
            for cote, binaire, db in (('rust', args.rust, dbs['c']), ('c', args.c, dbs['rust'])):
                h, err = tourner(cote, binaire, db, f'{cote}-sur-{db}')
                try:
                    if err:
                        ecarts_.append(f'{nom} : {cote} sur {db} : {err}')
                    elif 'ADMIN_PASSWORD' not in extra:
                        corps = json.dumps({'username': 'admin', 'password': st['admin_password']}).encode()
                        r = requete_brute(h.port, b'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                                          b'Content-Type: application/json\r\nContent-Length: '
                                          + str(len(corps)).encode() + b'\r\n\r\n' + corps)
                        if r['statut'] != 200:
                            ecarts_.append(f'{nom} : {cote} sur la base de l\'autre : connexion admin {r["statut"]}')
                finally:
                    code = h.arreter()
                    if cote == 'c' and code != 0:
                        ecarts_.append(f'{nom} : hub C (sur {db}) arrêté avec le code {code}')
            n = psql(st, dbs['c'], "SELECT count(*) FROM users WHERE role = 'admin'").strip()
            if n != '1':
                ecarts_.append(f'{nom} : {n} administrateurs après les redémarrages (idempotence)')
            for c in ('c',):
                for f in racine.rglob('c*.log'):
                    t = f.read_text(errors='replace')
                    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                        if m in t:
                            ecarts_.append(f'{nom} : rapport « {m} » dans {f}')
            print(f'{nom} : {"bases identiques" if not ecarts_ else "voir les écarts"}')
        finally:
            for db in dbs.values():
                psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    for e in ecarts_:
        print('ÉCART', e)
    print(f'TOTAL : {len(DEMARRAGES)} premiers démarrages, {len(ecarts_)} écarts')
    return 1 if ecarts_ else 0


def table_routes():
    """Routes du hub Rust : [(méthode, motif, fonction Rust)], lues dans leur référence figée
    (tests/reference-rust/routes, vérifiée par ses sommes ; sortie du Rust, étape 4)."""
    sys.path.insert(0, str(ICI.parent / 'tools'))
    import reference_rust
    import routes_rust
    t = routes_rust.toutes(reference_rust.charger(ICI.parent / 'tests' / 'reference-rust' / 'routes') / 'routes.json')
    return [(m, motif, f) for motif, meths in t for m, f in meths]


def motif_re(motif):
    r = ''
    for seg in motif.split('/')[1:]:
        if seg.startswith('{*'):
            r += '/.+'
        elif seg.startswith('{'):
            r += '/[^/]+'
        else:
            r += '/' + re.escape(seg)
    return re.compile('^' + (r or '/') + '$')


def route_de(methode, chemin, routes):
    chemin = chemin.split('?')[0]
    if methode == 'HEAD':
        methode = 'GET'
    meilleurs = [(m, motif, f) for m, motif, f in routes if m == methode and motif_re(motif).match(chemin)]
    # le motif le plus « fixe » d'abord (comme le routeur)
    meilleurs.sort(key=lambda x: [3 if not s.startswith('{') else 2 if not s.startswith('{*') else 1
                                  for s in x[1].split('/')], reverse=True)
    return meilleurs[0] if meilleurs else None


def couverture(args):
    """Nombre de requêtes des scénarios par route (colonne « scénarios » de suivi.md)."""
    routes = table_routes()
    compte = {}
    for f in sorted(SCENARIOS.glob('*.json')):
        for req in json.loads(f.read_text())['requetes']:
            if 'chemin' not in req and 'brut' not in req:
                continue
            if 'brut' in req:
                l = req['brut'].split('\r\n')[0].split('\n')[0].split(' ')
                if len(l) < 2:
                    continue
                m, c = l[0], re.sub(r'^https?://[^/]+', '', l[1])
            else:
                m, c = req.get('methode', 'GET'), req['chemin']
            r = route_de(m, c, routes)
            if r:
                compte[r] = compte.get(r, 0) + 1
    for (m, motif, f), n in sorted(compte.items(), key=lambda x: x[0][1]):
        print(f'{n:4d}  {m} {motif}  ({f})')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('preparer')
    p.add_argument('--rust', type=Path, help='hub Rust (seulement pour BANC_MODELE=rust)')
    p.set_defaults(f=preparer)
    p = sp.add_parser('comparer')
    p.add_argument('--rust', type=Path, required=True)
    p.add_argument('--c', type=Path, required=True)
    p.add_argument('--json', help='rapport détaillé en JSON')
    p.add_argument('--poller', help='mh-poller du hub C (défaut : build/mh-poller-san)')
    p.add_argument('--sans-poller', action='store_true', help='hub C sans ses tâches de fond')
    p.add_argument('--hubctl-rust', help='hubctl Rust (défaut : à côté de --rust)')
    p.add_argument('--hubctl-c', help='mh-hubctl du hub C (défaut : build/mh-hubctl-san)')
    p.add_argument('-v', '--verbeux', action='store_true')
    p.add_argument('--seconde-depart', type=float, metavar='S',
                   help='lancer chaque scénario à la seconde S de la minute (0 à 60) : place exprès un '
                        'changement de minute à un endroit choisi de la mesure (contrôle du banc lui-même)')
    p.add_argument('--mutation-c', metavar='SQL',
                   help='SQL joué sur la base du hub C juste avant le relevé final : le banc DOIT alors '
                        'signaler un écart (contrôle du banc lui-même, jamais en usage normal)')
    p.add_argument('scenarios', nargs='*')
    p.set_defaults(f=comparer)
    p = sp.add_parser('enregistrer', help='le hub Rust seul : relevés écrits dans la référence figée')
    p.add_argument('--rust', type=Path, required=True)
    p.add_argument('--reference', required=True, help='dossier de la référence (tests/reference-rust/banc)')
    p.add_argument('--commit', help='commit du Rust : écrit le LISEZ-MOI (sommes) à la fin')
    p.add_argument('--commande', default='make banc-figer')
    p.add_argument('--decalage', type=int, default=0, metavar='S',
                   help='enregistrer avec l\'horloge du passage décalée de S secondes (contrôle de l\'horloge : '
                        'le rejeu à l\'heure réelle doit donner 0 écart ; jamais pour le gel)')
    p.add_argument('--hubctl-rust', help='hubctl Rust (défaut : à côté de --rust)')
    p.add_argument('-v', '--verbeux', action='store_true')
    p.add_argument('--json', help='rapport détaillé en JSON')
    p.add_argument('scenarios', nargs='*')
    p.set_defaults(f=enregistrer)
    p = sp.add_parser('rejouer', help='un hub seul rejoue la référence figée (le C ; le Rust pour le témoin)')
    p.add_argument('--hub', type=Path, required=True)
    p.add_argument('--cote', choices=('c', 'rust'), default='c')
    p.add_argument('--reference', required=True)
    p.add_argument('--poller', help='mh-poller du hub C (défaut : build/mh-poller-san)')
    p.add_argument('--hubctl-rust', help='hubctl Rust (témoin ; défaut : à côté de --hub)')
    p.add_argument('--hubctl-c', help='mh-hubctl du hub C (défaut : build/mh-hubctl-san)')
    p.add_argument('--mutation-c', metavar='SQL', help='SQL joué sur la base du hub rejoué avant le relevé final '
                                                      '(contrôle du banc lui-même)')
    p.add_argument('-v', '--verbeux', action='store_true')
    p.add_argument('--json', help='rapport détaillé en JSON')
    p.add_argument('scenarios', nargs='*')
    p.set_defaults(f=rejouer)
    p = sp.add_parser('fond')
    p.add_argument('--rust', type=Path, required=True)
    p.add_argument('--duree', type=float, default=8)
    p.set_defaults(f=fond)
    p = sp.add_parser('migrations')
    p.add_argument('--rust', type=Path, required=True)
    p.add_argument('--c', type=Path, required=True)
    p.set_defaults(f=migrations)
    p = sp.add_parser('demarrage')
    p.add_argument('--rust', type=Path, required=True)
    p.add_argument('--c', type=Path, required=True)
    p.set_defaults(f=demarrage)
    p = sp.add_parser('couverture')
    p.set_defaults(f=couverture)
    p = sp.add_parser('arreter')
    p.set_defaults(f=arreter)
    a = ap.parse_args()
    sys.exit(a.f(a) or 0)


if __name__ == '__main__':
    main()
