#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : synchronisation de nœuds (tests/preuves/CRITERES.md § 3).

    python3 -I tests/preuves/synchro.py BINAIRE [LANCEUR…]

La synchronisation n'est pas écrite : cette preuve montre seulement que son absence est nette
(clés signalées, aucune connexion vers le pair, route `sync` fermée, rien d'appliqué).
"""
import importlib.util
import json
import os
import re

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
P_PAIR = PORT + 1
JETON_SYNC = "jeton-factice-sync-4Hq8Zt2Lw6Np"
JETON_NOEUD = "jeton-factice-noeud-7Kx3Vd9Rb5Wm"
MDP_ADMIN = "mdp-factice-admin-synchro-2Yc6"
CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
ban_failures: 0
node:
  - host: 127.0.0.1
    port: %d
    authorization: '%s'
    tls: false
    retry_delay: 1
syncer_auth: '%s'
""" % (PORT, P_PAIR, JETON_NOEUD, JETON_SYNC)
AUTH = K.AUTH + "chef:surveillant:%s\n" % MDP_ADMIN
# Ce qu'un pair pourrait envoyer : une sourcetable qui nomme un point de montage de plus.
CORPS = json.dumps({"type": "sourcetable", "hostname": "pair.invalid", "port": 2101, "mountpoints": {
    "INJECTE": {"str": "STR;INJECTE;Pair;RTCM 3.3;;2;GPS;E;FRA;44;1;0;0;E;none;B;N;0;"}}})


def statut(d):
    m = re.match(rb"HTTP/1\.[01] (\d{3})", d)
    return int(m.group(1)) if m else None


def table(d):
    """Lignes de la sourcetable servie (sans les en-têtes, dont la date change)."""
    return d.partition(b"\r\n\r\n")[2]


def poster(entetes="", corps=CORPS, chemin="/adm/api/v1/sync"):
    d, _ = K.requete(("POST %s HTTP/1.1\r\nHost: essai\r\nContent-Type: application/json\r\n%sContent-Length: %d\r\n\r\n%s"
                      % (chemin, entetes, len(corps), corps)), PORT)
    return d


def jouer(c, pair):
    # S1 : le caster démarre et sert (une source vivante : sa ligne est dans la sourcetable) ;
    # chaque clé est signalée.
    source, d = K.source2(PORT, "BASE1", "base1", K.MDP_BASE1)
    verifie("S1", K.tete(d) == "HTTP/1.1 200 OK", "source BASE1 : %r" % K.tete(d))
    avant, _ = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", PORT)
    verifie("S1", K.tete(avant) == "SOURCETABLE 200 OK" and b"STR;BASE1;" in avant, "sourcetable : %r" % K.tete(avant))
    ecrit = c.tout_ecrit()
    for cle in ("node", "syncer_auth"):
        lignes = [x for x in ecrit.splitlines() if re.search(r"\b%s\b" % cle, x) and re.search("avertissement|warning", x, re.I)]
        verifie("S1", len(lignes) >= 1, "aucun avertissement ne nomme la clé « %s »" % cle)

    # S3 : la route sync répond 401, quel que soit le jeton.
    cas = (("sans jeton", "", CORPS),
           ("jeton en Bearer", "Authorization: Bearer %s\r\n" % JETON_SYNC, CORPS),
           ("jeton en Basic", "Authorization: Basic %s\r\n" % K.b64("sync", JETON_SYNC), CORPS),
           ("jeton dans le corps", "", json.dumps({"authorization": JETON_SYNC, "table": json.loads(CORPS)})),
           ("faux jeton", "Authorization: Bearer jeton-factice-faux\r\n", CORPS))
    for nom, entetes, corps in cas:
        d = poster(entetes, corps)
        verifie("S3", statut(d) == 401, "POST …/sync, %s : %r (401 attendu)" % (nom, K.tete(d)))

    # S4 : rien n'est appliqué.
    d, _ = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", PORT)
    verifie("S4", b"INJECTE" not in d, "le point de montage du corps de …/sync est dans la sourcetable")
    verifie("S4", table(d) == table(avant) and b"STR;BASE1;" in d, "la sourcetable a changé après les POST …/sync")

    # S5 : aucun nœud.
    d, _ = K.requete("GET /adm/api/v1/nodes?user=surveillant&password=%s HTTP/1.1\r\nHost: essai\r\n\r\n" % MDP_ADMIN, PORT)
    corps = d.partition(b"\r\n\r\n")[2].strip()
    verifie("S5", statut(d) == 200 and corps == b"{ }", "GET …/nodes : %r, corps %r (« { } » attendu)" % (K.tete(d), corps[:60]))

    # S2 : aucune connexion vers le pair (5 s depuis le démarrage, au moins).
    s, _ = K.accepter(pair, 5)
    verifie("S2", s is None, "le caster s'est connecté au pair de « node »")
    if s is not None:
        s.close()
    source.close()


def principal():
    binaire, lanceur = K.arguments()
    fichiers = {"caster.yaml": CONFIG, "sourcetable.dat": K.SOURCETABLE, "source.auth": AUTH}
    pair = K.ecoute(P_PAIR)
    try:
        with K.Caster("synchro", binaire, lanceur, fichiers, PORT, secrets=[JETON_SYNC, JETON_NOEUD, MDP_ADMIN, K.MDP_BASE1],
                      critere_secrets="S6") as c:
            if c.proc.poll() is None:
                K.proteger("S1", jouer, c, pair)
    finally:
        pair.close()
    K.bilan("synchro")


if __name__ == "__main__":
    principal()
