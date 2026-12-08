#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : quotas de la liste de blocage (tests/preuves/CRITERES.md § 6).

    python3 -I tests/preuves/quotas.py BINAIRE [LANCEUR…]
"""
import importlib.util
import os
import re
import signal
import threading
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
trusted_http_proxy: [ "127.0.0.30" ]
trusted_http_ip_header: "X-Forwarded-For"
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: %d
source_read_timeout: %d
idle_max_delay: %d
ban_failures: 0
"""
# Délais du caster allongés comme ceux de l'essai sous un lanceur lent (valgrind) : sinon les
# connexions tenues sans requête (30 pour Q13) dépassent le délai de requête avant d'être servies.
# Une adresse par valeur de quota (Q1), puis les règles des autres critères.
QUOTAS = {"127.0.0.11": 1, "127.0.0.12": 2, "127.0.0.13": 3, "127.0.0.15": 5}
REGLES = "".join("%s %d\n" % (a, q) for a, q in QUOTAS.items()) + (
    "127.0.1.0/24 2\n"                     # Q3
    "127.0.2.0/24 1\n127.0.2.5 3\n"        # Q4, premier ordre
    "127.0.4.5 3\n127.0.4.0/24 1\n"        # Q4, second ordre
    "127.0.5.7 1\n127.0.5.7 3\n"           # Q5
    "127.0.6.1 1\n"                        # Q6
    "127.0.7.1 5\n"                        # Q7
    "127.0.3.5 3\n"                        # Q8, Q9
    "192.0.2.50 2\n")                      # Q11 (adresse annoncée)
DEMANDE = b"GET / HTTP/1.1\r\nHost: essai\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP preuve\r\n\r\n"


def ouvrir(src):
    """Ouvre une connexion et la tient. Rend (prise, état) : « TENUE » si le caster la laisse
    ouverte sans rien envoyer, « REFUS » s'il la ferme sans un octet (connexion de trop, fermée
    avant toute requête), « AUTRE » sinon (connexion impossible, octets reçus)."""
    try:
        s = K.cnx(PORT, src)
    except OSError:
        return None, "AUTRE"
    d, e = K.lire(s, 0.6)
    return s, "TENUE" if (e == "DÉLAI" and d == b"") else "REFUS" if (e == "EOF" and d == b"") else "AUTRE"


def fermer(prises):
    for s in prises:
        if s is not None:
            s.close()


def repond(s):
    """Envoie la demande sur une connexion tenue : vrai si la sourcetable y est reçue."""
    try:
        s.sendall(DEMANDE)
    except OSError:
        return False
    d, _ = K.lire(s, 3, jusqua=b"ENDSOURCETABLE")
    return K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d


def sourcetable(src):
    d, _ = K.requete(DEMANDE, PORT, src)
    return K.tete(d) == "HTTP/1.1 200 OK" and b"ENDSOURCETABLE" in d


def compter(src, essais):
    """Ouvre `essais` connexions tenues ensemble ; rend (prises, nombre de tenues, nombre de refus)."""
    prises, etats = [], []
    for _ in range(essais):
        s, etat = ouvrir(src)
        prises.append(s if etat == "TENUE" else None)
        if etat != "TENUE" and s is not None:
            s.close()
        etats.append(etat)
    return [s for s in prises if s is not None], etats.count("TENUE"), etats.count("REFUS")


def servies(prises):
    """Ferme les connexions tenues après avoir exigé la sourcetable sur chacune ; rend leur nombre."""
    n = sum(repond(s) for s in prises)
    fermer(prises)
    return n


