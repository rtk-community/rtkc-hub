#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : proxy amont (relais, clé `relay` ; ancienne clé `proxy`)
(tests/preuves/CRITERES.md § 2).

    python3 -I tests/preuves/proxy.py BINAIRE [LANCEUR…]

L'amont est un faux caster tenu par l'essai sur 127.0.0.1 : PORT + 1 (NTRIP 2, chunked),
PORT + 2 (NTRIP 1), PORT + 3 (amont de l'ancienne clé `proxy`, qui ne doit rien recevoir).
"""
import importlib.util
import os
import queue
import random
import threading
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
P_AMONT2, P_AMONT1, P_ANCIEN = PORT + 1, PORT + 2, PORT + 3
UTILISATEUR, MDP = "relais-preuve", "mdp-factice-relais-9Zk2Vt7"
BASE = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
idle_max_delay: 60
ban_failures: 0
""" % PORT
RELAIS = """relay:
  - host: 127.0.0.1
    port: %d
    mountpoint: AMONT2
    local_mountpoint: LOCAL2
    credentials_file: relais.id
    ntrip_version: 2
    retry_delay_min: 1
    retry_delay_max: 4
    silence_timeout: 2
  - host: 127.0.0.1
    port: %d
    mountpoint: AMONT1
    local_mountpoint: LOCAL1
    credentials_file: relais.id
    ntrip_version: 1
    retry_delay_min: 1
    retry_delay_max: 4
    silence_timeout: 60
""" % (P_AMONT2, P_AMONT1)
ANCIEN = """proxy:
  - host: 127.0.0.1
    port: %d
    table_refresh_delay: 1
""" % P_ANCIEN
SOURCETABLE = (K.SOURCETABLE + "STR;LOCAL1;Relais 1;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n"
               "STR;LOCAL2;Relais 2;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n")
OK2 = b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n"
ATTENTES = (1, 2, 4, 4)   # retry_delay_min doublé à chaque échec, plafonné à retry_delay_max


def lire_requete(s):
    d, _ = K.lire(s, 3, jusqua=b"\r\n\r\n")
    return d.decode("latin-1")


def refuser(e, instants, premiere, suivante):
    """Fil de l'amont NTRIP 2 : répond 401 aux quatre premiers essais (instants notés), puis
    confie le cinquième à l'essai."""
    for k in range(len(ATTENTES) + 1):
        s, t = K.accepter(e, 20)
        instants.append(t)
        if s is None:
            return
        r = lire_requete(s)
        if k == 0:
            premiere.append(r)
        if k < len(ATTENTES):
            s.sendall(b"HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n")
            s.close()
        else:
            suivante.put(s)


def morceaux(flux, alea):
    """Découpe en morceaux chunked de 1 à 4 000 octets, coupés n'importe où."""
    p, sortie = 0, []
    while p < len(flux):
        n = min(len(flux) - p, alea.choice((1, 2, 3, 7, 50, 300, 1024, 4000, alea.randint(1, 4000))))
        sortie.append(b"%x\r\n" % n + flux[p:p + n] + b"\r\n")
        p += n
    return sortie


def rover_servi(montage, delai):
    """Rover NTRIP 1 réessayé jusqu'à être servi ; rend (prise, en-tête, déjà lu) ou None."""
    fin = time.monotonic() + delai * K.LENT
    while True:
        r, entete, deja = K.rover(PORT, montage)
        if K.servi(entete):
            return r, entete, deja
        r.close()
        if time.monotonic() > fin:
            return None
        time.sleep(0.1)


def jouer(c, e2, e1, instants, premiere, suivante):
    # P2, P4 : amont NTRIP 1.
    a1, _ = K.accepter(e1, 10)
    verifie("P2", a1 is not None, "amont NTRIP 1 : aucune connexion du caster en 10 s")
    if a1 is not None:
        r = lire_requete(a1)
        verifie("P2", r.startswith("GET /AMONT1 HTTP/1.0\r\n"), "amont NTRIP 1 : ligne de requête %r" % r.split("\r\n")[0])
        verifie("P2", "ntrip-version" not in r.lower(), "amont NTRIP 1 : en-tête Ntrip-Version envoyé")
        a1.sendall(b"ICY 200 OK\r\n\r\n")
        v = rover_servi("LOCAL1", 5)
        verifie("P4", v is not None, "rover LOCAL1 pas servi 5 s après la réponse de l'amont")
        if v is not None:
            flux = K.envoyer_trames(a1, K.jeu_de_trames(300, 21))
            K.identique("P4", K.recevoir_flux(v[0], flux, v[2]), flux, "rover LOCAL1 (amont NTRIP 1)")
            v[0].close()

    # P5 : pendant les refus 401, pas de base locale.
    r, entete, _ = K.rover(PORT, "LOCAL2")
    verifie("P5", not K.servi(entete) and not entete.startswith(b"ICY 200"),
            "rover LOCAL2 servi alors que l'amont répond 401 (%r)" % entete[:20])
    r.close()
    a2 = None
    try:
        a2 = suivante.get(timeout=25 * K.LENT)
    except queue.Empty:
        pass
    verifie("P5", len(instants) == 5 and None not in instants, "amont NTRIP 2 : %d essais reçus (5 attendus)" % len([t for t in instants if t]))
    if len(instants) == 5 and None not in instants:
        for k, attendu in enumerate(ATTENTES):
            ecart = instants[k + 1] - instants[k]
            verifie("P5", attendu - 0.3 <= ecart <= (attendu + 1.5) * K.LENT,
                    "essai %d → %d : %.2f s (attente de %d s : entre %.1f et %.1f s)" % (k + 1, k + 2, ecart, attendu, attendu - 0.3, attendu + 1.5))
    # P1 : requête NTRIP 2 reçue par l'amont.
    r = premiere[0] if premiere else ""
    verifie("P1", r.startswith("GET /AMONT2 HTTP/1.1\r\n"), "amont NTRIP 2 : ligne de requête %r" % r.split("\r\n")[0])
    verifie("P1", "\r\nNtrip-Version: Ntrip/2.0\r\n" in r, "amont NTRIP 2 : en-tête Ntrip-Version absent ou autre")
    verifie("P1", "\r\nAuthorization: Basic %s\r\n" % K.b64(UTILISATEUR, MDP) in r, "amont NTRIP 2 : Authorization ≠ identifiants du fichier")
    if a2 is None:
        return

    # P3 : flux chunked aux morceaux irréguliers.
    a2.sendall(OK2)
    v = rover_servi("LOCAL2", 5)
    verifie("P3", v is not None, "rover LOCAL2 pas servi 5 s après la réponse 200 de l'amont")
    if v is None:
        return
    alea = random.Random(22)
    flux = b"".join(K.jeu_de_trames(300, 22))
    for m in morceaux(flux, alea):
        a2.sendall(m)
        time.sleep(0.002)
    # P7 : amont muet, silence_timeout: 2. La durée court du dernier octet envoyé : la fermeture
    # par le caster est attendue d'abord (le flux du rover reste dans sa prise, lu ensuite).
    dernier = time.monotonic()
    _, e = K.lire(a2, 8)
    duree = time.monotonic() - dernier
    verifie("P7", e == "EOF" and 1.5 <= duree <= 6 * K.LENT, "amont muet : %s après %.1f s (coupure entre 1,5 et 6 s attendue)" % (e, duree))
    a2.close()
    recu, e = K.lire(v[0], 10, n=len(flux) + 1)
    K.identique("P3", v[2] + recu, flux, "rover LOCAL2 (amont NTRIP 2, chunked)")
    verifie("P7", e == "EOF", "amont muet : le rover local n'est pas coupé (%s)" % e)
    v[0].close()

    # P6 : l'amont revient, puis coupe : rover coupé en 3 s ; il revient encore : nouveau rover servi.
    a3, _ = K.accepter(e2, 4 + 3)
    verifie("P6", a3 is not None, "après le silence : pas de nouvel essai en 7 s")
    if a3 is None:
        return
    lire_requete(a3)
    a3.sendall(OK2)
    v = rover_servi("LOCAL2", 5)
    verifie("P6", v is not None, "rover LOCAL2 pas servi à la reprise")
    a3.sendall(b"".join(morceaux(K.trame(b"\x3e\xd0\x00\x01"), alea)))
    coupe = time.monotonic()
    a3.close()
    if v is not None:
        _, e = K.lire(v[0], 3)
        verifie("P6", e == "EOF" and time.monotonic() - coupe <= 3 * K.LENT, "amont coupé : rover local %s après %.1f s (coupé en 3 s attendu)"
                % (e, time.monotonic() - coupe))
        v[0].close()
    a4, _ = K.accepter(e2, 4 + 3)
    verifie("P6", a4 is not None, "amont coupé : pas de nouvel essai en 7 s")
    if a4 is None:
        return
    lire_requete(a4)
    a4.sendall(OK2)
    v = rover_servi("LOCAL2", 5)
    reprise = time.monotonic() - coupe
    verifie("P6", v is not None and reprise <= (4 + 3) * K.LENT,
            "amont revenu : rover LOCAL2 %s %.1f s après la coupure (servi en retry_delay_max + 3 = 7 s au plus)"
            % ("servi" if v is not None else "pas servi", reprise))
    if v is not None:
        flux = b"".join(K.jeu_de_trames(20, 23))
        a4.sendall(b"".join(morceaux(flux, alea)))
        K.identique("P6", K.recevoir_flux(v[0], flux, v[2]), flux, "rover LOCAL2 après la reprise")
        v[0].close()
    a4.close()
    if a1 is not None:
        a1.close()


def principal():
    binaire, lanceur = K.arguments()
    secrets = [MDP, K.b64(UTILISATEUR, MDP)]
    fichiers = {"caster.yaml": BASE + RELAIS, "sourcetable.dat": SOURCETABLE, "source.auth": K.AUTH,
                "relais.id": ("%s:%s\n" % (UTILISATEUR, MDP), 0o600)}
    e2, e1 = K.ecoute(P_AMONT2), K.ecoute(P_AMONT1)
    instants, premiere, suivante = [], [], queue.Queue()
    fil = threading.Thread(target=refuser, args=(e2, instants, premiere, suivante), daemon=True)
    fil.start()
    try:
        with K.Caster("proxy", binaire, lanceur, fichiers, PORT, secrets=secrets, critere_secrets="P11") as c:
            if c.proc.poll() is None:
                K.proteger("P1", jouer, c, e2, e1, instants, premiere, suivante)
    finally:
        e2.close()
        e1.close()
    fil.join(5)

    # P8 : fichier d'identifiants lisible par d'autres.
    K.refus_de_demarrer("P8", "proxy-droits", binaire, lanceur,
                        dict(fichiers, **{"relais.id": ("%s:%s\n" % (UTILISATEUR, MDP), 0o644)}), PORT,
                        "fichier d'identifiants en 0644", secrets, "P11")
    # P9 : boucle écrite en clair.
    boucle = RELAIS.replace("port: %d\n    mountpoint: AMONT2" % P_AMONT2, "port: %d\n    mountpoint: AMONT2" % PORT)
    K.refus_de_demarrer("P9", "proxy-boucle", binaire, lanceur, dict(fichiers, **{"caster.yaml": BASE + boucle}), PORT,
                        "relais vers une écoute de ce caster")
    # P10 : ancienne clé `proxy`, lue sans effet.
    ancien = K.ecoute(P_ANCIEN)
    try:
        with K.Caster("proxy-ancien", binaire, lanceur, {"caster.yaml": BASE + ANCIEN, "sourcetable.dat": SOURCETABLE,
                                                         "source.auth": K.AUTH}, PORT) as c:
            if c.proc.poll() is None:
                s, _ = K.accepter(ancien, 4)
                verifie("P10", s is None, "ancienne clé « proxy » : le caster s'est connecté à l'amont nommé")
                if s is not None:
                    s.close()
                d, _ = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", PORT)
                verifie("P10", K.tete(d) == "SOURCETABLE 200 OK", "ancienne clé « proxy » : sourcetable %r" % K.tete(d))
            else:
                verifie("P10", False, "ancienne clé « proxy » : le caster ne démarre pas")
    finally:
        ancien.close()
    K.bilan("proxy")


if __name__ == "__main__":
    principal()
