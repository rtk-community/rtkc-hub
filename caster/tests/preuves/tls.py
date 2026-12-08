#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : TLS des écoutes (tests/preuves/CRITERES.md § 1).

    python3 -I tests/preuves/tls.py BINAIRE [LANCEUR…]

Certificats auto-signés faits à la volée par openssl (jamais dans Git). Écoutes : PORT (TLS,
certificat ECDSA), PORT + 1 (en clair), PORT + 2 (TLS, certificat RSA), PORT + 3 (TLS 1.3 au moins).
"""
import importlib.util
import os
import select
import signal
import socket
import ssl
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
P_EC, P_CLAIR, P_RSA, P_13 = PORT, PORT + 1, PORT + 2, PORT + 3
CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine-rsa.pem
    tls_private_key: tls/cle-rsa.pem
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
    tls_min_version: 1.3
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 2
source_read_timeout: 60
idle_max_delay: 60
ban_failures: 0
""" % (P_EC, P_CLAIR, P_RSA, P_13)
SUITES_ADMISES = {"ECDHE-ECDSA-AES128-GCM-SHA256", "ECDHE-ECDSA-AES256-GCM-SHA384", "ECDHE-ECDSA-CHACHA20-POLY1305",
                  "ECDHE-RSA-AES128-GCM-SHA256", "ECDHE-RSA-AES256-GCM-SHA384", "ECDHE-RSA-CHACHA20-POLY1305"}
# Suites hors de la liste fixée, que le serveur saurait pourtant mener avec sa clé : sans la
# liste du contrat, la poignée de main réussirait.
HORS_LISTE_EC = "ECDHE-ECDSA-AES128-SHA:ECDHE-ECDSA-AES256-SHA:ECDHE-ECDSA-AES128-SHA256:ECDHE-ECDSA-AES256-SHA384"
HORS_LISTE_RSA = ("AES128-GCM-SHA256:AES256-GCM-SHA384:AES128-SHA:AES256-SHA:ECDHE-RSA-AES128-SHA:"
                  "ECDHE-RSA-AES256-SHA384")
SOURCETABLE2 = b"GET / HTTP/1.1\r\nHost: essai\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP preuve\r\n\r\n"


def contexte(mini=None, maxi=None, suites=None):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    c.check_hostname = False
    c.verify_mode = ssl.CERT_NONE   # auto-signé : le certificat reçu est comparé octet pour octet
    if mini is not None:
        c.minimum_version = mini
    if maxi is not None:
        c.maximum_version = maxi
    if suites is not None:
        c.set_ciphers(suites)
    return c


def poignee(port, ctx):
    """Poignée de main ; rend la prise TLS, ou None si elle est refusée."""
    try:
        s = K.cnx(port)
    except OSError:
        return None
    try:
        return ctx.wrap_socket(s)
    except (ssl.SSLError, OSError):
        s.close()
        return None


def certificat_presente(port, ctx=None):
    s = poignee(port, ctx or contexte())
    if s is None:
        return None
    try:
        return s.getpeercert(binary_form=True)
    finally:
        s.close()


def demande_tls(port, texte, ctx=None):
    s = poignee(port, ctx or contexte())
    if s is None:
        return b"", "REFUS"
    try:
        s.sendall(texte)
        return K.lire(s, 3)
    finally:
        s.close()


def hello_ancien(version):
    """ClientHello écrit à la main à la version donnée (0x0301 : TLS 1.0, 0x0302 : TLS 1.1), sans
    extension supported_versions : un serveur qui admettrait cette version répondrait ServerHello."""
    suites = bytes.fromhex("c02bc02fc009c013c00ac014002f0035")
    extensions = (bytes.fromhex("000a0006" "0004" "001d0017")      # groupes : x25519, secp256r1
                  + bytes.fromhex("000b0002" "0100")                # formats de points : non compressé
                  + bytes.fromhex("000d0008" "0006" "040308040401"))  # signatures : ECDSA, RSA-PSS, RSA, SHA-256
    corps = (version.to_bytes(2, "big") + bytes(range(32)) + b"\x00"
             + len(suites).to_bytes(2, "big") + suites + b"\x01\x00"
             + len(extensions).to_bytes(2, "big") + extensions)
    poignee_ = b"\x01" + len(corps).to_bytes(3, "big") + corps
    return b"\x16\x03\x01" + len(poignee_).to_bytes(2, "big") + poignee_


def enregistrements(octets):
    """Liste (type, contenu) des enregistrements TLS lus dans les octets reçus."""
    r, p = [], 0
    while p + 5 <= len(octets):
        n = int.from_bytes(octets[p + 3:p + 5], "big")
        r.append((octets[p], octets[p + 5:p + 5 + n]))
        p += 5 + n
    return r


