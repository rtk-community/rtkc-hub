#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Accès au caster préparé : limites, bannissements, places du hub. Sources locales synthétiques.

python3 -I essai_acces.py DOSSIER_PREPARE [scénario ...]"""

import json
import os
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