def jouer(c):
    # Q1, Q12 : N servies ensemble, la N + 1ᵉ refusée sans un octet ; ligne de journal.
    for adresse, q in QUOTAS.items():
        prises, n, _ = compter(adresse, q)
        verifie("Q1", n == q, "quota %d (%s) : %d connexions tenues sur %d" % (q, adresse, n, q))
        verifie("Q1", sourcetable(adresse) is False, "quota %d (%s) : la connexion de trop est servie" % (q, adresse))
        d, e = K.requete(DEMANDE, PORT, adresse)
        verifie("Q1", d == b"" and e == "EOF", "quota %d (%s) : connexion de trop, reçu %r (%s)" % (q, adresse, d[:30], e))
        motif = r"%s:\d+ \d+ over quota \(%d connections, max %d\), dropping" % (re.escape(adresse), q + 1, q)
        c.attendre_journal("over quota (%d connections, max %d), dropping" % (q + 1, q), 3)
        verifie("Q12", len(re.findall(motif, c.journal())) == 2,
                "quota %d (%s) : %d ligne(s) « over quota (%d connections, max %d) », 2 attendues"
                % (q, adresse, len(re.findall(motif, c.journal())), q + 1, q))
        # Q2 : une place rendue en 2 s au plus.
        retiree = prises.pop()
        verifie("Q1", repond(retiree), "quota %d (%s) : une connexion tenue ne reçoit pas la sourcetable" % (q, adresse))
        retiree.close()
        fin = time.monotonic() + 2 * K.LENT
        rendu = False
        while not rendu and time.monotonic() < fin:
            rendu = sourcetable(adresse)
            if not rendu:
                time.sleep(0.1)
        verifie("Q2", rendu, "quota %d (%s) : place non rendue 2 s après une fermeture" % (q, adresse))
        reste = len(prises)
        verifie("Q1", servies(prises) == reste, "quota %d (%s) : une connexion tenue ne reçoit pas la sourcetable" % (q, adresse))

    # Q3 : par adresse, pas par préfixe.
    p5, n5, r5 = compter("127.0.1.5", 3)
    p6, n6, r6 = compter("127.0.1.6", 3)
    verifie("Q3", (n5, n6, r5, r6) == (2, 2, 1, 1), "127.0.1.0/24 2 : .5 a %d et .6 a %d connexions (2 et 2 attendues)" % (n5, n6))
    verifie("Q3", servies(p5 + p6) == 4, "127.0.1.0/24 2 : une connexion tenue ne reçoit pas la sourcetable")

    # Q4 : préfixe le plus long, dans les deux ordres.
    for reseau, ordre in (("127.0.2", "préfixe puis adresse"), ("127.0.4", "adresse puis préfixe")):
        p5, n5, r5 = compter(reseau + ".5", 4)
        p6, n6, r6 = compter(reseau + ".6", 2)
        verifie("Q4", (n5, n6, r5, r6) == (3, 1, 1, 1), "%s (%s) : .5 a %d et .6 a %d (3 et 1 attendues)" % (reseau, ordre, n5, n6))
        verifie("Q4", servies(p5 + p6) == 4, "%s (%s) : une connexion tenue ne reçoit pas la sourcetable" % (reseau, ordre))

    # Q5 : même préfixe deux fois, la dernière ligne.
    p, n, r = compter("127.0.5.7", 4)
    verifie("Q5", (n, r) == (3, 1), "127.0.5.7 écrit « 1 » puis « 3 » : %d connexions (3 attendues)" % n)
    verifie("Q5", servies(p) == 3, "127.0.5.7 : une connexion tenue ne reçoit pas la sourcetable")

    # Q6 : source et rover comptés ensemble.
    s, d = K.source2(PORT, "BASE1", "base1", K.MDP_BASE1, src="127.0.6.1")
    verifie("Q6", K.tete(d) == "HTTP/1.1 200 OK", "source de 127.0.6.1 (quota 1) : %r" % K.tete(d))
    d, e = K.requete(b"GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", PORT, "127.0.6.1")
    verifie("Q6", d == b"" and e == "EOF", "rover de 127.0.6.1 pendant sa source : reçu %r (%s)" % (d[:30], e))
    r, entete, _ = K.rover(PORT, "BASE1", src="127.0.6.2")
    verifie("Q6", K.servi(entete), "rover d'une autre adresse sur la même base : %r" % entete[:30])
    fermer([s, r])

    # Q7 : rafale de 40 connexions lancées ensemble, quota 5.
    resultats, depart = [], threading.Barrier(40)

    def une():
        try:
            depart.wait(10)
        except threading.BrokenBarrierError:
            pass
        resultats.append(ouvrir("127.0.7.1"))
    fils = [threading.Thread(target=une) for _ in range(40)]
    for f in fils:
        f.start()
    for f in fils:
        f.join()
    tenues = [s for s, etat in resultats if etat == "TENUE"]
    refus = sum(etat == "REFUS" for _, etat in resultats)
    verifie("Q7", (len(tenues), refus) == (5, 35),
            "rafale de 40 connexions, quota 5 : %d tenues et %d fermées sans un octet (5 et 35 attendues)" % (len(tenues), refus))
    verifie("Q7", sum(repond(s) for s in tenues) == len(tenues), "rafale : une connexion tenue ne reçoit pas la sourcetable")
    fermer(s for s, _ in resultats)

    # Q13 : une adresse sans règle n'est pas limitée.
    p, n, _ = compter("127.0.9.9", 30)
    verifie("Q13", n == 30, "adresse sans règle : %d connexions tenues sur 30" % n)
    verifie("Q13", servies(p) == 30, "adresse sans règle : une connexion tenue ne reçoit pas la sourcetable")

    # Q11 : derrière un mandataire de confiance, l'adresse de X-Forwarded-For est comptée. Des
    # rovers (connexions tenues une fois la requête lue) sur une base vivante.
    s, d = K.source2(PORT, "BASE1", "base1", K.MDP_BASE1, src="127.0.9.8")
    verifie("Q11", K.tete(d) == "HTTP/1.1 200 OK", "source pour les rovers annoncés : %r" % K.tete(d))
    vus = [K.rover(PORT, "BASE1", src="127.0.0.30", entetes="X-Forwarded-For: 192.0.2.50\r\n") for _ in range(3)]
    n = sum(K.servi(entete) for _, entete, _ in vus)
    verifie("Q11", n == 2 and vus[2][1] == b"",
            "X-Forwarded-For 192.0.2.50 (quota 2) : %d rovers servis sur 3 (2 attendus), le 3ᵉ a reçu %r" % (n, vus[2][1][:30]))
    fermer([s] + [v[0] for v in vus])

    # Q8 : rechargement avec un quota plus bas, puis plus haut.
    s, d = K.source2(PORT, "BASE2", "base2", K.MDP_BASE2, src="127.0.3.5")
    r, entete, deja = K.rover(PORT, "BASE2", src="127.0.3.5")
    tenue, etat = ouvrir("127.0.3.5")
    verifie("Q8", K.tete(d) == "HTTP/1.1 200 OK" and K.servi(entete) and etat == "TENUE", "quota 3 : source, rover et une connexion admis")
    trames = K.jeu_de_trames(60, 61)
    flux = K.envoyer_trames(s, trames[:30])
    c.ecrire("blocklist", REGLES.replace("127.0.3.5 3\n", "127.0.3.5 1\n"))
    c.signal(signal.SIGHUP)
    verifie("Q8", c.attendre_journal("Reloading blocklist", 5, fois=2), "rechargement : ligne « Reloading blocklist » au journal")
    time.sleep(0.2 * K.LENT)
    flux += K.envoyer_trames(s, trames[30:])
    K.identique("Q8", K.recevoir_flux(r, flux, deja), flux, "quota abaissé à 1 : flux de la source ouverte avant")
    _, e = K.lire(tenue, 0.3)
    verifie("Q8", e == "DÉLAI", "quota abaissé à 1 : la connexion ouverte avant est restée (%s)" % e)
    d, e = K.requete(DEMANDE, PORT, "127.0.3.5")
    verifie("Q8", d == b"" and e == "EOF", "quota abaissé à 1 : nouvelle connexion, reçu %r (%s)" % (d[:30], e))
    verifie("Q8", c.attendre_journal("over quota (4 connections, max 1), dropping", 3),
            "quota abaissé à 1 : ligne « over quota (4 connections, max 1) »")
    c.ecrire("blocklist", REGLES.replace("127.0.3.5 3\n", "127.0.3.5 4\n"))
    c.signal(signal.SIGHUP)
    verifie("Q8", c.attendre_journal("Reloading blocklist", 5, fois=3), "second rechargement : ligne « Reloading blocklist »")
    time.sleep(0.2 * K.LENT)
    quatrieme, etat = ouvrir("127.0.3.5")
    verifie("Q8", etat == "TENUE", "quota relevé à 4 : la 4ᵉ connexion est refusée (%s)" % etat)
    d, e = K.requete(DEMANDE, PORT, "127.0.3.5")
    verifie("Q8", d == b"" and e == "EOF", "quota relevé à 4 : la 5ᵉ connexion, reçu %r (%s)" % (d[:30], e))

    # Q9 : liste mal écrite au rechargement, l'ancienne (quota 4) reste.
    c.ecrire("blocklist", "127.0.3.5 abc\n")
    c.signal(signal.SIGHUP)
    verifie("Q9", c.attendre_journal("Can't read or parse blocklist, keeping the previous one", 5),
            "liste mal écrite au rechargement : le refus n'est pas au journal")
    d, e = K.requete(DEMANDE, PORT, "127.0.3.5")
    verifie("Q9", d == b"" and e == "EOF", "liste mal écrite au rechargement : la 5ᵉ connexion, reçu %r (%s)" % (d[:30], e))
    quatrieme.close()
    time.sleep(0.3)
    verifie("Q9", sourcetable("127.0.3.5"), "liste mal écrite au rechargement : la 4ᵉ place (quota d'avant) est perdue")
    verifie("Q9", sourcetable("127.0.9.9"), "liste mal écrite au rechargement : une adresse sans règle n'est plus servie")
    fermer([s, r, tenue])


def principal():
    binaire, lanceur = K.arguments()
    fichiers = {"caster.yaml": CONFIG % ((PORT,) + (int(60 * K.LENT),) * 3), "sourcetable.dat": K.SOURCETABLE, "source.auth": K.AUTH, "blocklist": REGLES}
    with K.Caster("quotas", binaire, lanceur, fichiers, PORT, secrets=[K.MDP_BASE1, K.MDP_BASE2]) as c:
        if c.proc.poll() is None:
            K.proteger("Q1", jouer, c)
    # Q10 : liste mal écrite au démarrage.
    K.refus_de_demarrer("Q10", "quotas-refus", binaire, lanceur, dict(fichiers, blocklist="127.0.3.5 abc\n"), PORT,
                        "liste de blocage mal écrite au démarrage")
    K.bilan("quotas")


if __name__ == "__main__":
    principal()
