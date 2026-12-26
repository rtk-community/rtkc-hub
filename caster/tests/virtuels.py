#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais de l'état des points de montage virtuels (docs/contrats/admin-api.md § 6) contre le
binaire.

    python3 -I tests/virtuels.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Clé `virtual_api` absente : `GET /adm/api/v1/virtual` reçoit la même réponse qu'un point de
montage inconnu (404). Clé présente : accès par le compte d'administration en
`Authorization: Basic` seulement (sans identifiants, faux, dans l'adresse : 401 ; écoute
`no_adm` : 404) ; réponse 200 en JSON, relue ; contenu juste avec des bases candidates ou non
(SSR, no-near, position absente, hors sourcetable avec un nom à échapper), des rovers NEAR,
NEAR4 et VBS qui basculent (base partie, repli du VBS) ; aucune position, aucune GGA, aucune
adresse IP dans la réponse ; clé allumée par un rechargement ; bannissement après `ban_failures`
échecs sur ce chemin ; bascule `base_plus_proche` d'un rover qui se déplace ; refus de ce chemin
et bascules comptés par la page des métriques (même module d'administration, admin.c) ; bon mot
de passe d'administration avec un autre utilisateur : 401 ; champ `user` d'un rover accepté par
le contrôle des rovers (`rover_auth_file`), nom à échapper, relu à l'identique ;
rover servi par le caster VBS (simulé), sans chemin VBS ni position dans la réponse, puis qui
sort de la fenêtre (raison `vbs_sortie`, comptée par les métriques, écrite au journal) ;
NEAR et les droits des comptes (`near_respect_rights`, instance « near-droits ») et base mise de
côté sans remplaçante (instance « near-retrait ») : ntrip.md § 2.3. Ports :
CASTER_ESSAI_PORT + 7, + 8 et + 9 (caster VBS absent, ou simulé pour « virtuels-vbs »).
Bibliothèque standard seulement.
"""
import importlib.util
import json
import math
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
PORT_VBS = S.PORT + 9  # personne n'y écoute (le VBS refuse, le rover se replie), sauf « virtuels-vbs »
MDP_ADMIN = "mdp-essai-admin-virtuels"
S_FAUX = "mdp-sentinelle-virtuels-faux-3Kd8Zq"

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
idle_max_delay: 60
ntripcli_default_read_timeout: 2
ntripcli_default_write_timeout: 2
vbs:
  - host: 127.0.0.1
    port: %d
    vbs_min_km: 13
    vbs_max_km: 60
    vbs_mountpoint: VBS
rtcm_filter:
  - apply: NEAR4
    pass: 1005,1006
    convert:
      - types: 1077,1087
        conversion: msm7_4
ppp_rtk_mountpoints: [ PPPX ]
%s"""
AUTH = ("chef:surveillant:%s\nBASE1:b:mdp-essai-un\nBASE2:b:mdp-essai-deux\nSSR1:b:mdp-essai-ssr\nPPPX:b:mdp-essai-ppp\n"
        "LOIN:b:mdp-essai-loin\nSANSPOS:b:mdp-essai-pos\n*:joker:mdp-essai-joker\n") % MDP_ADMIN
# NOM_SPECIAL : voir NOM_JOKER plus bas.
NOM_SPECIAL = b'J\xc3\xa9\\"x'  # octets UTF-8, barre, guillemet
SOURCETABLE = (
    "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
    "STR;BASE2;Lyon;RTCM 3.3;;2;GPS;E;FRA;45.76;4.84;0;0;E;none;B;N;0;\n"
    "STR;SSR1;Corrections;RTCM3 SSR;;2;GPS;E;FRA;48.80;2.30;0;0;E;none;B;N;0;\n"
    # PPP-RTK : format sans « SSR », écartée seulement par ppp_rtk_mountpoints (ntrip.md § 2.3).
    "STR;PPPX;Etat;RTCM 3.3;;2;GPS;E;FRA;48.81;2.31;0;0;E;none;B;N;0;\n"
    "STR;LOIN;Ailleurs;RTCM 3.3;;2;GPS;E;FRA;48.84;2.34;0;0;E;none;B;N;0;no-near\n"
    "STR;SANSPOS;Inconnue;RTCM 3.3;;2;GPS;E;FRA;95.0;2.0;0;0;E;none;B;N;0;\n"
    "STR;NEAR;Proche;RTCM 3.3;;2;GPS;E;FRA;46.00;2.00;1;0;E;none;B;N;0;\n"
    "STR;NEAR4;Proche MSM4;RTCM 3.3;;2;GPS;E;FRA;46.00;2.00;1;0;E;none;B;N;0;\n"
    # Nom à octets à échapper, listé (relecture de la PR 48) ; « no-near » : n'est pas candidate.
    "STR;" + NOM_SPECIAL.decode("utf-8") + ";Speciale;RTCM 3.3;;2;GPS;E;FRA;48.83;2.33;0;0;E;none;B;N;0;no-near\n")
CHEMIN = "/adm/api/v1/virtual"
# Contrôle des rovers : un compte dont le nom a des octets à échapper (UTF-8, guillemet, barre).
NOM_ROVER = b'ro\xc3\xa9"v\\er'
MDP_ROVER = "mdp-essai-rover-virtuel"
# Texte écrit en UTF-8 par service.lancer : décodé en UTF-8 ici, le fichier a les octets voulus.
ROVER_AUTH = (b"user:" + NOM_ROVER + b":$5$selrover$9QDGsg42mDXUl0LWPEwzHPjjEYG25wfHPq2xMdZ4iQ2:2:*\n").decode("utf-8")
# Nom venu du réseau, admis par le joker : 3 à 5 lettres majuscules et chiffres (décision du
# propriétaire du 03/12/2026). Un nom à octets à échapper (UTF-8, barre, guillemet) n'est plus
# admis par le joker (refus vérifié ci-dessous) ; il est listé dans la sourcetable (NOM_SPECIAL,
# pas soumis au joker) pour que son échappement soit vérifié de bout en bout.
NOM_JOKER = b"JOK9"
NOM_JOKER_REFUSE = b'K\xc3\xa9\\"x'  # même forme, absent de la sourcetable : refusé par le joker


def demande(entetes="", chemin=CHEMIN, port=PORT, src=None):
    return S.requete("GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % (chemin, entetes), port=port, src=src)


def avec_compte(utilisateur="surveillant", mdp=MDP_ADMIN):
    return "Authorization: Basic %s\r\n" % S.b64(utilisateur, mdp)


def etat():
    """(objet JSON, texte) lus avec le bon compte ; objet None si la réponse est mauvaise."""
    d, e = demande(avec_compte())
    if not d.startswith(b"HTTP/1.1 200 OK\r\n") or not S.corps_conforme(d):
        return None, d.decode("latin-1")
    corps = d.partition(b"\r\n\r\n")[2]
    try:
        texte = corps.decode("ascii")  # contrat : sortie ASCII, noms échappés
        return json.loads(texte), texte
    except (ValueError, UnicodeDecodeError) as x:
        print("JSON refusé :", x)
        return None, corps.decode("latin-1")


def haversine_km(a, b):
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * 6371.0 * math.asin(math.sqrt(h))


def source(nom, mdp):
    s = S.cnx(PORT)
    s.sendall(b"SOURCE " + mdp.encode() + b" /" + nom + b"\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, _ = S.lire(s, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "source %r acceptée (%r)" % (nom, d[:40]))
    s.sendall(S.trame(1005, 19))
    return s


def rover(montage, lat=None, lon=None):
    r = S.cnx(PORT)
    r.sendall(b"GET /" + montage.encode() + b" HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "rover %s : 200" % montage)
    if lat is not None:
        r.sendall(S.gga_vbs(lat, lon))
    return r


def attendre(cond, delai=5.0):
    fin = time.monotonic() + delai * S.LENT
    while time.monotonic() < fin:
        e, _ = etat()
        if e is not None and cond(e):
            return e
        time.sleep(0.1)
    e, _ = etat()
    return e


def par_cle(liste, cle):
    return {x[cle]: x for x in liste}


def recharger(travail, proc, cles):
    """Réécrit caster.yaml avec `cles` en plus, envoie SIGHUP et attend le rechargement."""
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, cles))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)


def scenarios_eteint(travail, proc):
    d, _ = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "éteint : 404 (%r)" % S.tete(d))
    d3, _ = demande(avec_compte(), chemin="/INCONNU")
    verifie(d.split(b"\r\n")[0] == d3.split(b"\r\n")[0] and len(d) == len(d3),
            "éteint : même réponse qu'un point de montage inconnu")
    # Allumé par un rechargement (relecture de la PR 44 : seule l'extinction était essayée).
    recharger(travail, proc, "virtual_api: true\n")
    e, t = etat()
    verifie(e is not None and e["mountpoints_total"] == 3, "clé mise au rechargement : état servi (%s)" % t[:80])


