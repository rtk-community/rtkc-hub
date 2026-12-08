#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais des événements du caster (docs/contrats/evenements.md) contre le binaire.

    python3 -I tests/evenements.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Un faux caster-nats (prise Unix SOCK_SEQPACKET dans un dossier 0700) reçoit les événements.
Chaque message est vérifié : JSON, ordre des champs du contrat, raisons de la liste fermée et
jamais « autre », numéros croissants, preuve HMAC juste avec la clé lue dans le fichier des
clés, aucune adresse IP ni aucun nom de compte en clair. Scénarios : prise absente puis
présente (événements jetés comptés), sources et rovers (toutes les raisons de fin qu'un client
peut provoquer), refus, quota, bannissement et sa fin, rechargements, comptes des rovers,
alerte max_clients, poignée de main TLS ratée, arrêt ; fichier des clés créé, refusé, périmé (changé au démarrage) ; module
éteint sans aucune trace. Ports : CASTER_ESSAI_PORT + 8 et + 9. Bibliothèque standard seulement.
"""
import hashlib
import hmac
import importlib.util
import json
import os
import shutil
import signal
import socket
import stat
import sys
import tempfile
import threading
import time

_ici = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("service", os.path.join(_ici, "service.py"))
S = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(S)

PORT = S.PORT + 8
PORT_B = S.PORT + 9

ORDRE = ["v", "type", "caster", "instance", "seq", "heure", "source_module", "reason_code", "connexion", "role",
         "montage", "protocole", "chunked", "adresse", "compte", "duree_ms", "octets_recus", "octets_envoyes",
         "rovers_coupes", "duree_s", "echecs", "fin", "revision", "jetes", "fichiers_gardes", "montages_ajoutes",
         "montages_retires", "periode", "resolution", "lat", "lon", "nombre", "statut", "crochet", "cause", "revision_hub",
         "cle", "preuve"]
RAISONS = {
    "source.up": {"source_acceptee", "relais_connecte"},
    "source.down": {"fin_lue", "erreur_connexion", "delai_lecture", "chunked_illisible", "memoire", "arret",
                    "relais_retire", "coupure_admin", "quarantaine", "adresse_bloquee"},
    "rover.connect": {"rover_abonne"},
    "rover.disconnect": {"fin_lue", "erreur_connexion", "inactif", "retard", "source_partie", "plus_autorise",
                         "gga_trop_longue", "memoire", "arret", "coupure_admin", "arret_urgence",
                         "adresse_bloquee"},
    "acces.refus": {"sans_identifiants", "authorization_illisible", "mot_de_passe_faux", "compte_desactive",
                    "sans_droit", "plafond_sessions", "montage_pris", "quota_adresse", "quarantaine", "regle_wasm"},
    "acces.ban": {"echecs_repetes"},
    "acces.unban": {"fin_duree", "reglage"},
    "config.revision": {"prise_connectee", "rechargement", "rechargement_partiel", "rechargement_refuse"},
    "alerte": {"max_clients", "table_bans_pleine", "descripteurs", "memoire", "cle_changee", "tls_poignee",
               "wasm_erreurs", "wasm_mis_de_cote"},
    "rovers.totaux": {"totaux_periode"},
    "rover.bascule": {"base_plus_proche", "base_ecartee", "vbs", "vbs_repli", "vbs_sortie"},
    "relais.refus": {"statut_refuse", "montage_inconnu", "reponse_illisible"},
    "admin.action": {"quarantaine_posee", "quarantaine_levee", "arret_urgence_pose", "arret_urgence_leve",
                     "revision_appliquee"},
    "wasm.regle": {"piege", "plafond_instructions", "sortie_refusee", "entree_trop_longue", "module_absent", "memoire",
                   "mis_de_cote"},
    "wasm.filtre": {"piege", "plafond_instructions", "sortie_refusee", "entree_trop_longue", "module_absent", "memoire",
                    "mis_de_cote"},
}
EN_CLAIR = ["127.0.0.", "alice", "carole", "mallory", "base1", "base2", "nostr", "mdp-", "texte-inconnu"]

CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 2
source_read_timeout: @SRC@
idle_max_delay: 30
ban_failures: 3
ban_window: 60
ban_duration: @BAN@
ban_max_duration: 3600
events_socket: evt/prise
events_key_file: cles
events_name: %s
trusted_http_proxy: [ "127.0.0.40" ]
trusted_http_ip_header: "X-Forwarded-For"
""" % (PORT, "%s")
BLOCKLIST = "127.0.0.9 0\n"
SOURCETABLE3 = S.SOURCETABLE + "STR;BASE3;Lille;RTCM 3.3;;2;GPS;E;FRA;50.6;3.06;0;0;E;none;B;N;0;\n"


def config(nom="essai", extra=""):
    return (CONFIG % nom).replace("@SRC@", str(3 * S.LENT)).replace("@BAN@", str(2 * S.LENT)) + extra


class Ecouteur:
    """Faux caster-nats : accepte les connexions du caster et garde chaque message reçu."""

    def __init__(self, chemin):
        self.chemin = chemin
        self.messages = []
        self.verrou = threading.Lock()
        self.fin = threading.Event()
        if os.path.exists(chemin):
            os.unlink(chemin)
        self.prise = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.prise.bind(chemin)
        self.prise.listen(4)
        self.prise.settimeout(0.1)
        self.fil = threading.Thread(target=self.tourner, daemon=True)
        self.fil.start()

    def tourner(self):
        cnxs = []
        while not self.fin.is_set():
            try:
                c, _ = self.prise.accept()
                c.settimeout(0.05)
                cnxs.append(c)
            except OSError:
                pass
            for c in list(cnxs):
                while True:
                    try:
                        d = c.recv(65536)
                    except socket.timeout:
                        break
                    except OSError:
                        d = b""
                    if not d:
                        cnxs.remove(c)
                        c.close()
                        break
                    with self.verrou:
                        self.messages.append(d)
        for c in cnxs:
            c.close()

    def arreter(self):
        self.fin.set()
        self.fil.join(5)
        self.prise.close()
        if os.path.exists(self.chemin):
            os.unlink(self.chemin)

    def reprendre(self):
        """Écoute de nouveau (après arreter), en gardant les messages déjà reçus."""
        self.fin = threading.Event()
        self.prise = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.prise.bind(self.chemin)
        self.prise.listen(4)
        self.prise.settimeout(0.1)
        self.fil = threading.Thread(target=self.tourner, daemon=True)
        self.fil.start()

    def tous(self):
        with self.verrou:
            return list(self.messages)

    def attendre(self, pred, delai=5.0, depuis=0):
        """Premier événement (dict), après les `depuis` premiers messages, qui vérifie `pred`."""
        fin = time.monotonic() + delai * S.LENT
        while True:
            for m in self.tous()[depuis:]:
                e = json.loads(m)
                if pred(e):
                    return e
            if time.monotonic() > fin:
                return None
            time.sleep(0.05)

    def nb(self):
        with self.verrou:
            return len(self.messages)


def cles(travail):
    t = open(os.path.join(travail, "cles")).read()
    _, date, kp, kq = t.split()
    return date, bytes.fromhex(kp), bytes.fromhex(kq)


def empreinte(travail, etiquette, valeur):
    _, kp, _ = cles(travail)
    return hmac.new(kp, etiquette.encode() + bytes([0]) + valeur.encode(), hashlib.sha256).hexdigest()


