#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Accès au caster préparé : limites, bannissements, places du hub. Sources locales synthétiques.

python3 -I essai_acces.py DOSSIER_PREPARE [scénario ...]"""

import json
import math
import os
import re
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(Path(__file__).resolve().parent))
from couper_reseau import permis, suspendre

sys.path.insert(0, str(racine / "tests"))
import service as s

cas = {}
MDP_ADMIN = "mdp-essai-admin"
HUB = "127.0.0.80"
AUTH = s.AUTH + f"admin:admin:{MDP_ADMIN}\n"
# Empreintes de mdp-rover-alice et de mdp-rover-bob (openssl passwd -5 -salt essai).
COMPTES = ("user:alice:$5$essai$Jo.duP9/g9VhbUtNU9NClFzfyWRF2m8d5D4ZQfCjVl6:10:*\n"
           "user:bob:$5$essai$ADMeaJIFrp8So8bAPDeaClql7Rzke5GMrS0YOGRXzE/:10:*\n")
BASE = """listen:
  - port: %d
    ip: 0.0.0.0
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
blocklist_file: blocklist
admin_user: admin
access_log: access.log
log: caster.log
log_level: INFO
hub_addresses:
  - 127.0.0.80/32
"""


def scenario(config, *fichiers, ecoute=""):
    """Inscrit un scénario : réglages ajoutés à BASE, fichiers et écoute de plus."""
    def inscrire(jouer):
        cas[jouer.__name__] = ((BASE % s.PORT).replace("source_auth_file:", ecoute + "source_auth_file:") + config, [("blocklist", ""), *fichiers], jouer)
        return jouer
    return inscrire


def ouvrir(src, texte=b"GET /BASE1 HTTP/1.1\r\n"):
    """Connexion gardée ouverte, requête commencée."""
    c = s.cnx(s.PORT, src)
    try:
        c.sendall(texte)
    except OSError:
        pass
    return c


def tenues(connexions):
    """Combien restent ouvertes (les autres ont été fermées sans un octet)."""
    time.sleep(0.4)
    n = 0
    for c in connexions:
        c.setblocking(False)
        try:
            n += c.recv(1) != b""
        except BlockingIOError:
            n += 1
        except OSError:
            pass
    return n


def fermer(connexions):
    for c in connexions:
        c.close()
    time.sleep(0.2)


def reponse(src, requete):
    c = s.cnx(s.PORT, src)
    try:
        c.sendall(requete)
    except OSError:
        pass
    d = s.lire(c, 3)[0]
    c.close()
    return d


def rover(src, compte, mdp, montage="BASE2"):
    """Première ligne de la réponse à un rover."""
    c = s.cnx(s.PORT, src)
    c.sendall((f"GET /{montage} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
               f"Authorization: Basic {s.b64(compte, mdp)}\r\n\r\n").encode())
    d = s.tete(s.lire(c, 3, jusqua=b"\r\n\r\n")[0])
    c.close()
    return d


def base(src, montage, mdp):
    """Base NTRIP 1 : la connexion si elle est acceptée, sinon None."""
    c = s.cnx(s.PORT, src)
    c.sendall(f"SOURCE {mdp} /{montage}\r\n\r\n".encode())
    if s.lire(c, 3, jusqua=b"\r\n")[0].startswith(b"ICY 200 OK"):
        return c
    c.close()
    return None


def api(page, corps=None, src=HUB):
    """Page de l'API d'administration (corps : POST) ; None sans réponse 200."""
    ident = f"user=admin&password={MDP_ADMIN}"
    if corps is None:
        d = reponse(src, f"GET /adm/api/v1/{page}?{ident} HTTP/1.1\r\n\r\n".encode())
    else:
        corps = f"{ident}&{corps}"
        d = b""
        c = s.cnx(s.PORT, src)
        c.sendall(f"POST /adm/api/v1/{page} HTTP/1.1\r\nContent-Length: {len(corps)}\r\n\r\n{corps}".encode())
        d = s.lire(c, 3, jusqua=b"}\n")[0]
        c.close()
    if s.tete(d) != "HTTP/1.1 200 OK":
        return None
    return json.loads(d.split(b"\r\n\r\n", 1)[1])


def couper_reseau(*connexions):
    """Le système jette tout ce qui arrive à ces clients : liaison perdue, aucune fermeture vue."""
    time.sleep(0.4)  # ce qui est parti est confirmé : rien ne sera répété
    # Le client possède déjà sa prise. Même filtre de perte, sans emprunter de descripteur
    # à un autre processus et sans toucher au réseau de l’hôte.
    if permis():
        for c in connexions:
            suspendre(c)
        return
    # Ni filtre ni réseau privé pour ce compte : seul ce petit programme passe par sudo.
    subprocess.run(["sudo", "-n", sys.executable, "-I", str(Path(__file__).with_name("couper_reseau.py")),
                    str(os.getpid()), *(str(c.fileno()) for c in connexions)], check=True, timeout=20)


def rendre_reseau(*connexions):
    """Le réseau de ces clients revient ; le caster répète alors ce qui n'a pas été confirmé."""
    for c in connexions:
        c.setsockopt(socket.SOL_SOCKET, 27, 0)  # SO_DETACH_FILTER


def bannissements():
    r = api("bans")
    return r["bans"] if r else []


# ---- Limite de connexions par adresse

@scenario("max_clients_per_address: 20\ntrusted_http_proxy:\n  - 127.0.0.35/32\n"
          "trusted_http_ip_header: X-Forwarded-For\n",
          ("blocklist", "127.0.0.33 25\n127.0.0.34 -1\n"))
def limite_par_adresse(travail, proc):
    for src, ouvertes, attendu, nom in [
            ("127.0.0.31", 26, 20, "sans règle"),
            ("127.0.0.33", 30, 25, "avec une règle de la liste de blocage"),
            ("127.0.0.34", 60, 60, "écrite sans limite dans la liste de blocage"),
            (HUB, 60, 60, "du hub"),
    ]:
        c = [ouvrir(src) for _ in range(ouvertes)]
        n = tenues(c)
        s.verifie(n == attendu, f"adresse {nom} : {n} connexions sur {ouvertes} (attendu {attendu})")
        with ouvrir("127.0.0.32") as voisin:
            s.verifie(tenues([voisin]) == 1, f"une autre adresse est servie pendant ce temps ({nom})")
        fermer(c)
    # Derrière un mandataire de confiance : la limite vaut pour chaque adresse annoncée.
    def annonce(ip):
        return ouvrir("127.0.0.35", f"GET /BASE9 HTTP/1.1\r\nX-Forwarded-For: {ip}\r\n".encode())
    c = [annonce(f"198.51.100.{k}") for k in range(1, 41)]
    s.verifie(tenues(c) == 40, "quarante adresses derrière un mandataire de confiance")
    fermer(c)
    with ouvrir("127.0.0.31") as r:
        s.verifie(tenues([r]) == 1, "place rendue à la fermeture")
    s.verifie("over quota (21 connections, max 20)" in s.journal(travail), "journal : connexion de trop")


# ---- Places du hub sous le plafond global

@scenario("max_clients: 40\n")
def places_du_hub(travail, proc):
    for _ in range(3):  # la connexion qui attendait le démarrage peut encore tenir une place
        foule = [ouvrir(f"127.0.1.{k}") for k in range(1, 61)]
        n = tenues(foule)
        if n == 35:
            break
        fermer(foule)
    s.verifie(n == 35, f"caster plein : {n} connexions publiques (attendu 35, 5 places gardées)")
    for k in range(3):
        s.verifie(api("bans") is not None, f"caster plein : le hub est servi ({k + 1})")
    fermer(foule)
    s.verifie(tenues([ouvrir("127.0.1.99")]) == 1, "la foule partie, un client entre")