def metrique(serie):
    """Valeur d'une série de la page des métriques (0 si absente), lue avec le bon compte."""
    d, _ = demande(avec_compte(), chemin="/adm/api/v1/metrics")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "page des métriques servie")
    for ligne in d.partition(b"\r\n\r\n")[2].decode("ascii").split("\n"):
        if ligne.startswith(serie + " "):
            return int(ligne.rpartition(" ")[2])
    return 0


def scenarios_admin(travail, proc):
    """Même module d'administration que les métriques : refus de /virtual comptés par code,
    bannissement après ban_failures échecs ; bascule base_plus_proche d'un rover qui se déplace,
    vue dans /virtual et comptée une fois par les métriques (premier choix non compté)."""
    e401 = 'caster_http_error_responses_total{code="401"}'
    e404 = 'caster_http_error_responses_total{code="404"}'
    a401, a404 = metrique(e401), metrique(e404)
    demande()
    demande(avec_compte(mdp=S_FAUX), src="127.0.0.5")
    demande(avec_compte(), port=PORT_SANS_ADM)
    verifie((metrique(e401) - a401, metrique(e404) - a404) == (2, 1),
            "refus de /virtual comptés par les métriques : deux 401, un 404")

    # Bannissement : ban_failures (3) mots de passe faux sur /virtual depuis 127.0.0.4.
    for k in range(3):
        d, _ = demande(avec_compte(mdp=S_FAUX), src="127.0.0.4")
        verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "échec %d : 401" % (k + 1))
    # Adresse bannie : gardée 10 s sans un octet puis fermée (acces.md § 3) ; lue ici 3 s.
    d, e = demande(avec_compte(), src="127.0.0.4")
    verifie(d == b"", "adresse bannie : aucune réponse, même avec le bon compte (%r, %s)" % (d[:40], e))
    verifie(metrique("caster_bans_total") == 1, "bannissement compté")
    e0, _ = etat()
    verifie(e0 is not None, "autre adresse : toujours servie")

    # Bascule par déplacement : r2 à Lyon (BASE2) va à Paris (BASE1, plus proche de plus de 500 m).
    s1 = source(b"BASE1", "mdp-essai-un")
    s2 = source(b"BASE2", "mdp-essai-deux")
    time.sleep(0.3 * S.LENT)
    r2 = rover("NEAR", 45.75, 4.85)
    e1 = attendre(lambda e: e["rovers"] and e["rovers"][0]["base"] == "BASE2")
    p = e1["rovers"][0] if e1 is not None and e1["rovers"] else {}
    verifie(p.get("base") == "BASE2" and p.get("switches") == 0, "rover sur BASE2, aucune bascule (%r)" % p)
    verifie(metrique('caster_near_switches_total{reason="base_plus_proche"}') == 0, "premier choix non compté")
    # Recalcul 10 s au moins après le précédent (ntrip.md § 2.3) : une GGA par seconde jusque-là.
    fin = time.monotonic() + 20 * S.LENT
    p2 = {}
    while time.monotonic() < fin:
        r2.sendall(S.gga_vbs(48.86, 2.36))
        e2, _ = etat()
        p2 = e2["rovers"][0] if e2 is not None and e2["rovers"] else {}
        if p2.get("base") == "BASE1":
            break
        time.sleep(1.0)
    verifie(p2.get("base") == "BASE1" and p2.get("switches") == 1 and p2.get("last_reason") == "base_plus_proche"
            and p2.get("choice_time", "") >= p.get("choice_time", "~"),
            "déplacement : bascule sur BASE1, base_plus_proche (%r)" % p2)
    attendu = round(haversine_km((48.86, 2.36), (48.85, 2.35)), 1)
    verifie(abs(p2.get("distance_km", 99) - attendu) <= 0.1, "distance à BASE1 après la bascule (%r)" % p2.get("distance_km"))
    verifie(metrique('caster_near_switches_total{reason="base_plus_proche"}') == 1,
            "bascule comptée une fois par les métriques (même point d'appel)")
    for x in (r2, s1, s2):
        x.close()