def goutte_a_goutte(port):
    """Un octet de ClientHello par seconde ; rend la durée avant la fermeture par le caster, ou None."""
    hello = hello_ancien(0x0303)
    s = K.cnx(port)
    debut = time.monotonic()
    try:
        for o in hello[:14]:
            try:
                s.sendall(bytes([o]))
            except OSError:
                return time.monotonic() - debut
            fin = time.monotonic() + 1.0
            while time.monotonic() < fin:
                if select.select([s], [], [], max(0.0, fin - time.monotonic()))[0]:
                    try:
                        if s.recv(4096) == b"":
                            return time.monotonic() - debut
                    except OSError:
                        return time.monotonic() - debut
        return None
    finally:
        s.close()


def lignes_de_cle(pem):
    return [x for x in pem.splitlines() if len(x) >= 24 and not x.startswith("-----")]


def jouer(c, certs):
    (chaine1, _), (chaine_rsa, _), (chaine2, cle2) = certs
    v12, v13 = ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3

    # T1 : poignées de main TLS 1.3 et 1.2, certificat du fichier.
    for nom, version in (("TLS 1.3", v13), ("TLS 1.2", v12)):
        s = poignee(P_EC, contexte(version, version))
        verifie("T1", s is not None, "%s : poignée de main refusée" % nom)
        if s is not None:
            verifie("T1", s.version() == nom.replace("TLS ", "TLSv"), "%s demandé, %s négocié" % (nom, s.version()))
            verifie("T1", s.getpeercert(binary_form=True) == K.der(chaine1), "%s : certificat présenté ≠ tls/chaine.pem" % nom)
            s.close()
    verifie("T1", certificat_presente(P_RSA) == K.der(chaine_rsa), "écoute RSA : certificat présenté ≠ tls/chaine-rsa.pem")
    d, _ = demande_tls(P_EC, SOURCETABLE2)
    verifie("T1", K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d, "sourcetable en TLS : %r" % K.tete(d))

    # T2, T3 : source TLS, rovers TLS (NTRIP 2 et 1) et rover en clair ; 400 trames.
    enveloppe = contexte().wrap_socket
    source, d = K.source2(P_EC, "BASE1", "base1", K.MDP_BASE1, enveloppe=enveloppe)
    verifie("T2", K.tete(d) == "HTTP/1.1 200 OK", "source NTRIP 2 en TLS : %r" % K.tete(d))
    r2, e2, deja2 = K.rover(P_EC, "BASE1", ntrip=2, enveloppe=enveloppe)
    r1, e1, deja1 = K.rover(P_EC, "BASE1", ntrip=1, enveloppe=enveloppe)
    rc, ec, dejac = K.rover(P_CLAIR, "BASE1", ntrip=1)
    verifie("T2", K.servi(e2) and K.servi(e1), "rovers TLS : %r, %r" % (e2[:20], e1[:20]))
    verifie("T3", K.servi(ec), "rover en clair : %r" % ec[:20])
    trames = K.jeu_de_trames(400, 11)
    debut = time.monotonic()
    flux = K.envoyer_trames(source, trames, chunked=False)
    K.identique("T2", K.recevoir_flux(r2, flux, deja2), flux, "rover NTRIP 2 en TLS")
    K.identique("T2", K.recevoir_flux(r1, flux, deja1), flux, "rover NTRIP 1 en TLS")
    K.identique("T3", K.recevoir_flux(rc, flux, dejac), flux, "rover en clair, source en TLS")
    verifie("T2", time.monotonic() - debut <= 10 * K.LENT, "400 trames en %.1f s (10 s au plus)" % (time.monotonic() - debut))
    r2.close()
    rc.close()

    # T4 : TLS 1.1 et 1.0 : aucun ServerHello, fermeture en 5 s au plus. Témoin d'abord : le même
    # ClientHello à la version TLS 1.2 reçoit un ServerHello (il est donc bien formé).
    d, _ = K.requete(hello_ancien(0x0303), P_EC, delai=2)
    verifie("T4", any(t == 0x16 and x[:1] == b"\x02" for t, x in enregistrements(d)),
            "témoin : le ClientHello écrit à la main, en TLS 1.2, ne reçoit pas de ServerHello")
    for nom, version in (("TLS 1.1", 0x0302), ("TLS 1.0", 0x0301)):
        d, e = K.requete(hello_ancien(version), P_EC, delai=5)
        hello_serveur = any(t == 0x16 and x[:1] == b"\x02" for t, x in enregistrements(d))
        verifie("T4", not hello_serveur, "%s : le caster a répondu ServerHello" % nom)
        verifie("T4", e == "EOF", "%s : connexion pas fermée en 5 s (%s)" % (nom, e))

    # T5 : requête en clair sur l'écoute TLS.
    d, e = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", P_EC, delai=5)
    verifie("T5", not any(m in d for m in (b"HTTP/", b"ICY", b"SOURCETABLE")), "requête en clair : réponse en clair %r" % d[:40])
    verifie("T5", e == "EOF", "requête en clair : connexion pas fermée en 5 s (%s)" % e)

    # T6 : suites hors de la liste fixée.
    for nom, port, suites in (("ECDSA", P_EC, HORS_LISTE_EC), ("RSA", P_RSA, HORS_LISTE_RSA)):
        s = poignee(port, contexte(v12, v12, suites + ":@SECLEVEL=0"))
        verifie("T6", s is None, "certificat %s : suite hors liste admise (%s)" % (nom, s.cipher()[0] if s else ""))
        if s is not None:
            s.close()

    # T7 : client qui offre tout, TLS 1.2.
    for nom, port in (("ECDSA", P_EC), ("RSA", P_RSA)):
        s = poignee(port, contexte(v12, v12, "ALL:@SECLEVEL=0"))
        verifie("T7", s is not None and s.cipher()[0] in SUITES_ADMISES,
                "certificat %s : suite négociée %s" % (nom, s.cipher()[0] if s else "aucune (refus)"))
        if s is not None:
            s.close()

    # T8 : tls_min_version: 1.3.
    s = poignee(P_13, contexte(v12, v12))
    verifie("T8", s is None, "écoute TLS 1.3 au moins : TLS 1.2 admis")
    if s is not None:
        s.close()
    s = poignee(P_13, contexte(v13, v13))
    verifie("T8", s is not None, "écoute TLS 1.3 au moins : TLS 1.3 refusé")
    if s is not None:
        s.close()

    # T12 : goutte-à-goutte.
    duree = goutte_a_goutte(P_EC)
    verifie("T12", duree is not None and 1.5 <= duree <= 6 * K.LENT,
            "goutte-à-goutte : fermé après %s s (entre 1,5 et 6 s attendu)" % ("%.1f" % duree if duree is not None else "plus de 14"))

    # T9 : rechargement avec un nouveau certificat ; le rover TLS ouvert avant reste servi.
    c.ecrire("tls/chaine.pem", chaine2)
    c.ecrire("tls/cle.pem", (cle2, 0o600))
    c.signal(signal.SIGHUP)
    fin, nouveau = time.monotonic() + 5 * K.LENT, None
    while time.monotonic() < fin:
        nouveau = certificat_presente(P_EC)
        if nouveau == K.der(chaine2):
            break
        time.sleep(0.2)
    verifie("T9", nouveau == K.der(chaine2), "nouveau certificat pas présenté 5 s après le rechargement")
    suite = K.jeu_de_trames(100, 12)
    flux2 = K.envoyer_trames(source, suite)
    recu, _ = K.lire(r1, 10, n=len(flux2))
    K.identique("T9", recu, flux2, "rover TLS ouvert avant le rechargement")

    # T10 : rechargement avec un certificat illisible.
    c.ecrire("tls/chaine.pem", "ceci n'est pas un certificat\n")
    c.signal(signal.SIGHUP)
    verifie("T10", c.attendre_journal("Can't reload TLS certificate of listener", 5), "certificat illisible : le refus n'est pas au journal")
    verifie("T10", certificat_presente(P_EC) == K.der(chaine2), "certificat illisible : l'ancien n'est plus présenté")
    d, e = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", P_EC, delai=5)
    verifie("T10", not any(m in d for m in (b"HTTP/", b"ICY", b"SOURCETABLE")),
            "certificat illisible : réponse en clair sur l'écoute TLS %r" % d[:40])
    r1.close()
    source.close()


