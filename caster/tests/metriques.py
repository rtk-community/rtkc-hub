#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais de la page des métriques (docs/contrats/metrics.md) contre le binaire.

    python3 -I tests/metriques.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Clé `metrics` absente : `GET /adm/api/v1/metrics` reçoit la même réponse qu'un point de montage
inconnu (404). Clé présente : accès par le compte d'administration en `Authorization: Basic`
seulement (sans identifiants, faux, dans l'adresse : 401 ; écoute `no_adm` : 404 ; échecs comptés
pour le bannissement), réponse 200 en `text/plain; version=0.0.4`, page relue par un lecteur du
format écrit ici, valeurs qui bougent avec une source, un rover, un refus, un bannissement et un
rechargement ; aucune adresse IP, aucun nom de compte, aucun mot de passe dans la page ni dans
les journaux ; clé retirée au rechargement : 404 de nouveau ; octets envoyés au caster VBS qui ne
reculent jamais (deux adresses, résolveur d'essai) ; connexion VBS refusée au plafond comptée
dans les alertes. Ports : CASTER_ESSAI_PORT + 7 et + 8 (caster VBS simulé : + 9, sur 127.0.0.1
et 127.0.0.2). Bibliothèque standard seulement.
"""
import importlib.util
import os
import re
import signal
import socket
import sys
import time

_ici = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("service", os.path.join(_ici, "service.py"))
S = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(S)
verifie = S.verifie

PORT = S.PORT + 7
PORT_SANS_ADM = S.PORT + 8
MDP_ADMIN = "mdp-essai-admin-metriques"
S_URL = "mdp-sentinelle-metriques-url-5Jw2Qm8Tz"   # mot de passe envoyé dans l'adresse
S_FAUX = "mdp-sentinelle-metriques-faux-9Rx4Lp1Hd"  # mauvais mot de passe d'administration

CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    no_adm: true
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
ban_failures: 3
ban_window: 60
ban_duration: 60
%s"""
AUTH = "chef:surveillant:%s\nBASE1:base1:mdp-essai-un\n" % MDP_ADMIN
SOURCETABLE = "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
CHEMIN = "/adm/api/v1/metrics"


def demande(entetes="", chemin=CHEMIN, port=PORT, src=None):
    return S.requete("GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % (chemin, entetes), port=port, src=src)


def avec_compte(utilisateur="surveillant", mdp=MDP_ADMIN):
    return "Authorization: Basic %s\r\n" % S.b64(utilisateur, mdp)


# ---------------------------------------------------------------------------------------------
# Lecteur du format texte de Prometheus 0.0.4, écrit d'après la description du format (plus
# strict que lui : ce que le contrat § 2 promet est exigé).

NOM = re.compile(r"[a-zA-Z_:][a-zA-Z0-9_:]*\Z")
ETIQUETTE = re.compile(r'([a-zA-Z_][a-zA-Z0-9_]*)="((?:[^"\\]|\\[\\"n])*)"')


def lire_page(texte):
    """Rend {série: valeur} (série « nom{…} » telle qu'écrite) ; lève ValueError si la page est
    mauvaise."""
    if not texte.endswith("\n") or "\r" in texte:
        raise ValueError("fin de ligne")
    series = {}
    familles = []
    courante, genre, attend_type = None, None, False
    for ligne in texte[:-1].split("\n"):
        if ligne.startswith("# HELP "):
            nom, _, aide = ligne[7:].partition(" ")
            if attend_type or not NOM.match(nom) or not aide or "\\" in aide or nom in familles:
                raise ValueError("HELP : " + ligne)
            familles.append(nom)
            courante, attend_type = nom, True
        elif ligne.startswith("# TYPE "):
            nom, _, genre = ligne[7:].partition(" ")
            if not attend_type or nom != courante or genre not in ("counter", "gauge"):
                raise ValueError("TYPE : " + ligne)
            if (genre == "counter") != nom.endswith("_total"):
                raise ValueError("_total : " + ligne)
            attend_type = False
        else:
            if attend_type or courante is None:
                raise ValueError("échantillon hors famille : " + ligne)
            serie, _, valeur = ligne.rpartition(" ")
            if not re.fullmatch(r"[0-9]{1,20}", valeur):
                raise ValueError("valeur : " + ligne)
            nom, accolade, reste = serie.partition("{")
            if nom != courante:
                raise ValueError("famille : " + ligne)
            if accolade:
                if not reste.endswith("}"):
                    raise ValueError("étiquettes : " + ligne)
                corps, vues, pos = reste[:-1], set(), 0
                while pos < len(corps):
                    m = ETIQUETTE.match(corps, pos)
                    if m is None or m.group(1) in vues or not all(0x20 <= ord(c) < 0x7F for c in m.group(2)):
                        raise ValueError("étiquette : " + ligne)
                    vues.add(m.group(1))
                    pos = m.end()
                    if pos < len(corps):
                        if corps[pos] != "," or pos + 1 == len(corps):
                            raise ValueError("séparateur : " + ligne)
                        pos += 1
            if serie in series:
                raise ValueError("en double : " + ligne)
            series[serie] = int(valeur)
    if attend_type:
        raise ValueError("TYPE manquant")
    return series


def page(port=PORT, src=None):
    """Page lue avec le bon compte : (series, texte) ; series vaut None si la page est mauvaise."""
    d, e = demande(avec_compte(), port=port, src=src)
    tete, _, corps = d.partition(b"\r\n\r\n")
    if not d.startswith(b"HTTP/1.1 200 OK\r\n"):
        return None, d.decode("latin-1")
    try:
        return lire_page(corps.decode("ascii")), corps.decode("ascii")
    except (ValueError, UnicodeDecodeError) as x:
        print("page refusée :", x)
        return None, corps.decode("latin-1")


def scenarios_eteinte(travail, proc):
    d, e = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "éteinte : 404 en HTTP (%r)" % S.tete(d))
    d2, _ = demande("Ntrip-Version: Ntrip/2.0\r\n" + avec_compte())
    verifie(S.tete(d2) == "HTTP/1.1 404 Not Found", "éteinte : 404 en NTRIP 2")
    d3, _ = demande(avec_compte(), chemin="/INCONNU")
    verifie(d.replace(b"\r\n", b"\n").split(b"\n")[0] == d3.split(b"\r\n")[0] and len(d) == len(d3),
            "éteinte : même réponse qu'un point de montage inconnu")
    verifie(b"caster_" not in d, "éteinte : aucune métrique")


def scenarios_allumee(travail, proc):
    # Refus. Chaque échec d'authentification vient d'une autre adresse (ban_failures : 3).
    d, _ = demande()
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized" and b'WWW-Authenticate: Basic realm="/adm"\r\n' in d,
            "sans identifiants : 401 avec WWW-Authenticate")
    # Le BON mot de passe, dans l'adresse et sans en-tête : refusé quand même (relecture de la PR 38).
    d, _ = demande(chemin=CHEMIN + "?user=surveillant&password=" + MDP_ADMIN)
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "bon mot de passe dans l'adresse : refusé (401)")
    d, _ = demande(chemin=CHEMIN + "?user=surveillant&password=" + S_URL)
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "mot de passe dans l'adresse : refusé (401)")
    d, _ = demande(avec_compte(mdp=S_FAUX), src="127.0.0.5")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized" and b"WWW-Authenticate" not in d,
            "mauvais mot de passe : 401 sans WWW-Authenticate")
    d, _ = demande(avec_compte(utilisateur="chef"), src="127.0.0.6")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "clé du compte à la place de l'utilisateur : 401")
    d, _ = demande(avec_compte(utilisateur="base1", mdp="mdp-essai-un"), src="127.0.0.7")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "compte d'une source : 401")
    d, _ = demande("Authorization: Basic !!!\r\n")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "Authorization illisible : 401")
    d, _ = demande(avec_compte(), port=PORT_SANS_ADM)
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "écoute no_adm : 404")
    d, _ = demande(avec_compte(), chemin="/adm/api/v1/net")
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "API JSON, Basic juste sans admin_header_auth : 404 (comme l'actuel, admin-api.md § 1)")

    # Page servie.
    d, e = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 200 OK" and e == "EOF", "bon compte : 200 puis fermeture")
    verifie(b"\r\nContent-Type: text/plain; version=0.0.4; charset=utf-8\r\n" in d, "Content-Type du format 0.0.4")
    verifie(b"\r\nConnection: close\r\n" in d and S.corps_conforme(d), "Content-Length juste, Connection: close")
    p1, t1 = page()
    verifie(p1 is not None, "page relue par le lecteur du format")
    if p1 is None:
        print(t1)
        return
    verifie(p1.get('caster_connections{type="adm"}') == 1, "la requête en cours compte dans type=\"adm\"")
    verifie(p1.get('caster_http_error_responses_total{code="401"}') == 7, "sept 401 comptés (dont le bon mot de passe dans l'adresse)")
    verifie(p1.get('caster_http_error_responses_total{code="404"}') == 2, "deux 404 comptés")
    verifie(p1.get('caster_bans_total') == 0, "pas encore de bannissement (un échec par adresse)")
    verifie(p1.get('caster_info{version="0.1.0"}') == 1, "caster_info")
    verifie(p1.get("caster_start_time_seconds", 0) > 1_700_000_000, "heure de démarrage")
    verifie(not any("mountpoint=" in k for k in p1), "aucune base vivante : aucune ligne par point de montage")

    # Une source, un rover : les valeurs bougent.
    src = S.cnx(PORT)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, _ = S.lire(src, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "source acceptée")
    rover = S.cnx(PORT)
    rover.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, _ = S.lire(rover, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "rover servi")
    trames = S.trame(1005, 19) + S.trame(1077, 100, 1) + S.trame(1004, 60, 2)
    src.sendall(trames)
    d, _ = S.lire(rover, n=len(trames))
    verifie(d.endswith(trames), "rover : trames reçues")
    time.sleep(0.2 * S.LENT)
    p2, t2 = page()
    verifie(p2 is not None, "page relue (source et rover)")
    if p2 is None:
        return
    verifie(p2.get('caster_connections{type="source"}') == 1, "une source ouverte")
    verifie(p2.get('caster_connections{type="client"}') == 1, "un rover ouvert")
    verifie(p2.get('caster_clients{mountpoint="BASE1"}') == 1, "un client sur BASE1")
    verifie(p2.get('caster_rtcm_packets_total{mountpoint="BASE1"}') == 3, "trois paquets de BASE1")
    verifie(p2.get('caster_rtcm_bytes_total{mountpoint="BASE1"}') == len(trames), "octets des paquets de BASE1")
    verifie(p2.get('caster_rtcm_last_packet_age_seconds{mountpoint="BASE1"}', 99) <= 2, "âge du dernier paquet")
    verifie(p2.get('caster_received_bytes_total{type="source"}') == len(trames),
            "octets reçus des sources : %r" % p2.get('caster_received_bytes_total{type="source"}'))
    verifie(p2.get('caster_sent_bytes_total{type="client"}') == len(trames), "octets envoyés aux rovers")
    verifie(p2.get('caster_connections_closed_total{type="adm"}') == 2, "deux pages servies avant, fermées, comptées « adm »")
    rover.close()
    # Refus d'une source (mot de passe faux) : refus d'accès, depuis une autre adresse.
    d, _ = S.requete("SOURCE mdp-faux-source /BASE1\r\n\r\n", port=PORT, src="127.0.0.3")
    verifie(d == b"ERROR - Bad Password\r\n", "source refusée")
    # Trois échecs d'administration depuis 127.0.0.4 : bannissement (ban_failures 3).
    for _ in range(3):
        demande(avec_compte(mdp=S_FAUX), src="127.0.0.4")
    d, e = demande(avec_compte(), src="127.0.0.4")
    verifie(d == b"", "adresse bannie : fermée sans réponse, même avec le bon compte")
    time.sleep(0.3 * S.LENT)
    p3, _ = page()
    verifie(p3 is not None, "page relue (après le rover)")
    if p3 is None:
        return
    verifie(p3.get('caster_connections{type="client"}') == 0, "plus de rover")
    verifie(p3.get('caster_connections_closed_total{type="client"}') == 1, "un rover fermé")
    verifie(p3.get('caster_disconnects_total{type="client",reason="fin_lue"}') == 1, "fin du rover : fin_lue")
    verifie(p3.get('caster_sent_bytes_total{type="client"}') == len(trames), "octets envoyés gardés après la fin")
    verifie(p3.get('caster_access_refusals_total{reason="mot_de_passe_faux"}') == 1, "refus mot_de_passe_faux")
    verifie(p3.get('caster_bans_total') == 1, "un bannissement")
    verifie(p3.get('caster_ban_tracked_addresses', 0) >= 1, "adresses suivies par le bannissement")
    verifie(p3.get("caster_config_reloads_total") == 0, "aucun rechargement encore")
    # Bilan de l'étape 7 (contrat § 3.4) : la connexion de l'adresse bannie est comptée, et les
    # connexions acceptées (toutes, refusées comprises) n'ont fait que monter.
    verifie(p3.get("caster_banned_connections_total") == 1,
            "connexion d'une adresse bannie comptée (%r)" % p3.get("caster_banned_connections_total"))
    a1, a2, a3 = (x.get("caster_connections_accepted_total", -1) for x in (p1, p2, p3))
    verifie(a1 >= 11 and a2 > a1 and a3 >= a2 + 6,
            "connexions acceptées comptées, refusées comprises (%r, %r, %r)" % (a1, a2, a3))
    src.close()
    time.sleep(0.3 * S.LENT)
    p4, t4 = page()
    verifie(p4 is not None and p4.get('caster_disconnects_total{type="source",reason="fin_lue"}') == 1
            and p4.get('caster_received_bytes_total{type="source"}') == len(trames)
            and not any("mountpoint=" in k for k in p4),
            "source partie : fin comptée, octets gardés, plus de ligne par point de montage")
    for texte in (t1, t2, t4):
        verifie("127.0.0." not in texte and "surveillant" not in texte and "base1" not in texte
                and "chef" not in texte and "mdp-" not in texte,
                "page sans adresse IP, sans nom de compte, sans mot de passe")
    # Compteurs monotones entre deux pages.
    if p4 is not None:
        recules = [k for k, v in p2.items() if "_total" in k and "mountpoint=" not in k and p4.get(k, -1) < v]
        verifie(not recules, "aucun compteur ne recule : %s" % recules)

    # Rechargement : compté ; clé retirée : 404 aussitôt.
    proc.send_signal(signal.SIGHUP)
    verifie(S.attendre_journal(travail, "Reloading blocklist", 5), "rechargement")
    time.sleep(0.3 * S.LENT)
    p5, _ = page()
    verifie(p5 is not None and p5.get("caster_config_reloads_total") == 1, "rechargement compté")
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG % (PORT, PORT_SANS_ADM, "metrics: false\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)
    d, _ = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "clé retirée au rechargement : 404")
    # Allumée par un rechargement (relecture de la PR 38 : seule l'extinction était essayée).
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG % (PORT, PORT_SANS_ADM, "metrics: true\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)
    p6, _ = page()
    verifie(p6 is not None and p6.get("caster_config_reloads_total") == 3, "clé remise au rechargement : page servie")
    # Connexion ouverte avant que son écoute passe à no_adm (relecture de main, 08ebe90) : elle
    # prend le no_adm d'après le rechargement (avant : celui de son arrivée, page servie : 200).
    n_cnx = S.journal(travail).count("New connection")
    ouverte = socket.create_connection(("127.0.0.1", PORT), timeout=5 * S.LENT)
    ouverte.sendall(("GET %s HTTP/1.1\r\n" % CHEMIN).encode())
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("New connection") <= n_cnx:
        time.sleep(0.05)
    verifie(S.journal(travail).count("New connection") > n_cnx, "no_adm au rechargement : connexion acceptée avant")
    sans_adm = CONFIG.replace("    ip: 127.0.0.1\n  - port: %d", "    ip: 127.0.0.1\n    no_adm: true\n  - port: %d", 1)
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(sans_adm % (PORT, PORT_SANS_ADM, "metrics: true\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)
    ouverte.sendall(("Host: 127.0.0.1\r\n%s\r\n" % avec_compte()).encode())
    d, _ = S.lire(ouverte, 3 * S.LENT)
    ouverte.close()
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found",
            "écoute passée à no_adm au rechargement : connexion déjà ouverte, 404 (%r)" % S.tete(d))
    d, _ = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "écoute passée à no_adm : connexion nouvelle, 404")
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG % (PORT, PORT_SANS_ADM, "metrics: true\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)


def scenarios_plafond(travail, proc):
    """Refus au plafond de connexions comptés un par un (contrat § 3.3 ; relecture de la PR 38 :
    une rafale dans la même seconde ne comptait qu'une fois)."""
    time.sleep(0.5 * S.LENT)  # les connexions d'essai du démarrage sont fermées
    garde = socket.create_connection(("127.0.0.1", PORT), timeout=2 * S.LENT)  # occupe la seule place
    verifie(S.attendre_journal(travail, "New connection"), "plafond : connexion gardée acceptée")
    time.sleep(0.2 * S.LENT)
    refus = 0
    for _ in range(5):
        x = socket.create_connection(("127.0.0.1", PORT), timeout=2 * S.LENT)
        x.settimeout(2 * S.LENT)
        try:
            refus += x.recv(64) == b""  # fermée sans un octet : refusée au plafond
        except OSError:
            pass  # pas de réponse : pas un refus
        x.close()
    verifie(refus == 5, "plafond : 5 connexions refusées sans un octet (%d)" % refus)
    garde.close()  # libère la place pour la page
    time.sleep(1.5)
    p, _ = page()
    n = p.get('caster_alerts_total{reason="max_clients"}') if p is not None else None
    verifie(n == 5, "plafond : 5 refus comptés un par un (%r)" % n)


SOURCETABLE_NEAR = ("STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
                    "STR;BASE2;Lyon;RTCM 3.3;;2;GPS;E;FRA;45.76;4.84;0;0;E;none;B;N;0;\n"
                    "STR;NEAR;Proche;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n")
AUTH_NEAR = AUTH + "BASE2:base2:mdp-essai-deux\n"


def scenarios_near(travail, proc):
    """Bascule NEAR comptée sans module des événements (relecture de la PR 44 : le compteur
    n'était incrémenté que par l'événement rover.bascule, absent sans events_socket)."""
    s1 = S.cnx(PORT)
    s1.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    S.lire(s1, 2, jusqua=b"\r\n\r\n")
    s2 = S.cnx(PORT)
    s2.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    S.lire(s2, 2, jusqua=b"\r\n\r\n")
    time.sleep(0.3 * S.LENT)
    r = S.cnx(PORT)
    r.sendall(b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    S.lire(r, 2, jusqua=b"\r\n\r\n")
    r.sendall(S.gga_vbs(48.86, 2.36))
    verifie(S.attendre_journal(travail, "Switching virtual source from (null) to BASE1"), "near : rover sur BASE1")
    s1.close()
    verifie(S.attendre_journal(travail, "Switching virtual source from BASE1 to BASE2"), "near : bascule sur BASE2")
    time.sleep(0.3 * S.LENT)
    p, _ = page()
    n = p.get('caster_near_switches_total{reason="base_ecartee"}') if p is not None else None
    verifie(n == 1, "near : bascule comptée sans module des événements (%r)" % n)
    r.close()
    s2.close()


# Instance « métriques-événements » (contrat § 3.4) : file d'envoi de la prise des événements et
# événements jetés par raison. Le faux caster-nats accepte la connexion et ne lit rien : ce que le
# caster écrit reste dans la file du noyau.
CONFIG_EVT = "metrics: true\nevents_socket: evt/prise\nevents_key_file: cles\nevents_name: essai\n"


def jetes(p, raison):
    return p.get('caster_events_dropped_by_reason_total{reason="%s"}' % raison, -1) if p is not None else None


def cycle_source():
    """Une source qui arrive puis part : deux événements (source.up, source.down)."""
    s = S.cnx(PORT)
    s.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    S.lire(s, 2, jusqua=b"\r\n\r\n")
    s.close()
    time.sleep(0.1 * S.LENT)


def scenarios_evenements(travail, proc):
    p0, _ = page()
    verifie(p0 is not None and p0.get("caster_events_enabled") == 1
            and p0.get("caster_events_socket_connected") == 0, "événements : module allumé, prise absente")
    cycle_source()
    p1, _ = page()
    verifie(jetes(p1, "non_connectee") >= 2, "événements : jetés sans prise, raison non_connectee (%r)"
            % jetes(p1, "non_connectee"))
    verifie(p1 is not None and p1.get("caster_events_socket_queued_bytes") == 0, "événements : rien en file sans prise")
    # Faux caster-nats muet.
    dossier = os.path.join(travail, "evt")
    os.mkdir(dossier, 0o700)
    chemin = os.path.join(dossier, "prise")
    ecoute = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    ecoute.bind(chemin)
    ecoute.listen(1)
    ecoute.settimeout(5 * S.LENT)
    try:
        muet, _ = ecoute.accept()
    except socket.timeout:
        muet = None
    verifie(muet is not None, "événements : le caster se connecte à la prise")
    if muet is None:
        ecoute.close()
        return
    verifie(S.attendre_journal(travail, "Events: connected to"), "événements : connectée (journal)")
    for _ in range(3):
        cycle_source()
    p2, _ = page()
    q = p2.get("caster_events_socket_queued_bytes", 0) if p2 is not None else 0
    verifie(p2 is not None and p2.get("caster_events_socket_connected") == 1 and p2.get("caster_events_sent_total", 0) >= 7,
            "événements : prise connectée, événements écrits")
    verifie(q >= 7 * 100, "événements : non lus, ils attendent dans la file (%r octets)" % q)
    verifie(p2 is not None and all(jetes(p2, r) == 0 for r in ("pleine", "erreur", "invalide", "memoire", "retard")),
            "événements : aucun jeté d'une autre raison")
    # caster-nats part : l'envoi suivant voit l'erreur, les suivants trouvent la prise absente.
    ecoute.close()
    os.unlink(chemin)
    muet.close()
    for _ in range(2):
        cycle_source()
    p3, _ = page()
    verifie(jetes(p3, "erreur") == 1, "événements : prise fermée en face : un jeté « erreur » (%r)" % jetes(p3, "erreur"))
    verifie(jetes(p3, "non_connectee") >= jetes(p1, "non_connectee") + 3,
            "événements : puis jetés « non_connectee » (%r)" % jetes(p3, "non_connectee"))
    verifie(p3 is not None and p3.get("caster_events_socket_queued_bytes") == 0
            and p3.get("caster_events_socket_connected") == 0, "événements : plus de file sans prise")
    if p3 is not None:
        somme = sum(v for k, v in p3.items() if k.startswith("caster_events_dropped_by_reason_total"))
        verifie(somme == p3.get("caster_events_dropped_total"), "événements : la somme des raisons fait le total")


# Instances « métriques-vbs » et « métriques-vbs-plafond » : connexion sortante vers un caster VBS
# (relecture de main, 08ebe90). Caster VBS simulé sur CASTER_ESSAI_PORT + 9.
PORT_VBS = S.PORT + 9
SERIE_VBS = 'caster_sent_bytes_total{type="vbs"}'


def config_vbs(hote, cles):
    """Configuration des instances VBS : `hote` du caster VBS, `cles` en plus (délais de la
    connexion sortante : 3 s, plus sous valgrind, lus quand S.LENT est fixé)."""
    return CONFIG % (PORT, PORT_SANS_ADM, cles + (
        "metrics: true\nntripcli_default_read_timeout: %d\nntripcli_default_write_timeout: %d\n"
        "vbs:\n  - host: %s\n    port: %d\n    vbs_min_km: 13\n    vbs_max_km: 60\n    vbs_mountpoint: VBS\n")
        % (3 * S.LENT, 3 * S.LENT, hote, PORT_VBS))


def rover_vbs():
    """Rover du point de montage VBS à 26,7 km de BASE2 (dans la fenêtre 13-60 km)."""
    r = S.cnx(PORT)
    r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    S.lire(r, 2, jusqua=b"\r\n\r\n")
    r.sendall(S.gga_vbs(46.0))
    return r


def source_base2():
    s2 = S.cnx(PORT)
    s2.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    S.lire(s2, 2, jusqua=b"\r\n\r\n")
    position = S.trame(1005, 19)
    s2.sendall(position)
    time.sleep(0.3 * S.LENT)
    return s2, position


def scenarios_vbs_octets(travail, proc):
    """Octets envoyés au caster VBS : le compteur ne recule jamais. Hôte à deux adresses
    (résolveur d'essai, « vbs-double.essai ») : la première (127.0.0.2) ne répond pas (file
    d'attente pleine), une GGA est mise en file pendant cet essai, puis la seconde (127.0.0.1)
    est essayée après le délai d'écriture. Avant, le compteur était ramené à la seule requête :
    il reculait entre deux relevés."""
    s2, _ = source_base2()
    muet = socket.socket()
    muet.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    muet.bind(("127.0.0.2", PORT_VBS))
    muet.listen(0)
    plein = socket.create_connection(("127.0.0.2", PORT_VBS))  # occupe la seule place
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS))
    v.listen(8)
    v.settimeout(10 * S.LENT)
    p0, _ = page()
    a0 = p0.get(SERIE_VBS) if p0 is not None else None
    verifie(a0 == 0, "vbs-octets : rien envoyé au caster VBS au départ (%r)" % a0)
    r = rover_vbs()
    verifie(S.attendre_journal(travail, "Starting source_fetcher from vbs-double.essai:%d" % PORT_VBS),
            "vbs-octets : connexion VBS lancée")
    gga = S.gga_vbs(46.0)
    r.sendall(gga)  # mise en file pendant le premier essai
    time.sleep(0.3 * S.LENT)
    p1, _ = page()
    a1 = p1.get(SERIE_VBS) if p1 is not None else None
    verifie("Connected to" not in S.journal(travail), "vbs-octets : premier essai encore en attente au premier relevé")
    try:
        u, _ = v.accept()
    except socket.timeout:
        u = None
    verifie(u is not None, "vbs-octets : seconde adresse essayée")
    q = b""
    if u is not None:
        q, _ = S.lire(u, 2, jusqua=b"\r\n\r\n")
    requete = q[:q.find(b"\r\n\r\n") + 4] if b"\r\n\r\n" in q else b""
    verifie(requete.startswith(b"GET /46.000000/4.840000/"), "vbs-octets : requête reçue par la seconde adresse")
    verifie(S.attendre_journal(travail, "Connected to vbs-double.essai:%d" % PORT_VBS),
            "vbs-octets : connectée à la seconde adresse")
    p2, _ = page()
    a2 = p2.get(SERIE_VBS) if p2 is not None else None
    verifie(a1 == len(requete) + len(gga), "vbs-octets : premier relevé : requête et GGA en file (%r, attendu %d)"
            % (a1, len(requete) + len(gga)))
    verifie(a1 is not None and a2 is not None and a2 >= a1,
            "vbs-octets : %s ne recule pas entre deux relevés (%r puis %r)" % (SERIE_VBS, a1, a2))
    verifie(a2 == 2 * len(requete) + len(gga),
            "vbs-octets : chaque requête confiée à l'envoi compte (%r, attendu %d)" % (a2, 2 * len(requete) + len(gga)))
    for k in (r, u, v, plein, muet, s2):
        if k is not None:
            k.close()
    # Connexion fermée : le total des connexions fermées prend le relais, sans recul.
    verifie(S.attendre_journal(travail, "not running"), "vbs-octets : connexion VBS fermée")
    p3, _ = page()
    a3 = p3.get(SERIE_VBS) if p3 is not None else None
    verifie(a3 is not None and a2 is not None and a3 >= a2, "vbs-octets : après la fermeture, pas de recul (%r)" % a3)


def scenarios_vbs_plafond(travail, proc):
    """max_clients: 2 : la source et le rover remplissent le plafond ; la connexion VBS n'est pas
    ouverte (rover servi par BASE2) et ce refus au plafond compte dans
    caster_alerts_total{reason="max_clients"} (contrat § 4.4), une fois : les recalculs du
    rover pendant son repli ne réessaient pas le VBS et ne comptent rien de plus."""
    s2, position = source_base2()
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS))
    v.listen(8)
    v.settimeout(1.0 * S.LENT)
    r = rover_vbs()
    d, _ = S.lire(r, 3, n=len(position))
    verifie(d == position, "vbs-plafond : plafond atteint : BASE2 servie (%r)" % d[:8])
    verifie(S.attendre_journal(travail, "VBS: too many upstream connections (max 1024) or connections (max 2), "
                                        "nearest base served"), "vbs-plafond : WARNING")
    try:
        u, _ = v.accept()
        u.close()
        verifie(False, "vbs-plafond : aucune connexion VBS")
    except socket.timeout:
        verifie(True, "vbs-plafond : aucune connexion VBS")
    # Recalculs pendant le plafond (relecture de la PR 50 : chacun comptait une alerte de plus,
    # sans connexion de plus) : 10 s plus tard, 5,5 km plus loin, toujours dans la fenêtre.
    time.sleep(10.5)
    r.sendall(S.gga_vbs(46.05))
    time.sleep(1.0 * S.LENT)
    r.sendall(S.gga_vbs(46.05))
    time.sleep(0.5 * S.LENT)
    n_warn = S.journal(travail).count("VBS: too many upstream connections")
    verifie(n_warn == 1, "vbs-plafond : recalculs pendant le repli : pas de nouvel essai du VBS (%d WARNING)" % n_warn)
    r.close()  # libère la place pour la page
    time.sleep(1.5)
    p, _ = page()
    n = p.get('caster_alerts_total{reason="max_clients"}') if p is not None else None
    verifie(n == 1, "vbs-plafond : connexion VBS refusée au plafond comptée une fois, recalculs compris (%r)" % n)
    for k in (v, s2):
        k.close()


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    secrets = [MDP_ADMIN, S_URL, S_FAUX, "mdp-faux-source", "mdp-essai-un"]
    fichiers = [("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH)]
    S.executer(binaire, lanceur, "métriques-éteintes", [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, ""))] + fichiers,
               PORT, scenarios_eteinte, secrets)
    S.executer(binaire, lanceur, "métriques", [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, "metrics: true\n"))]
               + fichiers, PORT, scenarios_allumee, secrets)
    S.executer(binaire, lanceur, "métriques-near",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, "metrics: true\n")),
                ("sourcetable.dat", SOURCETABLE_NEAR), ("source.auth", AUTH_NEAR)],
               PORT, scenarios_near, secrets)
    S.executer(binaire, lanceur, "métriques-plafond",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, "metrics: true\nmax_clients: 1\n"))] + fichiers,
               PORT, scenarios_plafond, secrets)
    S.executer(binaire, lanceur, "métriques-événements",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, CONFIG_EVT))] + fichiers,
               PORT, scenarios_evenements, secrets)
    fichiers_near = [("sourcetable.dat", SOURCETABLE_NEAR), ("source.auth", AUTH_NEAR)]
    S.avec_resolveur(binaire, "métriques-vbs", {},
                     lambda: S.executer(binaire, lanceur, "métriques-vbs",
                                        [("caster.yaml", config_vbs("vbs-double.essai", ""))] + fichiers_near,
                                        PORT, scenarios_vbs_octets, secrets))
    S.executer(binaire, lanceur, "métriques-vbs-plafond",
               [("caster.yaml", config_vbs("127.0.0.1", "max_clients: 2\n"))] + fichiers_near,
               PORT, scenarios_vbs_plafond, secrets)
    print("métriques : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