def confidentiel(texte):
    """Ni position, ni GGA, ni chemin VBS (il porte la position), ni adresse IP, ni secret.
    Les heures ISO (choice_time…) sont ôtées d'abord : « 20:34:48.869Z » contient « 48.86 » par hasard
    (faux échec vu sous valgrind le 07/12/2026). Seules les heures au format exact sont ôtées."""
    texte = re.sub(r'"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z"', '"HEURE"', texte)
    return ("127.0.0." not in texte and "GPGGA" not in texte and "48.86" not in texte and "4851" not in texte
            and "45.75" not in texte and "46.000000" not in texte and "4.840000" not in texte
            and "/147.0" not in texte and "?c=" not in texte and "4600.0" not in texte
            and '"position"' not in texte and '"lat"' not in texte and '"ip"' not in texte
            and "mdp-" not in texte and "surveillant" not in texte)


def scenarios_vbs(travail, proc):
    """Rover servi par le caster VBS (simulé ici, qui accepte et répond 200) : `served_by` vaut
    `vbs`, sans nom de base ; la réponse ne porte ni le chemin VBS ni la position (relecture de
    main, 08ebe90 : vérifié seulement après le repli sur une base)."""
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS))
    v.listen(8)
    v.settimeout(5 * S.LENT)
    s2 = source(b"BASE2", "mdp-essai-deux")
    time.sleep(0.3 * S.LENT)
    r = rover("VBS", 46.0, 4.84)
    u = None
    try:
        u, _ = v.accept()
    except socket.timeout:
        verifie(False, "vbs : connexion au caster VBS")
    if u is not None:
        q, _ = S.lire(u, 2, jusqua=b"\r\n\r\n")
        verifie(q.startswith(b"GET /46.000000/4.840000/"), "vbs : chemin VBS (position du rover) reçu (%r)" % q[:30])
        t = S.trame(1077, 30, 1)
        u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
        d, _ = S.lire(r, 3, n=len(t))
        verifie(d == t, "vbs : rover servi par le caster VBS (%r)" % d[:8])
    e = attendre(lambda e: len(e["rovers"]) == 1 and e["rovers"][0]["served_by"] == "vbs")
    p = e["rovers"][0] if e is not None and e["rovers"] else {}
    verifie(p.get("served_by") == "vbs" and p.get("base") is None and p.get("distance_km") is None
            and p.get("switches") == 0, "vbs : served_by vbs, sans base ni distance (%r)" % p)
    _, texte = etat()
    verifie(texte is not None and '"served_by":"vbs"' in texte and confidentiel(texte),
            "vbs : réponse pendant le service par le VBS sans chemin VBS, sans position, sans GGA, sans adresse "
            "IP, sans secret : %s" % texte)
    # Sortie de la fenêtre : le rover s'approche de BASE2 (1,4 km, sous vbs_min_km moins
    # l'hystérésis) ; au recalcul suivant (10 s au moins après le précédent, ntrip.md § 2.3), il
    # quitte le VBS pour BASE2 avec la raison vbs_sortie (pas base_ecartee), dans /virtual, la
    # page des métriques et le journal.
    fin = time.monotonic() + 20 * S.LENT
    p2 = {}
    while time.monotonic() < fin:
        r.sendall(S.gga_vbs(45.77, 4.85))
        e2, _ = etat()
        p2 = e2["rovers"][0] if e2 is not None and e2["rovers"] else {}
        if p2.get("served_by") == "base":
            break
        time.sleep(1.0)
    verifie(p2.get("served_by") == "base" and p2.get("base") == "BASE2" and p2.get("switches") == 1
            and p2.get("last_reason") == "vbs_sortie",
            "vbs : sortie de la fenêtre : BASE2, une bascule, raison vbs_sortie (%r)" % p2)
    verifie(metrique('caster_near_switches_total{reason="vbs_sortie"}') == 1
            and metrique('caster_near_switches_total{reason="base_ecartee"}') == 0,
            "vbs : sortie de la fenêtre comptée en vbs_sortie, pas en base_ecartee")
    verifie(S.attendre_journal(travail, "VBS: leaving (nearest base 1.4 km, out of window)"),
            "vbs : sortie de la fenêtre écrite au journal")
    for x in (r, u, v, s2):
        if x is not None:
            x.close()