def principal():
    binaire, lanceur = K.arguments()
    certs = [K.certificat("preuve-1.invalid"), K.certificat("preuve-rsa.invalid", "rsa"), K.certificat("preuve-2.invalid")]
    (chaine1, cle1), (chaine_rsa, cle_rsa), (_, cle2) = certs
    fichiers = {"caster.yaml": CONFIG, "sourcetable.dat": K.SOURCETABLE, "source.auth": K.AUTH,
                "tls/chaine.pem": chaine1, "tls/cle.pem": (cle1, 0o600),
                "tls/chaine-rsa.pem": chaine_rsa, "tls/cle-rsa.pem": (cle_rsa, 0o600)}
    secrets = [K.MDP_BASE1] + lignes_de_cle(cle1) + lignes_de_cle(cle_rsa) + lignes_de_cle(cle2)
    with K.Caster("tls", binaire, lanceur, fichiers, P_CLAIR, secrets=secrets, critere_secrets="T13") as c:
        if c.proc.poll() is None:
            K.proteger("T1", jouer, c, certs)
    # T11 : clé qui ne va pas avec le certificat.
    K.refus_de_demarrer("T11", "tls-refus", binaire, lanceur, dict(fichiers, **{"tls/cle.pem": (cle2, 0o600)}), P_CLAIR,
                        "clé privée d'un autre certificat", secrets, "T13")
    K.bilan("tls")


if __name__ == "__main__":
    socket.setdefaulttimeout(None)
    principal()
