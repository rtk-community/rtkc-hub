#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Accès au caster préparé : limites, bannissements, places du hub. Sources locales synthétiques.

python3 -I essai_acces.py DOSSIER_PREPARE [scénario ...]"""

import ctypes
import json
import os
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

racine = Path(sys.argv[1]).resolve()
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


def scenario(config, *fichiers):
    """Inscrit un scénario : réglages ajoutés à BASE, fichiers de plus."""
    def inscrire(jouer):
        cas[jouer.__name__] = (BASE % s.PORT + config, [("blocklist", ""), *fichiers], jouer)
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
    s.verifie("connections memory over 8 MiB" in s.journal(travail), "journal : plafond de mémoire atteint")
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


@scenario("dead_peer_timeout: 4\nidle_max_delay: 60\n")
def liaison_perdue(travail, proc):
    b2 = base("127.0.0.50", "BASE2", "mdp-essai-deux")
    b1 = base("127.0.0.51", "BASE1", "mdp-essai-un")
    sain, perdu = abonner("127.0.0.61", "BASE2"), abonner("127.0.0.62", "BASE2")
    muet = abonner("127.0.0.63", "BASE1")  # sa base n'envoie rien : silencieux, mais présent
    absent = abonner("127.0.0.64", "BASE1")
    # Le système jette tout ce qui arrive à ces deux clients : réseau coupé, aucune fermeture vue.
    jeter = struct.pack("HBBI", 0x06, 0, 0, 0)  # BPF : « ret 0 »
    memoire = ctypes.create_string_buffer(jeter)
    filtre = struct.pack("HL", 1, ctypes.addressof(memoire))
    for c in (perdu, absent):
        c.setsockopt(socket.SOL_SOCKET, 26, filtre)  # SO_ATTACH_FILTER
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


def jouer(noms):
    for nom in noms:
        config, autres, fonction = cas[nom]
        fichiers = {"caster.yaml": config, "sourcetable.dat": s.SOURCETABLE, "source.auth": AUTH}
        fichiers.update(autres)
        s.executer(str(racine / "build/test/caster"), [], nom, list(fichiers.items()), s.PORT, fonction,
                   [MDP_ADMIN, "mdp-rover-alice", "mdp-faux"])
        print(nom, s.nb, s.echecs, flush=True)
    return bool(s.echecs)


def main():
    if sys.argv[2:]:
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