def scenarios_allume(travail, proc):
    # Accès.
    d, _ = demande()
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized" and b'WWW-Authenticate: Basic realm="/adm"\r\n' in d,
            "sans identifiants : 401 avec WWW-Authenticate")
    d, _ = demande(chemin=CHEMIN + "?user=surveillant&password=" + MDP_ADMIN)
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "bon mot de passe dans l'adresse : refusé (401)")
    d, _ = demande(avec_compte(mdp=S_FAUX), src="127.0.0.5")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized" and b"WWW-Authenticate" not in d,
            "mauvais mot de passe : 401 sans WWW-Authenticate")
    d, _ = demande(avec_compte(utilisateur="b", mdp="mdp-essai-un"), src="127.0.0.6")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "compte d'une source : 401")
    d, _ = demande(avec_compte(utilisateur="intrus"), src="127.0.0.7")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized" and b"WWW-Authenticate" not in d,
            "bon mot de passe, mauvais utilisateur : 401")
    d, _ = demande("Authorization: Basic !!!\r\n")
    verifie(S.tete(d) == "HTTP/1.1 401 Unauthorized", "Authorization illisible : 401")
    d, _ = demande(avec_compte(), port=PORT_SANS_ADM)
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "écoute no_adm : 404")
    d, e = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 200 OK" and e == "EOF", "bon compte : 200 puis fermeture")
    verifie(b"\r\nContent-Type: application/json\r\n" in d and b"\r\nConnection: close\r\n" in d,
            "Content-Type JSON, Connection: close")

    # Sans base ni rover.
    e0, t0 = etat()
    verifie(e0 is not None, "JSON relu (vide)")
    if e0 is None:
        print(t0)
        return
    m0 = par_cle(e0["mountpoints"], "name")
    verifie(sorted(m0) == ["NEAR", "NEAR4", "VBS"] and e0["mountpoints_total"] == 3, "trois points virtuels")
    verifie(m0["NEAR"]["type"] == "near" and m0["NEAR"]["in_sourcetable"] and m0["NEAR"]["rtcm_filter"] is None,
            "NEAR : near, dans la table, sans filtre")
    verifie(m0["NEAR4"]["rtcm_filter"] == {"pass": [1005, 1006], "convert": [{"types": [1077, 1087],
                                                                              "conversion": "msm7_4"}]},
            "NEAR4 : filtre msm7_4 (%r)" % m0["NEAR4"]["rtcm_filter"])
    verifie(m0["VBS"]["type"] == "vbs" and not m0["VBS"]["in_sourcetable"], "VBS : vbs, hors de la table")
    verifie(e0["rovers"] == [] and e0["bases"] == [] and e0["truncated"] is False, "aucun rover, aucune base")

    # Bases : deux candidates, une écartée pour chaque raison d'exclusion (ppp_rtk comprise), plus une hors table.
    s1 = source(b"BASE1", "mdp-essai-un")
    s2 = source(b"BASE2", "mdp-essai-deux")
    autres = [source(b"SSR1", "mdp-essai-ssr"), source(b"PPPX", "mdp-essai-ppp"), source(b"LOIN", "mdp-essai-loin"),
              source(b"SANSPOS", "mdp-essai-pos"), source(NOM_JOKER, "mdp-essai-joker"),
              source(NOM_SPECIAL, "mdp-essai-joker")]
    x = S.cnx(PORT)
    x.sendall(b"SOURCE mdp-essai-joker /" + NOM_JOKER_REFUSE + b"\r\n\r\n")
    d, _ = S.lire(x, 2, jusqua=b"\r\n\r\n")
    x.close()
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n",
            "joker : nom à octets à échapper refusé (règle du 03/12/2026) (%r)" % d[:40])
    time.sleep(0.3 * S.LENT)
    # Rovers : r1 NEAR à Paris (BASE1), r2 NEAR4 à Lyon (BASE2), r3 VBS à 26,7 km de BASE2 (le
    # caster VBS n'écoute pas : repli sur BASE2), r4 NEAR sans GGA.
    r1 = rover("NEAR", 48.86, 2.36)
    r2 = rover("NEAR4", 45.75, 4.85)
    r3 = rover("VBS", 46.0, 4.84)
    r4 = rover("NEAR")
    e1 = attendre(lambda e: len(e["rovers"]) == 4 and all(
        r["served_by"] == "base" for r in e["rovers"] if r["mountpoint"] != "NEAR" or r["choice_time"]))
    verifie(e1 is not None, "JSON relu (bases et rovers)")
    if e1 is None:
        return
    rv = e1["rovers"]
    verifie([r["id"] for r in rv] == sorted(r["id"] for r in rv) and e1["rovers_total"] == 4,
            "rovers rangés par identifiant, total 4")
    p1, p2, p3, p4 = rv
    verifie(p1["mountpoint"] == "NEAR" and p1["served_by"] == "base" and p1["base"] == "BASE1"
            and p1["switches"] == 0 and p1["last_reason"] is None and p1["user"] is None
            and isinstance(p1["choice_time"], str) and p1["choice_time"].endswith("Z"),
            "r1 : NEAR servi par BASE1, aucune bascule (%r)" % p1)
    attendu = round(haversine_km((48.86, 2.36), (48.85, 2.35)), 1)
    verifie(abs(p1["distance_km"] - attendu) <= 0.1 and p1["distance_km"] == round(p1["distance_km"], 1),
            "r1 : distance à BASE1 arrondie à 0,1 km (%r, attendu ≈ %r)" % (p1["distance_km"], attendu))
    verifie(p2["mountpoint"] == "NEAR4" and p2["base"] == "BASE2" and p2["switches"] == 0, "r2 : NEAR4 servi par BASE2")
    verifie(p3["mountpoint"] == "VBS" and p3["served_by"] == "base" and p3["base"] == "BASE2"
            and p3["switches"] == 1 and p3["last_reason"] == "vbs_repli",
            "r3 : VBS refusé, repli sur BASE2 (%r)" % p3)
    verifie(p4["mountpoint"] == "NEAR" and p4["served_by"] == "none" and p4["base"] is None
            and p4["distance_km"] is None and p4["choice_time"] is None and p4["switches"] == 0,
            "r4 : sans GGA, aucune base (%r)" % p4)
    m1 = par_cle(e1["mountpoints"], "name")
    verifie((m1["NEAR"]["rovers"], m1["NEAR4"]["rovers"], m1["VBS"]["rovers"]) == (2, 1, 1),
            "rovers par point virtuel : 2, 1, 1")
    b1 = par_cle(e1["bases"], "mountpoint")
    nom_joker = NOM_JOKER.decode("latin-1")
    nom_special = NOM_SPECIAL.decode("latin-1")  # \u00XX par octet : relu en Latin-1, octets d'origine
    verifie(sorted(b1) == sorted(["BASE1", "BASE2", "LOIN", "SANSPOS", "SSR1", "PPPX", nom_joker, nom_special])
            and e1["bases_total"] == 8, "huit bases vivantes (%r)" % sorted(b1))
    verifie("PPPX" in b1 and b1["PPPX"]["exclusion"] == "ppp_rtk" and not b1["PPPX"]["near_candidate"],
            "exclusion : ppp_rtk (ppp_rtk_mountpoints, format sans « SSR »)")
    verifie(b1["BASE1"]["near_candidate"] and b1["BASE1"]["exclusion"] is None and b1["BASE1"]["virtual_rovers"] == 1,
            "BASE1 candidate, un rover virtuel")
    verifie(b1["BASE2"]["near_candidate"] and b1["BASE2"]["virtual_rovers"] == 2 and b1["BASE2"]["rovers"] == 2,
            "BASE2 candidate, deux rovers virtuels")
    verifie((b1["SSR1"]["exclusion"], b1["LOIN"]["exclusion"], b1["SANSPOS"]["exclusion"]) == ("ssr", "no_near",
                                                                                              "no_position")
            and not any(b1[n]["near_candidate"] for n in ("SSR1", "LOIN", "SANSPOS")),
            "exclusions : ssr, no_near, no_position")
    verifie(nom_joker in b1 and b1[nom_joker]["exclusion"] == "not_in_sourcetable",
            "nom venu du réseau (joker) relu à l'identique, hors sourcetable")
    verifie(nom_special in b1 and b1[nom_special]["exclusion"] == "no_near",
            "nom à octets à échapper (UTF-8, barre, guillemet) échappé puis relu à l'identique")

    # BASE1 part : r1 bascule sur BASE2 (base_ecartee).
    s1.close()
    e2 = attendre(lambda e: e["rovers"][0]["base"] == "BASE2")
    p1b = e2["rovers"][0] if e2 is not None else {}
    verifie(p1b.get("base") == "BASE2" and p1b.get("switches") == 1 and p1b.get("last_reason") == "base_ecartee"
            and p1b.get("choice_time", "") >= p1["choice_time"],
            "BASE1 partie : r1 bascule sur BASE2, base_ecartee (%r)" % p1b)
    attendu = round(haversine_km((48.86, 2.36), (45.76, 4.84)), 1)
    verifie(abs(p1b.get("distance_km", 0) - attendu) <= 0.2, "r1 : distance à BASE2 (%r ≈ %r)" % (
        p1b.get("distance_km"), attendu))
    verifie("BASE1" not in par_cle(e2["bases"], "mountpoint") if e2 else False, "BASE1 n'est plus listée")

    # Aucune position, aucune GGA, aucune adresse dans la réponse.
    _, t = etat()
    for texte in (t0, t, json.dumps(e1)):
        verifie(confidentiel(texte), "réponse sans position, sans GGA, sans adresse IP, sans secret : " + texte)
    r4.close()
    e3 = attendre(lambda e: e["rovers_total"] == 3)
    verifie(e3 is not None and e3["rovers_total"] == 3, "rover parti : plus listé")
    for x in [s2, r1, r2, r3] + autres:
        x.close()

    # Filtre changé au rechargement : un rover garde celui de son arrivée (rtcm-filtre.md) ; la page
    # le compte dans `rovers_previous_filter` (relecture de main, 08ebe90 : elle montrait le filtre
    # lu comme celui que tous les rovers suivent).
    s2 = source(b"BASE2", "mdp-essai-deux")
    time.sleep(0.3 * S.LENT)
    ra = rover("NEAR4", 45.75, 4.85)
    e = attendre(lambda e: par_cle(e["mountpoints"], "name")["NEAR4"]["rovers"] == 1)
    verifie(e is not None and par_cle(e["mountpoints"], "name")["NEAR4"]["rovers_previous_filter"] == 0,
            "filtre : rover arrivé avec le filtre en service : 0 sur l'ancien")
    recharger(travail, proc, "virtual_api: true\n")
    e, _ = etat()
    verifie(e is not None and par_cle(e["mountpoints"], "name")["NEAR4"]["rovers_previous_filter"] == 0,
            "filtre : rechargement sans changement du filtre : toujours 0")
    change = CONFIG.replace("    pass: 1005,1006\n", "    pass: 1005\n", 1)
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(change % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)
    rb = rover("NEAR4", 45.75, 4.85)
    e = attendre(lambda e: par_cle(e["mountpoints"], "name")["NEAR4"]["rovers"] == 2)
    m = par_cle(e["mountpoints"], "name")["NEAR4"] if e is not None else {}
    verifie(m.get("rtcm_filter", {}).get("pass") == [1005] and m.get("rovers_previous_filter") == 1,
            "filtre changé : filtre lu affiché, 1 rover sur l'ancien (%r)" % m.get("rovers_previous_filter"))
    verifie(e is not None and all(x.get("rovers_previous_filter") == 0 for x in e["mountpoints"] if x["name"] != "NEAR4"),
            "filtre changé : les autres points de montage à 0")
    for x in (ra, rb, s2):
        x.close()
    recharger(travail, proc, "virtual_api: true\n")

    # Clé retirée au rechargement : 404 aussitôt.
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: false\n"))
    n_avant = S.journal(travail).count("Reloading blocklist")
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * S.LENT
    while time.monotonic() < fin and S.journal(travail).count("Reloading blocklist") <= n_avant:
        time.sleep(0.1)
    time.sleep(0.3 * S.LENT)
    d, _ = demande(avec_compte())
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "clé retirée au rechargement : 404")