@scenario("max_clients: 40\n")
def places_de_l_api(travail, proc):
    def rovers_du_hub(n):
        """Rovers de la passerelle web du hub : ceux qui sont servis."""
        r = [ouvrir(HUB, b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n") for _ in range(n)]
        return [c for c in r if s.lire(c, 3, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK")]

    with base("127.0.0.50", "BASE2", "mdp-essai-deux"):
        for avant in (8, 0):
            servis = rovers_du_hub(avant)
            s.verifie(len(servis) == avant, f"{len(servis)} rovers du hub servis sur {avant}")
            foule = [ouvrir(f"127.0.1.{k}") for k in range(1, 61)]
            s.verifie(0 < tenues(foule) < 40, "caster plein")
            servis += rovers_du_hub(10)
            s.verifie(avant or 0 < len(servis) < 10, f"caster plein : {len(servis)} rovers du hub servis sur 10")
            for k in range(3):
                s.verifie(api("bans") is not None, f"caster plein, {avant} rovers du hub avant la foule : son API répond")
            fermer(foule + servis)


# ---- Mots de passe faux : un compte, pas toute l'adresse

COMPTES_CFG = "rover_auth_file: rover.auth\nban_address_failures: 30\nban_duration: 60\n"


@scenario(COMPTES_CFG, ("rover.auth", COMPTES), ("blocklist", "127.0.0.44 -1\n"))
def bannissement_par_compte(travail, proc):
    ok, refus = "HTTP/1.1 200 OK", "HTTP/1.1 401 Unauthorized"
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    s.verifie(b2 is not None, "base BASE2 acceptée")
    ici = "127.0.0.41"
    for _ in range(5):
        s.verifie(rover(ici, "alice", "mdp-faux") == refus, "mot de passe faux : 401")
    s.verifie(rover(ici, "alice", "mdp-rover-alice") == refus, "compte écarté depuis cette adresse")
    s.verifie(rover(ici, "bob", "mdp-rover-bob") == ok, "un voisin de la même adresse est servi")
    s.verifie(rover("127.0.0.42", "alice", "mdp-rover-alice") == ok, "le même compte est servi d'ailleurs")
    # Une base au mauvais mot de passe n'écarte pas l'autre base de la même box.
    for _ in range(5):
        s.verifie(base(ici, "BASE2", "mdp-faux") is None, "base au mauvais mot de passe refusée")
    b1 = base(ici, "BASE1", "mdp-essai-un")
    s.verifie(b1 is not None, "l'autre base de la même adresse est acceptée")
    # L'opérateur voit les deux, sans nom de compte inconnu, et peut lever.
    for _ in range(5):
        rover(ici, "motdepassetape", "x")
    vus = {(x["kind"], x["role"], x["account"]): x for x in bannissements() if x["ip"] == ici}
    s.verifie(set(vus) == {("account", "rover", "alice"), ("account", "source", "BASE2"), ("account", "rover", None)},
              f"liste des comptes écartés : {sorted(map(str, vus))}")
    a = vus[("account", "rover", "alice")]
    s.verifie(0 < a["seconds"] <= 60 and a["count"] == 1, f"durée restante : {a}")
    s.verifie(api("unban", f"id={a['id']}&kind=address") == {"result": 0}, "le genre doit correspondre")
    s.verifie(api("unban", f"id={a['id']}&kind=account") == {"result": 1}, "suspension levée")
    s.verifie(api("unban", f"id={a['id']}&kind=account") == {"result": 0}, "déjà levée")
    s.verifie(rover(ici, "alice", "mdp-rover-alice") == ok, "servi dès la levée")
    # Trop d'échecs, tous comptes confondus : l'adresse entière.
    for k in range(30):
        rover("127.0.0.43", f"inconnu{k}", "x")
    s.verifie(reponse("127.0.0.43", b"GET / HTTP/1.0\r\n\r\n") == b"", "adresse bannie après 30 échecs")
    vus = [x for x in bannissements() if x["ip"] == "127.0.0.43"]
    s.verifie([x["kind"] for x in vus] == ["address"] and vus[0]["account"] is None, f"adresse listée : {vus}")
    s.verifie(api("unban", f"id={vus[0]['id']}&kind=address") == {"result": 1}, "adresse libérée")
    s.verifie(reponse("127.0.0.43", b"GET / HTTP/1.0\r\n\r\n").startswith(b"HTTP/1.1 200"), "servie dès la levée")
    # Adresse sans limite dans la liste de blocage : jamais bannie en entier.
    for k in range(40):
        rover("127.0.0.44", f"inconnu{k}", "x")
    s.verifie(rover("127.0.0.44", "bob", "mdp-rover-bob") == ok, "adresse exemptée jamais bannie")
    journal = s.journal(travail)
    s.verifie("one account suspended for this address for 60 seconds" in journal, "journal : compte écarté")
    s.verifie("motdepassetape" not in journal and "alice suspended" not in journal, "journal : aucun nom inconnu")
    s.verifie(journal.count("lifted by the administration") == 2, "journal : levées")
    for b in (b1, b2):
        b.close()


@scenario("rover_auth_file: rover.auth\nban_failures: 1\nban_address_failures: 1\n", ("rover.auth", COMPTES))
def liste_pleine(travail, proc):
    for k in range(505):
        rover(f"127.0.{2 + k // 250}.{1 + k % 250}", "bob", "x")
    rover("127.0.0.41", "alice", "x")
    r = api("bans")
    genres = [x["kind"] for x in r["bans"]]
    s.verifie(r["total"] == 1012 and len(genres) == 500 and genres.count("account") == 250,
              f"{r['total']} bannissements, {len(genres)} montrés dont {genres.count('account')} comptes")
    dernier = [x for x in r["bans"][:2] if x["account"] == "alice" and x["ip"] == "127.0.0.41"]
    s.verifie(len(dernier) == 1 and api("unban", f"id={dernier[0]['id']}&kind=account") == {"result": 1},
              f"le plus récent est en tête et peut être levé : {r['bans'][:2]}")


# ---- Le hub n'est jamais banni, avec ou sans les bannissements par compte

def hub_jamais_banni(travail, proc):
    with base("127.0.0.50", "BASE2", "mdp-essai-deux"):
        for k in range(8):
            s.verifie(rover(HUB, "ws-abcdef", "-") == "HTTP/1.1 401 Unauthorized", "passerelle : refus simple")
        reponse(HUB, b"GET /adm/api/v1/net?user=admin&password=faux HTTP/1.1\r\n\r\n")
        s.verifie(api("net") is not None, "l'API d'administration répond encore au hub")
        s.verifie(rover(HUB, "alice", "mdp-rover-alice") == "HTTP/1.1 200 OK", "la passerelle sert encore")
        for k in range(8):
            rover("127.0.0.45", "alice", "mdp-faux")
        s.verifie(bannissements() != [], "une autre adresse est toujours comptée")
        s.verifie(all(x["ip"] != HUB for x in bannissements()), "le hub n'est pas dans la liste")
    s.verifie(s.journal(travail).count("failed authentication from the hub") == 1, "journal : une ligne par minute")


cas["hub_jamais_banni"] = (BASE % s.PORT + "rover_auth_file: rover.auth\n",
                           [("blocklist", ""), ("rover.auth", COMPTES)], hub_jamais_banni)
cas["hub_jamais_banni_par_compte"] = (BASE % s.PORT + COMPTES_CFG,
                                      [("blocklist", ""), ("rover.auth", COMPTES)], hub_jamais_banni)


# ---- Mémoire des connexions, clients lents, liaisons perdues

def memoire_kio(proc):
    for ligne in Path(f"/proc/{proc.pid}/status").read_text().splitlines():
        if ligne.startswith("VmRSS:"):
            return int(ligne.split()[1])
    return 0


@scenario("http_request_max_size: 16384\n")
def requete_bornee(travail, proc):
    ligne = b"X-Essai: " + b"a" * 4000 + b"\r\n"
    debut = b"GET /BASE1 HTTP/1.1\r\n"
    s.verifie(s.tete(reponse("127.0.0.60", debut + ligne * 3 + b"\r\n")) == "HTTP/1.1 404 Not Found",
              "requête de 12 Kio : servie comme avant")
    s.verifie(s.tete(reponse("127.0.0.60", debut + ligne * 5)) == "HTTP/1.1 431 Request Header Fields Too Large",
              "requête de 20 Kio, pas encore finie : 431")
    # Un User-Agent très long est gardé en partie seulement.
    with base("127.0.0.50", "BASE2", "mdp-essai-deux"):
        c = s.cnx(s.PORT, "127.0.0.60")
        c.sendall(b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP " + b"u" * 5000 + b"\r\n\r\n")
        s.verifie(s.lire(c, 3, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK"), "rover au nom très long servi")
        noms = [x.get("user_agent", "") for x in api("net").values() if isinstance(x, dict)]
        s.verifie(max(map(len, noms), default=0) == 256, f"nom gardé : {max(map(len, noms), default=0)} caractères")
        c.close()


def recevoir(c, attendu, delai):
    """Octets reçus d'un rover, au plus `attendu`, en `delai` secondes."""
    c.settimeout(0.2)
    n, fin = 0, time.time() + delai
    while n < attendu and time.time() < fin:
        try:
            d = c.recv(65536)
        except TimeoutError:
            continue
        except OSError:
            return n
        if not d:
            return n
        n += len(d)
    return n


def abonner(src, montage, tampon=None):
    """Rover servi (tampon de réception du système réduit s'il est donné)."""
    c = s.cnx(s.PORT, src) if tampon is None else petite(src, tampon)
    c.sendall(f"GET /{montage} HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n".encode())
    s.verifie(s.lire(c, 3, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK"), f"rover {src} servi par {montage}")
    return c


def petite(src, tampon):
    c = socket.socket()
    c.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, tampon)
    c.bind((src, 0))
    c.connect(("127.0.0.1", s.PORT))
    return c


@scenario("connections_memory_max: 8\nbacklog_evbuffer: 262144\n")
def memoire_bornee(travail, proc):
    # Une base à gros débit et cent rovers qui ne lisent plus ; un rover sain et un rover très lent.
    gros = base("127.0.0.50", "BASE1", "mdp-essai-un")
    lente = base("127.0.0.51", "BASE2", "mdp-essai-deux")
    sain, lent = abonner("127.0.0.61", "BASE1"), abonner("127.0.0.62", "BASE2", 4096)
    muets = [abonner("127.0.0.63", "BASE1", 4096) for _ in range(100)]
    trame = s.trame(1077, 900)
    envoye = recu = 0
    for _ in range(300):
        gros.sendall(trame)
        lente.sendall(s.trame(1005, 19))
        envoye += len(trame)
        recu += recevoir(sain, len(trame), 2)
        time.sleep(0.01)
    s.verifie(recu == envoye, f"rover sain : {recu} octets sur {envoye}")
    time.sleep(2.5)
    coupes = [x for x in s.journal(travail).splitlines() if "closed to free memory" in x]
    s.verifie(0 < len(coupes) < 100 and all(" 127.0.0.63:" in x for x in coupes),
              f"rovers qui ne lisent plus : {len(coupes)} coupés sur 100, et eux seulement")
    s.verifie(memoire_kio(proc) < 40000, f"mémoire du caster : {memoire_kio(proc)} Kio")
    # Le passage d'une seconde voit la mémoire juste avant ou juste après le plafond : deux débuts de ligne possibles.
    s.verifie(re.search(r"connections memory (over|close to) 8 MiB \(connections_memory_max\): \d+ MiB held, "
                        r"[1-9]\d* late", s.journal(travail)), "journal : plafond de mémoire atteint, rovers coupés")
    # Le rover lent lit 300 trames à 2 Ko/s : jamais coupé.
    n, attendu = 0, 300 * len(s.trame(1005, 19))
    while n < attendu:
        d = recevoir(lent, 1000, 3)
        if d == 0:
            break
        n += d
        time.sleep(0.3)
    s.verifie(n == attendu, f"rover très lent : {n} octets sur {attendu}")
    gros.sendall(trame)
    s.verifie(recevoir(sain, len(trame), 2) == len(trame), "la base à gros débit et son rover servent encore")
    with abonner("127.0.0.64", "BASE1"):
        s.verifie(api("net") is not None, "un nouveau rover et le hub entrent encore")
    fermer(muets)


@scenario("connections_memory_max: 4\nhttp_request_max_size: 16384\n")
def requetes_inachevees(travail, proc):
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    sain = abonner("127.0.0.61", "BASE2")
    repos = memoire_kio(proc)
    corps = b"GET /" + b"a" * 7000 + b" HTTP/1.1\r\nUser-Agent: " + b"a" * 7000 + b"\r\n"
    foule = []
    for k in range(900):  # select() des essais : 1 024 descripteurs au plus
        try:
            foule.append(ouvrir(f"127.0.{1 + k // 250}.{1 + k % 250}", corps))
        except OSError:
            break
    prise = memoire_kio(proc) - repos
    s.verifie(prise < 8000, f"mémoire prise par {len(foule)} requêtes inachevées : {prise} Kio")
    s.verifie(tenues(foule) < 600, "les requêtes inachevées de trop sont fermées")
    s.verifie(api("net") is not None, "le hub est servi pendant ce temps")
    b2.sendall(s.trame(1005, 19))
    s.verifie(recevoir(sain, len(s.trame(1005, 19)), 3) > 0, "le rover déjà servi reçoit toujours")
    fermer(foule)
    time.sleep(1.2)
    with abonner("127.0.0.62", "BASE2"):
        pass


@scenario("connections_memory_max: 4\n")
def rovers_nombreux(travail, proc):
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    servis, refus = [], []
    for k in range(560):
        c = ouvrir(f"127.0.{1 + k // 250}.{1 + k % 250}", b"GET /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        d = s.lire(c, 3, jusqua=b"\r\n\r\n")[0]
        if d.startswith(b"HTTP/1.1 200"):
            servis.append(c)
        else:
            refus.append(s.tete(d))
            c.close()
    s.verifie(420 < len(servis) < 500, f"{len(servis)} rovers sains servis avec 4 Mio")
    s.verifie(refus and all(x.startswith("HTTP/1.1 503") for x in refus), f"les suivants ont une réponse claire : {refus[:2]}")
    s.verifie(s.journal(travail).count("new rovers refused, bases still accepted") == 1, "journal : dit une fois")
    b1 = base("127.0.0.51", "BASE1", "mdp-essai-un")
    s.verifie(b1 is not None and api("net") is not None, "une base et le hub entrent encore")
    b2.sendall(s.trame(1005, 19))
    recus = sum(recevoir(c, 10, 3) >= 10 for c in servis[::60])
    s.verifie(recus == len(servis[::60]), f"rovers déjà servis : {recus} sur {len(servis[::60])} reçoivent")
    fermer(servis[:50])
    with abonner("127.0.0.62", "BASE2"):
        s.verifie(b1 is not None and tenues([b1]) == 1, "la place revenue, un rover entre ; la base est restée")
    fermer(servis)


ECOUTE_TLS = f"""  - port: {s.PORT + 2}
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: chaine.pem
    tls_private_key: cle.pem
"""


@scenario("connections_memory_max: 4\nidle_max_delay: 60\n", ecoute=ECOUTE_TLS)
def rovers_nombreux_tls(travail, proc):
    # Une connexion TLS tient à elle seule plus de mémoire qu'un rover en clair en retard : à jour, elle est
    # gardée ; seuls les nouveaux rovers sont refusés.
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    contexte, servis, refus = s.contexte_client(), [], []
    for k in range(110):
        c = contexte.wrap_socket(s.cnx(s.PORT + 2, f"127.0.1.{1 + k}"))
        c.sendall(b"GET /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        d = s.lire_tls(c, 3, jusqua=b"\r\n\r\n")[0]
        if d.startswith(b"HTTP/1.1 200"):
            servis.append(c)
        else:
            refus.append(s.tete(d))
            c.close()
    s.verifie(60 < len(servis) < 100, f"{len(servis)} rovers TLS servis avec 4 Mio")
    s.verifie(refus and all(x.startswith("HTTP/1.1 503") for x in refus), f"les suivants ont une réponse claire : {refus[:2]}")
    du_hub = [abonner(HUB, "BASE2") for _ in range(15)]  # acceptés, eux : la mémoire passe le seuil de coupure
    for _ in range(4):  # la mémoire est mesurée chaque seconde
        time.sleep(1)
        b2.sendall(s.trame(1005, 19))
    recus = sum(recevoir(c, 40, 3) >= 40 for c in servis)
    s.verifie(recus == len(servis), f"rovers TLS à jour : {recus} sur {len(servis)} toujours servis")
    s.verifie("closed to free memory" not in s.journal(travail), "journal : aucun rover TLS à jour coupé")
    fermer(servis + du_hub)


@scenario("dead_peer_timeout: 4\nidle_max_delay: 60\n")
def liaison_perdue(travail, proc):
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    b1 = base("127.0.0.51", "BASE1", "mdp-essai-un")
    sain, perdu = abonner("127.0.0.61", "BASE2"), abonner("127.0.0.62", "BASE2")
    muet = abonner("127.0.0.63", "BASE1")  # sa base n'envoie rien : silencieux, mais présent
    absent = abonner("127.0.0.64", "BASE1")
    couper_reseau(perdu, absent)
    debut, vus = time.time(), {}
    while time.time() - debut < 12 and len(vus) < 2:
        b2.sendall(s.trame(1005, 19))
        for nom, src in (("perdu", "127.0.0.62"), ("absent", "127.0.0.64")):
            if nom not in vus and f"{src}:" in "".join(
                    x for x in s.journal(travail).splitlines(True) if "Got an error on connection" in x):
                vus[nom] = time.time() - debut
        time.sleep(0.2)
    for nom in ("perdu", "absent"):
        s.verifie(1 < vus.get(nom, 99) < 9, f"client {nom} : fermé après {vus.get(nom, 99):.1f} s (délai 4 s)")
    s.verifie(tenues([muet]) == 1, "rover silencieux mais présent : gardé")
    b1.sendall(s.trame(1005, 19))
    s.verifie(recevoir(muet, 10, 3) >= 10, "rover silencieux : servi dès que sa base reprend")
    s.verifie(recevoir(sain, 10, 3) >= 10, "rover sain : jamais coupé")


LIVREE = (Path(__file__).resolve().parents[2] / "deploy/caster/caster.yaml").read_text()
REGLAGES_LIVRES = "".join(re.findall(r"^(?:dead_peer_timeout|backlog_socket|backlog_evbuffer):.*\n", LIVREE, re.M))


@scenario(REGLAGES_LIVRES + "idle_max_delay: 60\n")
def trou_de_reseau(travail, proc):
    # Réglages livrés, réseau perdu 40 s (tunnel, zone sans réseau) : le rover qui n'envoie rien n'a aucun
    # moyen de voir une fermeture faite pendant ce temps. Il doit recevoir de nouveau sans se reconnecter.
    s.verifie(REGLAGES_LIVRES.count("\n") == 3, "réglages livrés lus dans caster.yaml")
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    muet, parlant = abonner("127.0.0.61", "BASE2"), abonner("127.0.0.62", "BASE2")
    muet.setblocking(False)
    parlant.setblocking(False)

    def rouler(duree):
        recus = [0, 0]
        for _ in range(duree):
            b2.sendall(s.trame(1005, 494))
            time.sleep(1)
            for k, c in enumerate((muet, parlant)):
                try:
                    recus[k] += len(c.recv(1 << 20))
                except OSError:
                    pass
        return recus

    s.verifie(min(rouler(3)) >= 1000, "les deux rovers sont servis")
    couper_reseau(muet, parlant)
    s.verifie(rouler(40) == [0, 0], "réseau perdu 40 s : rien ne passe")
    rendre_reseau(muet, parlant)
    parlant.sendall(s.gga_vbs(48.85, 2.35))
    recus = rouler(35)
    # Les 40 s perdues et les 35 suivantes, à 500 octets par seconde.
    for nom, n in zip(("muet", "qui envoie sa position"), recus):
        s.verifie(n >= 30000, f"rover {nom} : {n} octets reçus dans les 35 s qui suivent")
    s.verifie("Got an error on connection" not in s.journal(travail), "journal : aucun rover fermé")


# ---- Un appareil qui perd sa liaison et revient reprend sa place ; un appareil présent la garde

UNE_SESSION = COMPTES.replace(":10:*", ":1:*")


def demander(src, requete):
    """Connexion laissée ouverte, première ligne de la réponse et délai de celle-ci."""
    c, debut = s.cnx(s.PORT, src), time.time()
    c.sendall(requete)
    d = s.lire(c, 8, jusqua=b"\r\n")[0]
    return c, d.split(b"\r\n")[0].decode(), time.time() - debut


def demander_rover(src, compte="alice", montage="BASE2"):
    return demander(src, (f"GET /{montage} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                          f"Authorization: Basic {s.b64(compte, 'mdp-rover-' + compte)}\r\n\r\n").encode())


def refuse_vite(src, texte, **k):
    c, ligne, delai = demander_rover(src, **k)
    c.close()
    s.verifie(ligne == "HTTP/1.1 403 Forbidden" and delai < 3, f"{texte} : {ligne} en {delai:.1f} s")


@scenario("rover_auth_file: rover.auth\nsession_takeover: true\n", ("rover.auth", UNE_SESSION))
def reprise_rover(travail, proc):
    ok = "HTTP/1.1 200 OK"
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    b1 = base("127.0.0.51", "BASE1", "mdp-essai-un")
    ancien, ligne, _ = demander_rover("127.0.0.71")
    s.verifie(ligne == ok, "première session ouverte")
    b2.sendall(s.trame(1005, 19))
    s.verifie(recevoir(ancien, 10, 3) >= 10, "première session servie")
    # Second appareil avec le même compte : le premier répond, il garde sa place, à chaque essai.
    for _ in range(4):
        refuse_vite("127.0.0.72", "second appareil, le premier est présent")
        b2.sendall(s.trame(1005, 19))
        s.verifie(recevoir(ancien, 10, 3) >= 10, "le premier est toujours servi")
    # Liaison perdue : l'appareil revient, d'une autre adresse, et reprend sa place.
    couper_reseau(ancien)
    b2.sendall(s.trame(1005, 19))
    nouveau, ligne, delai = demander_rover("127.0.0.73")
    s.verifie(ligne == ok and delai < 6, f"revenu après une coupure : {ligne} en {delai:.1f} s")
    b2.sendall(s.trame(1005, 19))
    s.verifie(recevoir(nouveau, 10, 3) >= 10, "servi de nouveau")
    refuse_vite("127.0.0.74", "un troisième appareil ne le remplace pas")
    # Rover présent mais silencieux (sa base n'envoie rien) : il répond au système, donc il reste.
    calme, ligne, _ = demander_rover("127.0.0.75", "bob", "BASE1")
    s.verifie(ligne == ok, "autre compte servi")
    time.sleep(1.5)
    refuse_vite("127.0.0.76", "rover silencieux mais présent", compte="bob", montage="BASE1")
    b1.sendall(s.trame(1005, 19))
    s.verifie(recevoir(calme, 10, 3) >= 10, "rover silencieux : gardé et servi")
    # L'ancienne session finit pendant l'attente : la nouvelle passe aussitôt. Celui qui n'attend plus ne
    # laisse rien derrière lui.
    couper_reseau(calme)
    parti = ouvrir("127.0.0.77", (f"GET /BASE1 HTTP/1.1\r\nAuthorization: Basic {s.b64('bob', 'mdp-rover-bob')}"
                                  "\r\n\r\n").encode())
    parti.close()
    time.sleep(5)
    calme, ligne, delai = demander_rover("127.0.0.78", "bob", "BASE1")
    s.verifie(ligne == ok and delai < 6, f"revenu après un essai abandonné : {ligne} en {delai:.1f} s")
    s.verifie(s.journal(travail).count("link lost, place taken over by") >= 2, "journal : places reprises")


@scenario("rover_auth_file: rover.auth\nsession_takeover: true\n",
          ("rover.auth", COMPTES.replace(":10:*", ":2:*")))
def reprise_plusieurs_sessions(travail, proc):
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    b1 = base("127.0.0.51", "BASE1", "mdp-essai-un")
    calme, _, _ = demander_rover("127.0.0.81", montage="BASE1")  # présent, sans rien recevoir
    time.sleep(1.5)
    actif, _, _ = demander_rover("127.0.0.82")
    b2.sendall(s.trame(1005, 19))
    s.verifie(recevoir(actif, 10, 3) >= 10, "les deux sessions du compte sont ouvertes")
    c, ligne, delai = demander_rover("127.0.0.83")
    c.close()
    s.verifie(ligne == "HTTP/1.1 403 Forbidden" and delai < 6, f"les deux présents : {ligne} en {delai:.1f} s")
    couper_reseau(actif)
    nouveau, ligne, delai = demander_rover("127.0.0.84")
    s.verifie(ligne == "HTTP/1.1 200 OK" and delai < 8, f"l'un des deux revient : {ligne} en {delai:.1f} s")
    b1.sendall(s.trame(1005, 19))
    b2.sendall(s.trame(1005, 19))
    s.verifie(recevoir(calme, 10, 3) >= 10, "l'autre session, silencieuse, n'a pas été touchée")
    s.verifie(recevoir(nouveau, 10, 3) >= 10, "l'appareil revenu est servi")


@scenario("session_takeover: true\n")
def reprise_base(travail, proc):
    ntrip2 = (f"POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
              f"Authorization: Basic {s.b64('base2', 'mdp-essai-deux')}\r\n\r\n").encode()
    pris = "ERROR - Mount Point Taken or Invalid"
    ancienne = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    for _ in range(3):
        c, ligne, delai = demander("127.0.0.52", b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
        s.verifie(ligne == pris and delai < 3, f"base présente, silencieuse : {ligne} en {delai:.1f} s")
        c.close()
        c, ligne, delai = demander("127.0.0.52", ntrip2)
        s.verifie(ligne == "HTTP/1.1 409 Conflict" and delai < 3, f"de même en NTRIP 2 : {ligne} en {delai:.1f} s")
        c.close()
    client = abonner("127.0.0.61", "BASE2")
    ancienne.sendall(s.trame(1005, 19))
    s.verifie(recevoir(client, 10, 3) >= 10, "la base présente est toujours relayée")
    couper_reseau(ancienne)
    c, ligne, delai = demander("127.0.0.53", b"SOURCE mdp-faux /BASE2\r\n\r\n")
    s.verifie(ligne == "ERROR - Bad Password" and delai < 1, "autre mot de passe : refusé, sans attendre")
    c.close()
    nouvelle, ligne, delai = demander("127.0.0.53", ntrip2)
    s.verifie(ligne == "HTTP/1.1 200 OK" and delai < 6, f"base revenue : {ligne} en {delai:.1f} s")
    client = abonner("127.0.0.62", "BASE2")
    nouvelle.sendall(b"19\r\n" + s.trame(1005, 19) + b"\r\n")
    s.verifie(recevoir(client, 10, 3) >= 10, "la base revenue est relayée")
    # Mot de passe commun « * » : la place n'est rendue qu'à la même adresse.
    j = base("127.0.0.54", "JOK1", "mdp-essai-joker")
    couper_reseau(j)
    c, ligne, _ = demander("127.0.0.55", b"SOURCE mdp-essai-joker /JOK1\r\n\r\n")
    s.verifie(ligne == pris, f"mot de passe commun, autre adresse : {ligne}")
    c.close()
    c, ligne, delai = demander("127.0.0.54", b"SOURCE mdp-essai-joker /JOK1\r\n\r\n")
    s.verifie(ligne == "ICY 200 OK" and delai < 6, f"mot de passe commun, même adresse : {ligne} en {delai:.1f} s")


# ---- Un fichier refusé est annoncé ; une ligne fautive n'empêche pas de démarrer

FAUTIFS = [("sourcetable.dat", s.SOURCETABLE + "STR;CASSE\x01;x\n"), ("source.auth", AUTH + "ligne-perdue\n"),
           ("blocklist", "192.0.2.300 0\n127.0.0.99 0\n"), ("rover.auth", COMPTES + "user:carole:en-clair:1:*\n")]


@scenario("rover_auth_file: rover.auth\nstart_without_bad_lines: true\n", *FAUTIFS)
def fichiers_fautifs(travail, proc):
    r = subprocess.run([str(racine / "build/test/caster"), "-c", str(Path(travail) / "caster.yaml"), "--check"],
                       capture_output=True, timeout=20)
    s.verifie(r.returncode == 1, f"le contrôle avant mise en service refuse ces fichiers : code {r.returncode}")
    sortie = s.journal(travail, "sortie.txt")
    s.verifie(sortie.count("ignorée : ") == 5 and "en-clair" not in sortie, "chaque ligne ignorée est annoncée")
    ok = "HTTP/1.1 200 OK"
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    s.verifie(b2 is not None, "démarré : une base est acceptée")
    s.verifie(rover("127.0.0.91", "alice", "mdp-rover-alice") == ok, "un compte sain est servi")
    s.verifie(rover("127.0.0.91", "carole", "en-clair") == "HTTP/1.1 401 Unauthorized", "le compte fautif est refusé")
    s.verifie(reponse("127.0.0.99", b"GET / HTTP/1.0\r\n\r\n") == b"", "les blocages lisibles restent appliqués")
    s.verifie(base("127.0.0.51", "JOK1", "mdp-essai-joker") is None,
              "bases : mot de passe commun suspendu tant qu'une ligne est perdue")
    tous = ["sourcetable", "source.auth", "blocklist", "rover_auth"]
    r = api("reload", "x=")
    s.verifie(r == {"result": 1, "kept": tous}, f"rechargement : les quatre fichiers gardés sont nommés : {r}")
    # Corrigés l'un après l'autre : la réponse ne nomme que ceux qui restent.
    propres = {"sourcetable.dat": s.SOURCETABLE, "source.auth": AUTH, "blocklist": "", "rover.auth": COMPTES}
    for k, (nom, contenu) in enumerate(propres.items()):
        (Path(travail) / nom).write_text(contenu)
        r, reste = api("reload", "x="), tous[k + 1:]
        s.verifie(r == ({"result": 1, "kept": reste} if reste else {"result": 0}), f"{nom} corrigé : {r}")
    s.verifie(base("127.0.0.51", "JOK1", "mdp-essai-joker") is not None, "mot de passe commun rendu")
    (Path(travail) / "caster.yaml").write_text("listen: non\n")
    s.verifie(api("reload", "x=") == {"result": -1}, "réglages refusés : toujours -1")


# ---- Journaux : ni adresse entière, ni position exacte ; le détail à part, et seulement sur demande

PRIVE = """trusted_http_proxy:
  - 127.0.0.35/32
trusted_http_ip_header: X-Forwarded-For
hysteresis_m: 500
vbs:
  - host: 127.0.0.1
    port: %d
    vbs_min_km: 13
    vbs_max_km: 60
    vbs_mountpoint: VBS
log_private: true
""" % (s.PORT + 1)
TABLE_VBS = s.SOURCETABLE + "STR;VBS;Calcul;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n"


def positions(texte):
    """Coordonnées à plus d'une décimale et distances, l'heure de chaque ligne mise à part."""
    return [m for ligne in texte.splitlines() for m in re.findall(r"(?<![\d.])\d+\.\d{2,}(?![\d.])|dist \S+|km\b", ligne[24:])]


@scenario(PRIVE, ("sourcetable.dat", TABLE_VBS))
def journaux_reduits(travail, proc):
    fichier, detail = Path(travail) / "caster.yaml", Path(travail) / "detail.log"
    config = fichier.read_text()

    def mobile(montage, lat, ip):
        c = s.cnx(s.PORT, "127.0.0.35")
        c.sendall(f"GET /{montage} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nX-Forwarded-For: {ip}\r\n\r\n".encode())
        s.verifie(s.tete(s.lire(c, 3, jusqua=b"\r\n\r\n")[0]) == "HTTP/1.1 200 OK", f"{montage} : {ip} servi")
        c.sendall(s.gga_vbs(lat, 4.8765432))
        return c

    def journaux():
        return "".join(s.journal(travail, n) for n in ("caster.log", "access.log", "sortie.txt"))

    def recharger(suite):  # `config` : celui du moment
        fichier.write_text(config + suite)
        s.verifie(api("reload", "x=") == {"result": 0}, "rechargement appliqué")

    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    b2.sendall(s.trame(1005, 19))
    api("bans")  # une ligne du hub
    v = socket.create_server(("127.0.0.1", s.PORT + 1))
    v.settimeout(5)
    a = mobile("NEAR", 46.1234567, "203.0.113.77")
    b = mobile("VBS", 46.2345678, "2001:db8:1:2::77")
    calcul, _ = v.accept()
    demande = s.lire(calcul, 3, jusqua=b"\r\n\r\n")[0]
    s.verifie(b"/46.2345" in demande and b"/4.8765" in demande, f"la position exacte va toujours au calcul : {demande[:40]}")
    calcul.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + s.trame(1077, 25, 3))
    s.lire(b, 3, n=31)
    c = mobile("VBS", 45.9456789, "198.51.100.9")
    refus, _ = v.accept()
    s.lire(refus, 3, jusqua=b"\r\n\r\n")
    refus.sendall(b"HTTP/1.1 404 Not Found\r\n\r\n")
    s.verifie(s.attendre_journal(travail, "status_code 404"), "calcul refusé : annoncé")
    calcul.close()
    s.verifie(s.attendre_journal(travail, "VBS: leaving"), "calcul arrêté : annoncé")
    j = journaux()
    s.verifie("dist_table from (46.1, 4.9)" in j and "tile 46.2/4.9" in j, "positions au dixième de degré")
    s.verifie(not positions(j), f"aucune position exacte ni distance : {positions(j)[:4]}")
    for entiere, reseau in [("203.0.113.77", "203.0.113.0/24 "), ("2001:db8:1:2::77", "2001:db8:1::/48 "),
                            ("198.51.100.9", "198.51.100.0/24 "), ("127.0.0.50", "127.0.0.0/24 ")]:
        s.verifie(entiere not in j and reseau in j, f"{entiere} réduite à son réseau")
    s.verifie(f"{HUB}:" in s.journal(travail, "access.log"), "adresse du hub entière")

    recharger("log_detail_file: detail.log\n")
    s.verifie(detail.stat().st_mode & 0o777 == 0o600, "journal détaillé : réservé au compte du caster")
    # Le rechargement confirme le nouveau réglage, pas le passage du fil
    # d'écriture. Exiger la ligne de l'appareil déjà présent avant tout nouvel accès.
    s.verifie(s.attendre_journal(travail, "client 203.0.113.77", delai=1, nom="detail.log"),
              "l'adresse déjà connue doit être inscrite")
    s.verifie(re.search(r"connection \d+: client 203\.0\.113\.77", detail.read_text()), "détail : appareil déjà connecté")
    d = mobile("NEAR", 46.4567891, "192.0.2.44")
    s.verifie(s.attendre_journal(travail, "dist_table from (46.456", nom="detail.log"), "détail : position exacte")
    s.verifie("client 192.0.2.44" in detail.read_text(), "détail : adresse entière")
    # Un rover du VBS qui sort de la fenêtre : la distance à la base la plus proche n'est que dans le détail.
    e = mobile("VBS", 46.2345678, "192.0.2.45")
    calcul, _ = v.accept()
    s.lire(calcul, 3, jusqua=b"\r\n\r\n")
    calcul.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + s.trame(1077, 25, 3))
    s.verifie(s.trame(1077, 25, 3) in s.lire(e, 3, jusqua=s.trame(1077, 25, 3))[0], "première trame du VBS")
    # Cet essai fait sortir le rover par sa position, pas par silence du moteur.
    # Garder le calcul actif pendant les 10,5 s qui séparent les deux choix.
    time.sleep(5.25)
    suivante = s.trame(1077, 26, 3)
    calcul.sendall(suivante)
    s.verifie(suivante in s.lire(e, 3, jusqua=suivante)[0], "le calcul répond avant le déplacement")
    time.sleep(5.25)
    e.sendall(s.gga_vbs(47.1234567, 4.8765432))
    s.verifie(s.attendre_journal(travail, "VBS: leaving (nearest base out of window)"), "sortie du VBS : sans distance")
    s.verifie(s.attendre_journal(travail, "VBS: leaving (nearest base ", delai=1, nom="detail.log"),
              "ligne détaillée de sortie du VBS reçue")
    s.verifie(re.search(r"VBS: leaving \(nearest base \d+\.\d km", detail.read_text()), "détail : sortie du VBS, distance")
    calcul.close()
    j = journaux()
    s.verifie("192.0.2.44" not in j and not positions(j), "les autres journaux restent réduits")
    garde = detail.read_text()
    recharger("log_detail_file: detail.log\n# rien de changé\n")
    s.verifie(detail.read_text().startswith(garde), "un rechargement ne le vide pas")
    recharger("")
    s.verifie(not detail.exists(), "détail retiré : effacé")
    s.attendre_journal(travail, "Detailed log erased", delai=1)
    s.verifie("Detailed log erased" in s.journal(travail), "détail retiré : annoncé")
    recharger("log_detail_file: absent/detail.log\n")
    s.attendre_journal(travail, "Detailed log: ", delai=1)
    s.verifie("Detailed log: " in s.journal(travail), "fichier impossible : annoncé, le caster continue")
    config = config.replace("log_private: true\n", "")
    recharger("log_detail_file: detail.log\n")
    a.close()
    s.verifie(s.attendre_journal(travail, "203.0.113.77:0 "), "réglage retiré : adresse entière, appareils connectés compris")
    fermer([b, c, d, e])
    s.verifie(detail.exists(), "journal détaillé rouvert")
    proc.terminate()
    proc.wait(20)
    s.verifie(not detail.exists(), "journal détaillé effacé à l'arrêt")
    s.verifie(" lines lost" not in s.journal(travail), "aucune perte pendant les rechargements")


@scenario("log_private: true\nlog_detail_file: detail.log\nlog_detail_keep: true\n")
def journal_permanent(travail, proc):
    dossier, fichier = Path(travail), Path(travail) / "caster.yaml"
    permanent = fichier.read_text()
    reduit = permanent.replace("log_detail_file: detail.log\nlog_detail_keep: true\n", "")
    b2 = [base("127.0.0.50", "BASE2", "mdp-essai-deux")]

    def restes():
        return sorted(p.name for p in dossier.glob("detail.log*"))

    def mobile(lat):
        c = s.cnx(s.PORT, "127.0.0.61")
        c.sendall(b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        s.verifie(s.tete(s.lire(c, 3, jusqua=b"\r\n\r\n")[0]) == "HTTP/1.1 200 OK", "appareil servi")
        c.sendall(s.gga_vbs(lat, 4.8765432))
        return c

    def recharger(texte):
        fichier.write_text(texte)
        s.verifie(api("reload", "x=") == {"result": 0}, "rechargement appliqué")

    def date(jours):
        return time.strftime("detail.log.%Y%m%dT%H%M%SZ", time.gmtime(time.time() + 86400 * jours))

    def poser(nom):
        (dossier / nom).write_text("position exacte\n")

    b2[0].sendall(s.trame(1005, 19))
    a = mobile(46.1234567)
    noms = restes()
    s.verifie(len(noms) == 1 and re.fullmatch(r"detail\.log\.\d{8}T\d{6}Z", noms[0]), f"un seul fichier, daté : {noms}")
    garde = noms[0]
    s.verifie((dossier / garde).stat().st_mode & 0o777 == 0o600, "réservé au compte du caster")
    s.verifie(s.attendre_journal(travail, "dist_table from (46.123", nom=garde), "position exacte gardée à part")
    s.verifie("client 127.0.0.61" in (dossier / garde).read_text(), "adresse entière gardée à part")
    s.verifie("each line erased within 30 days" in s.journal(travail), "durée dite au journal général")
    s.verifie("46.123" not in s.journal(travail) and "127.0.0.61" not in s.journal(travail), "journal général réduit")
    recharger(permanent + "# rien de changé\n")
    s.verifie(restes() == [garde], "un rechargement garde le fichier")

    # Arrêt normal, puis un caster resté arrêté longtemps : au retour, rien de plus vieux que promis.
    fermer([a, *b2])
    proc.terminate()
    s.verifie(proc.wait(20) == 0 and restes() == [garde], "gardé après un arrêt normal")
    avant = (dossier / garde).read_text()
    cible = dossier / "ailleurs"
    cible.write_text("intact\n")
    for nom in (date(-400), date(-31), date(-28.1), "detail.log"):
        poser(nom)
    (dossier / date(-3)).symlink_to(cible)
    poser(jeune := date(-20))
    suite = s.lancer(str(racine / "build/test/caster"), [], travail, [("caster.yaml", permanent)], s.PORT)
    try:
        s.verifie(suite.poll() is None, "redémarré")
        s.verifie(restes() == sorted([jeune, garde]), f"au retour : trop vieux et lien effacés : {restes()}")
        s.verifie(cible.read_text() == "intact\n", "un lien n'est pas suivi")
        b2 = [base("127.0.0.50", "BASE2", "mdp-essai-deux")]
        b2[0].sendall(s.trame(1005, 19))
        a = mobile(46.2345678)
        s.verifie(s.attendre_journal(travail, "dist_table from (46.234", nom=garde), "même fichier continué")
        s.verifie((dossier / garde).read_text().startswith(avant), "rien de perdu")

        recharger(permanent.replace("log_detail_keep: true\n", ""))
        s.verifie(restes() == ["detail.log"], f"permanence vers 24 h : tout ce qui était gardé est effacé : {restes()}")
        s.verifie("46.234" not in (dossier / "detail.log").read_text(), "24 h : fichier neuf")
        recharger(permanent)
        noms = restes()
        s.verifie(len(noms) == 1 and noms != ["detail.log"], f"24 h vers permanence : les 24 h sont effacées : {noms}")
        poser(jeune)
        recharger(reduit)
        s.verifie(restes() == [], "« Réduites » : tout est effacé tout de suite")
        poser(jeune)
        poser(date(3))
        recharger(permanent)
        noms = restes()
        s.verifie(len(noms) == 1 and noms[0] not in (jeune, date(3)) and "position exacte" not in (dossier / noms[0]).read_text(),
                  f"un fichier daté du futur (l'horloge a reculé) : tous les âges sont faux, tout est effacé : {noms}")
        recharger(reduit)
        s.verifie(restes() == [], "de nouveau « Réduites »")
        a.sendall(s.gga_vbs(46.3456789, 4.8765432))
        time.sleep(1)
        s.verifie(restes() == [] and "46.345" not in s.journal(travail), "et plus rien de précis ne s'écrit")
        fermer([a, *b2])
    finally:
        suite.terminate()
        s.verifie(suite.wait(20) == 0, "second arrêt")
        suite.sortie.close()


# ---- Nombre de places VBS limité (ntrip.md § 6.2)

class CalculSimule:
    """Caster VBS simulé : une tuile par connexion, un flux par seconde ; note ce qui lui est demandé."""

    def __init__(self):
        self.cnx, self.demandes, self.plein, self.ouvert = [], 0, False, True
        self.ecoute = socket.create_server(("127.0.0.1", s.PORT + 1), backlog=64)
        threading.Thread(target=self.accepter, daemon=True).start()

    def accepter(self):
        while self.ouvert:
            try:
                c, _ = self.ecoute.accept()
            except OSError:
                return
            demande = s.lire(c, 3, jusqua=b"\r\n\r\n")[0]
            self.demandes += 1
            if self.plein:
                c.sendall(b"HTTP/1.1 503 Service Unavailable\r\n\r\n")
                c.close()
                continue
            c.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            x = {"chemin": demande.split()[1].decode(), "gga": [], "finie": False}
            self.cnx.append(x)
            threading.Thread(target=self.servir, args=(c, x), daemon=True).start()

    def servir(self, c, x):
        c.settimeout(0.25)
        while self.ouvert:
            try:
                c.sendall(DU_VBS)
                d = c.recv(4096)
            except TimeoutError:
                continue
            except OSError:
                d = b""
            if d == b"":
                break
            x["gga"] += d.decode().split()
        x["finie"] = True
        c.close()

    def ouvertes(self):
        return sum(not x["finie"] for x in self.cnx)

    def fermer(self):
        self.ouvert = False
        self.ecoute.close()


DU_VBS, DE_BASE2 = s.msm_essai(1077, False, station=9), s.msm_essai(1077, False, station=2)


def places(limites, delai=30):
    return ("rover_auth_file: rover.auth\nmetrics: true\nlog_private: true\n" + limites +
            "vbs:\n  - host: 127.0.0.1\n    port: %d\n    vbs_min_km: 13\n    vbs_max_km: 60\n"
            "    vbs_mountpoint: VBS\n    retry_delay: %d\n" % (s.PORT + 1, delai))


LIMITE = "vbs_connections_per_client: 3\n"
RESERVE = "vbs_new_tiles_per_client: 3\nvbs_new_tile_delay: 6\n"


def lieu(k, nord=0.0):
    """GGA du lieu `k`, à 25 km de BASE2, chacun à plus de 6 km des autres."""
    return s.gga_vbs(45.76 + nord + 0.2245 * math.cos(k / 4), 4.84 + 0.3222 * math.sin(k / 4))


def mobile_vbs(src, k, compte=None):
    c = s.cnx(s.PORT, src)
    qui = f"Authorization: Basic {s.b64(compte, 'mdp-rover-' + compte)}\r\n" if compte else ""
    c.sendall(f"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n{qui}\r\n".encode())
    s.verifie(s.tete(s.lire(c, 3, jusqua=b"\r\n\r\n")[0]) == "HTTP/1.1 200 OK", "point de montage VBS : 200")
    c.sendall(lieu(k))
    return c


def servi_par(c, delai=1.0):
    """« vbs », « base » ou « rien », d'après ce que le rover reçoit en dernier ; « coupé »."""
    d, fin = s.lire(c, delai)
    if fin == "EOF":
        return "coupé"
    vbs, base_ = d.rfind(DU_VBS), d.rfind(DE_BASE2)
    return "rien" if vbs == base_ else "vbs" if vbs > base_ else "base"


def refus_vbs():
    d = reponse(HUB, f"GET /adm/api/v1/metrics HTTP/1.1\r\nAuthorization: Basic {s.b64('admin', MDP_ADMIN)}\r\n\r\n".encode()).decode()
    lues = re.findall(r'^caster_vbs_refusals_total\{reason="(\w+)"\} (\d+)$', d, re.M)
    return {k: int(v) for k, v in lues}


def scenario_places(config, public="*"):
    """Scénario avec la base BASE2, qui émet sans cesse, et le caster VBS simulé."""
    def inscrire(jouer):
        def tout(travail, proc):
            calcul = CalculSimule()
            b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")

            def emettre():
                while calcul.ouvert:
                    try:
                        b2.sendall(DE_BASE2)
                    except OSError:
                        return
                    time.sleep(0.25)
            fil = threading.Thread(target=emettre, daemon=True)
            fil.start()
            try:
                jouer(travail, proc, calcul)
            finally:
                calcul.fermer()
                fil.join()
                b2.close()
        tout.__name__ = jouer.__name__
        return scenario(config, ("rover.auth", f"public:{public}\n" + COMPTES), ("sourcetable.dat", TABLE_VBS))(tout)
    return inscrire


@scenario_places(places(LIMITE))
def vbs_places_connexions(travail, proc, calcul):
    ici = "127.0.0.61"
    r = [mobile_vbs(ici, k) for k in range(3)]
    s.verifie([servi_par(c) for c in r] == ["vbs"] * 3, "trois rovers d'une adresse servis par le VBS")
    # Point de montage public : aucun compte n'y est vérifié, l'adresse seule compte.
    trop = [mobile_vbs(ici, 3), mobile_vbs(ici, 4, "alice")]
    s.verifie([servi_par(c) for c in trop] == ["base"] * 2 and calcul.demandes == 3,
              "les suivants reçoivent la base la plus proche, avec ou sans compte")
    voisin = mobile_vbs("127.0.0.62", 5)
    s.verifie(servi_par(voisin) == "vbs" and servi_par(r[0]) == "vbs", "une autre adresse a ses places, les premiers les leurs")
    m = refus_vbs()
    s.verifie(m == {"connections": 2, "tiles": 0, "moves": 0, "full": 0}, f"mesures : {m}")
    # Un rover parti rend sa place aussitôt : celui qui se reconnecte ne compte pas deux fois.
    for k in range(5):
        r[2].close()
        time.sleep(0.05)
        r[2] = mobile_vbs(ici, 2)
    s.verifie(servi_par(r[2]) == "vbs" and refus_vbs()["connections"] == 2, "cinq reconnexions de suite : servies par le VBS")
    time.sleep(2)
    s.verifie(calcul.ouvertes() == 4, f"deux secondes après, une connexion par rover : {calcul.ouvertes()}")
    # Le rover refusé reste sur la base sans insister, puis retrouve le VBS.
    r[1].close()
    avant, debut, vu = calcul.demandes, time.monotonic(), "base"
    while time.monotonic() - debut < 40:
        trop[0].sendall(lieu(3))
        vu = servi_par(trop[0])
        if vu == "vbs":
            break
        s.verifie(vu == "base" and calcul.demandes == avant, "en attendant : la base, aucune demande au VBS")
    s.verifie(vu == "vbs" and time.monotonic() - debut > 10, "après le délai : servi par le VBS, dans la même session")
    j = s.journal(travail)
    s.verifie(j.count("places limited") == 1 and "VBS: places limited, 1 request(s) refused since the last line, 3 connection(s) open" in j,
              "journal : une ligne")
    fermer([*r, *trop, voisin])


@scenario_places(places(LIMITE), public="*,!VBS")
def vbs_places_comptes(travail, proc, calcul):
    # Point de montage avec comptes : le compte prime sur l'adresse.
    alice = [mobile_vbs(f"127.0.0.{61 + k}", k, "alice") for k in range(4)]
    s.verifie([servi_par(c) for c in alice] == ["vbs"] * 3 + ["base"], "un compte a trois places, d'où qu'il vienne")
    bob = [mobile_vbs("127.0.0.61", 4 + k, "bob") for k in range(3)]
    s.verifie([servi_par(c) for c in bob] == ["vbs"] * 3, "un autre compte de la même adresse a les siennes")
    fermer([*alice, *bob])


@scenario_places(places(RESERVE))
def vbs_places_tuiles(travail, proc, calcul):
    ici = "127.0.0.61"
    a = mobile_vbs(ici, 0)
    s.verifie(servi_par(a) == "vbs", "servi par le VBS")
    for k in range(1, 9):  # une GGA par lieu : une tuile chacune
        a.sendall(lieu(k))
    s.verifie(servi_par(a) == "vbs", "au-delà de la réserve : le rover garde le VBS, sans coupure")
    lues = calcul.cnx[0]["gga"]
    s.verifie([x.encode() for x in lues] == [lieu(1).strip(), lieu(2).strip()], f"{len(lues)} GGA transmises sur 8 (attendu 2)")
    b = mobile_vbs(ici, 12)
    s.verifie(servi_par(b) == "base", "réserve vide : un nouveau rover reçoit la base la plus proche")
    c = mobile_vbs(ici, 1)
    s.verifie(servi_par(c) == "vbs", "réserve vide : un lieu déjà servi reste ouvert")
    d = mobile_vbs("127.0.0.62", 13)
    s.verifie(servi_par(d) == "vbs", "une autre adresse a sa réserve")
    m = refus_vbs()
    s.verifie(m["tiles"] == 1 and m["moves"] == 1 and m["connections"] == 0, f"mesures : {m}")
    # Sur place : chaque GGA est transmise, rien n'est pris.
    avant = len(calcul.cnx[2]["gga"])
    for _ in range(5):
        d.sendall(lieu(13))
    time.sleep(0.6)
    s.verifie(len(calcul.cnx[2]["gga"]) == avant + 5, "rover arrêté : toutes ses GGA sont transmises")
    # Arrêté à 200 m du lieu retenu : position gardée ici, et le VBS le sert toujours.
    servi_par(d)  # vide ce qui est déjà reçu
    avant = len(calcul.cnx[2]["gga"])
    for _ in range(5):
        d.sendall(lieu(13, 0.0018))
    time.sleep(0.6)
    s.verifie(len(calcul.cnx[2]["gga"]) == avant and servi_par(d) == "vbs", "rover arrêté à 200 m : reste servi par le VBS")
    time.sleep(5)
    a.sendall(lieu(8))
    time.sleep(0.6)
    s.verifie(lues[-1].encode() == lieu(8).strip(), "une tuile revenue : le rover change de lieu")
    fermer([a, b, c, d])


@scenario_places(places(RESERVE))
def vbs_places_pleines(travail, proc, calcul):
    calcul.plein = True
    r = []
    for k in range(5):  # l'un après l'autre : chaque refus rend sa tuile avant la demande suivante
        r.append(mobile_vbs("127.0.0.61", k))
        s.verifie(s.attendre_journal_n(travail, "status_code 503", k + 1), "demande refusée par le caster VBS")
    s.verifie([servi_par(c) for c in r] == ["base"] * 5 and calcul.demandes == 5, "caster VBS plein : la base la plus proche")
    for _ in range(5):
        time.sleep(1)
        for k, c in enumerate(r):
            c.sendall(lieu(k))
    s.verifie(calcul.demandes == 5 and refus_vbs()["full"] == 5, "aucun essai rapproché, refus comptés")
    calcul.plein = False
    c = mobile_vbs("127.0.0.61", 9)
    s.verifie(servi_par(c) == "vbs", "les demandes refusées n'ont rien pris sur la réserve")
    fermer([*r, c])


@scenario_places(places("vbs_connections_per_client: 1\n"))
def vbs_places_reglages(travail, proc, calcul):
    fichier, ici = Path(travail) / "caster.yaml", "127.0.0.61"
    config = fichier.read_text()

    def recharger(texte):
        fichier.write_text(texte)
        s.verifie(api("reload", "x=") == {"result": 0}, "rechargement appliqué")

    a, b = mobile_vbs(ici, 0), mobile_vbs(ici, 1)
    s.verifie([servi_par(a), servi_par(b)] == ["vbs", "base"], "une seule place")
    recharger(config.replace("vbs_connections_per_client: 1\n", ""))
    c = [mobile_vbs(ici, k) for k in range(2, 8)]
    s.verifie([servi_par(x) for x in c] == ["vbs"] * 6, "clé retirée : sans limite")
    recharger(config + RESERVE)
    s.verifie([servi_par(x) for x in (a, *c)] == ["vbs"] * 7, "clés remises : personne n'est coupé")
    d = mobile_vbs(ici, 9)
    s.verifie(servi_par(d) == "base", "et la limite vaut de nouveau")
    fermer([a, b, *c, d])


def jouer(noms):
    for nom in noms:
        config, autres, fonction = cas[nom]
        if "cle.pem" in config:
            autres = [*autres, *zip(("chaine.pem", "cle.pem"), s.certificat("127.0.0.1"))]
        fichiers = {"caster.yaml": config, "sourcetable.dat": s.SOURCETABLE, "source.auth": AUTH}
        fichiers.update(autres)
        s.executer(str(racine / "build/test/caster"), [], nom, list(fichiers.items()), s.PORT, fonction,
                   [MDP_ADMIN, "mdp-rover-alice", "mdp-faux"])
        print(nom, s.nb, s.echecs, flush=True)
    return bool(s.echecs)


def main():
    if sys.argv[2:]:
        # Certains noyaux réservent les filtres de prise à un processus privilégié.
        # Les cinq essais de perte créent donc leurs prises et leur caster dans leur
        # propre réseau, avec la seule boucle locale. Aucun droit sur le réseau hôte.
        # Si la machine refuse aussi ce réseau privé, la coupure passe par sudo (couper_reseau).
        pertes = {"liaison_perdue", "trou_de_reseau", "reprise_rover", "reprise_plusieurs_sessions", "reprise_base"}
        prive = ["unshare", "--user", "--map-root-user", "--net", "sh", "-ec", 'ip link set lo up; exec "$@"', "essai"]
        if pertes.intersection(sys.argv[2:]) and not permis() and \
                subprocess.run([*prive, "true"], stderr=subprocess.DEVNULL).returncode == 0:
            os.execvp(prive[0], [*prive, sys.executable, "-I", *sys.argv])
        sys.exit(jouer(sys.argv[2:]))
    # Tous ensemble, chacun son caster et ses ports : la durée est celle du plus long.
    lances = []
    for rang, nom in enumerate(cas):
        env = os.environ | {"CASTER_ESSAI_PORT": str(s.PORT + 10 * rang)}
        lances.append(subprocess.Popen([sys.executable, "-I", __file__, str(racine), nom], env=env,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT))
    echec = False
    for p in lances:
        sortie, _ = p.communicate()
        sys.stdout.buffer.write(sortie)
        sys.stdout.flush()
        echec |= p.returncode != 0
    sys.exit(echec)


if __name__ == "__main__":
    main()