def verifier_messages(nom, messages, kq_par_date, nom_caster="essai"):
    """Contrôles communs à tous les messages d'une instance."""
    instance = None
    seq = 0
    for brut in messages:
        texte = brut.decode("ascii", errors="replace")
        try:
            paires = json.loads(brut, object_pairs_hook=lambda p: p)
        except ValueError:
            S.verifie(False, "%s : JSON illisible %r" % (nom, brut[:80]))
            continue
        cles_ = [k for k, _ in paires]
        e = dict(paires)
        S.verifie(cles_ == [k for k in ORDRE if k in e], "%s : ordre des champs %s" % (nom, cles_))
        S.verifie(e.get("v") == 1 and e.get("caster") == nom_caster, "%s : v et caster" % nom)
        S.verifie(e.get("reason_code") in RAISONS.get(e.get("type"), set()),
                  "%s : raison %s/%s de la liste (jamais « autre »)" % (nom, e.get("type"), e.get("reason_code")))
        if instance is None:
            instance = e.get("instance")
        S.verifie(e.get("instance") == instance, "%s : une seule instance" % nom)
        S.verifie(e.get("seq", 0) > seq, "%s : seq croissant (%s après %s)" % (nom, e.get("seq"), seq))
        seq = e.get("seq", seq)
        kq = kq_par_date.get(e.get("cle"))
        corps = brut[:brut.rindex(b',"preuve":"')]
        S.verifie(kq is not None and hmac.new(kq, corps, hashlib.sha256).hexdigest() == e.get("preuve"),
                  "%s : preuve juste (%s)" % (nom, e.get("type")))
        for mot in EN_CLAIR:
            S.verifie(mot not in texte, "%s : « %s » absent en clair" % (nom, mot))
        S.verifie(brut.isascii() and len(brut) <= 2048, "%s : ASCII, 2 048 octets au plus" % nom)
        for k in ("adresse", "compte"):
            if k in e:
                S.verifie(len(e[k]) == 64 and all(c in "0123456789abcdef" for c in e[k]), "%s : %s en hex" % (nom, k))
        if e.get("type") in ("rover.connect", "rover.disconnect", "rover.bascule"):
            S.verifie(not any(k in e for k in ("gga", "position", "lat", "lon")), "%s : aucune position" % nom)


def source1(montage="BASE1", mdp="mdp-essai-un", src=None, port=PORT):
    s = S.cnx(port, src)
    s.sendall(("SOURCE %s /%s\r\n\r\n" % (mdp, montage)).encode())
    d, _ = S.lire(s, 2, jusqua=b"\r\n\r\n")
    return s, d


def source_acceptee(montage, mdp):
    """Source NTRIP 1, réessayée tant que le point de montage est pris (5 s au plus)."""
    fin = time.monotonic() + 5 * S.LENT
    while True:
        s, d = source1(montage, mdp)
        if d == b"ICY 200 OK\r\n\r\n" or time.monotonic() > fin:
            return s, d
        s.close()
        time.sleep(0.1)


def rover(montage, ntrip2=True, auth=None, src=None, port=PORT):
    s = S.cnx(port, src)
    t = "GET /%s HTTP/1.1\r\n" % montage
    t += "Ntrip-Version: Ntrip/2.0\r\n" if ntrip2 else "User-Agent: NTRIP essai\r\n"
    if auth is not None:
        t += "Authorization: Basic %s\r\n" % S.b64(*auth)
    s.sendall((t + "\r\n").encode())
    return s


def de_type(t, **k):
    return lambda e: e.get("type") == t and all(e.get(a) == b for a, b in k.items())


def scenarios(travail, proc):
    E = None
    os.chmod(os.path.join(travail, "evt"), 0o700)
    chemin = os.path.join(travail, "evt", "prise")
    # A. Prise absente : rien n'attend, événements jetés et comptés ; fichier des clés créé 0600.
    S.verifie(S.attendre_journal(travail, "Events: key file created"), "A : fichier des clés créé (journal)")
    st = os.stat(os.path.join(travail, "cles"))
    S.verifie(stat.S_IMODE(st.st_mode) == 0o600, "A : fichier des clés en 0600")
    S.verifie(S.attendre_journal(travail, "Events: socket %s unavailable" % chemin), "A : prise absente dite")
    s, d = source1()
    S.verifie(d == b"ICY 200 OK\r\n\r\n", "A : source servie sans prise")
    s.close()
    S.verifie(S.attendre_journal(travail, "Unregistered livesource BASE1"), "A : source partie")
    E = Ecouteur(chemin)
    try:
        e = E.attendre(de_type("config.revision"))
        S.verifie(e is not None and e["reason_code"] == "prise_connectee" and e["source_module"] == "evt"
                  and e["revision"] == 0 and e["jetes"] >= 2,
                  "A : premier message prise_connectee, jetes ≥ 2 (%r)" % e)
        S.verifie(E.nb() >= 1 and json.loads(E.tous()[0])["reason_code"] == "prise_connectee",
                  "A : prise_connectee en premier")
        S.verifie(S.attendre_journal(travail, "Events: connected to %s" % chemin), "A : connexion dite")
        jouer(travail, proc, E, chemin)
    finally:
        # N. Arrêt avec une source et un rover vivants : fins publiées avec « arret ».
        n0 = E.nb()
        s, d = source1("BASE2", "mdp-essai-deux")
        r = rover("BASE2")
        S.lire(r, 2, jusqua=b"\r\n\r\n")
        E.attendre(de_type("rover.connect", montage="BASE2"), depuis=n0)
        proc.send_signal(signal.SIGTERM)
        proc.wait(60 * S.LENT)
        s.close()
        r.close()
        time.sleep(0.3)
        tous = [json.loads(m) for m in E.tous()[n0:]]
        S.verifie(any(x["type"] == "source.down" and x["reason_code"] == "arret" and x["montage"] == "BASE2"
                      for x in tous), "N : source.down arret")
        S.verifie(any(x["type"] == "rover.disconnect" and x["reason_code"] == "arret" for x in tous),
                  "N : rover.disconnect arret")
        E.arreter()
        date, _, kq = cles(travail)
        verifier_messages("événements", E.tous(), {date: kq})