def scenarios_comptes(travail, proc):
    """Champ `user` de bout en bout : rover accepté par rover_auth_file, nom échappé et relu."""
    s1 = source(b"BASE1", "mdp-essai-un")
    time.sleep(0.3 * S.LENT)
    r = S.cnx(PORT)
    cle = __import__("base64").b64encode(NOM_ROVER + b":" + MDP_ROVER.encode()).decode()
    r.sendall(("GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n" % cle).encode())
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "rover avec compte : 200 (%r)" % S.tete(d))
    r.sendall(S.gga_vbs(48.86, 2.36))
    e = attendre(lambda e: len(e["rovers"]) == 1 and e["rovers"][0]["served_by"] == "base")
    p = e["rovers"][0] if e is not None and e["rovers"] else {}
    verifie(p.get("user") == NOM_ROVER.decode("latin-1") and p.get("base") == "BASE1",
            "user : compte du rover, relu à l'identique (%r)" % p)
    _, t = etat()
    verifie('"user":"ro\\u00c3\\u00a9\\u0022v\\u005cer"' in t,
            "user : octets hors ASCII, guillemet et barre écrits \\u00XX (%s)" % t)
    verifie(MDP_ROVER not in t and "selrover" not in t, "ni mot de passe ni empreinte du rover")
    for x in (r, s1):
        x.close()


