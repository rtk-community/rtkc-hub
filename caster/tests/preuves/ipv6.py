#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : IPv6, par de vraies prises sur ::1 (tests/preuves/CRITERES.md § 7).

    python3 -I tests/preuves/ipv6.py BINAIRE [LANCEUR…]

Sans IPv6 sur la machine : « NON JOUÉ », code 77 (admis en local seulement) ; en CI (variable
CI), la même absence est un échec. Écoutes : PORT (::1), PORT + 1 (::0), PORT + 2 (127.0.0.1),
PORT + 3 (::1, TLS) ; faux amont de l'essai sur [::1]:PORT + 4.
"""
import importlib.util
import json
import os
import select
import signal
import socket
import ssl
import sys
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
P_UN, P_TOUTES, P_V4, P_TLS, P_AMONT = PORT, PORT + 1, PORT + 2, PORT + 3, PORT + 4
V6 = "::1"
ECOUTES = """listen:
  - port: %d
    ip: "::1"
  - port: %d
    ip: 127.0.0.1
""" % (P_UN, P_V4)
COMMUN = """source_auth_file: source.auth
sourcetable_file: sourcetable.dat
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
source_read_timeout: 60
idle_max_delay: 60
ban_failures: 0
"""
COMPLET = ECOUTES + """  - port: %d
    ip: "::0"
  - port: %d
    ip: "::1"
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
""" % (P_TOUTES, P_TLS) + COMMUN + """events_gelf: "[::1]:%d"
events_key_file: cles
events_name: preuve-ipv6
relay:
  - host: "::1"
    port: %d
    mountpoint: AMONT6
    local_mountpoint: LOCAL6
    ntrip_version: 1
    retry_delay_min: 1
    retry_delay_max: 2