def jouer(travail, proc, E, chemin):
    adresse_locale = empreinte(travail, "adresse", "127.0.0.1")
    # B. Source NTRIP 1, deux rovers ; fin lue d'un rover, puis départ de la source.
    n0 = E.nb()
    s, d = source1()
    S.verifie(d == b"ICY 200 OK\r\n\r\n", "B : source acceptée")
    up = E.attendre(de_type("source.up", montage="BASE1"), depuis=n0)
    S.verifie(up is not None and up["protocole"] == "ntrip1" and up["chunked"] is False
              and up["adresse"] == adresse_locale and "compte" not in up, "B : source.up NTRIP 1 (%r)" % up)
    r1 = rover("BASE1")
    r2 = rover("BASE1", ntrip2=False)
    S.lire(r1, 2, jusqua=b"\r\n\r\n")
    S.lire(r2, 2, jusqua=b"\r\n\r\n")
    c1 = E.attendre(de_type("rover.connect", protocole="ntrip2"), depuis=n0)
    c2 = E.attendre(de_type("rover.connect", protocole="ntrip1"), depuis=n0)
    S.verifie(c1 is not None and c2 is not None and c1["montage"] == "BASE1" and "compte" not in c1,
              "B : rover.connect NTRIP 2 et NTRIP 1")
    t = S.trame(1005, 19)
    s.sendall(t * 3)
    S.lire(r1, 2, n=len(t) * 3)
    r1.close()
    f1 = E.attendre(de_type("rover.disconnect", connexion=c1["connexion"] if c1 else -1), depuis=n0)
    S.verifie(f1 is not None and f1["reason_code"] == "fin_lue" and f1["octets_envoyes"] == len(t) * 3
              and f1["duree_ms"] >= 0, "B : rover.disconnect fin_lue, octets (%r)" % f1)
    s.close()
    dn = E.attendre(de_type("source.down", montage="BASE1"), depuis=n0)
    S.verifie(dn is not None and dn["reason_code"] == "fin_lue" and dn["octets_recus"] == len(t) * 3
              and dn["rovers_coupes"] == 1, "B : source.down fin_lue, 1 rover coupé (%r)" % dn)
    f2 = E.attendre(de_type("rover.disconnect", connexion=c2["connexion"] if c2 else -1), depuis=n0)
    S.verifie(f2 is not None and f2["reason_code"] == "source_partie", "B : rover.disconnect source_partie")
    r2.close()

    # C. Source NTRIP 2 chunked, compte en empreinte ; taille de morceau illisible.
    n0 = E.nb()
    s = S.cnx(PORT)
    s.sendall(("POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nTransfer-Encoding: chunked\r\n"
               "Authorization: Basic %s\r\n\r\n" % S.b64("base2", "mdp-essai-deux")).encode())
    S.lire(s, 2, jusqua=b"\r\n\r\n")
    up = E.attendre(de_type("source.up", montage="BASE2"), depuis=n0)
    S.verifie(up is not None and up["protocole"] == "ntrip2" and up["chunked"] is True
              and up.get("compte") == empreinte(travail, "compte", "base2"), "C : source.up NTRIP 2 (%r)" % up)
    s.sendall(b"zz\r\n")
    dn = E.attendre(de_type("source.down", montage="BASE2"), depuis=n0)
    S.verifie(dn is not None and dn["reason_code"] == "chunked_illisible", "C : source.down chunked_illisible")
    s.close()

    # D. Source muette : délai de lecture.
    n0 = E.nb()
    s, _ = source1()
    dn = E.attendre(de_type("source.down", montage="BASE1"), delai=6, depuis=n0)
    S.verifie(dn is not None and dn["reason_code"] == "delai_lecture", "D : source.down delai_lecture")
    s.close()

    # E. Refus des sources (adresses différentes : pas de bannissement ici).
    n0 = E.nb()
    s, d = source1(mdp="mdp-faux", src="127.0.0.11")
    s.close()
    e = E.attendre(de_type("acces.refus", reason_code="mot_de_passe_faux"), depuis=n0)
    S.verifie(e is not None and e["role"] == "source" and e["montage"] == "BASE1" and "compte" not in e
              and e["adresse"] == empreinte(travail, "adresse", "127.0.0.11"), "E : refus mot_de_passe_faux")
    vive, _ = source1()
    verrou = threading.Lock()
    garder = threading.Event()

    def entretenir():
        # Une petite trame toutes les 0,5 s : BASE1 reste vivante (source_read_timeout).
        while not garder.wait(0.5):
            with verrou:
                try:
                    vive.sendall(S.trame(1005, 19))
                except OSError:
                    return
    fil = threading.Thread(target=entretenir, daemon=True)
    fil.start()
    s, d = source1(src="127.0.0.12")
    s.close()
    e = E.attendre(de_type("acces.refus", reason_code="montage_pris"), depuis=n0)
    S.verifie(e is not None and e["role"] == "source" and "compte" not in e, "E : refus montage_pris (NTRIP 1)")

    def post(montage, auth, src):
        x = S.cnx(PORT, src)
        t = "POST /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n" % montage
        if auth is not None:
            t += "Authorization: %s\r\n" % auth
        x.sendall((t + "\r\n").encode())
        S.lire(x, 2)
        x.close()
    n1 = E.nb()
    post("BASE2", None, "127.0.0.13")
    e = E.attendre(de_type("acces.refus", reason_code="sans_identifiants"), depuis=n1)
    S.verifie(e is not None and e["role"] == "source", "E : refus sans_identifiants (source)")
    post("BASE2", "Basic !!!", "127.0.0.14")
    e = E.attendre(de_type("acces.refus", reason_code="authorization_illisible"), depuis=n1)
    S.verifie(e is not None and e["role"] == "source", "E : refus authorization_illisible")
    post("BASE2", "Basic " + S.b64("base2", "mdp-faux"), "127.0.0.15")
    e = E.attendre(de_type("acces.refus", reason_code="mot_de_passe_faux", role="source"), depuis=n1)
    S.verifie(e is not None and "compte" not in e, "E : NTRIP 2 mot_de_passe_faux sans compte")
    n2 = E.nb()
    post("NOSTR", "Basic " + S.b64("nostr", "mdp-essai-nostr"), "127.0.0.16")
    e = E.attendre(de_type("acces.refus", reason_code="montage_pris"), depuis=n2)
    S.verifie(e is not None and e.get("compte") == empreinte(travail, "compte", "nostr") and e["montage"] == "NOSTR",
              "E : 404 montage_pris avec compte")
    post("BASE1", "Basic " + S.b64("base1", "mdp-essai-un"), "127.0.0.17")
    e = E.attendre(de_type("acces.refus", reason_code="montage_pris", montage="BASE1"), depuis=n2)
    S.verifie(e is not None and e.get("compte") == empreinte(travail, "compte", "base1"), "E : 409 montage_pris")

    # Refus avant toute authentification : le mot mis à la place du point de montage n'est publié
    # que s'il est connu du caster. « SOURCE /BASE1 motdepasse » (mots à l'envers) : le 3ᵉ mot est
    # le mot de passe ; un rover inconnu ne glisse pas non plus son texte dans un événement.
    n3 = E.nb()
    x = S.cnx(PORT, "127.0.0.18")
    x.sendall(b"SOURCE /BASE1 mdp-sentinelle-inversee-evenement\r\n\r\n")
    d, _ = S.lire(x, 2)
    x.close()
    e = E.attendre(de_type("acces.refus", adresse=empreinte(travail, "adresse", "127.0.0.18")), depuis=n3)
    S.verifie(d == b"ERROR - Bad Password\r\n" and e is not None and e["reason_code"] == "mot_de_passe_faux"
              and "montage" not in e, "E : mots inversés : le mot de passe n'est pas publié comme point de montage (%r)" % e)
    post("texte-inconnu-choisi-par-le-client", None, "127.0.0.19")
    e = E.attendre(de_type("acces.refus", adresse=empreinte(travail, "adresse", "127.0.0.19")), depuis=n3)
    S.verifie(e is not None and e["reason_code"] == "sans_identifiants" and "montage" not in e,
              "E : point de montage inconnu d'un client sans identifiants : pas publié (%r)" % e)
    # Joker « * » et nom coupé au « ? » d'un mot de passe (« POST /nom:motde?passe@hôte ») : le nom
    # « nom:motde » n'est admis ni publié (suite du masquage, 03/12/2026).
    post("nom:mdp-sentinelle-joker-evt?suite@caster.invalid/JX", "Basic " + S.b64("joker", "mdp-essai-joker"),
         "127.0.0.21")
    e = E.attendre(de_type("acces.refus", adresse=empreinte(travail, "adresse", "127.0.0.21")), depuis=n3)
    S.verifie(e is not None and e["reason_code"] == "montage_pris" and "montage" not in e,
              "E : joker, nom avec « : » : refusé, point de montage non publié (%r)" % e)
    # Nom hors de la règle du joker (minuscules ; décision du propriétaire du 03/12/2026) : refusé,
    # nom non publié.
    post("texte-inconnu-joker", "Basic " + S.b64("joker", "mdp-essai-joker"), "127.0.0.22")
    e = E.attendre(de_type("acces.refus", adresse=empreinte(travail, "adresse", "127.0.0.22")), depuis=n3)
    S.verifie(e is not None and e["reason_code"] == "montage_pris" and "montage" not in e,
              "E : joker, nom hors règle : refusé, point de montage non publié (%r)" % e)
    S.verifie(not any(b"mdp-sentinelle" in m or b"texte-inconnu" in m for m in E.tous()),
              "E : aucun événement ne porte le mot de passe ni le texte inconnu")

    # F. Quota de la blocklist (0 pour 127.0.0.9).
    n0 = E.nb()
    x = S.cnx(PORT, "127.0.0.9")
    S.lire(x, 1)
    x.close()
    e = E.attendre(de_type("acces.refus", reason_code="quota_adresse"), depuis=n0)
    S.verifie(e is not None and "role" not in e and e["adresse"] == empreinte(travail, "adresse", "127.0.0.9"),
              "F : refus quota_adresse")

    # G. Bannissement (3 échecs) puis sa fin, publiée au plus 10 s après.
    n0 = E.nb()
    for _ in range(3):
        x, _ = source1(mdp="mdp-faux", src="127.0.0.20")
        x.close()
    b = E.attendre(de_type("acces.ban"), depuis=n0)
    a20 = empreinte(travail, "adresse", "127.0.0.20")
    S.verifie(b is not None and b["adresse"] == a20 and b["duree_s"] == 2 * S.LENT and b["echecs"] == 3
              and b["source_module"] == "acces" and len(b["fin"]) == 24, "G : acces.ban (%r)" % b)
    u = E.attendre(de_type("acces.unban", adresse=a20), delai=2 + 10 + 3, depuis=n0)
    passage = time.monotonic()  # un passage de la minuterie des fins (au plus 0,05 s plus tôt)
    S.verifie(u is not None and u["reason_code"] == "fin_duree", "G : acces.unban fin_duree")

    # G2. IPv6 : le bannissement porte sur le /64 (relecture de la PR 29). A, bannie, puis B, une
    # autre adresse du même /64, bannie juste après la fin de celui de A : la fin de A est publiée
    # avant le bannissement de B (comparées par adresse, elle partait après, à la minuterie, comme
    # si le /64 avait été libre pendant le bannissement de B).
    # Rendu déterministe le 03/12/2026 : la minuterie publie les fins toutes les 10 s ; si elle
    # passait entre la fin de A et le bannissement de B, la fin de A partait avant B même avec
    # l'ancien code (environ 5 % de réussites à tort). Un témoin C (IPv4), banni juste avant A,
    # pour la même durée, finit au plus tard avec A, et seule la minuterie publie sa fin : publiée
    # APRÈS le bannissement de B, elle prouve que la minuterie n'est pas passée entre la fin de A
    # et le bannissement de B (essai probant). Sinon l'essai est refait (autre /64, autre témoin),
    # calé pour que la fin de A tombe juste après un passage de la minuterie ; 5 fois au plus, et
    # aucun essai probant est un échec.
    def echec_xff(adresse):
        x = S.cnx(PORT, "127.0.0.40")
        x.sendall(("POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nX-Forwarded-For: %s\r\n"
                   "Authorization: Basic %s\r\n\r\n" % (adresse, S.b64("base2", "mdp-faux"))).encode())
        S.lire(x, 2)
        x.close()
    probant = False
    for essai in range(5):
        # Fin de A attendue dans 2 * LENT s (plus les échecs) : calée à 1 s après un passage.
        time.sleep((1.0 - (time.monotonic() + 2 * S.LENT + 0.2 - passage)) % 10.0)
        n0 = E.nb()
        ta, tb, tc = "2001:db8:5:%d::a" % (6 + essai), "2001:db8:5:%d::b" % (6 + essai), "127.0.0.%d" % (41 + essai)
        aa, ab, ac = (empreinte(travail, "adresse", t) for t in (ta, tb, tc))
        for _ in range(3):
            echec_xff(tc)
        bc = E.attendre(de_type("acces.ban", adresse=ac), depuis=n0)
        for _ in range(3):
            echec_xff(ta)
        b = E.attendre(de_type("acces.ban", adresse=aa), depuis=n0)
        S.verifie(b is not None and bc is not None, "G2 : acces.ban de A (%s) et du témoin C (%s)" % (ta, tc))
        if b is None or bc is None:
            break
        time.sleep(b["duree_s"] + 0.3)
        for _ in range(3):
            echec_xff(tb)
        bb = E.attendre(de_type("acces.ban", adresse=ab), depuis=n0)
        S.verifie(bb is not None, "G2 : acces.ban de B, même /64, après la fin de celui de A")
        if bb is None:
            break
        ub = E.attendre(de_type("acces.unban", adresse=ab), delai=2 * bb["duree_s"] + 10 + 3, depuis=n0)
        uc = E.attendre(de_type("acces.unban", adresse=ac), delai=10 + 3, depuis=n0)
        S.verifie(ub is not None and uc is not None, "G2 : acces.unban de B et du témoin C")
        if ub is None or uc is None:
            break
        suite = [json.loads(m) for m in E.tous()[n0:]]
        cles_ = [(x["type"], x.get("adresse")) for x in suite]
        if cles_.index(("acces.unban", ac)) < cles_.index(("acces.ban", ab)):
            continue  # la minuterie est passée entre la fin de C et le bannissement de B : refait
        probant = True
        # Toutes les lignes ban/unban sauf celles du témoin C : un ban ou unban parasite fait échouer.
        ordre = [(ty, ad) for ty, ad in cles_ if ty in ("acces.ban", "acces.unban") and ad != ac]
        S.verifie(ordre == [("acces.ban", aa), ("acces.unban", aa), ("acces.ban", ab), ("acces.unban", ab)],
                  "G2 : fin de A publiée avant le bannissement de B, même /64 (%r)"
                  % [(ty, "A" if ad == aa else "B" if ad == ab else ad) for ty, ad in ordre])
        break
    S.verifie(probant, "G2 : un essai probant (minuterie pas passée entre la fin de A et le bannissement de B)")

    # H. Rechargements.
    n0 = E.nb()
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "H : rechargement")
    e = E.attendre(de_type("config.revision", reason_code="rechargement"), depuis=n0)
    S.verifie(e is not None and e["revision"] == 1 and e["montages_ajoutes"] == 0 and e["source_module"] == "config",
              "H : config.revision 1")
    S.ecrire(travail, "sourcetable.dat", SOURCETABLE3)
    S.verifie(S.recharger(travail, proc, "Added source BASE3"), "H : BASE3 ajoutée")
    e = E.attendre(de_type("config.revision", revision=2), depuis=n0)
    S.verifie(e is not None and e["montages_ajoutes"] == 1 and e["montages_retires"] == 0, "H : montages_ajoutes 1")
    S.ecrire(travail, "sourcetable.dat", "STR;illisible\n")
    S.verifie(S.recharger(travail, proc, "keeping the previous one"), "H : sourcetable illisible")
    e = E.attendre(de_type("config.revision", revision=3), depuis=n0)
    S.verifie(e is not None and e["reason_code"] == "rechargement_partiel" and e["fichiers_gardes"] == ["sourcetable"],
              "H : rechargement_partiel (%r)" % e)
    S.ecrire(travail, "sourcetable.dat", SOURCETABLE3)
    S.ecrire(travail, "caster.yaml", config() + "port_inconnu_mal_forme: [\n")
    S.verifie(S.recharger(travail, proc, "Can't parse configuration"), "H : caster.yaml illisible")
    e = E.attendre(de_type("config.revision", reason_code="rechargement_refuse"), depuis=n0)
    S.verifie(e is not None and e["revision"] == 3, "H : rechargement_refuse, révision inchangée")
    S.ecrire(travail, "caster.yaml", config("autre-nom"))
    S.verifie(S.recharger(travail, proc, "events_* keys changed: restart the caster to apply them"),
              "H : clés events_* changées : avertissement")
    e = E.attendre(de_type("config.revision", revision=4), depuis=n0)
    S.verifie(e is not None and e["caster"] == "essai", "H : nom gardé tel qu'au démarrage")

    # I. Comptes des rovers.
    S.ecrire(travail, "rover.auth", S.COMPTES)
    S.ecrire(travail, "caster.yaml", config("essai", "rover_auth_file: rover.auth\nmax_clients: 0\n"))
    S.verifie(S.recharger(travail, proc, "Reloading rover accounts"), "I : comptes des rovers")
    n0 = E.nb()
    cas = [("sans_identifiants", None, "BASE1", "127.0.0.31", None),
           ("authorization_illisible", "illisible", "BASE1", "127.0.0.32", None),
           ("mot_de_passe_faux", ("alice", "mdp-faux-rover"), "BASE1", "127.0.0.33", None),
           ("compte_desactive", ("carole", "mdp-rover-carole"), "BASE1", "127.0.0.34", "carole"),
           ("sans_droit", ("alice", "mdp-rover-alice"), "BASE2", "127.0.0.35", "alice")]
    for raison, auth, montage, src, compte in cas:
        x = S.cnx(PORT, src)
        t = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n" % montage
        if auth == "illisible":
            t += "Authorization: Basic !!!\r\n"
        elif auth is not None:
            t += "Authorization: Basic %s\r\n" % S.b64(*auth)
        x.sendall((t + "\r\n").encode())
        S.lire(x, 2)
        x.close()
        e = E.attendre(de_type("acces.refus", reason_code=raison, role="rover"), depuis=n0)
        attendu = empreinte(travail, "compte", compte) if compte else None
        S.verifie(e is not None and e.get("compte") == attendu and e["montage"] == montage,
                  "I : refus %s (%r)" % (raison, e))
    # Identifiants collés dans le chemin, refus après authentification (sans droit) : le point de
    # montage, inconnu du caster, n'est pas publié (relecture de la PR 31).
    secret = "mdp-sentinelle-uri-evt-8Rk3Vn6Zp1Xq"
    x = S.cnx(PORT, "127.0.0.38")
    x.sendall(("GET /alice:%s@caster.invalid/BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
               "Authorization: Basic %s\r\n\r\n" % (secret, S.b64("alice", "mdp-rover-alice"))).encode())
    S.lire(x, 2)
    x.close()
    e = E.attendre(lambda v: v.get("type") == "acces.refus" and v.get("reason_code") == "sans_droit"
                   and v.get("adresse") == empreinte(travail, "adresse", "127.0.0.38"), depuis=n0)
    S.verifie(e is not None and e.get("montage") is None and secret not in json.dumps(e),
              "I : identifiants dans le chemin : point de montage non publié (%r)" % e)
    # Mot de passe qui contient « ? » : le point de montage est « alice:début » (sans « @ ») ; un
    # point de montage inconnu qui contient « : » n'est pas publié (suite du masquage, 03/12/2026).
    secret2 = "mdp-sentinelle-question-evt-4Lb7Xs2Qw9Dn"
    x = S.cnx(PORT, "127.0.0.39")
    x.sendall(("GET /alice:%s?suite@caster.invalid/BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
               "Authorization: Basic %s\r\n\r\n" % (secret2, S.b64("alice", "mdp-rover-alice"))).encode())
    S.lire(x, 2)
    x.close()
    e = E.attendre(lambda v: v.get("type") == "acces.refus" and v.get("reason_code") == "sans_droit"
                   and v.get("adresse") == empreinte(travail, "adresse", "127.0.0.39"), depuis=n0)
    S.verifie(e is not None and e.get("montage") is None and secret2 not in json.dumps(e),
              "I : « ? » dans le mot de passe : point de montage non publié (%r)" % e)
    # Relecture de la PR 48 : nom connu « alice:secret » (sourcetable) demandé par une adresse à
    # « @ » : pas publié, connu ou non ; « @ » avant et après le « ? » : pas publié.
    secret3 = "mdp-sentinelle-connu-evt-2Hw9Rc5Mx7Bt"
    S.ecrire(travail, "sourcetable.dat", SOURCETABLE3 + "STR;alice:%s;Connu;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n"
             % secret3)
    S.verifie(S.recharger(travail, proc, "Added source alice:"), "I : sourcetable avec un nom « alice:secret »")
    for src, chemin, auth, raison in (("127.0.0.41", "alice:%s?suite@caster.invalid/BASE1" % secret3, None,
                                       "sans_identifiants"),
                                      ("127.0.0.42", "alice:debut@%s?suite@caster.invalid/BASE1" % secret3,
                                       ("alice", "mdp-rover-alice"), "sans_droit")):
        x = S.cnx(PORT, src)
        t = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n" % chemin
        if auth is not None:
            t += "Authorization: Basic %s\r\n" % S.b64(*auth)
        x.sendall((t + "\r\n").encode())
        S.lire(x, 2)
        x.close()
        e = E.attendre(lambda v: v.get("type") == "acces.refus" and v.get("adresse") == empreinte(travail, "adresse", src),
                       depuis=n0)
        S.verifie(e is not None and e["reason_code"] == raison and e.get("montage") is None,
                  "I : « @ » dans l'adresse (%s) : point de montage non publié (%r)" % (raison, e))
    S.ecrire(travail, "sourcetable.dat", SOURCETABLE3)
    S.verifie(S.recharger(travail, proc, "Removed source alice:"), "I : sourcetable rétablie")
    ra = rover("BASE1", auth=("alice", "mdp-rover-alice"), src="127.0.0.36")
    S.lire(ra, 2, jusqua=b"\r\n\r\n")
    c = E.attendre(de_type("rover.connect", montage="BASE1"), depuis=n0)
    S.verifie(c is not None and c.get("compte") == empreinte(travail, "compte", "alice"), "I : rover.connect avec compte")
    rb = rover("BASE1", auth=("alice", "mdp-rover-alice"), src="127.0.0.37")
    S.lire(rb, 2)
    rb.close()
    e = E.attendre(de_type("acces.refus", reason_code="plafond_sessions"), depuis=n0)
    S.verifie(e is not None and e.get("compte") == empreinte(travail, "compte", "alice"), "I : refus plafond_sessions")
    S.ecrire(travail, "rover.auth", S.COMPTES.replace("user:alice:", "user:alicia:"))
    S.verifie(S.recharger(travail, proc, "no longer allowed after reload"), "I : compte retiré")
    e = E.attendre(de_type("rover.disconnect", reason_code="plus_autorise"), depuis=n0)
    S.verifie(e is not None and e.get("compte") == empreinte(travail, "compte", "alice"), "I : plus_autorise")
    ra.close()
    S.ecrire(travail, "caster.yaml", config())
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "I : retour sans comptes")

    # J. Rover trop lent (retard) et ligne montante trop longue.
    n0 = E.nb()
    lent = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    lent.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    lent.connect(("127.0.0.1", PORT))
    lent.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    E.attendre(de_type("rover.connect", montage="BASE1"), depuis=n0)
    grosse = S.trame(1077, 1000)
    for _ in range(1500):
        try:
            with verrou:
                vive.sendall(grosse)
        except OSError:
            break
        if E.attendre(de_type("rover.disconnect", reason_code="retard"), delai=0, depuis=n0):
            break
    e = E.attendre(de_type("rover.disconnect", reason_code="retard"), depuis=n0)
    S.verifie(e is not None and e["octets_envoyes"] > 16384, "J : rover.disconnect retard (%r)" % e)
    lent.close()
    g = rover("BASE1")
    S.lire(g, 2, jusqua=b"\r\n\r\n")
    g.sendall(b"$" + b"G" * 600)
    e = E.attendre(de_type("rover.disconnect", reason_code="gga_trop_longue"), depuis=n0)
    S.verifie(e is not None, "J : rover.disconnect gga_trop_longue")
    g.close()
    garder.set()
    fil.join(5)
    vive.close()

    # J2. Point de montage virtuel (NEAR) : rover.connect au choix de la première base, avec le
    # point de montage demandé (ni la base choisie, ni la position) ; la base part : le rover
    # n'est pas coupé, il passe à la suivante (rover.bascule base_ecartee) ; sa fin : NEAR.
    n0 = E.nb()
    # La source BASE1 de J peut être encore en train de partir (valgrind) : réessayer.
    s1, d1 = source_acceptee("BASE1", "mdp-essai-un")
    s2, d2 = source_acceptee("BASE2", "mdp-essai-deux")
    S.verifie(d1 == d2 == b"ICY 200 OK\r\n\r\n", "J2 : sources acceptées")
    position = S.trame(1005, 19)
    s1.sendall(position)
    time.sleep(0.3 * S.LENT)
    r = S.cnx(PORT)
    r.sendall(("GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: %s\r\n\r\n"
               % nmea(48.86, 2.36)).encode())
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    reste = d[d.find(b"\r\n\r\n") + 4:] if b"\r\n\r\n" in d else b""
    if len(reste) < len(position):
        d2, _ = S.lire(r, 2, n=len(position) - len(reste))
        reste += d2
    S.verifie(d.startswith(b"HTTP/1.1 200 OK") and reste == position,
              "J2 : NEAR servi par BASE1 dès Ntrip-GGA, sa dernière 1005 d'abord (%r)" % reste)
    c = E.attendre(de_type("rover.connect", montage="NEAR"), depuis=n0)
    S.verifie(c is not None and c["protocole"] == "ntrip2", "J2 : rover.connect NEAR (%r)" % c)
    s1.close()
    b = E.attendre(de_type("rover.bascule", connexion=c["connexion"] if c else -1), depuis=n0)
    S.verifie(b is not None and b["reason_code"] == "base_ecartee" and b["montage"] == "NEAR",
              "J2 : rover.bascule base_ecartee (%r)" % b)
    S.verifie(S.attendre_journal(travail, "Switching virtual source from BASE1 to BASE2"), "J2 : BASE2 choisie")
    t = S.trame(1077, 30)
    s2.sendall(t)
    d3, _ = S.lire(r, 2, n=len(t))
    S.verifie(d3 == t, "J2 : flux de BASE2 reçu sans reconnexion")
    S.verifie(E.attendre(de_type("rover.disconnect", connexion=c["connexion"] if c else -1), delai=0.3,
                         depuis=n0) is None, "J2 : pas de rover.disconnect au départ de la base")
    # La base la plus proche revient (source reconnectée) : le rover, immobile, y retourne à la
    # GGA suivante, 10 s au moins après le calcul précédent (relecture de la PR 34 : il restait
    # sur la base lointaine tant qu'il ne bougeait pas de plus de 10 m).
    n1 = E.nb()
    s1b, d1b = source_acceptee("BASE1", "mdp-essai-un")
    S.verifie(d1b == b"ICY 200 OK\r\n\r\n", "J2 : BASE1 revient")
    vivantes = threading.Event()

    def nourrir():  # sources vivantes tout du long : délai de lecture court dans cet essai
        while not vivantes.is_set():
            try:
                s1b.sendall(S.trame(1077, 30))
                s2.sendall(S.trame(1077, 30))
            except OSError:
                return
            vivantes.wait(0.5)
    fil = threading.Thread(target=nourrir, daemon=True)
    fil.start()
    time.sleep(10.5)
    r.sendall((nmea(48.86, 2.36) + "\r\n").encode())
    S.verifie(S.attendre_journal(travail, "Switching virtual source from BASE2 to BASE1"),
              "J2 : retour sur BASE1, revenue, sans bouger")
    b2 = E.attendre(de_type("rover.bascule", connexion=c["connexion"] if c else -1), depuis=n1)
    S.verifie(b2 is not None and b2["reason_code"] == "base_plus_proche", "J2 : rover.bascule base_plus_proche (%r)" % b2)
    vivantes.set()
    fil.join(5)
    S.lire(r, 0.5)  # le flux reçu entre-temps : lu, pour une fin propre (« fin_lue »)
    r.close()
    f = E.attendre(de_type("rover.disconnect", connexion=c["connexion"] if c else -1), depuis=n0)
    S.verifie(f is not None and f["montage"] == "NEAR" and f["reason_code"] == "fin_lue",
              "J2 : rover.disconnect NEAR (%r)" % f)
    s2.close()
    s1b.close()
    S.verifie(not any("BASE1" in m.decode() or "BASE2" in m.decode() for m in E.tous()[n0:]
                      if json.loads(m)["type"].startswith("rover.")), "J2 : aucune base nommée pour NEAR")

    # J3. VBS : rover.connect au passage au caster VBS (point de montage demandé), puis
    # rover.bascule vbs_repli à son refus (404) ; ni base, ni position.
    n0 = E.nb()
    port_vbs = PORT_B  # libre pendant cette instance (dix ports par série, Makefile)
    S.ecrire(travail, "caster.yaml", config("essai", "vbs:\n  - host: 127.0.0.1\n    port: %d\n    vbs_min_km: 13\n"
                                            "    vbs_max_km: 60\n    vbs_mountpoint: VBS\n" % port_vbs))
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "J3 : VBS configuré")
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", port_vbs))
    v.listen(2)
    v.settimeout(5 * S.LENT)
    s2, d2 = source_acceptee("BASE2", "mdp-essai-deux")
    S.verifie(d2 == b"ICY 200 OK\r\n\r\n", "J3 : source BASE2")
    r = S.cnx(PORT)
    r.sendall(("GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: %s\r\n\r\n" % nmea(46.0, 4.84)).encode())
    S.lire(r, 2, jusqua=b"\r\n\r\n")
    try:
        u, _ = v.accept()
        S.lire(u, 2, jusqua=b"\r\n\r\n")
        c = E.attendre(de_type("rover.connect", montage="VBS"), depuis=n0)
        S.verifie(c is not None, "J3 : rover.connect VBS (%r)" % c)
        u.sendall(b"HTTP/1.1 404 Not Found\r\n\r\n")
        b = E.attendre(de_type("rover.bascule", connexion=c["connexion"] if c else -1), depuis=n0)
        S.verifie(b is not None and b["reason_code"] == "vbs_repli" and b["montage"] == "VBS",
                  "J3 : rover.bascule vbs_repli (%r)" % b)
        u.close()
    except socket.timeout:
        S.verifie(False, "J3 : connexion au caster VBS")
    r.close()
    # J3 bis (mission 51). Sortie de la fenêtre : un rover servi par le VBS s'approche de BASE2
    # (1,4 km) ; au recalcul suivant (10 s au moins après le précédent), rover.bascule vbs_sortie.
    n0 = E.nb()
    r = S.cnx(PORT)
    r.sendall(("GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: %s\r\n\r\n" % nmea(46.0, 4.84)).encode())
    S.lire(r, 2, jusqua=b"\r\n\r\n")
    u = None
    try:
        u, _ = v.accept()
        S.lire(u, 2, jusqua=b"\r\n\r\n")
        u.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
        c = E.attendre(de_type("rover.connect", montage="VBS"), depuis=n0)
        S.verifie(c is not None, "J3 bis : rover.connect VBS (%r)" % c)
        # Une GGA, une trame du VBS et une de BASE2 par seconde : ni le rover, ni la connexion VBS,
        # ni la source (source_read_timeout) ne restent muets ; la GGA près de BASE2 ne compte qu'au
        # recalcul, 10 s au moins après le précédent.
        fin = time.monotonic() + 20 * S.LENT
        b = None
        while time.monotonic() < fin and b is None:
            u.sendall(S.trame(1077, 30, 1))
            s2.sendall(S.trame(1077, 30, 2))
            r.sendall((nmea(45.77, 4.85) + "\r\n").encode())
            S.lire(r, 0.2)
            b = E.attendre(de_type("rover.bascule", connexion=c["connexion"] if c else -1), depuis=n0, delai=0.8)
        S.verifie(b is not None and b["reason_code"] == "vbs_sortie" and b["montage"] == "VBS",
                  "J3 bis : rover.bascule vbs_sortie (%r)" % b)
    except socket.timeout:
        S.verifie(False, "J3 bis : connexion au caster VBS")
    v.close()
    r.close()
    if u is not None:
        u.close()
    s2.close()
    S.ecrire(travail, "caster.yaml", config())
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "J3 : retour")

    # K. max_clients : une alerte, cas comptés.
    n0 = E.nb()
    S.ecrire(travail, "caster.yaml", config("essai", "max_clients: 1\n"))
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "K : max_clients 1")
    occupe = S.cnx(PORT)
    time.sleep(0.2)
    for _ in range(3):
        x = S.cnx(PORT)
        S.lire(x, 1)
        x.close()
    e = E.attendre(de_type("alerte", reason_code="max_clients"), depuis=n0)
    S.verifie(e is not None and e["nombre"] >= 1 and e["source_module"] == "acces", "K : alerte max_clients (%r)" % e)
    occupe.close()
    S.ecrire(travail, "caster.yaml", config())
    S.verifie(S.recharger(travail, proc, "Reloading blocklist"), "K : retour")

    # L. Lecteur perdu puis revenu : événements jetés comptés, puis prise_connectee.
    E.arreter()
    avant = S.journal(travail).count("Unregistered livesource BASE1")
    s, _ = source1()
    s.close()
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Unregistered livesource BASE1") <= avant:
        time.sleep(0.05)
    S.verifie(S.attendre_journal(travail, "(Broken pipe)") or S.attendre_journal(travail, "(Connection reset"),
              "L : perte de la prise dite")
    n0 = E.nb()
    E.reprendre()
    e = E.attendre(de_type("config.revision", reason_code="prise_connectee"), depuis=n0)
    S.verifie(e is not None and e["jetes"] >= 2, "L : prise_connectee, jetes ≥ 2 (%r)" % e)