# NEAR et les droits (clé near_respect_rights, ntrip.md § 2.3) : bases A (km 0), B (km 20) et C
# (km 60) sur un méridien, rover au km 2, donc plus près de A.
def km(d):
    return 45.0 + d / 111.19493


STR_DROITS = "STR;%s;%s;RTCM 3.3;;2;GPS;E;FRA;%.5f;3.00;%d;0;E;none;B;N;0;%s\n"


def table_droits(ecartees=()):
    return ("".join(STR_DROITS % (n, n, km(d), 0, "no-near" if n in ecartees else "")
                    for n, d in (("A", 0), ("B", 20), ("C", 60)))
            + "".join(STR_DROITS % (n, "Proche", 46.0, 1, "") for n in ("NEAR", "NEAR4")))


AUTH_DROITS = "chef:surveillant:%s\nA:b:mdp-essai-un\nB:b:mdp-essai-deux\nC:b:mdp-essai-trois\n" % MDP_ADMIN
MDP_DROITS = {"A": "mdp-essai-un", "B": "mdp-essai-deux", "C": "mdp-essai-trois"}
EMPREINTE = "$5$selrover$9QDGsg42mDXUl0LWPEwzHPjjEYG25wfHPq2xMdZ4iQ2"  # MDP_ROVER
VIRTUELS = "NEAR,NEAR4,VBS"
CLE_DROITS = "near_respect_rights: true\nrover_auth_file: rover.auth\n"


def comptes(limite=None, public=None):
    """Fichier des comptes : « limite » (droits donnés ; None : pas de compte), « seul » (aucune
    base), « tout », et la ligne « public » s'il y en a une."""
    t = "group:lot:C\n"
    if limite is not None:
        t += "user:limite:%s:-1:%s\n" % (EMPREINTE, limite)
    t += "user:seul:%s:-1:%s\nuser:tout:%s:-1:*\n" % (EMPREINTE, VIRTUELS, EMPREINTE)
    return t + ("public:%s\n" % public if public is not None else "")


def poser(travail, proc, cles=None, **fichiers):
    """Écrit les fichiers donnés (« rover » : rover.auth ; « table » : sourcetable.dat), recharge, et
    rend l'heure du signal."""
    for cle, nom in (("rover", "rover.auth"), ("table", "sourcetable.dat")):
        if cle in fichiers:
            S.ecrire(travail, nom, fichiers[cle])
    if cles is not None:
        S.ecrire(travail, "caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\n" + cles))
    t = time.monotonic()
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "droits : rechargement")
    return t


def rover_droits(montage, compte=None, d=2):
    r = S.cnx(PORT)
    a = "Authorization: Basic %s\r\n" % S.b64(compte, MDP_ROVER) if compte is not None else ""
    r.sendall(("GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n%s\r\n" % (montage, a)).encode())
    t, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    code = S.tete(t)
    if code == "HTTP/1.1 200 OK" and d is not None:
        r.sendall(S.gga_vbs(km(d), 3.0))
    return r, code


SUITE = [0]


def recues(rovers, sources):
    """Chaque source envoie une trame neuve ; rend, pour chaque rover, les bases dont il a reçu la
    trame, dans l'ordre alphabétique (« fermé » : connexion fermée)."""
    SUITE[0] += 1
    t = {}
    for k, (nom, s) in enumerate(sorted(sources.items())):
        t[nom] = S.trame(1077 + 10 * k, 60 + SUITE[0] % 200, SUITE[0] % 16)
        s.sendall(t[nom])
    time.sleep(0.4 * S.LENT)
    sortie = []
    for r in rovers:
        d, fin = S.lire(r, 0.1)
        sortie.append("fermé" if fin == "EOF" else "".join(n for n in sorted(t) if t[n] in d))
    return sortie


def etat_rover(montage, compte):
    e, _ = etat()
    return next((x for x in (e or {"rovers": []})["rovers"] if x["mountpoint"] == montage and x["user"] == compte), {})