"""
SOURCETABLE = K.SOURCETABLE + "STR;LOCAL6;Relais IPv6;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n"
TABLE1 = b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n"
TABLE2 = b"GET / HTTP/1.1\r\nHost: essai\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP preuve\r\n\r\n"


def ipv6_present():
    try:
        s = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
    except OSError:
        return False
    try:
        s.bind((V6, 0))
        return True
    except OSError:
        return False
    finally:
        s.close()


def tenue(port):
    """Connexion IPv6 ouverte et tenue ; rend (prise, état) : « TENUE », « REFUS » (fermée sans un
    octet) ou « AUTRE »."""
    try:
        s = K.cnx(port, hote=V6)
    except OSError:
        return None, "AUTRE"
    d, e = K.lire(s, 0.6)
    return s, "TENUE" if (e == "DÉLAI" and d == b"") else "REFUS" if (e == "EOF" and d == b"") else "AUTRE"


def repond(s):
    """Envoie la demande sur une connexion tenue : vrai si la sourcetable y est reçue."""
    try:
        s.sendall(TABLE2)
    except OSError:
        return False
    d, _ = K.lire(s, 3, jusqua=b"ENDSOURCETABLE")
    return K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d


def jouer(c, udp, amont, chaine):
    # I1 : sourcetable par ::1, NTRIP 1 et 2.
    d, _ = K.requete(TABLE1, P_UN, hote=V6)
    verifie("I1", K.tete(d) == "SOURCETABLE 200 OK" and b"ENDSOURCETABLE" in d, "écoute ::1, NTRIP 1 : %r" % K.tete(d))
    d, _ = K.requete(TABLE2, P_UN, hote=V6)
    verifie("I1", K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d, "écoute ::1, NTRIP 2 : %r" % K.tete(d))
    if K.tete(d) != "HTTP/1.1 200 OK":
        return   # sans écoute ::1, la suite ne peut pas être jouée
    # I4 : adresse du client au journal d'accès.
    c.attendre_journal("GET / HTTP/1.0", 3, nom="access.log")
    lignes = [x for x in c.journal("access.log").splitlines() if "GET / HTTP/1.0" in x]
    verifie("I4", any("::1" in x for x in lignes), "journal d'accès : aucune ligne de la requête ne porte ::1 (%r)" % lignes[:2])

    # I2 : source et rover par ::1.
    source, d = K.source2(P_UN, "BASE1", "base1", K.MDP_BASE1, hote=V6)
    verifie("I2", K.tete(d) == "HTTP/1.1 200 OK", "source par ::1 : %r" % K.tete(d))
    r, entete, deja = K.rover(P_UN, "BASE1", hote=V6)
    verifie("I2", K.servi(entete), "rover par ::1 : %r" % entete[:20])
    flux = K.envoyer_trames(source, K.jeu_de_trames(300, 71))
    K.identique("I2", K.recevoir_flux(r, flux, deja), flux, "rover par ::1")

    # I3 : écoute ::0.
    d, _ = K.requete(TABLE1, P_TOUTES, hote=V6)
    verifie("I3", K.tete(d) == "SOURCETABLE 200 OK" and b"STR;BASE1;" in d, "écoute ::0, client ::1 : %r" % K.tete(d))

    # I7 : TLS sur ::1.
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE   # auto-signé : comparé octet pour octet
    try:
        t = ctx.wrap_socket(K.cnx(P_TLS, hote=V6))
        verifie("I7", t.getpeercert(binary_form=True) == K.der(chaine), "TLS sur ::1 : certificat présenté ≠ tls/chaine.pem")
        t.sendall(TABLE2)
        d, _ = K.lire(t, 3)
        t.close()
        verifie("I7", K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d, "TLS sur ::1 : sourcetable %r" % K.tete(d))
    except (ssl.SSLError, OSError) as x:
        verifie("I7", False, "TLS sur ::1 : poignée de main refusée (%s)" % x)

    # I9 : relais vers un amont ::1.
    a, _ = K.accepter(amont, 10)
    verifie("I9", a is not None, "amont ::1 : aucune connexion du caster en 10 s")
    if a is not None:
        req, _ = K.lire(a, 3, jusqua=b"\r\n\r\n")
        verifie("I9", req.startswith(b"GET /AMONT6 HTTP/1.0\r\n"), "amont ::1 : requête %r" % req[:30])
        a.sendall(b"ICY 200 OK\r\n\r\n")
        fin, v = time.monotonic() + 5 * K.LENT, None
        while v is None and time.monotonic() < fin:
            rl, entete, deja = K.rover(P_UN, "LOCAL6", hote=V6)
            if K.servi(entete):
                v = (rl, deja)
            else:
                rl.close()
                time.sleep(0.1)
        verifie("I9", v is not None, "rover LOCAL6 pas servi 5 s après la réponse de l'amont ::1")
        if v is not None:
            flux6 = K.envoyer_trames(a, K.jeu_de_trames(100, 72))
            K.identique("I9", K.recevoir_flux(v[0], flux6, v[1]), flux6, "rover LOCAL6 (amont ::1)")
            v[0].close()
        a.close()
    source.close()
    r.close()

    # I8, I10 : événements GELF reçus en IPv6, sans adresse en clair.
    recus, fin = [], time.monotonic() + 5 * K.LENT
    while time.monotonic() < fin:
        if select.select([udp], [], [], 0.2)[0]:
            recus.append(udp.recv(65535))
        elif any(b'"_type":"source.up"' in o.replace(b" ", b"") for o in recus):
            break
    lus = []
    for o in recus:
        try:
            lus.append(json.loads(o))
        except ValueError:
            verifie("I8", False, "datagramme GELF illisible (%r)" % o[:40])
    verifie("I8", any(g.get("_type") == "source.up" and g.get("_montage") == "BASE1" for g in lus),
            "GELF sur [::1] : source.up de BASE1 non reçu (%d datagrammes)" % len(recus))
    verifie("I10", not any(b"::1" in o for o in recus), "GELF : l'adresse ::1 est en clair dans un datagramme")


def blocage(c):
    # I5 : ::1 bloquée (quota 0), l'IPv4 servie.
    d, e = K.requete(TABLE1, P_UN, hote=V6)
    verifie("I5", d == b"" and e == "EOF", "::1 au quota 0 : reçu %r (%s)" % (d[:30], e))
    d, _ = K.requete(TABLE1, P_V4)
    verifie("I5", K.tete(d) == "SOURCETABLE 200 OK", "127.0.0.1 pendant le blocage de ::1 : %r" % K.tete(d))
    # I6 : quota 2 après rechargement.
    c.ecrire("blocklist", "::1 2\n")
    c.signal(signal.SIGHUP)
    verifie("I6", c.attendre_journal("Reloading blocklist", 5, fois=2), "rechargement de la liste de blocage")
    time.sleep(0.3 * K.LENT)
    prises = [tenue(P_UN) for _ in range(3)]
    etats = [etat for _, etat in prises]
    verifie("I6", etats == ["TENUE", "TENUE", "REFUS"], "::1 au quota 2 : états %r (deux tenues puis un refus attendus)" % etats)
    verifie("I6", all(repond(s) for s, etat in prises if etat == "TENUE"), "::1 au quota 2 : une connexion tenue ne reçoit pas la sourcetable")
    for s, _ in prises:
        if s is not None:
            s.close()


def principal():
    binaire, lanceur = K.arguments()
    if not ipv6_present():
        if os.environ.get("CI"):
            verifie("I1", False, "pas d'IPv6 sur cette machine (échec en CI)")
            K.bilan("ipv6")
        print("preuve ipv6 : NON JOUÉ, pas d'IPv6 sur cette machine")
        sys.exit(77)
    chaine, cle = K.certificat("preuve-ipv6.invalid")
    udp = K.port_libre_udp(socket.AF_INET6, V6)
    amont = K.ecoute(P_AMONT, socket.AF_INET6, V6)
    fichiers = {"caster.yaml": COMPLET % (udp.getsockname()[1], P_AMONT), "sourcetable.dat": SOURCETABLE,
                "source.auth": K.AUTH, "blocklist": "0.0.0.0/0 -1\n", "tls/chaine.pem": chaine, "tls/cle.pem": (cle, 0o600)}
    secrets = [K.MDP_BASE1, K.MDP_BASE2] + [ligne for ligne in cle.splitlines() if ligne and not ligne.startswith("-----")]
    try:
        with K.Caster("ipv6", binaire, lanceur, fichiers, P_V4, secrets=secrets) as c:
            if c.proc.poll() is None:
                K.proteger("I1", jouer, c, udp, amont, chaine)
            else:
                verifie("I1", False, "le caster ne démarre pas avec une écoute ::1")
    finally:
        udp.close()
        amont.close()
    fichiers = {"caster.yaml": ECOUTES + COMMUN, "sourcetable.dat": SOURCETABLE, "source.auth": K.AUTH, "blocklist": "::1 0\n"}
    with K.Caster("ipv6-blocage", binaire, lanceur, fichiers, P_V4) as c:
        if c.proc.poll() is None:
            K.proteger("I5", blocage, c)
        else:
            verifie("I5", False, "le caster ne démarre pas avec une écoute ::1")
    K.bilan("ipv6")


if __name__ == "__main__":
    principal()