def instance(binaire, lanceur, nom, preparer, jouer_, secrets=()):
    travail = tempfile.mkdtemp(prefix="cev-", dir="/tmp")
    os.mkdir(os.path.join(travail, "evt"), 0o700)
    try:
        preparer(travail)
        proc = S.lancer(binaire, lanceur, travail, [], PORT)
        S.verifie(proc.poll() is None, "%s : démarrage du caster" % nom)
        if proc.poll() is None:
            try:
                jouer_(travail, proc)
            finally:
                if proc.poll() is None:
                    proc.send_signal(signal.SIGTERM)
                try:
                    code = proc.wait(60 * S.LENT)
                except Exception:
                    proc.kill()
                    code = proc.wait()
                S.verifie(code == 0, "%s : arrêt, code %s (attendu 0)" % (nom, code))
        proc.sortie.close()
        j = S.journal(travail) + S.journal(travail, "access.log") + S.journal(travail, "sortie.txt")
        for s in secrets:
            S.verifie(s not in j, "%s : « %s » absent des journaux" % (nom, s))
        k = os.path.join(travail, "cles")
        if os.path.exists(k):
            t = open(k).read().split()
            for c in t[2:]:
                S.verifie(c not in j, "%s : clé absente des journaux" % nom)
        if S.echecs:
            print("---- journaux (%s) ----\n%s" % (nom, j))
    finally:
        shutil.rmtree(travail, ignore_errors=True)