def scenarios_droits(travail, proc):
    """near_respect_rights : comptes limités, groupes, comptes sans base, repli du VBS, droits retirés
    et rendus à chaud, compte révoqué, bases publiques, réseau ouvert."""
    src = {n: source(n.encode(), m) for n, m in MDP_DROITS.items()}
    time.sleep(0.3 * S.LENT)
    # Réseau tout réservé (aucune ligne « public ») ; « limite » : B par son nom, C par un groupe.
    _, code = rover_droits("A", "limite")
    verifie(code == "HTTP/1.1 401 Unauthorized", "droits : A refusée par son nom au compte limité (%r)" % code)
    _, code = rover_droits("NEAR")
    verifie(code == "HTTP/1.1 401 Unauthorized", "droits : NEAR réservé : 401 sans compte (%r)" % code)
    r, _ = rover_droits("NEAR", "limite")
    r4, _ = rover_droits("NEAR4", "limite")
    seul, _ = rover_droits("NEAR", "seul")
    tout, _ = rover_droits("NEAR", "tout")
    # VBS : rover au km -15 (A à 15 km, dans la fenêtre), caster VBS absent : repli.
    v, _ = rover_droits("VBS", "limite", -15)
    verifie(S.attendre_journal(travail, "VBS: leaving (upstream refused or failed"),
            "droits : VBS essayé, fenêtre jugée sur toutes les bases")
    d = recues([r, seul, tout, v], src)
    verifie(d == ["B", "", "A", "B"], "droits : limité B, sans base rien, tout A, repli du VBS B (%r)" % d)
    e = etat_rover("NEAR4", "limite")
    verifie(e.get("base") == "B", "droits : NEAR4 suit les mêmes droits (%r)" % e)
    e = etat_rover("NEAR", "seul")
    verifie(e.get("served_by") == "none", "droits : compte sans base : served_by none (%r)" % e)
    ligne = "closest bases - dist -1.00, - dist -1.00"
    for _ in range(3):
        seul.sendall(S.gga_vbs(km(2), 3.0))
        time.sleep(1.1)
    verifie(S.journal(travail).count(ligne) == 1, "droits : compte sans base : une seule ligne dist_table (%d)"
            % S.journal(travail).count(ligne))
    r4.close()
    v.close()

    # La source de B part : C, permise par le groupe, jamais A.
    src.pop("B").close()
    verifie(S.attendre_journal(travail, "Switching virtual source from B to C"), "droits : B partie : C")
    d = recues([r, tout], src)
    verifie(d == ["C", "A"], "droits : B partie : limité sur C, jamais A (%r)" % d)
    # C retirée au compte, B revenue entre-temps et permise : changement au rechargement, sans GGA.
    src["B"] = source(b"B", MDP_DROITS["B"])
    poser(travail, proc, rover=comptes(VIRTUELS + ",B"))
    d = recues([r, tout], src)
    verifie(d == ["B", "A"], "droits : droit sur C retiré à chaud : B dès le rechargement (%r)" % d)
    # Plus aucune base permise : envoi arrêté, connexion ouverte ; puis retour, sans GGA non plus.
    avant = etat_rover("NEAR", "limite")
    poser(travail, proc, rover=comptes(VIRTUELS))
    d = [recues([r, tout], src) for _ in range(3)]
    verifie(d == [["", "A"]] * 3, "droits : plus aucune base permise : plus rien (%r)" % d)
    e = etat_rover("NEAR", "limite")
    verifie(e.get("served_by") == "none" and e.get("base") is None and e.get("last_reason") == "base_ecartee"
            and e.get("switches") == avant.get("switches") and e.get("id") == avant.get("id"),
            "droits : served_by none, base_ecartee, même connexion, pas une bascule (%r)" % e)
    verifie(S.attendre_journal(travail, "Leaving virtual source B: no base allowed for this rover, waiting"),
            "droits : arrêt écrit au journal")
    poser(travail, proc, rover=comptes(VIRTUELS + ",B,@lot"))
    d = recues([r, tout], src)
    e = etat_rover("NEAR", "limite")
    verifie(d == ["B", "A"] and e.get("id") == avant.get("id") and e.get("switches") == avant.get("switches", 0) + 1,
            "droits : droits rendus : B reprend seule, même connexion, une bascule (%r, %r)" % (d, e))
    # Marque no-near : prioritaire, même pour le compte « * » et une base de la liste du compte.
    poser(travail, proc, table=table_droits("AB"))
    d = recues([r, tout], src)
    verifie(d == ["C", "C"], "droits : no-near sur A et B : C pour les deux (%r)" % d)
    poser(travail, proc, table=table_droits())

    # Compte révoqué. NEAR réservé : session coupée, comme avant. NEAR public : session gardée, mais
    # sur les seules bases publiques.
    r2, _ = rover_droits("NEAR", "limite")
    d = recues([r2], src)
    verifie(d == ["B"], "droits : nouvelle session du compte limité : B (%r)" % d)
    poser(travail, proc, rover=comptes(None, "NEAR,C"))
    d = recues([r2, tout], src)
    verifie(d[0] == "C", "droits : compte révoqué, NEAR public : base publique C seulement (%r)" % d)
    poser(travail, proc, rover=comptes(None))
    d = recues([r2], src)
    verifie(d == ["fermé"], "droits : compte révoqué, NEAR réservé : session coupée (%r)" % d)
    r.close()
    seul.close()

    # Sans compte : bases ouvertes à tous. Tout public d'abord (réseau ouvert).
    poser(travail, proc, rover=comptes(public="*"))
    libre, _ = rover_droits("NEAR")
    nomme, _ = rover_droits("A")
    d = recues([libre, nomme], src)
    verifie(d == ["A", "A"], "droits : tout public : A, la plus proche (%r)" % d)
    # A réservée en cours de service.
    avant = recues([tout], src)[0]
    poser(travail, proc, rover=comptes(public="*,!A"))
    d = recues([libre, nomme, tout], src)
    verifie(d[0] == "B" and d[1] == "fermé" and d[2] == avant,
            "droits : A réservée en service : NEAR sans compte sur B, A par son nom coupée, compte « * » "
            "inchangé (%r, avant %r)" % (d, avant))
    # Toutes réservées, puis rouvertes.
    poser(travail, proc, rover=comptes(public=VIRTUELS))
    d = recues([libre], src)
    verifie(d == [""], "droits : toutes les bases réservées : plus rien, connexion ouverte (%r)" % d)
    poser(travail, proc, rover=comptes(public="*"))
    d = recues([libre], src)
    verifie(d == ["A"], "droits : bases rouvertes : A reprend seule (%r)" % d)
    # Clé retirée : les droits ne limitent plus NEAR (comportement d'avant la clé).
    poser(travail, proc, cles="rover_auth_file: rover.auth\n", rover=comptes(public=VIRTUELS))
    sans, _ = rover_droits("NEAR")
    d = recues([libre, sans], src)
    verifie(d == ["A", "A"], "droits : clé absente : A servie comme avant (%r)" % d)
    # Clé posée sans contrôle des rovers : sans effet.
    poser(travail, proc, cles="near_respect_rights: true\n")
    sans2, _ = rover_droits("NEAR")
    d = recues([libre, sans2], src)
    verifie(d == ["A", "A"], "droits : sans fichier des comptes, la clé n'a pas d'effet (%r)" % d)
    for x in (libre, nomme, tout, sans, sans2, r2, *src.values()):
        x.close()