def fichiers_base(travail, yaml, cles_texte=None, mode=0o600):
    for nom, texte in (("caster.yaml", yaml), ("sourcetable.dat", S.SOURCETABLE), ("source.auth", S.AUTH),
                       ("blocklist", BLOCKLIST)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    if cles_texte is not None:
        k = os.path.join(travail, "cles")
        with open(k, "w") as f:
            f.write(cles_texte)
        os.chmod(k, mode)


CLES_FACTICES = "caster-evt-1 %s " + "11" * 32 + " " + "22" * 32 + "\n"


def jouer_cle_refusee(travail, proc):
    S.verifie(S.attendre_journal(travail, "Events: key file refused (droits trop larges"), "clé refusée : ERR")
    d, _ = S.requete("GET / HTTP/1.0\r\n\r\n", PORT)
    S.verifie(S.tete(d) == "HTTP/1.1 200 OK", "clé refusée : le caster sert quand même")
    S.verifie(not os.path.exists(os.path.join(travail, "evt", "prise")) and
              "Events: connected" not in S.journal(travail), "clé refusée : module éteint")
    S.verifie(open(os.path.join(travail, "cles")).read() == CLES_FACTICES % "20261201", "clé refusée : fichier intact")


def preparer_perimee(travail):
    fichiers_base(travail, config(), CLES_FACTICES % "20200101")
    preparer_perimee.ecouteur = Ecouteur(os.path.join(travail, "evt", "prise"))


def jouer_perimee(travail, proc):
    E = preparer_perimee.ecouteur
    try:
        S.verifie(S.attendre_journal(travail, "Events: key changed"), "clé périmée : changée au démarrage")
        e = E.attendre(de_type("alerte", reason_code="cle_changee"))
        date, _, kq = cles(travail)
        S.verifie(e is not None and e["cle"] == date and date != "20200101" and e["source_module"] == "evt",
                  "clé périmée : alerte cle_changee avec la nouvelle clé (%r)" % e)
        p = E.attendre(de_type("config.revision"))
        S.verifie(p is not None and p["cle"] == "20200101" and p["seq"] < e["seq"],
                  "clé périmée : prise_connectee d'abord, avec l'ancienne clé")
        st = os.stat(os.path.join(travail, "cles"))
        S.verifie(stat.S_IMODE(st.st_mode) == 0o600, "clé périmée : nouveau fichier 0600")
        S.verifie("1111111111" not in open(os.path.join(travail, "cles")).read(), "clé périmée : ancienne clé effacée")
    finally:
        E.arreter()
        date, _, kq = cles(travail)
        verifier_messages("clé périmée", E.tous(), {date: kq, "20200101": bytes([0x22]) * 32})


def jouer_eteint(travail, proc):
    d, _ = S.requete("GET / HTTP/1.0\r\n\r\n", PORT)
    S.verifie(S.tete(d) == "HTTP/1.1 200 OK", "éteint : le caster sert")
    s, d = source1()
    s.close()
    S.verifie(S.attendre_journal(travail, "Unregistered livesource BASE1"), "éteint : source")
    S.verifie("Events" not in S.journal(travail) and "events_" not in S.journal(travail),
              "éteint : aucune ligne de journal des événements")
    S.verifie(not os.path.exists(os.path.join(travail, "cles")) and os.listdir(os.path.join(travail, "evt")) == [],
              "éteint : ni fichier des clés, ni prise")


def nmea(lat, lon):
    """Phrase GGA (qualité 4 : RTK fixe) avec sa somme de contrôle."""
    def dm(v, chiffres):
        a = abs(v)
        d = int(a)
        return "%0*d%07.4f" % (chiffres, d, (a - d) * 60)
    corps = "GPGGA,120000.00,%s,%s,%s,%s,4,12,0.8,100.0,M,47.0,M,1.0,0001" % (
        dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3), "E" if lon >= 0 else "W")
    somme = 0
    for o in corps.encode():
        somme ^= o
    return "$%s*%02X" % (corps, somme)


def periode_totaux():
    return 10 if S.LENT == 1 else 60


def attendre_periode():
    """Attend le début d'une période (alignées sur l'heure UTC), plus une marge : le caster ne
    compte pas les GGA d'une période tant que sa minuterie n'a pas fini la précédente (au plus 1 s,
    davantage sous valgrind). Rend (durée, début)."""
    p = periode_totaux()
    marge = 1.5 * S.LENT ** 0.5
    while not marge <= time.time() % p < marge + 1:
        time.sleep(0.05)
    return p, int(time.time() // p * p)


def totaux_recus(E, n0, p, attendus):
    """rovers.totaux reçus depuis n0, après la fin de la période (au plus p + 15 s)."""
    tot = []
    fin = time.monotonic() + p + 15 * S.LENT
    while time.monotonic() < fin and len(tot) < attendus:
        tot = [json.loads(m) for m in E.tous()[n0:] if json.loads(m)["type"] == "rovers.totaux"]
        time.sleep(0.1)
    time.sleep(2 * S.LENT)
    return [json.loads(m) for m in E.tous() if json.loads(m)["type"] == "rovers.totaux"]


def jouer_totaux(travail, proc):
    """rovers.totaux (contrat § 4.7) : 5 + 2 rovers dans deux petites cases d'une même mère →
    la mère seule (7) ; 6 rovers dans une case seule → la case (6) ; 3 rovers → rien."""
    E = jouer_totaux.ecouteur
    try:
        S.verifie(E.attendre(de_type("config.revision")) is not None, "totaux : prise connectée")
        p, debut = attendre_periode()
        # Chaque rover a son adresse (127.0.0.x, boucle locale). Puis, dans la case de 6 et dans
        # celle de 3, chaque rover se reconnecte une fois de la même adresse : toujours 6 et 3
        # (compté par adresse, pas par connexion), donc rien publié pour les 3 (et pas « 6 »).
        groupes = [((48.855, 2.355), range(100, 105)), ((48.865, 2.355), range(105, 107)),
                   ((48.855, 2.455), range(107, 113)), ((45.005, 4.805), range(113, 116)),
                   ((48.855, 2.455), range(107, 113)), ((45.005, 4.805), range(113, 116))]
        rovers = []
        for (lat, lon), adresses in groupes:
            for x in adresses:
                r = rover("NEAR", src="127.0.0.%d" % x)
                S.lire(r, 2, jusqua=b"\r\n\r\n")
                r.sendall((nmea(lat, lon) + "\r\n").encode())
                rovers.append(r)
        # Un rover qui envoie plusieurs GGA dans la même case ne compte qu'une fois.
        rovers[0].sendall(((nmea(48.855, 2.355) + "\r\n") * 3).encode())
        S.verifie(time.time() < debut + p, "totaux : GGA envoyées dans une seule période")
        tot = totaux_recus(E, E.nb(), p, 2)
        vus = sorted((e["resolution"], e["lat"], e["lon"], e["nombre"]) for e in tot)
        S.verifie(vus == [(1, "48.8", "2.3", 7), (2, "48.85", "2.45", 6)],
                  "totaux : mère seule (7), case seule (6), rien sous 5 (%r)" % vus)
        attendu = time.strftime("%Y-%m-%dT%H:%M:%S.000Z", time.gmtime(debut))
        S.verifie(all(e["periode"] == attendu and e["source_module"] == "evt" and e["reason_code"] == "totaux_periode"
                      and "adresse" not in e and "compte" not in e and "connexion" not in e for e in tot),
                  "totaux : période %s, aucune donnée de rover (%r)" % (attendu, tot))
        for r in rovers:
            r.close()
    finally:
        E.arreter()
        date, _, kq = cles(travail)
        verifier_messages("totaux", E.tous(), {date: kq})


def preparer_totaux(travail):
    # Clé réservée aux binaires d'essai (CASTER_ESSAIS) : une période courte, pas une heure.
    fichiers_base(travail, config("essai", "essai_events_totals_period: %d\n" % periode_totaux()))
    jouer_totaux.ecouteur = Ecouteur(os.path.join(travail, "evt", "prise"))


def jouer_attaque(travail, proc):
    """Relecture B1 : un compte (mallory), cinq adresses, des GGA sur les 100 petites cases de la
    case de 0,1° (48.8, 2.3), pour que chacune atteigne 5 et que « nombre − 5 » révèle les vrais
    rovers. Mallory ne compte qu'une fois, dans la case de sa dernière GGA (48.81, 2.31), où sont
    aussi 4 vrais rovers (comptes r1 à r4) : une seule case publiée, 5."""
    E = jouer_attaque.ecouteur
    try:
        S.verifie(E.attendre(de_type("config.revision")) is not None, "attaque : prise connectée")
        p, debut = attendre_periode()
        rovers = []
        for k in range(4):
            r = rover("NEAR", auth=("r%d" % (k + 1), "mdp-rover-alice"), src="127.0.0.%d" % (140 + k))
            S.lire(r, 2, jusqua=b"\r\n\r\n")
            r.sendall((nmea(48.815, 2.315) + "\r\n").encode())
            rovers.append(r)
        balayage = "".join(nmea(48.8 + i / 100 + 0.005, 2.3 + j / 100 + 0.005) + "\r\n"
                           for i in range(10) for j in range(10) if (i, j) != (1, 1))
        for k in range(5):
            r = rover("NEAR", auth=("mallory", "mdp-rover-alice"), src="127.0.0.%d" % (150 + k))
            S.lire(r, 2, jusqua=b"\r\n\r\n")
            r.sendall((balayage + nmea(48.815, 2.315) + "\r\n").encode())
            rovers.append(r)
        S.verifie(time.time() < debut + p, "attaque : GGA envoyées dans une seule période")
        tot = totaux_recus(E, E.nb(), p, 1)
        vus = sorted((e["resolution"], e["lat"], e["lon"], e["nombre"]) for e in tot)
        S.verifie(vus == [(2, "48.81", "2.31", 5)], "attaque : une seule case, 4 vrais rovers + mallory (%r)" % vus)
        for r in rovers:
            r.close()
    finally:
        E.arreter()
        date, _, kq = cles(travail)
        verifier_messages("attaque", E.tous(), {date: kq})


def preparer_attaque(travail):
    fichiers_base(travail, config("essai", "essai_events_totals_period: %d\nrover_auth_file: rover.auth\n"
                                  % periode_totaux()))
    S.ecrire(travail, "rover.auth", "".join("user:%s:%s:-1:*\n" % (n, S.H_ALICE)
                                            for n in ("r1", "r2", "r3", "r4", "mallory")))
    jouer_attaque.ecouteur = Ecouteur(os.path.join(travail, "evt", "prise"))


def preparer_tls(travail):
    chaine, cle = S.certificat("essai-evt.invalid")
    os.mkdir(os.path.join(travail, "tls"))
    for nom, texte in (("tls/chaine.pem", chaine), ("tls/cle.pem", cle)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    fichiers_base(travail, config("essai", "") .replace(
        "listen:\n", "listen:\n  - port: %d\n    ip: 127.0.0.1\n    tls: true\n"
        "    tls_full_certificate_chain: tls/chaine.pem\n    tls_private_key: tls/cle.pem\n" % PORT_B, 1))
    jouer_tls.ecouteur = Ecouteur(os.path.join(travail, "evt", "prise"))


def jouer_tls(travail, proc):
    """Poignée de main TLS ratée : alerte « tls_poignee » (une par seconde au plus, `nombre`
    cumulé) ; une sonde TCP sans un octet n'en est pas une."""
    E = jouer_tls.ecouteur
    try:
        S.verifie(E.attendre(de_type("config.revision")) is not None, "tls : prise connectée")
        S.cnx(PORT_B).close()  # sonde
        time.sleep(0.3 * S.LENT)
        S.verifie(E.attendre(de_type("alerte", reason_code="tls_poignee"), delai=0.5) is None,
                  "tls : sonde TCP : pas d'alerte")
        for _ in range(3):  # client en clair sur l'écoute TLS, trois fois dans la même seconde
            d, _ = S.requete("GET / HTTP/1.0\r\n\r\n", PORT_B)
            S.verifie(b"HTTP/1." not in d, "tls : client en clair : pas de réponse HTTP")
        e = E.attendre(de_type("alerte", reason_code="tls_poignee"))
        S.verifie(e is not None and e["source_module"] == "ntrip" and e["nombre"] >= 1,
                  "tls : alerte tls_poignee (%r)" % e)
        S.verifie(S.attendre_journal(travail, "TLS handshake failed: http request"), "tls : journal")
        time.sleep(1.2)
        d, _ = S.requete("GET / HTTP/1.0\r\n\r\n", PORT_B)  # seconde suivante : le reste cumulé
        fin = time.monotonic() + 5 * S.LENT
        total = 0
        while time.monotonic() < fin:
            total = sum(json.loads(m)["nombre"] for m in E.tous()
                        if json.loads(m)["type"] == "alerte" and json.loads(m)["reason_code"] == "tls_poignee")
            if total >= 4:
                break
            time.sleep(0.1)
        S.verifie(total == 4, "tls : quatre poignées ratées comptées dans les alertes (%d)" % total)
    finally:
        E.arreter()
        date, _, kq = cles(travail)
        verifier_messages("tls", E.tous(), {date: kq})


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    instance(binaire, lanceur, "événements", lambda t: fichiers_base(t, config()), scenarios,
             secrets=["mdp-essai-un", "mdp-essai-deux", "mdp-rover-alice", "mdp-rover-carole", "mdp-faux"])
    instance(binaire, lanceur, "clé refusée", lambda t: fichiers_base(t, config(), CLES_FACTICES % "20261201", 0o644),
             jouer_cle_refusee)
    instance(binaire, lanceur, "clé périmée", preparer_perimee, jouer_perimee)
    instance(binaire, lanceur, "totaux", preparer_totaux, jouer_totaux)
    instance(binaire, lanceur, "attaque des totaux", preparer_attaque, jouer_attaque, secrets=["mdp-rover-alice"])
    eteint = "\n".join(l for l in config().splitlines() if not l.startswith("events_")) + "\n"
    instance(binaire, lanceur, "éteint", lambda t: fichiers_base(t, eteint), jouer_eteint)
    instance(binaire, lanceur, "tls", preparer_tls, jouer_tls, secrets=["PRIVATE KEY"])
    print("evenements : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