def scenarios_retrait(travail, proc):
    """Sans la clé : base mise de côté (no-near) à chaud, seule du réseau. Le rover qui n'envoie plus
    de GGA n'en reçoit plus rien 15 s au plus après le rechargement, sans être coupé ; la reprise suit
    le retrait de la marque ; le rover qui la demande par son nom la garde."""
    src = {"A": source(b"A", MDP_DROITS["A"])}
    time.sleep(0.3 * S.LENT)
    r, _ = rover_droits("NEAR")
    nomme, _ = rover_droits("A")
    verifie(recues([r, nomme], src) == ["A", "A"], "retrait : NEAR sert A")
    t0 = poser(travail, proc, table=table_droits("A"))
    arret = None
    while arret is None and time.monotonic() - t0 < 14.5 + 3 * (S.LENT - 1):
        if etat_rover("NEAR", None).get("served_by") == "none":
            arret = time.monotonic() - t0
        time.sleep(0.2)
    verifie(arret is not None, "retrait : envoi arrêté 15 s au plus après le rechargement (%r s)" % arret)
    d = [recues([r, nomme], src) for _ in range(3)]
    # La première lecture vide ce qui restait en route d'avant l'arrêt.
    verifie(d == [["", "A"]] * 3, "retrait : plus une trame de A par NEAR, connexion ouverte (%r)" % d)
    e = etat_rover("NEAR", None)
    verifie(e.get("last_reason") == "base_ecartee" and e.get("switches") == 0, "retrait : base_ecartee (%r)" % e)
    poser(travail, proc, table=table_droits())
    d = recues([r, nomme], src)
    verifie(d == ["A", "A"], "retrait : marque ôtée : reprise seule, sans GGA (%r)" % d)
    # Avec des GGA : arrêt au premier calcul dû, puis une autre base arrive et sert.
    poser(travail, proc, table=table_droits("A"))
    fin = time.monotonic() + 14.5 + 3 * (S.LENT - 1)
    while time.monotonic() < fin and etat_rover("NEAR", None).get("served_by") != "none":
        r.sendall(S.gga_vbs(km(2), 3.0))
        time.sleep(1.0)
    verifie(recues([r], src) == [""], "retrait : avec des GGA, arrêt aussi")
    src["B"] = source(b"B", MDP_DROITS["B"])
    time.sleep(1.1 * S.LENT)
    r.sendall(S.gga_vbs(km(2), 3.0))
    verifie(attendre(lambda e: any(x["base"] == "B" for x in e["rovers"])) is not None
            and recues([r], src) == ["B"], "retrait : B arrive : servie à la GGA suivante")
    for x in (r, nomme, *src.values()):
        x.close()


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    secrets = [MDP_ADMIN, S_FAUX, "mdp-essai-un", "mdp-essai-deux", "mdp-essai-joker", MDP_ROVER]
    fichiers = [("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH)]
    S.executer(binaire, lanceur, "virtuels-éteint",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, ""))] + fichiers, PORT, scenarios_eteint,
               secrets)
    S.executer(binaire, lanceur, "virtuels",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\n"))] + fichiers, PORT,
               scenarios_allume, secrets)
    # Délai de lecture du caster VBS long : le caster VBS simulé se tait pendant les 10 s qui
    # précèdent le recalcul de la sortie de la fenêtre (sans cela : repli, vbs_repli).
    config_vbs = CONFIG.replace("ntripcli_default_read_timeout: 2\n", "ntripcli_default_read_timeout: 120\n")
    S.executer(binaire, lanceur, "virtuels-vbs",
               [("caster.yaml", config_vbs % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\nmetrics: true\n"))]
               + fichiers, PORT,
               scenarios_vbs, secrets)
    S.executer(binaire, lanceur, "virtuels-admin",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS,
                                          "virtual_api: true\nmetrics: true\nban_failures: 3\nban_window: 60\n"
                                          "ban_duration: 60\n"))] + fichiers, PORT,
               scenarios_admin, secrets)
    S.executer(binaire, lanceur, "virtuels-comptes",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS,
                                          "virtual_api: true\nrover_auth_file: rover.auth\n")),
                ("rover.auth", ROVER_AUTH)] + fichiers, PORT, scenarios_comptes, secrets)
    droits = [("sourcetable.dat", table_droits()), ("source.auth", AUTH_DROITS)]
    S.executer(binaire, lanceur, "near-droits",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\n" + CLE_DROITS)),
                ("rover.auth", comptes(VIRTUELS + ",B,@lot"))] + droits, PORT, scenarios_droits, secrets)
    S.executer(binaire, lanceur, "near-retrait",
               [("caster.yaml", CONFIG % (PORT, PORT_SANS_ADM, PORT_VBS, "virtual_api: true\n"))] + droits, PORT,
               scenarios_retrait, secrets)
    print("virtuels : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
