#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais du service NTRIP (étape 3) contre le binaire, sans caster de référence.

    python3 -I tests/service.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Lance le caster sur 127.0.0.1 (ports 24200-24201, ou CASTER_ESSAI_PORT et le suivant) avec une
configuration écrite ici (mots de passe d'essai factices), joue des échanges NTRIP 1 et 2 et
vérifie les réponses octet pour octet (textes de docs/contrats/ntrip.md), le relais, les refus,
la file bornée d'un rover lent, le quota, le rechargement par SIGHUP (fichier invalide : l'ancien gardé), l'absence de mot de passe
dans les journaux et l'arrêt propre (code 0). Bibliothèque standard seulement.
"""
import base64
import datetime
import http.server
import json
import os
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

PORT = int(os.environ.get("CASTER_ESSAI_PORT", "24200"))  # deux ports à partir de celui-ci
LENT = 1  # facteur de délais (valgrind : plus lent)

CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    proxy_protocol: true
trusted_http_proxy: [ "127.0.0.1", "10.0.0.1" ]
trusted_http_ip_header: "X-Forwarded-For"
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
host_auth_file: host.auth
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 2
source_read_timeout: 4
idle_max_delay: 30
backlog_evbuffer: 16384
http_header_max_size: 512
http_content_length_max: 200
# Bannissement essayé à part (scénario « accès ») : ici, des refus voulus viennent de 127.0.0.1.
ban_failures: 0
""" % (PORT, PORT + 1)
SOURCETABLE = ("CAS;essai.invalid;2101;E;E;0;FRA;48.85;2.35;0.0.0.0;0;http://essai.invalid/\n"
               "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
               "STR;BASE2;Lyon;RTCM 3.3;;2;GPS;E;FRA;45.76;4.84;0;0;E;none;B;N;0;\n"
               "STR;NEAR;Proche;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n")
AUTH = ("BASE1:base1:mdp-essai-un\nBASE2:base2:mdp-essai-deux\nNOSTR:nostr:mdp-essai-nostr\n"
        "*:joker:mdp-essai-joker\n")
AUTH2 = "BASE1:base1:mdp-essai-nouveau\nBASE2:base2:mdp-essai-deux\n"
# Instance « accès » : un point de montage connu dont le nom contient « : » (relecture de la PR
# 48) ; admis (sourcetable), écrit en clair aux journaux.
SOURCETABLE_ACCES = (SOURCETABLE + "STR;A:B;Deux-points;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n"
                     # Nom connu qui ressemble à des identifiants (relecture de la PR 48).
                     "STR;alice:mdp-sentinelle-rover-connu-6Vb1Hs4Zt9Lm;Connu;RTCM 3.3;;2;GPS;E;FRA;47;3;0;0;E;none;B;N;0;\n")
# Valeurs envoyées par les clients et absentes de source.auth : ni dans les journaux, ni dans la
# mémoire du caster après usage (effacées avant d'être libérées). Longues : la mémoire est
# cherchée sur leur fin seulement (à partir du 16ᵉ caractère, MOTIF_DEBUT), car l'allocateur
# réécrit le début d'un bloc libéré (glibc : 16 octets de chaînage ; ASan : sa marque de
# libération) ; sans cela un reste en tête de bloc échapperait à l'essai.
S_SOURCE = "mdp-sentinelle-source-7Kq2Vx9Lp4Wz"
S_CASSE = "mdp-sentinelle-casse-3Hn8Rt5Ym1Qd"
S_POST = "mdp-sentinelle-post-6Bv4Jc2Ns8Xf"
S_ROVER = "mdp-sentinelle-rover-9Gm3Tk7Pw5Ze"
S_DEUX = "mdp-sentinelle-deux-mots-2Ld6Wq8Hr4"
S_DOUBLE = "mdp-sentinelle-remplacee-5Tc9Mw3Kx7"  # Authorization remplacé par un second
S_NONLU = "mdp-sentinelle-non-lue-8Fp2Zr6Vb4"     # requête refusée avant cet en-tête
S_JETE = "mdp-sentinelle-jetee-4Qy7Hd1Ns9Lc"      # octets lus et jetés après la réponse
S_INVERSE = "mdp-sentinelle-inversee-1Vt6Bq3Jx8Rm"  # « SOURCE /MOUNT motdepasse » : mots à l'envers
S_INVERSE2 = "mdp-sentinelle-inversee-casse-7Yk2Dn5Wp9"  # de même avec « Source » (501)
S_INVERSE3 = "/mdp-sentinelle-barre-6Rw3Tz8Hq2Yd"  # mot de passe qui commence par « / », ligne à l'endroit
S_URI = "mdp-sentinelle-uri-absolue-3Gh8Lq1Zc6Nt"    # « GET http://nom:motdepasse@hôte/BASE »
S_URI2 = "mdp-sentinelle-uri-chemin-9Pw4Xs7Kb2Mf"    # « GET /nom:motdepasse@hôte:2101/BASE »
# Relecture de la PR 31 : « :// » dans le mot de passe d'un chemin ; mot de passe en 3ᵉ mot écrit
# « /motdepasse » après un point de montage en « / », ou sans aucun « / ».
S_SCHEMA = "mdp-sentinelle-schema-4Kd8Wq2Zr7Np"      # « GET /alice:S_SCHEMA://suite@hôte/BASE »
S_SCHEMA2 = "mdp-sentinelle-schema-deux-8Tb3Yh6Lc1Qs"  # « GET http://alice:S_SCHEMA2://suite@hôte/BASE »
S_BARRES = "mdp-sentinelle-deux-barres-2Gm7Rx4Vn9Kd"  # « SOURCE /BASE1 /S_BARRES »
S_REQ = "mdp-sentinelle-avant-question-6Gv2Nd9Kx4"   # « GET /alice:S_REQ?suite@hôte/BASE »
S_SANS = "mdp-sentinelle-sans-barre-5Hj1Pc8Ws3Tf"     # « SOURCE BASE1 S_SANS »
# Suite du masquage (03/12/2026) : mot de passe en 3ᵉ mot « /motdepasse » après un point de
# montage connu sans « / » ; identifiants collés dans le 3ᵉ mot d'un SOURCE ; nom de point de
# montage qui porte des identifiants, admis par le joker « * » (POST et SOURCE).
S_INV4 = "mdp-sentinelle-connu-puis-barre-7Jw2Qm5Xt8Ld"  # « SOURCE BASE1 /S_INV4 »
S_SRC_AT = "mdp-sentinelle-source-arobase-4Ny9Kc3Vh6Ps"  # « SOURCE mdp /alice:S_SRC_AT@hôte/BASE1 »
S_JOK1 = "mdp-sentinelle-joker-post-3Fz8Lw1Rq6Hn"      # « POST /XS_JOK1@hôte/JX », joker (« @ » seul)
S_JOK2 = "mdp-sentinelle-joker-question-9Dk4Tb7Wm2Yc"  # « POST /nom:S_JOK2?suite@hôte/JX », joker
S_JOK3 = "mdp-sentinelle-joker-source-6Hv1Np8Zs3Qg"    # « SOURCE mdp-essai-joker /XS_JOK3@hôte/JX » (« @ » seul)
S_HTTP = "mdp-sentinelle-source-http-8Ty3Lc6Qm1Wv"     # « SOURCE mdp HTTP/alice:S_HTTP@hôte/BASE1 »
S_JOK4 = "mdp-sentinelle-joker-deux-points-2Wq7Kd4Zn9Fb"  # « SOURCE mdp-essai-joker /nom:S_JOK4 » (sans « @ »)
S_DPT = "mdp-sentinelle-deux-points-8Hs3Lq6Vd1Zr"  # « GET /alice:S_DPT », ni « @ » ni « ? »
S_METH = "mdp-sentinelle-methode-4Gp7Kx2Rv9Qe"  # « PUT /alice:S_METH », « HEAD … », « OPTIONS … »
S_DEUX2 = "mdp-sentinelle-deux-points-enc-3Fm9Tc5Wy2Jn"  # « GET /alice%3aS_DEUX2?x=1 » (minuscules)
S_ENC = "mdp-sentinelle-encodee-5Rt8Bn3Xw6Kq"  # « GET /alice%3AS_ENC%40hôte/BASE1 » (« : » et « @ » encodés)
SENTINELLES = [S_SOURCE, S_CASSE, S_POST, base64.b64encode(("base2:" + S_POST).encode()).decode(),
               base64.b64encode(("rover:" + S_ROVER).encode()).decode(), S_ROVER, S_DEUX,
               base64.b64encode(("base2:" + S_DOUBLE).encode()).decode(), S_DOUBLE,
               base64.b64encode(("rover:" + S_NONLU).encode()).decode(), S_JETE, S_INVERSE, S_INVERSE2,
               S_INVERSE3, S_URI, S_URI2, S_SCHEMA, S_SCHEMA2, S_BARRES, S_SANS, S_REQ, S_INV4, S_SRC_AT,
               S_JOK1, S_JOK2, S_JOK3, S_JOK4, S_ENC, S_HTTP, S_DEUX, S_DPT, S_DEUX2, S_METH]
MOTIF_DEBUT = 16
BLOCKLIST = "0.0.0.0/0 -1\n127.0.0.9 0\n"
SECRETS = ["mdp-essai-un", "mdp-essai-deux", "mdp-essai-nouveau", "mdp-faux", "mdp-essai-nostr",
           "mdp-essai-joker"] + SENTINELLES

# Instance « accès » (extensions, docs/extensions/acces.md) : comptes des rovers, bannissement,
# plafond global. Ports PORT + 2 et suivants. %s : clés ajoutées au rechargement. Durées de
# bannissement : BAN1 puis BAN2 (= 2 × BAN1, plafond), allongées sous valgrind (config_acces).
PORT_ACCES = PORT + 2
CONFIG_ACCES = """listen:
  - port: %d
    ip: 127.0.0.1
trusted_http_proxy: [ "127.0.0.30" ]
trusted_http_ip_header: "X-Forwarded-For"
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 2
idle_max_delay: 30
ban_failures: 5
ban_window: 60
ban_duration: @BAN1@
ban_max_duration: @BAN2@
""".replace("%d", str(PORT_ACCES)) + "%s"
AVEC_COMPTES = "rover_auth_file: rover.auth\n"
# Instance « descripteurs » : limite de descripteurs basse (LIMITE_FD), max_clients au-delà.
PORT_DESCRIPTEURS = PORT + 4
# Instance « descripteurs-auto » : même limite basse, plafond automatique (gardes + clients +
# caster dans la limite). Instance « vidage » : rover qui vide encore sa file au rechargement.
PORT_AUTO = PORT + 5
PORT_VIDAGE = PORT + 6
# Cinq écoutes : la part du caster dans la limite est mesurée (écoutes comprises), pas devinée.
CONFIG_AUTO = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.2
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 60
ban_failures: 1
""" % (PORT_AUTO, PORT_AUTO, PORT + 7, PORT + 8, PORT + 9)
CONFIG_VIDAGE = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
rover_auth_file: rover.auth
log: caster.log
log_level: INFO
ban_failures: 0
idle_max_delay: 60
backlog_socket: 4096
""" % PORT_VIDAGE
LIMITE_FD = 48
CONFIG_DESCRIPTEURS = """listen:
  - port: %d
    ip: 127.0.0.1
sourcetable_file: sourcetable.dat
log: caster.log
ntripsrv_default_read_timeout: 30
max_clients: 1000
""" % PORT_DESCRIPTEURS
H_ALICE = ("$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qp"
           "fgrXr92wILp1")
H_ALICE_NOUVEAU = ("$6$selnouveau$hxWDuwRCGrZJX7Gxr6Vp3Y0M5l/85/Gtnw96YB7kC2MDS6.v1.WrxE0Wd4zs.zXn5/mi6KaZCNqzWcaRI"
                   "tAOb/")
COMPTES_MODELE = ("group:nord:BASE1,NEAR\n"
                  "user:alice:%s:1:@nord\n"
                  "user:bob:$6$rounds=20000$selbob$XFPpVMoPBaB0hZISG3Yb2Fh3W7bdf9Vk2NEcvD2M641M.GFI3Wtd.PYWLFmw8ytVNOfJ"
                  "F7KWHNrrjicwum1Xo0:-1:BASE2\n"
                  "user:carole:$5$selcarole$TKCGflhHftoooQyxKd5XCnfJ8GjTVjQRGM85X.8Bg.A:0:*\n"
                  "user:eve:$6$rounds=20000$seleve$TBCr3BoneSR.R9EfI30dhaxg2mO.h7pGihTVjW1Gt8N2Rf4ZEp7XoI4vgjQwXohN2jbH"
                  "J1SEJQPqKpR.nXwzD1:2:*\n"
                  # bcrypt (libxcrypt), mot de passe pw-b (vecteur de la sonde p7b).
                  "user:bea:$2b$05$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq:1:*\n")
COMPTES = COMPTES_MODELE % H_ALICE
S_COMPTE = "mdp-sentinelle-compte-rover-3Wd8Kp5Ty1"  # mot de passe faux d'un compte existant
S_BCRYPT = "mdp-sentinelle-bcrypt-rover-6Qe2Lm9Zw4"  # mot de passe faux d'un compte $2b$
S_URI3 = "mdp-sentinelle-uri-rover-5Hc2Wm8Qt4Lz"  # « GET /nom:motdepasse@hôte/BASE », contrôle des rovers actif
S_URI4 = "mdp-sentinelle-uri-admis-2Nf7Xc4Rw9Kb"  # de même, compte qui a droit sur tout (copie du chemin)
# Suite du masquage (03/12/2026), contrôle des rovers actif : mot de passe qui contient « ? »
# (le point de montage est coupé au « ? », sans « @ » : « alice:début ») ; faux schéma « :// ».
S_QUEST = "mdp-sentinelle-rover-question-8Mx3Gw6Tk1Bv"  # « GET /alice:S_QUEST?suite@hôte/BASE1 »
S_SCHEMA3 = "mdp-sentinelle-rover-schema-5Cq9Rf2Jn7Wd"  # « GET /alice:S_SCHEMA3://suite@hôte/BASE1 »
S_ENC3 = "mdp-sentinelle-rover-encodee-7Gp2Vk9Mz4Hd"  # « GET /alice%3AS_ENC3?x@hôte/BASE1 » (relecture PR 48)
S_DEMI = "mdp-sentinelle-rover-demi-3Kx8Np2Wd5Qr"  # « GET /alice:début@S_DEMI?suite@hôte/BASE1 »
S_CONNU = "mdp-sentinelle-rover-connu-6Vb1Hs4Zt9Lm"  # « alice:S_CONNU » dans la sourcetable
S_DOUBLE_ENC = "mdp-sentinelle-rover-double-4Pk7Wn2Ct8Xs"  # « GET /alice%253AS%2540hôte/BASE1 » (« %25 »)
SECRETS_ACCES = ["mdp-rover-alice", "mdp-rover-bob", "mdp-rover-carole", "mdp-rover-eve", "mdp-essai-un",
                 "mdp-faux-rover", S_COMPTE, S_BCRYPT, S_URI3, S_URI4, S_QUEST, S_SCHEMA3, S_ENC3, S_DEMI, S_CONNU, S_DOUBLE_ENC]

echecs = []
nb = 0


def verifie(cond, texte):
    global nb
    nb += 1
    if not cond:
        echecs.append(texte)
        print("ÉCHEC :", texte, flush=True)


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(t, n, g=0):
    ch = bytearray(n)
    ch[0] = (t >> 4) & 0xFF
    ch[1] = ((t & 0xF) << 4) | (g & 0xF)
    for i in range(2, n):
        ch[i] = (g * 31 + i * 7) & 0xFF
    tr = bytes([0xD3, (n >> 8) & 3, n & 0xFF]) + bytes(ch)
    c = crc24q(tr)
    return tr + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def cnx(port=PORT, src=None):
    return socket.create_connection(("127.0.0.1", port), timeout=5, source_address=(src, 0) if src else None)


def lire(s, delai=3.0, jusqua=None, n=None):
    """Lit jusqu'à EOF, ou jusqu'au motif, ou n octets, ou délai. Rend (octets, 'EOF'|'DÉLAI'|'OK')."""
    fin = time.monotonic() + delai * LENT
    data = b""
    while True:
        if jusqua is not None and jusqua in data:
            return data, "OK"
        if n is not None and len(data) >= n:
            return data, "OK"
        reste = fin - time.monotonic()
        if reste <= 0:
            return data, "DÉLAI"
        r, _, _ = select.select([s], [], [], reste)
        if not r:
            return data, "DÉLAI"
        try:
            d = s.recv(65536)
        except ConnectionResetError:
            return data, "EOF"
        if not d:
            return data, "EOF"
        data += d


def requete(texte, port=PORT, src=None):
    s = cnx(port, src)
    s.sendall(texte if isinstance(texte, bytes) else texte.encode("latin-1"))
    d, e = lire(s)
    s.close()
    return d, e


def b64(u, p):
    return base64.b64encode(("%s:%s" % (u, p)).encode()).decode()


def tete(d):
    return d.split(b"\r\n")[0].decode("latin-1")


def corps_conforme(d):
    """Content-Length égal à la longueur du corps."""
    t, _, c = d.partition(b"\r\n\r\n")
    m = re.search(rb"Content-Length: (\d+)\r", t)
    return m is not None and int(m.group(1)) == len(c)


def lancer(binaire, lanceur, travail, fichiers, port, limite_fd=None, env=None):
    """Écrit les fichiers et lance le caster ; rend le processus (déjà arrêté s'il n'a pas démarré)."""
    FICHIERS_POSES[os.path.realpath(travail)] = {os.path.normpath(f[0]) for f in fichiers}
    for nom, texte, *date in fichiers:  # date : heure de dernière écriture imposée (facultative)
        os.makedirs(os.path.dirname(os.path.join(travail, nom)), exist_ok=True)
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
        if date:
            os.utime(os.path.join(travail, nom), (date[0], date[0]))
    sortie = open(os.path.join(travail, "sortie.txt"), "wb")

    def limiter():
        if limite_fd is not None:
            import resource
            resource.setrlimit(resource.RLIMIT_NOFILE, (limite_fd, limite_fd))
    proc = subprocess.Popen(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml")], cwd=travail,
                            stdout=sortie, stderr=subprocess.STDOUT, preexec_fn=limiter, env=env)
    proc.sortie = sortie
    fin = time.monotonic() + 30
    while time.monotonic() < fin:
        if proc.poll() is not None:
            break
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            break
        except OSError:
            time.sleep(0.1)
    return proc


def executer(binaire, lanceur, nom, fichiers, port, jouer, secrets, limite_fd=None, apres=None, env=None):
    """Une instance du caster : lancement, scénario `jouer`, arrêt (code 0), journaux sans secret."""
    travail = tempfile.mkdtemp(prefix="caster-service-%s-" % nom)
    try:
        proc = lancer(binaire, lanceur, travail, fichiers, port, limite_fd, env)
        verifie(proc.poll() is None, "%s : démarrage du caster" % nom)
        if proc.poll() is None:
            try:
                jouer(travail, proc)
            finally:
                if proc.poll() is None:
                    proc.send_signal(signal.SIGTERM)
                try:
                    code = proc.wait(60)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    code = proc.wait()
                verifie(code == 0, "%s : arrêt par SIGTERM : code %s (attendu 0)" % (nom, code))
        proc.sortie.close()
        # Fichiers tournés à minuit compris : un secret n'y est pas plus admis.
        journaux = ""
        for n in ("caster.log", "access.log", "sortie.txt"):
            journaux += journal(travail, n)
        for s in secrets:
            verifie(s not in journaux, "%s : mot de passe « %s » absent des journaux" % (nom, s))
        verifie("Stopping caster" in journaux, "%s : journal : arrêt" % nom)
        if apres is not None:
            apres(journaux)
        if echecs:
            print("---- journaux (%s) ----" % nom)
            print(journaux)
    finally:
        shutil.rmtree(travail, ignore_errors=True)


def signal_au_demarrage(binaire, lanceur, fois):
    """Un signal reçu pendant le démarrage, dès que le journal porte « Reloading blocklist »
    (lignes écrites avant l'ouverture des écoutes et avant que la boucle ne tourne), ne tue pas
    le caster : SIGHUP le recharge, SIGTERM et SIGINT l'arrêtent proprement (code 0). Les signaux
    sont bloqués dès le début et débloqués une fois leurs gestionnaires en place. (Cause de
    l'échec rare de l'instance « accès » sous valgrind : son premier geste est un SIGHUP, juste
    après l'ouverture de l'écoute.)"""
    port = PORT + 3
    morts = {signal.SIGHUP: 0, signal.SIGTERM: 0, signal.SIGINT: 0}
    signaux = list(morts)
    for k in range(fois):
        numero = signaux[k % 3]
        travail = tempfile.mkdtemp(prefix="caster-service-signal-")
        try:
            with open(os.path.join(travail, "caster.yaml"), "w") as f:
                f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\n"
                        "log: caster.log\nlog_level: INFO\n" % port)
            with open(os.path.join(travail, "sourcetable.dat"), "w") as f:
                f.write(SOURCETABLE)
            with open(os.path.join(travail, "sortie.txt"), "wb") as sortie:
                proc = subprocess.Popen(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml")],
                                        cwd=travail, stdout=sortie, stderr=subprocess.STDOUT)
                fin = time.monotonic() + 30
                while (time.monotonic() < fin and proc.poll() is None and
                       "Reloading blocklist" not in journal(travail)):
                    time.sleep(0.001)
                proc.send_signal(numero)
                if numero == signal.SIGHUP:
                    fin = time.monotonic() + 10 * LENT
                    while (time.monotonic() < fin and proc.poll() is None and
                           journal(travail).count("Reloading blocklist") < 2):
                        time.sleep(0.02)
                    bon = proc.poll() is None and journal(travail).count("Reloading blocklist") >= 2
                    if proc.poll() is None:
                        proc.send_signal(signal.SIGTERM)
                try:
                    code = proc.wait(60)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    code = proc.wait()
                if numero != signal.SIGHUP:
                    nom = "SIGINT" if numero == signal.SIGINT else "SIGTERM"
                    bon = "Caught %s signal; exiting." % nom in journal(travail)
                if not bon or code != 0:
                    morts[numero] += 1
                    print("signal %s, essai %d : code %s, journal :\n%s" % (numero, k, code, journal(travail)))
        finally:
            shutil.rmtree(travail, ignore_errors=True)
    for numero, texte in ((signal.SIGHUP, "SIGHUP : rechargé"), (signal.SIGTERM, "SIGTERM : arrêt propre"),
                          (signal.SIGINT, "SIGINT : arrêt propre")):
        verifie(morts[numero] == 0, "démarrage : %s reçu avant la boucle : %s, jamais tué (%d sur %d)"
                % (texte.split(" : ")[0], texte.split(" : ")[1], morts[numero], len(range(signaux.index(numero), fois, 3))))


def signaux_par_defaut():
    """Dans le processus lancé, avant exec : SIGINT et SIGTERM à leur action par défaut. Une série
    d'essais lancée en arrière-plan par un shell (`make test &`) hérite d'un SIGINT ignoré, que
    `caster --check` garde comme tout programme : l'essai échouait alors à chaque fois (« --check :
    arrêté par SIGINT pendant la lecture », vu le 01/12/2026 avec deux séries lancées ensemble)."""
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    signal.signal(signal.SIGTERM, signal.SIG_DFL)


def etat_processus(pid):
    """Lettre d'état de /proc/PID/stat (R, S, T arrêté, Z fini…), ou None s'il n'existe plus."""
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0]
    except OSError:
        return None


def lire_jusqua(fd, motif, delai):
    """Lit `fd` jusqu'au motif, à la fin ou au délai ; rend les octets lus."""
    fin = time.monotonic() + delai
    lu = b""
    while motif not in lu:
        reste = fin - time.monotonic()
        if reste <= 0 or not select.select([fd], [], [], reste)[0]:
            break
        d = os.read(fd, 65536)
        if not d:
            break
        lu += d
    return lu


def check_interrompu(binaire, lanceur):
    """`--check` et `--resume` (sans service) gardent l'action par défaut des signaux : SIGTERM et
    SIGINT les arrêtent tout de suite, même pendant la lecture d'un gros fichier de comptes
    (32 000 comptes). (`--yaml-seul` suit le même chemin mais ne lit que caster.yaml : non
    essayé.)

    Sans course : une clé inconnue de caster.yaml fait écrire un avertissement par main() juste
    avant la lecture des fichiers nommés ; l'essai attend cette ligne (main() tourne, sous
    valgrind aussi), arrête le processus (SIGSTOP), vérifie qu'il n'a pas déjà fini ni écrit sa
    dernière ligne, envoie le signal puis le relance (SIGCONT) : il doit mourir du signal sans
    rien écrire de plus. Un essai où le caster avait déjà fini n'est pas compté."""
    travail = tempfile.mkdtemp(prefix="caster-service-check-")
    h = "$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1"
    try:
        with open(os.path.join(travail, "rover.auth"), "w") as f:
            f.write("".join("user:u%d:%s:1:*\n" % (i, h) for i in range(32000)))
        with open(os.path.join(travail, "sourcetable.dat"), "w") as f:
            f.write(SOURCETABLE)
        with open(os.path.join(travail, "caster.yaml"), "w") as f:
            f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\n"
                    "rover_auth_file: rover.auth\ncle_inconnue_de_l_essai: 1\n" % (PORT + 3))
        for option, numero, temoin in (("--check", signal.SIGTERM, b"configuration valide"),
                                       ("--check", signal.SIGINT, b"configuration valide"),
                                       ("--resume", signal.SIGTERM, b"Configuration ")):
            comptes, mauvais = 0, []
            for k in range(4 if lanceur else 10):
                proc = subprocess.Popen(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml"), option],
                                        cwd=travail, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                        preexec_fn=signaux_par_defaut)
                fd = proc.stdout.fileno()
                lu = lire_jusqua(fd, b"avertissement", 60 * LENT)
                os.kill(proc.pid, signal.SIGSTOP)
                fin = time.monotonic() + 10 * LENT
                while time.monotonic() < fin and etat_processus(proc.pid) not in ("T", "Z", "X", None):
                    time.sleep(0.001)
                arrete = etat_processus(proc.pid) == "T"
                while select.select([fd], [], [], 0)[0]:  # ce qu'il a écrit avant d'être arrêté
                    d = os.read(fd, 65536)
                    if not d:
                        break
                    lu += d
                compte = arrete and b"avertissement" in lu and temoin not in lu
                if compte:
                    proc.send_signal(numero)
                os.kill(proc.pid, signal.SIGCONT)
                reste, _ = proc.communicate(timeout=120)
                if not compte:
                    continue  # déjà fini (ou sa dernière ligne déjà écrite) avant l'arrêt
                comptes += 1
                if proc.returncode != -numero or temoin in lu + reste:
                    mauvais.append(proc.returncode)
            verifie(comptes > 0 and not mauvais,
                    "%s : arrêté par %s pendant la lecture (%d essais comptés, codes contraires : %s)"
                    % (option, signal.Signals(numero).name, comptes, mauvais))
    finally:
        shutil.rmtree(travail, ignore_errors=True)


MARGE = 6  # marge de descripteurs du caster (src/ntrip/acces.c, MARGE_DESCRIPTEURS)
RESERVE_VALGRIND = 12  # valgrind garde pour lui les 12 derniers descripteurs de la limite (mesuré)


def libres_au_repos(pid, limite, lanceur, duree=1.0):
    """Le plus de descripteurs libres vus pendant `duree` (une connexion d'essai qui vient de se
    fermer tient encore le sien un instant)."""
    vus = []
    fin = time.monotonic() + duree * LENT
    while time.monotonic() < fin:
        vus.append(libres_du_caster(pid, limite, lanceur))
        time.sleep(0.05)
    return max(vus)


def libres_du_caster(pid, limite, lanceur):
    """Descripteurs encore libres pour le caster sous `limite` : sous valgrind, sa limite vue est
    plus basse de RESERVE_VALGRIND et les descripteurs de valgrind (au-dessus) ne comptent pas."""
    vue = limite - RESERVE_VALGRIND if lanceur else limite
    return vue - sum(1 for x in os.listdir("/proc/%d/fd" % pid) if int(x) < vue)


def demarrage_sans_marge(binaire, lanceur):
    """Démarrage sous une limite de descripteurs trop basse : le caster refuse (code 1,
    « écoute impossible ») plutôt que de démarrer sans sa marge (sinon le premier client tombe
    sur EMFILE, écoute suspendue : relecture de la PR 8). Cherche la plus petite limite où il
    démarre ; à la limite d'en dessous, il doit avoir refusé de lui-même ; à celle-ci, la marge
    entière doit rester libre."""
    port = PORT + 3
    travail = tempfile.mkdtemp(prefix="caster-service-limite-")
    try:
        with open(os.path.join(travail, "caster.yaml"), "w") as f:
            f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\n"
                    "log: caster.log\n" % port)
        with open(os.path.join(travail, "sourcetable.dat"), "w") as f:
            f.write(SOURCETABLE)
        precedent, libres, limite = None, None, None
        for essai in range(8 if not lanceur else 16, 80):
            proc = lancer(binaire, lanceur, travail, [], port, limite_fd=essai)
            if proc.poll() is not None:
                proc.sortie.close()
                sortie = open(os.path.join(travail, "sortie.txt"), errors="replace").read()
                precedent = (proc.returncode, "écoute impossible" in sortie)
                continue
            limite = essai
            time.sleep(0.5 * LENT)
            libres = libres_au_repos(proc.pid, essai, lanceur)
            proc.send_signal(signal.SIGTERM)
            proc.wait(60)
            proc.sortie.close()
            break
        verifie(limite is not None and precedent == (1, True),
                "démarrage, limite trop basse : refus (code 1, « écoute impossible ») juste sous la limite "
                "où le caster démarre (%s ; juste en dessous : %s)" % (limite, precedent))
        verifie(libres is not None and libres >= MARGE,
                "démarrage à la plus petite limite admise : marge entière libre (%s descripteurs libres, "
                "%d attendus)" % (libres, MARGE))
    finally:
        shutil.rmtree(travail, ignore_errors=True)


CONFIG_REMPLACEMENT = """listen:
  - port: %d
    ip: 127.0.0.1
%ssourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
"""


def scenarios_remplacement(travail, proc):
    """Limite de 48 descripteurs : un rechargement ajoute 40 écoutes (127.0.0.10 à 49), le caster
    en ouvre autant que sa marge le permet et atteint son plafond ; un second rechargement les
    remplace toutes (127.0.1.10 à 49, même port). Les écoutes retirées sont fermées au fur et à
    mesure pour faire la place : chaque écoute remplacée est rouverte (une de plus peut l'être si
    un descripteur passager du premier rechargement a disparu), jamais d'EMFILE (relecture de la
    PR 7 : au-delà de 6 remplacées, les suivantes étaient perdues)."""
    port = PORT + 3

    def config(reseau):
        return CONFIG_REMPLACEMENT % (port, "".join("  - port: %d\n    ip: 127.0.%d.%d\n" % (port, reseau, h)
                                                    for h in range(10, 50)))

    def ouverte(ip):
        try:
            socket.create_connection((ip, port), timeout=1).close()
            return True
        except OSError:
            return False
    ecrire(travail, "caster.yaml", config(0))
    verifie(recharger(travail, proc, "Reloading blocklist"), "remplacement : rechargement (40 écoutes de plus)")
    time.sleep(0.3 * LENT)
    j = journal(travail)
    avant = [h for h in range(10, 50) if "Opening listener 127.0.0.%d:" % h in j]
    verifie(len(avant) > 6 and "not opened: file descriptor limit reached" in j and "Can't open listener" not in j,
            "remplacement : plafond atteint après %d écoutes ajoutées (plus de 6), sans EMFILE" % len(avant))
    ecrire(travail, "caster.yaml", config(1))
    verifie(recharger(travail, proc, "Reloading blocklist"), "remplacement : rechargement (toutes remplacées)")
    time.sleep(0.3 * LENT)
    j = journal(travail)
    apres = [h for h in range(10, 50) if ouverte("127.0.1.%d" % h)]
    anciennes = [h for h in avant if ouverte("127.0.0.%d" % h)]
    verifie(apres[:len(avant)] == avant and not anciennes and "Can't open listener" not in j and ouverte("127.0.0.1"),
            "remplacement : %d écoutes remplacées à plafond atteint : toutes rouvertes (%d), anciennes fermées "
            "(%d restent), écoute gardée servie, jamais d'EMFILE" % (len(avant), len(apres), len(anciennes)))
    libres = libres_au_repos(proc.pid, LIMITE_FD, len(sys.argv) > 2)
    verifie(libres >= MARGE, "remplacement : après le rechargement, la marge entière libre (%d sur %d)" % (libres, MARGE))
    verifie(nb_fd(proc.pid) < LIMITE_FD, "remplacement : après le rechargement, une place libre (%d)" % nb_fd(proc.pid))
    # Toutes remplacées, celle de 127.0.0.1 comprise : aucune écoute gardée. La première écoute
    # nouvelle prend un descripteur de la marge, un instant, puis les retirées sont fermées.
    tout = config(2).replace("    ip: 127.0.0.1\n", "    ip: 127.0.0.2\n", 1)
    ecrire(travail, "caster.yaml", tout)
    verifie(recharger(travail, proc, "Reloading blocklist"), "remplacement : rechargement (aucune écoute gardée)")
    time.sleep(0.3 * LENT)
    j = journal(travail)
    tout_apres = [h for h in range(10, 50) if ouverte("127.0.2.%d" % h)]
    verifie(ouverte("127.0.0.2") and not ouverte("127.0.0.1") and tout_apres[:len(avant)] == avant and
            not any(ouverte("127.0.1.%d" % h) for h in apres) and "Can't open listener" not in j and
            "keeping the previous listeners" not in j,
            "remplacement : toutes remplacées, aucune gardée : rouvertes (%d), anciennes fermées, jamais d'EMFILE"
            % len(tout_apres))
    libres = libres_au_repos(proc.pid, LIMITE_FD, len(sys.argv) > 2)
    verifie(libres >= MARGE, "remplacement : aucune gardée : la marge entière libre (%d sur %d)" % (libres, MARGE))
    verifie(nb_fd(proc.pid) < LIMITE_FD, "remplacement : aucune gardée : une place libre (%d)" % nb_fd(proc.pid))


# Instance « vbs » : ports des instances « descripteurs » (+ 4) et « descripteurs-auto » (+ 5),
# finies avant elle (dix ports par série, Makefile).
PORT_VBS = PORT_DESCRIPTEURS  # caster ; PORT_VBS + 1 : caster VBS simulé
CONFIG_VBS = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
ntripsrv_default_read_timeout: 2
idle_max_delay: 30
ntripcli_default_read_timeout: 2
ntripcli_default_write_timeout: 2
vbs:
  - host: 127.0.0.1
    port: %d
    vbs_min_km: 13
    vbs_max_km: 60
    vbs_mountpoint: VBS
""" % (PORT_VBS, PORT_VBS + 1)


def gga_vbs(lat, lon=4.84):
    """GGA de la forme du banc (qualité 4, altitude 100 m, ondulation 47 m)."""
    def dm(v, chiffres):
        a = abs(v)
        d = int(a)
        return "%0*d%010.7f" % (chiffres, d, (a - d) * 60)
    corps = "GPGGA,120000.00,%s,N,%s,E,4,12,0.90,100.000,M,47.000,M,," % (dm(lat, 2), dm(lon, 3))
    somme = 0
    for o in corps.encode():
        somme ^= o
    return ("$%s*%02X\r\n" % (corps, somme)).encode()


GARDE_VBS = []


def scenarios_vbs_arret(travail, proc):
    """Arrêt (SIGTERM) pendant qu'un rover est servi par le caster VBS : la connexion sortante est
    fermée avant le rover, qui ne doit plus la relire (relecture de la PR 35 : lecture de mémoire
    libérée, vue par ASan et valgrind ; le code de sortie de l'arrêt est vérifié par executer)."""
    src = cnx(PORT_VBS)
    src.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    src.sendall(trame(1005, 19))
    time.sleep(0.3 * LENT)
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS + 1))
    v.listen(8)
    v.settimeout(5 * LENT)
    r = cnx(PORT_VBS)
    r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    lire(r, 2, jusqua=b"\r\n\r\n")
    r.sendall(gga_vbs(46.0))
    u, _ = v.accept()
    lire(u, 2, jusqua=b"\r\n\r\n")
    t = trame(1077, 25, 3)
    u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
    d, _ = lire(r, 3, n=len(t))
    verifie(t in d, "vbs-arrêt : rover servi par le caster VBS avant l'arrêt")
    GARDE_VBS.extend([src, v, r, u])  # tout reste ouvert : SIGTERM avec le VBS actif


def scenarios_vbs(travail, proc):
    """Aiguillage VBS (ntrip.md § 6) : le service des autres rovers n'attend jamais le caster VBS ;
    repli sur la base la plus proche quand il refuse, se tait, coupe ou n'écoute pas."""
    src = cnx(PORT_VBS)
    src.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    position = trame(1005, 19)
    src.sendall(position)
    time.sleep(0.3 * LENT)
    t = trame(1077, 30, 1)

    def rover_vbs(lat):
        r = cnx(PORT_VBS)
        r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        d, _ = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(tete(d) == "HTTP/1.1 200 OK", "vbs : 200 immédiat (%r)" % d[:40])
        r.sendall(gga_vbs(lat))
        return r

    def repli(r, texte):
        """Le rover reçoit la 1005 de BASE2 puis son flux : servi par la base la plus proche."""
        d, _ = lire(r, 4, n=len(position))
        src.sendall(t)
        d2, _ = lire(r, 3, n=len(t))
        verifie(d == position and d2 == t, "vbs : %s : repli sur BASE2 (%r, %r)" % (texte, d[:8], d2[:8]))

    # 1. Personne n'écoute : connexion refusée, repli aussitôt.
    r = rover_vbs(46.0)
    repli(r, "connexion refusée")
    verifie(attendre_journal(travail, "VBS: leaving (upstream refused or failed; nearest base for a while)"),
            "vbs : connexion refusée : ligne de repli")
    r.close()

    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS + 1))
    v.listen(8)
    v.settimeout(5 * LENT)

    # 2. Caster VBS muet : un rover de BASE2 continue d'être servi pendant l'attente ; délai de
    # lecture (2 s), repli.
    temoin = cnx(PORT_VBS)
    temoin.sendall(b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    lire(temoin, 2, jusqua=b"\r\n\r\n")
    r = rover_vbs(46.1)
    u, _ = v.accept()
    q, _ = lire(u, 2, jusqua=b"\r\n\r\n")
    verifie(q.startswith(b"GET /46.099998/4.840000/147.0?c=") and b"\r\nHost: 127.0.0.1:%d\r\n" % (PORT_VBS + 1) in q,
            "vbs : requête au caster VBS (%r)" % q[:60])
    t0 = time.monotonic()
    src.sendall(t)
    d, _ = lire(temoin, 2, n=len(t))
    verifie(d == t and time.monotonic() - t0 < 1.5 * LENT, "vbs : les autres rovers servis pendant l'attente")
    repli(r, "caster VBS muet")
    verifie(attendre_journal(travail, "ntripcli read timeout"), "vbs : délai de lecture du caster VBS")
    r.close()
    u.close()

    # 3. 200, flux relayé, GGA suivante relayée, puis le caster VBS coupe : repli.
    r = rover_vbs(46.0)
    u, _ = v.accept()
    lire(u, 2, jusqua=b"\r\n\r\n")
    flux = trame(1077, 25, 3) + b"VBS 0\r\n"
    u.sendall(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" + flux)
    d, _ = lire(r, 2, n=len(flux))
    verifie(d == flux, "vbs : flux du caster VBS relayé octet pour octet")
    r.sendall(gga_vbs(46.0))
    g, _ = lire(u, 2, jusqua=b"\r\n")
    verifie(g == gga_vbs(46.0), "vbs : GGA suivante relayée (%r)" % g[:20])
    u.close()
    repli(r, "caster VBS qui coupe")
    verifie(attendre_journal(travail, "Server EOF"), "vbs : fin du caster VBS dite")
    r.close()

    # 4. Flux chunked décodé ; le rover part : la connexion reste jusqu'à la fin du serveur.
    r = rover_vbs(46.0)
    u, _ = v.accept()
    lire(u, 2, jusqua=b"\r\n\r\n")
    morceau = trame(1077, 20, 4)
    u.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + (b"%x\r\n" % len(morceau)) + morceau +
              b"\r\n")
    d, _ = lire(r, 2, n=len(morceau))
    verifie(d == morceau, "vbs : flux chunked décodé")
    n_fermees = journal(travail).count("Connection closed, duration")
    r.close()
    time.sleep(0.5)  # pas × LENT : le délai de lecture (2 s) fermerait la connexion muette
    verifie(journal(travail).count("Connection closed, duration") == n_fermees,
            "vbs : rover parti, connexion VBS gardée jusqu'à la fin du serveur")
    u.close()
    verifie(attendre_journal(travail, "not running"), "vbs : connexion VBS terminée après la fin du serveur")

    # 5. Refus 404 : repli, puis pas de nouvel essai pendant le repli (recalcul 10 s plus tard).
    r = rover_vbs(46.0)
    u, _ = v.accept()
    lire(u, 2, jusqua=b"\r\n\r\n")
    u.sendall(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")
    repli(r, "404")
    verifie(attendre_journal(travail, "status_code 404"), "vbs : 404 dit")
    u.close()
    time.sleep(10.5)
    r.sendall(gga_vbs(46.05))  # 5,5 km plus loin, toujours dans la fenêtre
    v.settimeout(1.5 * LENT)
    try:
        u, _ = v.accept()
        verifie(False, "vbs : pas de nouvel essai pendant le repli")
        u.close()
    except socket.timeout:
        verifie(True, "vbs : pas de nouvel essai pendant le repli")
    r.close()
    temoin.close()
    v.close()
    src.close()



# Instances « vbs-cas », « vbs-plafond » et « vbs-1024 » : cas du VBS que seuls le code et sa
# relecture voyaient (relecture des PR 34 et 35, § essais manquants).
CONFIG_VBS_PLAFOND = CONFIG_VBS.replace("vbs:\n", "max_clients: 2\nvbs:\n", 1)
# Délais longs : rien ne se ferme de lui-même pendant les attentes de 10 s des recalculs.
CONFIG_VBS_LONG = CONFIG_VBS.replace("ntripcli_default_read_timeout: 2\nntripcli_default_write_timeout: 2\n",
                                     "ntripcli_default_read_timeout: 120\nntripcli_default_write_timeout: 120\n") \
    .replace("ntripsrv_default_read_timeout: 2\n", "ntripsrv_default_read_timeout: 120\n")
CONFIG_SANS_VBS = CONFIG_VBS_LONG[:CONFIG_VBS_LONG.index("vbs:\n")]


def lat_a(km):
    """Latitude à `km` au nord de BASE2 (45,76 ; 4,84), sur son méridien."""
    return 45.76 + km / 111.195


def base2_vbs(port):
    """Source BASE2 (position envoyée d'abord) ; rend (source, trame de position)."""
    src = cnx(port)
    src.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    position = trame(1005, 19)
    src.sendall(position)
    time.sleep(0.3 * LENT)
    return src, position


def rover_vbs_cas(port, lat):
    r = cnx(port)
    r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    lire(r, 2, jusqua=b"\r\n\r\n")
    r.sendall(gga_vbs(lat))
    return r


def ecoute_vbs(backlog=64):
    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS + 1))
    v.listen(backlog)
    v.settimeout(5 * LENT)
    return v


def servir_vbs(v, r, t, texte):
    """Le caster VBS simulé accepte, répond 200 et envoie `t` ; le rover doit le recevoir. Rend la
    connexion acceptée (ou None)."""
    try:
        u, _ = v.accept()
    except socket.timeout:
        verifie(False, "%s : connexion au caster VBS" % texte)
        return None
    lire(u, 2, jusqua=b"\r\n\r\n")
    u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
    d, _ = lire(r, 3, n=len(t))
    verifie(d == t, "%s : servi par le caster VBS (%r)" % (texte, d[:8]))
    return u


# Instance « vbs-reessai » (ntrip.md § 6.1, décision du propriétaire du 10/12/2026) : VBS avec
# `retry_delay: 30` (la borne basse), VBS2 sans la clé (défaut : 60 s).
# Rovers et source BASE2 sans données pendant les attentes (plus de 60 s) : idle_max_delay et
# source_read_timeout portés à 300 s.
CONFIG_VBS_REESSAI = CONFIG_VBS_LONG.replace("idle_max_delay: 30\n", "idle_max_delay: 300\nsource_read_timeout: 300\n") + \
    "    retry_delay: 30\n" + \
    "  - host: 127.0.0.1\n    port: %d\n    vbs_min_km: 13\n    vbs_max_km: 60\n    vbs_mountpoint: VBS2\n" % (
        PORT_VBS + 1)


def scenarios_vbs_reessai(travail, proc):
    """Rover immobile qui perd son VBS : servi par la base la plus proche, puis de nouveau par le
    VBS à la fin du délai `retry_delay` (30 s ; 60 s par défaut), sans bouger ni attendre un
    autre recalcul ; jamais avant."""
    src, position = base2_vbs(PORT_VBS)
    t = trame(1077, 30, 5)
    v = ecoute_vbs()
    lat = lat_a(30)  # dans la fenêtre 13-60 km
    ra = rover_vbs_cas(PORT_VBS, lat)
    ua = servir_vbs(v, ra, t, "vbs-reessai : rover A (VBS, 30 s)")
    rb = cnx(PORT_VBS)
    rb.sendall(b"GET /VBS2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    lire(rb, 2, jusqua=b"\r\n\r\n")
    rb.sendall(gga_vbs(lat))
    ub = servir_vbs(v, rb, t, "vbs-reessai : rover B (VBS2, défaut)")
    if ua is None or ub is None:
        return
    # Perte du VBS : le caster VBS coupe les deux connexions.
    t0 = time.monotonic()
    ua.close()
    ub.close()
    for r, nom in ((ra, "A"), (rb, "B")):
        d, _ = lire(r, 4, n=len(position))
        verifie(d == position, "vbs-reessai : %s : perte du VBS : repli sur BASE2 (%r)" % (nom, d[:8]))
    src.sendall(t)
    for r, nom in ((ra, "A"), (rb, "B")):
        d, _ = lire(r, 3, n=len(t))
        verifie(d == t, "vbs-reessai : %s : servi par BASE2 (%r)" % (nom, d[:8]))

    def attendre_essai(fin):
        """Le rover immobile envoie la même GGA toutes les 2 s ; rend (connexion, instant) du
        premier nouvel essai du VBS avant `fin` (secondes depuis la perte), ou (None, None)."""
        v.settimeout(1)
        prochaine = 0.0
        while time.monotonic() - t0 < fin:
            if time.monotonic() >= prochaine:
                try:
                    ra.sendall(gga_vbs(lat))
                    rb.sendall(gga_vbs(lat))
                except OSError as e:
                    verifie(False, "vbs-reessai : rovers toujours connectés (%s)" % e)
                    return None, None
                prochaine = time.monotonic() + 2
            try:
                u, _ = v.accept()
                return u, time.monotonic() - t0
            except socket.timeout:
                pass
        return None, None

    # A : rien avant 30 s, puis un nouvel essai, et la VRS revient.
    ua2, quand = attendre_essai(30 + 5 * LENT)
    verifie(ua2 is not None, "vbs-reessai : A immobile : nouvel essai du VBS après 30 s")
    if ua2 is None:
        return
    verifie(quand >= 29, "vbs-reessai : A : pas de nouvel essai avant 30 s (%.1f s)" % quand)
    q, _ = lire(ua2, 2, jusqua=b"\r\n\r\n")
    verifie(re.match(rb"GET /[0-9.]+/[0-9.]+/[0-9.]+\?c=[0-9]+\.2 HTTP/1\.1\r\n", q) is not None,
            "vbs-reessai : A : deuxième essai (%r)" % q[:60])
    flux = trame(1077, 25, 6)
    ua2.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + flux)
    d, _ = lire(ra, 3, n=len(flux))
    verifie(d == flux, "vbs-reessai : A : de nouveau servi par le VBS (%r)" % d[:8])
    verifie(attendre_journal_n(travail, "VBS: attached at", 3),
            "vbs-reessai : A : journal du retour au VBS")

    # B (défaut) : rien avant 60 s, puis un nouvel essai, et la VRS revient.
    ub2, quand = attendre_essai(60 + 5 * LENT)
    verifie(ub2 is not None, "vbs-reessai : B immobile : nouvel essai du VBS après 60 s (défaut)")
    if ub2 is None:
        return
    verifie(quand >= 59, "vbs-reessai : B : pas de nouvel essai avant 60 s (%.1f s)" % quand)
    lire(ub2, 2, jusqua=b"\r\n\r\n")
    ub2.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + flux)
    d, _ = lire(rb, 3, n=len(flux))
    verifie(d == flux, "vbs-reessai : B : de nouveau servi par le VBS (%r)" % d[:8])
    for k in (ra, rb, ua2, ub2, src, v):
        k.close()


def scenarios_vbs_cas(travail, proc):
    """(1) Rover parti avant que la connexion VBS soit établie : elle est fermée aussitôt, rien ne
    reste. (2) Sortie de la fenêtre avec hystérésis : un rover qui passe à 12,8 km de BASE2 (sous
    vbs_min_km = 13, mais à moins de 500 m) reste au VBS, un autre à 12,2 km le quitte pour BASE2
    (sa dernière 1005 d'abord), et sa connexion VBS est gardée jusqu'à la fin du serveur
    (vidage) ; la sortie est écrite au journal (« VBS: leaving (nearest base …, out of window) »).
    (3) Rechargement qui retire le point de montage VBS pendant qu'un rover y est servi : il le
    reste jusqu'au calcul suivant, puis passe à la base la plus proche (pas une sortie de la
    fenêtre)."""
    src, position = base2_vbs(PORT_VBS)
    t = trame(1077, 30, 1)

    # 1. Connexion VBS en attente (file d'attente du caster VBS pleine : rien n'est accepté).
    v = ecoute_vbs(0)
    plein = socket.create_connection(("127.0.0.1", PORT_VBS + 1))  # occupe la seule place
    fermees = journal(travail).count("Connection closed, duration")
    r = rover_vbs_cas(PORT_VBS, 46.0)
    verifie(attendre_journal(travail, "Starting source_fetcher from 127.0.0.1:%d" % (PORT_VBS + 1)),
            "vbs-cas : connexion VBS ouverte")
    time.sleep(0.5)
    verifie("Connected to" not in journal(travail), "vbs-cas : connexion VBS pas encore établie")
    r.close()
    fin = time.monotonic() + 2 * LENT
    while time.monotonic() < fin and journal(travail).count("Connection closed, duration") == fermees:
        time.sleep(0.05)
    j = journal(travail)
    verifie(j.count("Connection closed, duration") == fermees + 1 and "not running" in j and "Connected to" not in j,
            "vbs-cas : rover parti avant la connexion VBS : fermée aussitôt, sans attendre le serveur")
    plein.close()
    v.close()

    # 2. Fenêtre et hystérésis (vbs_min_km 13, hysteresis_m 500 par défaut).
    v = ecoute_vbs()
    x = rover_vbs_cas(PORT_VBS, 46.0)
    ux = servir_vbs(v, x, t, "vbs-cas : rover X")
    y = rover_vbs_cas(PORT_VBS, 46.0)
    uy = servir_vbs(v, y, t, "vbs-cas : rover Y")
    time.sleep(10.5)
    x.sendall(gga_vbs(lat_a(12.8)))
    g, _ = lire(ux, 2, jusqua=b"\r\n") if ux else (b"", "")
    verifie(g == gga_vbs(lat_a(12.8)), "vbs-cas : X à 12,8 km (sous la fenêtre, dans l'hystérésis) : reste au VBS, "
            "sa GGA relayée (%r)" % g[:20])
    fermees = journal(travail).count("Connection closed, duration")
    y.sendall(gga_vbs(lat_a(12.2)))
    d, _ = lire(y, 3, n=len(position))
    verifie(d == position, "vbs-cas : Y à 12,2 km (au-delà de l'hystérésis) : quitte le VBS pour BASE2, sa 1005 "
            "d'abord (%r)" % d[:8])
    verifie(re.search(r"Switching virtual source from vbs:\d+\.\d+ to BASE2", journal(travail)) is not None,
            "vbs-cas : Y : journal du passage à BASE2")
    verifie(len(re.findall(r"Switching virtual source from vbs:\d+\.\d+ to", journal(travail))) == 1,
            "vbs-cas : X : pas de passage")
    # Raison de la sortie : une ligne pour Y, avec la distance à la base la plus
    # proche au dixième de kilomètre ; aucune pour X, resté dans la fenêtre élargie.
    verifie(len(re.findall(r"VBS: leaving \(nearest base 12\.\d km, out of window\)", journal(travail))) == 1,
            "vbs-cas : Y : sortie de la fenêtre écrite au journal, une fois")
    time.sleep(0.5)
    verifie(journal(travail).count("Connection closed, duration") == fermees,
            "vbs-cas : Y : connexion VBS gardée (vidage) jusqu'à la fin du serveur")
    t_vbs = trame(1077, 30, 2)  # différente de t : un relais du VBS se verrait (relecture de la PR 43)
    if uy:
        uy.sendall(t_vbs)  # jeté : Y n'est plus servi par le VBS
        uy.close()
    verifie(attendre_journal_n(travail, "Connection closed, duration", fermees + 1),
            "vbs-cas : Y : connexion VBS fermée après la fin du serveur")
    src.sendall(t)
    d, _ = lire(y, 3, n=len(t))
    verifie(d == t, "vbs-cas : Y servi par BASE2, sans rien du VBS après le passage (%r)" % d[:8])
    for k in (x, y, ux):
        if k:
            k.close()

    # 3. Rechargement qui retire le point de montage VBS.
    z = rover_vbs_cas(PORT_VBS, 46.0)
    uz = servir_vbs(v, z, t, "vbs-cas : rover Z")
    ecrire(travail, "caster.yaml", CONFIG_SANS_VBS)
    verifie(recharger(travail, proc, "Reloading configuration"), "vbs-cas : rechargement sans VBS")
    if uz:
        uz.sendall(t)
        d, _ = lire(z, 3, n=len(t))
        verifie(d == t, "vbs-cas : VBS retiré : Z encore servi par le VBS jusqu'au calcul suivant (%r)" % d[:8])
    time.sleep(10.5)
    z.sendall(gga_vbs(46.0))  # sans bouger : les candidates ont changé (rechargement)
    d, _ = lire(z, 3, n=len(position))
    verifie(d == position, "vbs-cas : VBS retiré : Z passe à BASE2 au calcul suivant (%r)" % d[:8])
    verifie(len(re.findall(r"Switching virtual source from vbs:\d+\.\d+ to BASE2", journal(travail))) == 2,
            "vbs-cas : VBS retiré : journal du passage")
    verifie(journal(travail).count("out of window") == 1,
            "vbs-cas : VBS retiré : pas une sortie de la fenêtre (aucune ligne de plus)")
    for k in (z, uz, v, src):
        if k:
            k.close()




def scenarios_vbs_plafond(travail, proc):
    """max_clients: 2 : la source et le rover remplissent le plafond ; la connexion VBS, qui y
    compterait, n'est pas ouverte : rover servi par BASE2 (WARNING)."""
    src, position = base2_vbs(PORT_VBS)
    v = ecoute_vbs()
    v.settimeout(1.0 * LENT)
    r = rover_vbs_cas(PORT_VBS, 46.0)
    d, _ = lire(r, 3, n=len(position))
    verifie(d == position, "vbs-plafond : plafond de connexions atteint : BASE2 servie (%r)" % d[:8])
    verifie(attendre_journal(travail, "VBS: too many upstream connections (max 1024) or connections (max 2), "
                                      "nearest base served"), "vbs-plafond : WARNING")
    try:
        u, _ = v.accept()
        u.close()
        verifie(False, "vbs-plafond : aucune connexion VBS")
    except socket.timeout:
        verifie(True, "vbs-plafond : aucune connexion VBS")
    for k in (r, v, src):
        k.close()


def scenarios_vbs_1024(travail, proc):
    """1 024 rovers servis par le VBS (une connexion sortante chacun, acceptées et gardées par le
    caster VBS simulé) : le 1 025ᵉ est servi par BASE2 (WARNING, une ligne par seconde au plus) ;
    une place rendue sert de nouveau."""
    import resource
    import threading
    mou, dur = resource.getrlimit(resource.RLIMIT_NOFILE)
    # Côté essai : 1 025 rovers + 1 024 connexions acceptées + quelques autres ≈ 2 060 descripteurs
    # (relecture de la PR 43 : 4 300 faisait échouer à tort une machine limitée à 4 096).
    voulu = 2300
    if mou != resource.RLIM_INFINITY and mou < voulu and (dur == resource.RLIM_INFINITY or dur >= voulu):
        resource.setrlimit(resource.RLIMIT_NOFILE, (voulu, dur))
    mou, _ = resource.getrlimit(resource.RLIMIT_NOFILE)
    verifie(mou == resource.RLIM_INFINITY or mou >= voulu, "vbs-1024 : %d descripteurs pour l'essai (%d)" % (voulu, mou))
    src, position = base2_vbs(PORT_VBS)
    # Rovers lus plus loin (select : descripteurs sous 1 024) : prises créées avant les autres.
    tot = [socket.socket() for k in range(3)]
    v = ecoute_vbs(2048)
    v.settimeout(None)
    acceptees = []
    arret = threading.Event()

    def accepter():
        v.settimeout(0.2)
        while not arret.is_set():
            try:
                u, _ = v.accept()
                acceptees.append(u)
            except socket.timeout:
                continue
            except OSError:
                return
    fil = threading.Thread(target=accepter, daemon=True)
    fil.start()
    rovers = []
    for k in range(1024):
        r = cnx(PORT_VBS)
        r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" + gga_vbs(46.0))
        rovers.append(r)
    fin = time.monotonic() + 60 * LENT
    while time.monotonic() < fin and len(acceptees) < 1024:
        time.sleep(0.1)
    verifie(len(acceptees) == 1024, "vbs-1024 : 1 024 connexions VBS (%d)" % len(acceptees))
    j = journal(travail)
    verifie("too many upstream" not in j, "vbs-1024 : pas de WARNING avant la 1 025ᵉ")
    de_trop = tot
    for r in de_trop:
        r.settimeout(5)
        r.connect(("127.0.0.1", PORT_VBS))
        r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" + gga_vbs(46.0))
    for r in de_trop:
        d, _ = lire(r, 3 * LENT, jusqua=position)
        verifie(d.endswith(position), "vbs-1024 : rover au-delà de 1 024 : BASE2 servie (%r)" % d[-8:])
    time.sleep(0.5)
    verifie(len(acceptees) == 1024, "vbs-1024 : pas de 1 025ᵉ connexion VBS (%d)" % len(acceptees))
    n = journal(travail).count("VBS: too many upstream connections (max 1024)")
    verifie(1 <= n <= 2, "vbs-1024 : WARNING, une ligne par seconde au plus (%d pour 3 rovers)" % n)
    # Une place rendue (un rover part, puis le caster VBS ferme sa connexion) : un nouveau rover
    # est de nouveau servi par le VBS.
    rovers[0].close()
    acceptees[0].close()
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and journal(travail).count("not running") < 1:
        time.sleep(0.1)
    r = cnx(PORT_VBS)  # jamais lu : le descripteur peut dépasser 1 024
    r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" + gga_vbs(46.0))
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and len(acceptees) < 1025:
        time.sleep(0.1)
    verifie(len(acceptees) == 1025, "vbs-1024 : place rendue : nouvelle connexion VBS")
    arret.set()
    fil.join(5)
    for k in rovers + de_trop + acceptees + [r, v, src]:
        k.close()


# Instance « vbs-noms » : hôte VBS donné par un nom, résolu par le résolveur d'essai
# (tests/resolveur.c, chargé devant la libc) : serveur de noms lent, plusieurs adresses, échec de
# la connexion sur-le-champ (relecture des PR 34 et 35).
CONFIG_VBS_NOMS = CONFIG_VBS.replace("  - host: 127.0.0.1\n", "  - host: @HOTE@\n")


def avec_resolveur(binaire, nom, variables, lancer_instance, bibliotheque="resolveur.so"):
    """Lance une instance avec une bibliothèque d'essai de build/test/ (par défaut le résolveur
    d'essai) chargée devant les autres, et les variables d'environnement `variables` en plus."""
    so = os.path.join(os.path.dirname(os.path.dirname(binaire)), "test", bibliotheque)
    verifie(os.path.exists(so), "%s : bibliothèque d'essai construite (%s)" % (nom, so))
    avant = {k: os.environ.get(k) for k in ["LD_PRELOAD", "ASAN_OPTIONS"] + list(variables)}
    os.environ["LD_PRELOAD"] = so
    # Sous ASan, sa bibliothèque doit d'ordinaire être chargée la première : pas ici.
    os.environ["ASAN_OPTIONS"] = ((avant["ASAN_OPTIONS"] + ":") if avant["ASAN_OPTIONS"] else "") + \
        "verify_asan_link_order=0"
    os.environ.update(variables)
    try:
        lancer_instance()
    finally:
        for k, v in avant.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def une_vbs_noms(binaire, lanceur):
    """Lance l'instance « vbs-noms » avec le résolveur d'essai."""
    avec_resolveur(binaire, "vbs-noms", {"CASTER_ESSAI_RESOLUTION_S": str(2 * LENT)},
                   lambda: executer(binaire, lanceur, "vbs-noms",
                                    [("caster.yaml", CONFIG_VBS_NOMS.replace("@HOTE@", "vbs-echec.essai")),
                                     ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH)],
                                    PORT_VBS, scenarios_vbs_noms, []))


# Instance « vbs-minuterie » : armement de la minuterie de vidage VBS (30 s) qui échoue
# (tests/minuterie.c, CASTER_ESSAI_ECHEC_MINUTERIE_S=30). Relecture de main (08ebe90) : un rover servi par le
# VBS et coupé pour retard pendant la diffusion d'un paquet du caster VBS faisait alors libérer
# sur-le-champ la connexion sortante et sa base, encore lues par la diffusion (lecture de mémoire
# libérée, vue par ASan et valgrind).
CONFIG_VBS_MINUTERIE = CONFIG_VBS_LONG.replace("vbs:\n", "backlog_evbuffer: 64\nvbs:\n", 1)


def une_vbs_minuterie(binaire, lanceur):
    avec_resolveur(binaire, "vbs-minuterie", {"CASTER_ESSAI_ECHEC_MINUTERIE_S": "30"},
                   lambda: executer(binaire, lanceur, "vbs-minuterie",
                                    [("caster.yaml", CONFIG_VBS_MINUTERIE), ("sourcetable.dat", SOURCETABLE),
                                     ("source.auth", AUTH)], PORT_VBS, scenarios_vbs_minuterie, []),
                   "minuterie.so")


def scenarios_vbs_minuterie(travail, proc):
    """Rover servi par le VBS qui ne lit plus : le premier paquet du caster VBS dépasse
    backlog_evbuffer (64) et le coupe pendant la diffusion ; la minuterie de vidage ne peut pas
    être armée. La connexion sortante est fermée juste après la diffusion, sans attendre la fin du
    serveur (30 s), et le caster sert encore (le code de sortie de l'arrêt est vérifié par
    executer)."""
    src, position = base2_vbs(PORT_VBS)
    v = ecoute_vbs()
    r = rover_vbs_cas(PORT_VBS, 46.0)
    try:
        u, _ = v.accept()
    except socket.timeout:
        verifie(False, "vbs-minuterie : connexion au caster VBS")
        for k in (r, v, src):
            k.close()
        return
    lire(u, 2, jusqua=b"\r\n\r\n")
    verifie(attendre_journal(travail, "Connected to 127.0.0.1:%d" % (PORT_VBS + 1)), "vbs-minuterie : connexion VBS établie")
    gros = trame(1077, 200, 5)  # plus long que backlog_evbuffer : le rover est coupé aussitôt
    u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + gros)
    verifie(attendre_journal(travail, "dropping due to backlog len %d (max 64)" % len(gros)),
            "vbs-minuterie : rover coupé pour retard pendant la diffusion du VBS")
    verifie(attendre_journal(travail, "not running", 2),
            "vbs-minuterie : minuterie de vidage non armée : connexion VBS fermée sans attendre le serveur")
    verifie(attendre_journal(travail, "RTCM: 1 backlogged clients dropped from vbs:"),
            "vbs-minuterie : fin de la diffusion journalisée (base encore là)")
    time.sleep(0.3 * LENT)
    verifie(proc.poll() is None, "vbs-minuterie : caster toujours en marche (code %s)" % proc.poll())
    if proc.poll() is None:
        t = trame(1077, 30, 1)
        temoin = cnx(PORT_VBS)
        temoin.sendall(b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
        lire(temoin, 2, jusqua=b"\r\n\r\n")
        src.sendall(t)
        d, _ = lire(temoin, 3, n=len(t))
        verifie(d == t, "vbs-minuterie : le caster sert encore (%r)" % d[:8])
        temoin.close()
    for k in (u, r, v, src):
        k.close()


def scenarios_vbs_noms(travail, proc):
    """(1) Connexion impossible sur-le-champ : repli armé, pas de nouvel essai ni de ligne ERR à
    chaque recalcul. (2) Rechargement vers un nom que le serveur de noms met 2 s à résoudre : la
    boucle n'attend pas (un rover d'une base nommée reste servi) ; l'ancienne adresse d'un même
    hôte sert pendant une nouvelle résolution. (3) Nom à deux adresses dont la première refuse :
    la seconde est essayée, et les deux sont exemptées du quota."""
    src = cnx(PORT_VBS)
    src.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    position = trame(1005, 19)
    src.sendall(position)
    time.sleep(0.3 * LENT)

    def rover_vbs(lat):
        r = cnx(PORT_VBS)
        r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        lire(r, 2, jusqua=b"\r\n\r\n")
        r.sendall(gga_vbs(lat))
        return r

    # 1. Échec sur-le-champ (prise Unix absente) : servi par BASE2, puis 10 s plus tard et 5,5 km
    # plus loin (toujours dans la fenêtre), ni nouvel essai ni nouvelle ligne.
    r = rover_vbs(46.0)
    d, _ = lire(r, 3, n=len(position))
    verifie(d == position, "vbs-noms : connexion impossible sur-le-champ : BASE2 servie (%r)" % d[:8])
    verifie(journal(travail).count("VBS: can't connect to vbs-echec.essai") == 1,
            "vbs-noms : connexion impossible : une ligne")
    time.sleep(10.5)
    r.sendall(gga_vbs(46.05))
    time.sleep(1.0 * LENT)
    verifie(journal(travail).count("VBS: can't connect to vbs-echec.essai") == 1,
            "vbs-noms : connexion impossible : repli armé, pas de nouvel essai au recalcul (%d lignes)"
            % journal(travail).count("VBS: can't connect to vbs-echec.essai"))
    r.close()

    v = socket.socket()
    v.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    v.bind(("127.0.0.1", PORT_VBS + 1))
    v.listen(8)
    v.settimeout(5 * LENT)
    t = trame(1077, 30, 1)

    def servi_par_vbs(r, texte):
        try:
            u, _ = v.accept()
        except socket.timeout:
            verifie(False, "vbs-noms : %s : connexion au caster VBS" % texte)
            return
        lire(u, 2, jusqua=b"\r\n\r\n")
        u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
        d, _ = lire(r, 3, n=len(t))
        verifie(d == t, "vbs-noms : %s : servi par le caster VBS (%r)" % (texte, d[:8]))
        u.close()

    # 2. Rechargement vers un nom lent : la boucle n'attend pas.
    temoin = cnx(PORT_VBS)
    temoin.sendall(b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    lire(temoin, 2, jusqua=b"\r\n\r\n")
    ecrire(travail, "caster.yaml", CONFIG_VBS_NOMS.replace("@HOTE@", "vbs-lent.essai"))
    verifie(recharger(travail, proc, "Reloading configuration"), "vbs-noms : rechargement (nom lent)")
    t0 = time.monotonic()
    src.sendall(t)
    d, _ = lire(temoin, 2 * LENT, n=len(t))
    verifie(d == t and time.monotonic() - t0 < 1.0 * LENT,
            "vbs-noms : rechargement, nom lent à résoudre : rover servi sans attendre (%.1f s)" % (time.monotonic() - t0))
    verifie(attendre_journal(travail, "vbs: vbs-lent.essai (127.0.0.1) exempted from the connection quota", 5),
            "vbs-noms : nom lent résolu (exempté du quota)")
    r = rover_vbs(46.0)
    servi_par_vbs(r, "nom résolu après le rechargement")
    r.close()
    # Même hôte au rechargement suivant : l'adresse d'avant sert pendant la nouvelle résolution.
    n_exemptes = journal(travail).count("vbs: vbs-lent.essai (127.0.0.1) exempted")
    verifie(recharger(travail, proc, "Reloading configuration"), "vbs-noms : rechargement (même nom)")
    r = rover_vbs(46.0)
    servi_par_vbs(r, "même hôte, pendant sa nouvelle résolution")
    verifie(journal(travail).count("vbs: vbs-lent.essai (127.0.0.1) exempted") == n_exemptes,
            "vbs-noms : servi avant la fin de la nouvelle résolution")
    r.close()
    verifie(attendre_journal_n(travail, "vbs: vbs-lent.essai (127.0.0.1) exempted", n_exemptes + 1, 5),
            "vbs-noms : nouvelle résolution finie")

    # 3. Deux adresses, la première refuse : la seconde sert ; les deux exemptées du quota.
    ecrire(travail, "caster.yaml", CONFIG_VBS_NOMS.replace("@HOTE@", "vbs-double.essai"))
    verifie(recharger(travail, proc, "Reloading configuration"), "vbs-noms : rechargement (deux adresses)")
    verifie(attendre_journal(travail, "vbs: vbs-double.essai (127.0.0.1) exempted from the connection quota", 5) and
            "vbs: vbs-double.essai (127.0.0.2) exempted from the connection quota" in journal(travail),
            "vbs-noms : deux adresses, les deux exemptées du quota")
    r = rover_vbs(46.0)
    servi_par_vbs(r, "première adresse refusée, seconde essayée")
    r.close()

    # 4. Première adresse en échec sur-le-champ (prise Unix absente), seconde servie : la ligne
    # « Connection closed … sent N » compte la requête partie par la seconde (relecture de la
    # PR 50 : la requête jamais comptée du premier essai était retirée, N trop bas).
    ecrire(travail, "caster.yaml", CONFIG_VBS_NOMS.replace("@HOTE@", "vbs-echec-puis.essai"))
    verifie(recharger(travail, proc, "Reloading configuration"), "vbs-noms : rechargement (échec puis adresse)")
    verifie(attendre_journal(travail, "vbs: vbs-echec-puis.essai (127.0.0.1) exempted from the connection quota", 5),
            "vbs-noms : échec puis adresse : résolu")
    r = rover_vbs(46.0)
    requete = b""
    try:
        u, _ = v.accept()
        q, _ = lire(u, 2, jusqua=b"\r\n\r\n")
        requete = q[:q.find(b"\r\n\r\n") + 4] if b"\r\n\r\n" in q else b""
        u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
        d, _ = lire(r, 3, n=len(t))
        verifie(d == t, "vbs-noms : première adresse en échec sur-le-champ : servi par la seconde (%r)" % d[:8])
        u.close()
    except socket.timeout:
        verifie(False, "vbs-noms : première adresse en échec sur-le-champ : seconde essayée")
    motif = re.compile(r"vbs-echec-puis\.essai:\d+ \d+ Connection closed, duration \d+ ms, bytes received \d+ "
                       r"sent (\d+) left")
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and motif.search(journal(travail)) is None:
        time.sleep(0.1)
    m = motif.search(journal(travail))
    verifie(m is not None and requete != b"" and int(m.group(1)) == len(requete),
            "vbs-noms : « sent » compte la requête partie (%s, attendu %d)" % (m.group(1) if m else None, len(requete)))
    r.close()
    temoin.close()
    v.close()
    src.close()


def attendre_journal_n(travail, motif, n, delai=5):
    fin = time.monotonic() + delai * LENT
    while time.monotonic() < fin:
        if journal(travail).count(motif) >= n:
            return True
        time.sleep(0.1)
    return False
# Instance « near-journal » : volume de la ligne « dist_table » (relecture des PR 34 et 35).
CONFIG_NEAR_JOURNAL = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
source_read_timeout: 60
idle_max_delay: 60
""" % (PORT + 3)


CONFIG_REFUS_JOURNAL = CONFIG_NEAR_JOURNAL.replace(
    "listen:\n", "listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n"
    "  - port: %d\n    ip: 127.0.0.1\n" % (PORT + 4, PORT + 5), 1) + (
    "access_log: access.log\ntrusted_http_proxy: [ \"127.0.0.1\", \"127.0.0.9\" ]\ntrusted_http_ip_header: \"X-Forwarded-For\"\n")


def scenarios_refus_journal(travail, proc):
    """Requête refusée avant le journal d'accès : une ligne « bad request (code): raison » au journal
    général, au plus une par adresse et par minute, sans aucun octet reçu (journaux.md § 3.1,
    décision du propriétaire du 06/12/2026, issue 86). Chaque raison part d'une adresse à elle ;
    les neuf raisons du contrat sont essayées (PORT + 4 : écoute PROXY ; PORT + 5 : écoute
    ordinaire ; mandataires de confiance 127.0.0.1 et 127.0.0.9)."""
    port = PORT + 3
    marque = "MOTDEPASSE-FACTICE-86"
    cas = [("127.0.0.2", port, "X /a b c d\r\n\r\n", 400, "invalid request line"),
           ("127.0.0.3", port, "\r\n\r\nGET /BASE1 HTTP/1.1\r\n\r\n", 400, "empty request line"),
           ("127.0.0.4", port, "GET /BASE1 HTTP/1.1\r\n%s sans deux-points\r\n\r\n" % marque, 400, "invalid header"),
           ("127.0.0.5", port, "GET /BASE1 HTTP/1.1\r\n" + "A: b\r\n" * 2000 + "\r\n", 431, "too many headers"),
           ("127.0.0.6", port, "GET /BASE1 HTTP/1.1\r\nA: " + marque * 600 + "\r\n\r\n", 431, "header line too long"),
           ("127.0.0.7", port, "GET /" + marque * 600 + " HTTP/1.1\r\n\r\n", 400, "request line too long"),
           ("127.0.0.9", PORT + 4, "PROXY TCP4 %s\r\nGET / HTTP/1.0\r\n\r\n" % marque, 400, "invalid PROXY line"),
           ("127.0.0.10", PORT + 4, "PROXY TCP4 " + marque * 600 + "\r\nGET / HTTP/1.0\r\n\r\n", 400,
            "PROXY line too long"),
           ("127.0.0.1", PORT + 5, "GET /BASE1 HTTP/1.1\r\nX-Forwarded-For: %s\r\n\r\n" % marque, 400,
            "invalid forwarded address")]
    for src, p, texte, code, raison in cas:
        for fois in range(3):
            d, _ = requete(texte, p, src)
            verifie(tete(d).startswith("HTTP/1.1 %d " % code), "refus %s : réponse %d (reçu %r)" % (raison, code, d[:40]))
        attendu = " bad request (%d): %s" % (code, raison)
        verifie(attendre_journal(travail, attendu), "refus %s : ligne au journal général" % raison)
    time.sleep(0.3 * LENT)
    j = journal(travail)
    lignes = [x for x in j.splitlines() if " bad request (" in x]
    verifie(len(lignes) == len(cas), "une seule ligne par adresse pour trois refus (%d lignes pour %d adresses)"
            % (len(lignes), len(cas)))
    for src, _, texte, code, raison in cas:
        forme = re.compile(r"^\S+ \S+ %s:\d+ \d+ bad request \(%d\): %s$" % (re.escape(src), code, re.escape(raison)))
        verifie(sum(1 for x in lignes if forme.match(x)) == 1, "forme exacte de la ligne pour %s (%s)" % (raison, src))
    verifie(marque not in j, "aucun octet reçu recopié au journal général")
    verifie(journal(travail, "access.log") == "", "rien au journal d'accès pour ces refus")
    # Un refus déjà dit par une autre ligne n'en reçoit pas une seconde (Content-Length refusé).
    d, _ = requete("POST /BASE1 HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n", port, "127.0.0.8")
    verifie(tete(d).startswith("HTTP/1.1 413 "), "Content-Length refusé : réponse 413 (reçu %r)" % d[:40])
    time.sleep(0.3 * LENT)
    verifie(not any("127.0.0.8:" in x for x in journal(travail).splitlines() if " bad request (" in x),
            "pas de ligne « bad request » en double pour un refus déjà journalisé (reçu %r)" % d[:40])


# Instance « flux-brut » : points de montage relayés tels quels, sans découpage RTCM
# (raw_mountpoints, ntrip.md § 7.1, décision du propriétaire du 28/11/2026).
def config_flux_brut(montages):
    # Filtre RTCM sur NEAR : un rover filtré que NEAR envoie sur une base brute la reçoit telle quelle.
    return (CONFIG_NEAR_JOURNAL + "raw_mountpoints: [ %s ]\n" % ", ".join(montages) +
            "rtcm_filter:\n  - apply: NEAR\n    pass: 1005\n")


AUTH_BRUT = AUTH + "BRUT:brut:mdp-essai-brut\n"
# Format sans « SSR » : la base brute reste candidate au choix NEAR (ntrip.md § 7.1).
SOURCETABLE_BRUT = SOURCETABLE + "STR;BRUT;Brut;RAW;;2;GPS;E;FRA;44;1;0;0;E;none;B;N;0;\n"


def scenarios_flux_brut(travail, proc):
    """Un faux 0xD3 en fin d'envoi ne retient plus rien sur un point de montage brut ; un
    rechargement qui rend une base brute rend d'abord les octets retenus ; retirée de la liste,
    la base est de nouveau découpée en trames."""
    port = PORT + 3

    def source(montage, mdp):
        s = cnx(port)
        s.sendall(b"SOURCE %s /%s\r\nSource-Agent: NTRIP essai\r\n\r\n" % (mdp.encode(), montage.encode()))
        d, _ = lire(s, 2, jusqua=b"\r\n\r\n")
        verifie(d == b"ICY 200 OK\r\n\r\n", "flux-brut : source %s acceptée (%r)" % (montage, d[:20]))
        return s

    def rover(montage):
        r = cnx(port)
        r.sendall(b"GET /%s HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n" % montage.encode())
        d, _ = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(d.startswith(b"ICY 200 OK"), "flux-brut : rover %s accepté (%r)" % (montage, d[:20]))
        return r

    import random
    hasard = random.Random(11)
    avant_d3 = bytes(hasard.randrange(256) for _ in range(200)).replace(b"\xd3", b"\x00")
    bloc = avant_d3 + b"\xd3\x03\xff" + b"\x01" * 20  # faux en-tête : « trame » de 1 029 octets

    # (1) Base brute : tout part, rien n'est retenu, la source se taisant ensuite.
    s1 = source("BRUT", "mdp-essai-brut")
    r1 = rover("BRUT")
    s1.sendall(bloc)
    verifie(attendre_journal(travail, "raw stream for BRUT (raw_mountpoints): bytes relayed as received"),
            "flux-brut : ligne du journal au premier envoi de la base brute")
    d, e = lire(r1, 3, n=len(bloc))
    verifie(d == bloc, "flux-brut : faux 0xD3 en fin d'envoi, tous les octets relayés aussitôt (%d sur %d, %s)"
            % (len(d), len(bloc), e))
    trames = b"".join(trame(t, 40 + k, k) for k, t in enumerate((1005, 1077, 4076)))
    s1.sendall(trames)
    d, e = lire(r1, 3, n=len(trames))
    verifie(d == trames, "flux-brut : trames RTCM d'une base brute relayées telles quelles")
    verifie(" resending " not in journal(travail), "flux-brut : pas de ligne « resending » pour un flux brut")

    # Rover filtré (rtcm_filter sur NEAR) envoyé par NEAR sur la base brute : il reçoit le flux tel
    # quel (le filtre ne verrait jamais une trame ; sans cela il ne recevrait rien).
    rn = cnx(port)
    rn.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    d, _ = lire(rn, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"ICY 200 OK"), "flux-brut : rover NEAR filtré accepté (%r)" % d[:20])
    rn.sendall(gga_vbs(44.0, 1.0))
    verifie(attendre_journal(travail, "Switching virtual source from (null) to BRUT"),
            "flux-brut : rover NEAR envoyé sur la base brute")
    s1.sendall(bloc)
    d, e = lire(r1, 3, n=len(bloc))
    d2, e2 = lire(rn, 3, n=len(bloc))
    verifie(d == bloc and d2 == bloc, "flux-brut : rover direct et rover NEAR filtré reçoivent le flux brut tel quel "
            "(%d et %d sur %d)" % (len(d), len(d2), len(bloc)))
    rn.close()

    # La source se reconnecte : la ligne du journal revient (état propre à chaque connexion).
    s1.close()
    r1.close()
    s1 = source("BRUT", "mdp-essai-brut")
    r1 = rover("BRUT")
    s1.sendall(bloc)
    verifie(attendre_journal_n(travail, "raw stream for BRUT (raw_mountpoints)", 2),
            "flux-brut : ligne du journal après la reconnexion de la base")
    d, e = lire(r1, 3, n=len(bloc))
    verifie(d == bloc, "flux-brut : base reconnectée, toujours brute")

    # (2) BASE2 découpée en trames : le faux 0xD3 retient la fin du bloc ; le rechargement qui la
    # rend brute fait partir ces octets, dans l'ordre, avec l'envoi suivant.
    s2 = source("BASE2", "mdp-essai-deux")
    r2 = rover("BASE2")
    s2.sendall(bloc)
    d, e = lire(r2, 3, n=len(avant_d3))
    verifie(d == avant_d3, "flux-brut : BASE2 découpée, octets d'avant le faux 0xD3 relayés")
    ecrire(travail, "caster.yaml", config_flux_brut(["BRUT", "BASE2"]))
    verifie(recharger(travail, proc, "Reloading configuration"), "flux-brut : rechargement (BASE2 ajoutée)")
    verifie(attendre_journal(travail, "raw stream for BASE2 (raw_mountpoints)"),
            "flux-brut : ligne du journal dès le rechargement qui rend BASE2 brute")
    # La source se tait : les octets retenus partent quand même, au rechargement.
    reste = bloc[len(avant_d3):]
    d2, e = lire(r2, 3, n=len(reste))
    verifie(d2 == reste, "flux-brut : octets retenus rendus au rechargement, sans nouvel envoi (%d sur %d)"
            % (len(d2), len(reste)))
    s2.sendall(b"suite")
    d2, e = lire(r2, 3, n=5)
    verifie(d2 == b"suite", "flux-brut : envoi suivant de BASE2 brute relayé")

    # (3) Retirée de la liste : de nouveau découpée en trames. Preuve par le journal : des octets hors
    # trame donnent la ligne « resending N bytes », qu'un flux brut n'écrit jamais ; puis une trame
    # coupée en deux envois est rendue entière.
    ecrire(travail, "caster.yaml", config_flux_brut(["BRUT"]))
    verifie(recharger(travail, proc, "Reloading configuration"), "flux-brut : rechargement (BASE2 retirée)")
    verifie(attendre_journal(travail, "BASE2 removed from raw_mountpoints: stream split into RTCM frames again"),
            "flux-brut : ligne du journal quand BASE2 n'est plus brute")
    hors = b"texte-hors-trame"
    s2.sendall(hors)
    verifie(attendre_journal(travail, " resending %d bytes" % len(hors)),
            "flux-brut : BASE2 de nouveau découpée (ligne « resending %d bytes »)" % len(hors))
    d, e = lire(r2, 3, n=len(hors))
    verifie(d == hors, "flux-brut : octets hors trame relayés")
    t = trame(1077, 300, 3)
    s2.sendall(t[:100])
    s2.sendall(t[100:])
    d, e = lire(r2, 3, n=len(t))
    verifie(d == t, "flux-brut : BASE2 de nouveau découpée, trame rendue entière")
    for x in (s1, r1, s2, r2):
        x.close()


# Instance « ppp-rtk » : points de montage PPP-RTK jamais servis par NEAR ni par le VBS, quel
# que soit le format de leur ligne STR (ppp_rtk_mountpoints, ntrip.md § 2.3, décision du
# propriétaire du 07/12/2026).
def config_ppp_rtk(montages):
    texte = CONFIG_NEAR_JOURNAL + ("vbs:\n  - host: 127.0.0.1\n    port: %d\n    vbs_min_km: 13\n"
                                   "    vbs_max_km: 60\n    vbs_mountpoint: VBS\n" % (PORT + 9))
    if montages:
        texte += "ppp_rtk_mountpoints: [ %s ]\n" % ", ".join(montages)
    return texte


AUTH_PPP = AUTH + "PPP1:ppp:mdp-essai-ppp\n"
# PPP1 : format sans « SSR », position du rover : seule la liste l'écarte.
SOURCETABLE_PPP = SOURCETABLE + "STR;PPP1;Ppp;RTCM 3.3;;2;GPS;E;FRA;46.5;3;0;0;E;none;B;N;0;\n"


def scenarios_ppp_rtk(travail, proc):
    """Rover posé sur PPP1 : NEAR et VBS servent BASE2 (160 km) et jamais PPP1 (0 km) ; PPP1
    reste servie à qui la demande par son nom ; un rechargement qui ajoute PPP1 à la liste en
    retire aussitôt les rovers NEAR et VBS."""
    port = PORT + 3

    def source(montage, mdp):
        s = cnx(port)
        s.sendall(b"SOURCE %s /%s\r\nSource-Agent: NTRIP essai\r\n\r\n" % (mdp.encode(), montage.encode()))
        d, _ = lire(s, 2, jusqua=b"\r\n\r\n")
        verifie(d == b"ICY 200 OK\r\n\r\n", "ppp-rtk : source %s acceptée (%r)" % (montage, d[:20]))
        return s

    def rover(montage):
        r = cnx(port)
        r.sendall(b"GET /%s HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n" % montage.encode())
        d, _ = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(d.startswith(b"ICY 200 OK"), "ppp-rtk : rover %s accepté (%r)" % (montage, d[:20]))
        return r

    def bascules(de, vers):
        return journal(travail).count("Switching virtual source from %s to %s" % (de, vers))

    sp = source("PPP1", "mdp-essai-ppp")
    s2 = source("BASE2", "mdp-essai-deux")
    ici = gga_vbs(46.5, 3.0)
    rn = rover("NEAR")
    rn.sendall(ici)
    verifie(attendre_journal(travail, "Switching virtual source from (null) to "),
            "ppp-rtk : rover NEAR servi")
    verifie(bascules("(null)", "BASE2") == 1 and bascules("(null)", "PPP1") == 0,
            "ppp-rtk : NEAR sert BASE2 (160 km), jamais PPP1 (0 km, dans ppp_rtk_mountpoints)")
    rv = rover("VBS")
    rv.sendall(ici)
    verifie(attendre_journal_n(travail, "Switching virtual source from (null) to ", 2),
            "ppp-rtk : rover VBS servi")
    verifie(bascules("(null)", "BASE2") == 2 and bascules("(null)", "PPP1") == 0,
            "ppp-rtk : VBS (base la plus proche à 160 km, hors de la fenêtre) sert BASE2, jamais PPP1")
    # Rover VBS à 30 km de PPP1, dans la fenêtre du VBS (13 à 60 km) si PPP1 comptait : PPP1 ne
    # compte pas, la base la plus proche (BASE2) est hors de la fenêtre et servie directement.
    rw = rover("VBS")
    rw.sendall(gga_vbs(46.77, 3.0))
    verifie(attendre_journal_n(travail, "Switching virtual source from (null) to ", 3),
            "ppp-rtk : rover VBS à 30 km de PPP1 servi")
    loin = [l for l in journal(travail).splitlines() if "dist_table from (46.770000, 3.000000)" in l]
    verifie(bascules("(null)", "BASE2") == 3 and bascules("(null)", "PPP1") == 0
            and len(loin) > 0 and all("PPP1" not in l for l in loin),
            "ppp-rtk : PPP1 dans la fenêtre du VBS ne compte pas : BASE2 servie, pas de VBS, jamais PPP1")
    rw.close()
    rd = rover("PPP1")
    t = trame(1057, 60, 1)
    sp.sendall(t)
    d, e = lire(rd, 3, n=len(t))
    verifie(d == t, "ppp-rtk : PPP1 servie au rover qui la demande par son nom")
    t2 = trame(1077, 80, 2)
    s2.sendall(t2)
    for r, nom in ((rn, "NEAR"), (rv, "VBS")):
        d, e = lire(r, 3, jusqua=t2)
        verifie(t2 in d and t not in d, "ppp-rtk : rover %s reçoit BASE2, rien de PPP1" % nom)

    # Liste vidée : à la GGA suivante, les deux rovers vont sur PPP1 (la plus proche, sous vbs_min_km).
    ecrire(travail, "caster.yaml", config_ppp_rtk([]))
    verifie(recharger(travail, proc, "Reloading configuration"), "ppp-rtk : rechargement sans la liste")
    # Un rover n'est recalculé que 10 s au moins après son calcul précédent (ntrip.md § 2.3) : la
    # GGA est renvoyée chaque seconde jusqu'à la ligne du journal (30 s au plus).
    fin = time.monotonic() + 30 * LENT
    while bascules("BASE2", "PPP1") < 2 and time.monotonic() < fin:
        rn.sendall(ici)
        rv.sendall(ici)
        attendre_journal_n(travail, "Switching virtual source from BASE2 to PPP1", 2, delai=1)
    verifie(bascules("BASE2", "PPP1") == 2,
            "ppp-rtk : sans la liste, NEAR et VBS servent PPP1 (contrôle de l'essai)")
    # Liste remise : les deux rovers quittent PPP1 au rechargement, sans attendre de GGA.
    ecrire(travail, "caster.yaml", config_ppp_rtk(["PPP1"]))
    verifie(recharger(travail, proc, "Reloading configuration"), "ppp-rtk : rechargement avec la liste")
    verifie(attendre_journal(travail, "PPP1 is in ppp_rtk_mountpoints: 2 NEAR or VBS rover(s) detached, new choice made"),
            "ppp-rtk : ligne du journal des rovers déplacés")
    verifie(attendre_journal_n(travail, "Switching virtual source from PPP1 to BASE2", 2),
            "ppp-rtk : NEAR et VBS quittent PPP1 dès le rechargement, sans GGA")
    # PPP1 envoie d'abord, reçue par son rover direct avant que BASE2 n'envoie : un rover NEAR ou VBS
    # resté sur PPP1 l'aurait reçue avant t2.
    t3 = trame(1057, 64, 3)
    sp.sendall(t3)
    d, e = lire(rd, 3, jusqua=t3)
    verifie(t3 in d, "ppp-rtk : rover direct de PPP1 gardé au rechargement")
    s2.sendall(t2)
    for r, nom in ((rn, "NEAR"), (rv, "VBS")):
        d, e = lire(r, 3, jusqua=t2)
        verifie(d.endswith(t2) and t3 not in d,
                "ppp-rtk : après le rechargement, rover %s reçoit BASE2, rien de PPP1" % nom)
    for x in (sp, s2, rn, rv, rd):
        x.close()


def scenarios_near_journal(travail, proc):
    """La ligne « dist_table » (position du rover, niveau INFO) n'est plus écrite à chaque GGA
    d'un rover sans base (un client qui envoie ses GGA en rafale remplissait le disque), ni pour
    chaque rover NEAR quand une base arrive, part ou qu'un rechargement a lieu, s'il ne bouge pas
    et que ses deux bases les plus proches restent les mêmes (ntrip.md § 2.3, journaux.md § 4 ter)."""
    port = PORT + 3

    def rover_near(lat, lon):
        r = cnx(port)
        r.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
        d, _ = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(d.startswith(b"ICY 200 OK"), "near-journal : rover NEAR accepté (%r)" % d[:20])
        r.sendall(gga_vbs(lat, lon))
        return r

    def lignes():
        return journal(travail).count(" dist_table from ")

    # 1. Aucune base : 20 GGA en rafale, un seul calcul ; un autre une seconde plus tard.
    r = rover_near(48.86, 2.36)
    r.sendall(gga_vbs(48.86, 2.36) * 19)
    attendre_journal(travail, " dist_table from ")
    time.sleep(0.5)
    verifie(lignes() == 1, "near-journal : sans base, 20 GGA en rafale : une ligne dist_table (%d)" % lignes())
    time.sleep(1.1)
    r.sendall(gga_vbs(48.86, 2.36))
    time.sleep(0.5)
    verifie(lignes() == 2, "near-journal : sans base, une GGA une seconde plus tard : calcul refait (%d)" % lignes())
    r.close()

    # 2. Rover B à Lyon sur BASE1 (seule), BASE2 arrive, rover A à Paris (BASE1, BASE2),
    # rechargement : 10 s plus tard, sans bouger, A garde les mêmes bases (pas de ligne), B en a
    # d'autres (ligne, et BASE2 servie).
    s1 = cnx(port)
    s1.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    lire(s1, 2, jusqua=b"\r\n\r\n")
    s1.sendall(trame(1005, 19))
    time.sleep(0.3 * LENT)
    b = rover_near(45.77, 4.85)
    verifie(attendre_journal(travail, "Switching virtual source from (null) to BASE1"), "near-journal : B sur BASE1")
    s2 = cnx(port)
    s2.sendall(b"SOURCE mdp-essai-deux /BASE2\r\n\r\n")
    lire(s2, 2, jusqua=b"\r\n\r\n")
    time.sleep(0.3 * LENT)
    a = rover_near(48.86, 2.36)
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and journal(travail).count("Switching virtual source from (null) to BASE1") < 2:
        time.sleep(0.1)
    verifie(journal(travail).count("Switching virtual source from (null) to BASE1") == 2, "near-journal : A sur BASE1")
    verifie(recharger(travail, proc, "Reloading configuration"), "near-journal : rechargement")
    avant = lignes()
    time.sleep(10.5)
    a.sendall(gga_vbs(48.86, 2.36))
    time.sleep(0.5)
    b.sendall(gga_vbs(45.77, 4.85))
    verifie(attendre_journal(travail, "Switching virtual source from BASE1 to BASE2"),
            "near-journal : B passe sur BASE2, revenue plus proche, sans bouger")
    time.sleep(0.3)
    verifie(lignes() == avant + 1,
            "near-journal : candidates changées : ligne pour B seulement (%d de plus, 1 attendue)" % (lignes() - avant))
    for k in (a, b, s1, s2):
        k.close()


# Instance « historique-gelf » (docs/extensions/historique-gelf.md) : historique des connexions en
# CSV (une ligne par session finie, fichier du jour, vieux fichiers effacés) et événements en GELF
# sur UDP, reçus ici sur 127.0.0.1. GELF seul, sans prise des événements.
CONFIG_HISTORIQUE = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
source_read_timeout: 60
idle_max_delay: 60
history_csv: connexions.csv
history_retention_days: 90
history_max_mb: 1
events_gelf: 127.0.0.1:%d
events_key_file: cles
events_name: essai
"""


def scenarios_historique(travail, proc, udp):
    import csv
    import datetime
    import io
    import json
    port = PORT + 3
    aujourdhui = datetime.date.today()
    # Trois effacés par l'âge (moins 100, moins 90, moins 89) ; celui de moins 88 jours ne l'est
    # pas : il part ensuite avec le gros, par le plafond (« 2 oldest », plus bas).
    verifie(attendre_journal(travail, "History: 3 file(s) older than 90 days removed"),
            "historique : vieux fichiers effacés au démarrage, borne à 88 jours")
    verifie(not os.path.exists(os.path.join(travail, "connexions.%s.csv" % (aujourdhui - datetime.timedelta(100)))),
            "historique : fichier de 100 jours effacé")
    verifie(attendre_journal(travail, "History: 2 oldest file(s) removed, total size above 1 MiB"),
            "historique : plafond de taille appliqué au démarrage")
    for jours, garde in ((90, False), (89, False), (88, False), (60, False), (1, True)):
        verifie(os.path.exists(os.path.join(travail, "connexions.%s.csv" % (aujourdhui - datetime.timedelta(jours))))
                == garde, "historique : fichier d'il y a %d jour(s) %s" % (jours, "gardé" if garde else "effacé"))
    verifie("clock may be wrong" not in journal(travail), "historique : horloge crue (fichier d'hier)")
    # Attendue, pas lue sur-le-champ : cette ligne peut suivre celles de l'historique (échec vu
    # une fois sous valgrind, machine chargée, le 05/12/2026).
    verifie(attendre_journal(travail, "Events: GELF output to 127.0.0.1:%d (UDP)" % udp.getsockname()[1]),
            "historique : sortie GELF annoncée")

    def rover1(montage):
        r = cnx(port)
        r.sendall(("GET /%s HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n" % montage).encode())
        d, _ = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(d == b"ICY 200 OK\r\n\r\n", "historique : rover %s servi (%r)" % (montage, d[:20]))
        return r

    s1 = cnx(port)
    s1.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    lire(s1, 2, jusqua=b"\r\n\r\n")
    verifie(attendre_journal(travail, "livesource BASE1 created"), "historique : BASE1")
    a = rover1("BASE1")
    c = rover1("BASE1")
    b = rover1("NEAR")
    gga_b = gga_vbs(48.86, 2.36)
    b.sendall(gga_b)
    verifie(attendre_journal(travail, "Switching virtual source from (null) to BASE1"), "historique : NEAR sur BASE1")
    verifie(attendre_journal_n(travail, "subscription done to BASE1", 3), "historique : trois rovers abonnés")
    f1 = trame(1005, 19) + trame(1077, 40) + trame(1230, 6)
    s1.sendall(f1)
    gga_a = gga_vbs(48.0, 2.0) * 2
    a.sendall(gga_a)
    corps_a, _ = lire(a, 1)
    a.close()
    verifie(attendre_journal_n(travail, "Connection closed (EOF)", 1), "historique : A parti")
    s2 = cnx(port)
    s2.sendall(("POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                % b64("base2", "mdp-essai-deux")).encode())
    lire(s2, 2, jusqua=b"\r\n\r\n")
    verifie(attendre_journal(travail, "livesource BASE2 created"), "historique : BASE2")
    f2 = trame(1006, 21)
    s2.sendall(f2)
    time.sleep(0.3 * LENT)
    s1.close()
    corps_c, fin_c = lire(c, 3)
    verifie(fin_c == "EOF", "historique : C coupé quand BASE1 part")
    c.close()
    verifie(attendre_journal(travail, "Switching virtual source from BASE1 to BASE2"), "historique : NEAR passe à BASE2")
    corps_b, _ = lire(b, 0.5)
    verifie(recharger(travail, proc, "Reloading configuration"), "historique : rechargement")
    proc.send_signal(signal.SIGTERM)
    proc.wait(60)
    b.close()
    s2.close()

    # Fichier du jour : en-tête, puis une ligne par session finie.
    nom = os.path.join(travail, "connexions.%s.csv" % aujourdhui)
    verifie(os.path.exists(nom) and not os.path.exists(os.path.join(travail, "connexions.csv")),
            "historique : fichier du jour, daté")
    texte = open(nom, encoding="utf-8").read() if os.path.exists(nom) else ""
    verifie(texte.startswith("debut,fin,duree_ms,role,connexion,montage,base_servie,utilisateur,adresse_ip,"
                             "octets_recus,octets_envoyes,reason_code\n"), "historique : en-tête")
    verifie(oct(os.stat(nom).st_mode & 0o777) == oct(0o640) if os.path.exists(nom) else False,
            "historique : fichier 0640")
    lignes = list(csv.DictReader(io.StringIO(texte)))
    log = journal(travail)
    ids_rovers = set(re.findall(r" (\d+) subscription done to ", log))
    ids_sources = set(re.findall(r" (\d+) livesource \S+ created", log))
    rovers = {l["connexion"]: l for l in lignes if l["role"] == "rover"}
    sources = {l["connexion"]: l for l in lignes if l["role"] == "source"}
    verifie(len(lignes) == 5 and len(rovers) == 3 and len(sources) == 2,
            "historique : 5 lignes, 3 rovers et 2 sources (%r)" % texte)
    # Écart 0 avec le journal : mêmes sessions, mêmes numéros de connexion.
    verifie(set(rovers) == ids_rovers, "historique : rovers = abonnements du journal (%r, %r)" % (set(rovers), ids_rovers))
    verifie(set(sources) == ids_sources, "historique : sources = bases du journal")
    heure = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}[+-]\d\d:\d\d$")
    for l in lignes:
        verifie(heure.match(l["debut"]) and heure.match(l["fin"]) and l["debut"] <= l["fin"],
                "historique : heures ISO 8601 (%r)" % l)
        verifie(l["adresse_ip"] == "127.0.0.1" and int(l["duree_ms"]) >= 0, "historique : adresse, durée (%r)" % l)

    def rover_de(montage, raison):
        for l in rovers.values():
            if l["montage"] == montage and l["reason_code"] == raison:
                return l
        return None
    la = rover_de("BASE1", "fin_lue")
    lc = rover_de("BASE1", "source_partie")
    lb = rover_de("NEAR", "arret")
    verifie(la is not None and la["base_servie"] == "BASE1" and int(la["octets_recus"]) == len(gga_a)
            and int(la["octets_envoyes"]) == len(corps_a) and len(corps_a) > 0,
            "historique : rover A (GGA reçues, octets envoyés) %r, %d, %d" % (la, len(gga_a), len(corps_a)))
    verifie(lc is not None and int(lc["octets_envoyes"]) == len(corps_c) and lc["octets_recus"] == "0",
            "historique : rover C coupé, source partie (%r, %d)" % (lc, len(corps_c)))
    verifie(lb is not None and lb["base_servie"] == "BASE2" and int(lb["octets_recus"]) == len(gga_b),
            "historique : rover NEAR, base servie en dernier, arrêt (%r)" % lb)
    l1 = [l for l in sources.values() if l["montage"] == "BASE1"]
    l2 = [l for l in sources.values() if l["montage"] == "BASE2"]
    verifie(len(l1) == 1 and l1[0]["reason_code"] == "fin_lue" and int(l1[0]["octets_recus"]) == len(f1)
            and l1[0]["utilisateur"] == "" and l1[0]["octets_envoyes"] == "0" and l1[0]["base_servie"] == "",
            "historique : source NTRIP 1 (%r)" % l1)
    verifie(len(l2) == 1 and l2[0]["reason_code"] == "arret" and l2[0]["utilisateur"] == "base2"
            and int(l2[0]["octets_recus"]) == len(f2), "historique : source NTRIP 2, compte, arrêt (%r)" % l2)
    verifie("mdp-essai" not in texte, "historique : aucun mot de passe")

    # GELF : un datagramme par événement, JSON GELF 1.1, ni adresse ni compte en clair.
    udp.setblocking(False)
    messages = []
    while True:
        try:
            messages.append(udp.recv(65536))
        except BlockingIOError:
            break
    gelf = []
    for m in messages:
        try:
            gelf.append(json.loads(m))
        except ValueError:
            verifie(False, "historique : GELF illisible (%r)" % m[:80])
    verifie(all(len(m) <= 8192 and m.isascii() and b"127.0.0.1" not in m and b"base2" not in m
                and b"mdp-essai" not in m for m in messages),
            "historique : GELF borné, ASCII, sans adresse ni compte en clair")
    verifie(all(g.get("version") == "1.1" and g.get("host") == "essai" and g.get("_caster") == "essai"
                and isinstance(g.get("timestamp"), float) and g.get("level") in (4, 5, 6)
                and g.get("short_message") == "%s %s" % (g.get("_type"), g.get("_reason_code")) for g in gelf),
            "historique : champs GELF 1.1")
    types = [g.get("_type") for g in gelf]
    verifie(types.count("source.up") == 2 and types.count("source.down") == 2 and types.count("rover.connect") == 3
            and types.count("rover.disconnect") == 3 and "config.revision" in types,
            "historique : événements reçus en GELF (%r)" % types)
    # Même raison de fin dans l'historique et dans les événements, connexion par connexion.
    fins = {str(g.get("_connexion")): g.get("_reason_code") for g in gelf
            if g.get("_type") in ("rover.disconnect", "source.down")}
    verifie(fins == {l["connexion"]: l["reason_code"] for l in lignes},
            "historique : raisons identiques en CSV et en GELF (%r)" % fins)


# ---------------------------------------------------------------------------------------------
# Instance « clickhouse » (docs/extensions/clickhouse.md) : écriture des événements dans un faux
# ClickHouse, petit serveur HTTP écrit ici sur 127.0.0.1 (port pris par le système), qui garde
# chaque requête (chemin, en-têtes, corps, mode), même celles en échec. Contenu des lignes
# (colonne `brut` identique à l'événement), lots (taille et délai), jeton de déduplication (même
# lot réessayé, même jeton : le faux déduplique comme ClickHouse), panne (délai dépassé, réponses
# 503, puis serveur arrêté) et reprise sans perte ni double, file pleine (plus anciens jetés et
# comptés), contrôle de taille (plus vieux jours jetés, jamais aujourd'hui), essais épuisés (lot
# abandonné et compté), service NTRIP jamais ralenti, mot de passe jamais au journal.
MDP_CH = "mdp-essai-clickhouse-4Tq8Wz2Lk"
MDP_ADMIN_CH = "mdp-essai-admin-ch"
CONFIG_CH = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
ban_failures: 0
metrics: true
admin_user: chef
events_key_file: evt.cles
events_name: essai-ch
clickhouse_url: http://127.0.0.1:%%d
clickhouse_database: essai_db
clickhouse_table: evts
clickhouse_user: caster_essai
clickhouse_password_file: ch.mdp
clickhouse_batch_max: 5
clickhouse_flush_ms: 300
clickhouse_queue_max: 20
clickhouse_timeout: 2
clickhouse_max_attempts: 50
clickhouse_max_mb: 1
""" % (PORT + 3)
# Essais épuisés : 2 essais par lot, pas de plafond de taille.
CONFIG_CH_ESSAIS = CONFIG_CH.replace("clickhouse_max_attempts: 50\n", "clickhouse_max_attempts: 2\n").replace(
    "clickhouse_max_mb: 1\n", "clickhouse_max_mb: 0\n")
SELECT_TTL_CH = ("SELECT position(create_table_query, ' TTL ') > 0, extract(create_table_query, "
                 "'TTL toDateTime\\\\(heure\\\\) \\\\+ (?:toIntervalDay\\\\(|INTERVAL )(\\\\d+)') FROM system.tables "
                 "WHERE database = 'essai_db' AND name = 'evts' FORMAT TabSeparated")
SELECT_CH = ("SELECT partition_id, sum(bytes_on_disk) FROM system.parts WHERE active AND database = 'essai_db' "
             "AND table = 'evts' GROUP BY partition_id ORDER BY partition_id FORMAT TabSeparated")
AUTH_CH = AUTH + "chef:surveillant:%s\n" % MDP_ADMIN_CH
INSERT_CH = "INSERT INTO `essai_db`.`evts` FORMAT JSONEachRow"


class FauxClickHouse:
    """Serveur HTTP/1.1 qui répond 200 (mode « ok »), 503 (mode « panne »), 200 après 3 s (mode
    « lent », au-delà du délai du caster), 200 au goutte-à-goutte (mode « goutte » : un octet
    toutes les 0,5 s, 7 s en tout), ou 500 avec un corps de 100 Kio (mode « enorme », au-delà
    de ce que lit le caster), et garde chaque requête : (chemin, en-têtes, corps, mode). En mode
    « ok », le SELECT de system.parts reçoit `self.parts` (lignes « partition TAB octets ») et
    DROP PARTITION en retire la partition ; le SELECT de system.tables reçoit `self.ttl` (« a TAB
    jours ») que MODIFY TTL et REMOVE TTL changent, comme le ferait ClickHouse."""

    def __init__(self):
        self.requetes = []
        self.mode = "ok"
        self.parts = b""
        self.ttl = b"1\t182\n"
        self.delais = {}  # début du corps -> secondes d'attente avant la réponse (requête gardée avant)
        self.refus = ()   # débuts de corps refusés (HTTP 500), en mode « ok »
        self.verrou = threading.Lock()
        self.ouvertes = set()
        self.port = 0
        self.demarrer()

    def demarrer(self):
        faux = self

        class Gestion(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def setup(self):
                super().setup()
                with faux.verrou:
                    faux.ouvertes.add(self.connection)

            def finish(self):
                with faux.verrou:
                    faux.ouvertes.discard(self.connection)
                super().finish()

            def do_POST(self):
                n = int(self.headers.get("Content-Length", "0"))
                corps = self.rfile.read(n) if 0 < n <= 64 << 20 else b""
                with faux.verrou:
                    mode = faux.mode
                    faux.requetes.append((self.path, dict(self.headers), corps, mode))
                for debut, d in list(faux.delais.items()):
                    if corps.startswith(debut):
                        time.sleep(d)
                if mode == "lent":
                    time.sleep(3)
                texte = b"Code: 999. DB::Exception: panne simulee\r\n" if mode == "panne" else b"Ok.\n"
                statut = 503 if mode == "panne" else 200
                if mode == "enorme":
                    texte, statut = b"x" * (100 << 10), 500
                elif mode == "goutte":
                    texte = b"Ok." + b" " * 10 + b"\n"
                elif mode == "ok" and any(corps.startswith(d) for d in faux.refus):
                    texte, statut = b"Code: 497. DB::Exception: refus simule\r\n", 500
                elif mode == "ok" and corps.startswith(b"SELECT partition_id"):
                    texte = faux.parts
                elif mode == "ok" and corps.startswith(b"SELECT position(create_table_query"):
                    texte = faux.ttl
                elif mode == "ok" and corps.startswith(b"ALTER TABLE"):
                    m = re.search(rb" (MODIFY TTL .* INTERVAL (\d+) DAY DELETE|REMOVE TTL|DROP PARTITION ID '(\d+)')$",
                                  corps)
                    with faux.verrou:
                        if m and m.group(2):
                            faux.ttl = b"1\t" + m.group(2) + b"\n"
                        elif m and m.group(3):
                            faux.parts = b"".join(x + b"\n" for x in faux.parts.split(b"\n")
                                                  if x and not x.startswith(m.group(3) + b"\t"))
                        elif m:
                            faux.ttl = b"0\t\n"
                try:
                    self.send_response(statut)
                    self.send_header("Content-Length", str(len(texte)))
                    self.end_headers()
                    if mode == "goutte":
                        for o in texte:  # un octet toutes les 0,5 s : jamais 2 s sans rien
                            self.wfile.write(bytes([o]))
                            self.wfile.flush()
                            time.sleep(0.5)
                    else:
                        self.wfile.write(texte)
                except OSError:
                    self.close_connection = True  # le caster a fermé avant la réponse (délai)

            def log_message(self, *args):
                pass

        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", self.port), Gestion)
        self.srv.daemon_threads = True
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        """Serveur arrêté et connexions gardées ouvertes fermées : connexion refusée."""
        self.srv.shutdown()
        self.srv.server_close()
        with self.verrou:
            for c in list(self.ouvertes):
                try:
                    c.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

    def copie(self):
        with self.verrou:
            return list(self.requetes)


def inserts_ch(faux, mode=None):
    return [r for r in faux.copie() if r[0].startswith("/?query=") and (mode is None or r[3] == mode)]


def jeton_ch(requete):
    q = urllib.parse.parse_qs(urllib.parse.urlsplit(requete[0]).query)
    return q.get("insert_deduplication_token", [""])[0]


def lignes_ch(faux):
    """Événements écrits, relus depuis la colonne `brut` : ceux des INSERT que le serveur a traités
    (modes « ok », « lent » et « goutte » : un INSERT lent est écrit même si le caster n'attend plus), un même
    jeton écrit une fois, comme le fait ClickHouse (non_replicated_deduplication_window)."""
    evts = []
    vus = set()
    for r in inserts_ch(faux):
        if r[3] not in ("ok", "lent", "goutte") or jeton_ch(r) in vus:
            continue
        vus.add(jeton_ch(r))
        for ligne in r[2].decode("ascii").split("\n")[:-1]:
            evts.append(json.loads(json.loads(ligne)["brut"]))
    return evts


def autres_ch(faux, debut):
    """Corps des requêtes hors INSERT (CREATE, SELECT, ALTER) qui commencent par `debut`."""
    return [r[2].decode("ascii") for r in faux.copie() if not r[0].startswith("/?query=") and
            r[2].startswith(debut.encode("ascii"))]


def attendre_ch(cond, delai):
    fin = time.monotonic() + delai * LENT
    while time.monotonic() < fin:
        if cond():
            return True
        time.sleep(0.05)
    return cond()


def metriques_ch():
    d, _ = requete("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Basic %s\r\n\r\n"
                   % b64("surveillant", MDP_ADMIN_CH), port=PORT + 3)
    valeurs = {}
    for ligne in d.decode("latin-1").partition("\r\n\r\n")[2].splitlines():
        if ligne.startswith("caster_clickhouse_"):
            nom, _, v = ligne.partition(" ")
            valeurs[nom] = int(v)
    return valeurs


def refus_ch(n):
    """n refus d'accès (mauvais mot de passe d'une source) : un événement acces.refus chacun."""
    for _ in range(n):
        d, e = requete("SOURCE mdp-faux /BASE1\r\n\r\n", port=PORT + 3)
        verifie(d == b"ERROR - Bad Password\r\n", "clickhouse : refus servi pendant l'essai (%r)" % d[:30])


def service_rapide_ch(texte):
    """Le service NTRIP répond vite quel que soit l'état de ClickHouse."""
    t0 = time.monotonic()
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n", port=PORT + 3)
    duree = time.monotonic() - t0
    verifie(d.startswith(b"SOURCETABLE 200 OK") and duree < 1.0 * LENT,
            "clickhouse : sourcetable servie en %.3f s %s" % (duree, texte))


def scenarios_clickhouse(travail, proc, faux):
    # Démarrage : le CREATE TABLE d'abord, avec sa durée de vie (182 jours par défaut).
    verifie(attendre_ch(lambda: len(faux.copie()) >= 1, 5), "clickhouse : première requête reçue")
    r = faux.copie()
    chemin, entetes, corps, _ = r[0] if r else ("", {}, b"", "")
    verifie(chemin == "/" and corps.startswith(b"CREATE TABLE IF NOT EXISTS `essai_db`.`evts`\n(\n"),
            "clickhouse : CREATE TABLE en premier (%r)" % corps[:60])
    verifie(b"TTL toDateTime(heure) + INTERVAL 182 DAY DELETE" in corps, "clickhouse : durée de vie de 182 jours")
    verifie(entetes.get("X-ClickHouse-User") == "caster_essai" and entetes.get("X-ClickHouse-Key") == MDP_CH,
            "clickhouse : identifiants envoyés en en-têtes")
    verifie(attendre_journal(travail, "ClickHouse: writing events to table essai_db.evts"),
            "clickhouse : journal : écriture allumée")
    verifie(b"PARTITION BY toYYYYMMDD(heure)\n" in corps and
            b"SETTINGS non_replicated_deduplication_window = 1000" in corps,
            "clickhouse : partitions par jour, fenêtre de déduplication")
    # Puis la durée de vie de la table relue (system.tables) : déjà 182 jours, aucun ALTER TTL.
    verifie(attendre_ch(lambda: len(faux.copie()) >= 3, 5), "clickhouse : requêtes après le CREATE TABLE")
    r = faux.copie()
    verifie(len(r) >= 3 and r[1][2].decode("ascii") == SELECT_TTL_CH and r[2][2].startswith(b"SELECT partition_id"),
            "clickhouse : durée de vie relue, puis contrôle de taille (%r)" % [x[2][:40] for x in r[1:3]])

    # Contrôle de taille au démarrage (plafond de 1 Mio ; 3,5 Mo dont 2 Mo aujourd'hui) : SELECT de
    # system.parts, puis DROP PARTITION des trois jours anciens, du plus vieux au plus récent ;
    # aujourd'hui gardé même si le total reste au-dessus du plafond.
    verifie(attendre_ch(lambda: len(autres_ch(faux, "ALTER")) >= 3, 5), "clickhouse : DROP PARTITION envoyés")
    verifie(autres_ch(faux, "SELECT partition_id") == [SELECT_CH], "clickhouse : un SELECT de system.parts (%r)"
            % autres_ch(faux, "SELECT"))
    attendus = ["ALTER TABLE `essai_db`.`evts` DROP PARTITION ID '%s'" % j for j in ("20250101", "20250102", "20250103")]
    verifie(autres_ch(faux, "ALTER") == attendus, "clickhouse : trois plus vieux jours jetés, jamais aujourd'hui (%r)"
            % autres_ch(faux, "ALTER"))
    verifie(attendre_journal(travail, "ClickHouse: table uses 3 MiB, over the 1 MiB cap: dropping 3 oldest day "
                                      "partition(s), 20250101 to 20250103"), "clickhouse : journal : jours jetés")
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_partitions_dropped_total") == 3, 3),
            "clickhouse : jours jetés comptés")

    # Délai : deux événements partent ensemble avant que le lot soit plein (flush_ms = 300).
    refus_ch(2)
    verifie(attendre_ch(lambda: len(lignes_ch(faux)) >= 2, 3), "clickhouse : lot parti au délai")
    ins = inserts_ch(faux)
    verifie(len(ins) == 1 and ins[0][2].count(b"\n") == 2, "clickhouse : un seul INSERT de 2 lignes (%d)" % len(ins))

    # Taille : 12 événements de suite, lots de 5 au plus.
    refus_ch(12)
    verifie(attendre_ch(lambda: len(lignes_ch(faux)) >= 14, 5), "clickhouse : 14 événements reçus")
    ins = inserts_ch(faux)
    tailles = [x[2].count(b"\n") for x in ins]
    verifie(len(ins) >= 4 and max(tailles) <= 5 and sum(tailles) == 14,
            "clickhouse : lots de 5 au plus (%s)" % tailles)
    # Requête : INSERT encodé dans l'adresse, réglages, identifiants, Host.
    chemin, entetes, corps, _ = ins[-1]
    q = urllib.parse.parse_qs(urllib.parse.urlsplit(chemin).query)
    verifie(q.get("query") == [INSERT_CH], "clickhouse : requête INSERT (%r)" % q.get("query"))
    verifie(q.get("input_format_skip_unknown_fields") == ["1"] and q.get("date_time_input_format") == ["best_effort"],
            "clickhouse : réglages de lecture")
    verifie(entetes.get("X-ClickHouse-User") == "caster_essai" and entetes.get("X-ClickHouse-Key") == MDP_CH,
            "clickhouse : identifiants à chaque INSERT")
    verifie(entetes.get("Host") == "127.0.0.1:%d" % faux.port, "clickhouse : en-tête Host")
    # Contenu : chaque ligne porte l'événement octet pour octet (`brut`) et ses champs ; numéros
    # suivis, sans trou ni double ; aucune adresse ni mot de passe en clair.
    bons = True
    for _, _, corps, _ in ins:
        for ligne in corps.decode("ascii").split("\n")[:-1]:
            d = json.loads(ligne)
            brut = d.pop("brut")
            bons = bons and json.loads(brut) == d and list(json.loads(brut)) == list(d)
            bons = bons and brut.startswith('{"v":1,"type":"acces.refus","caster":"essai-ch"')
            bons = bons and len(d.get("adresse", "")) == 64 and len(d.get("preuve", "")) == 64
            bons = bons and "127.0.0.1" not in ligne and "mdp" not in ligne
    verifie(bons, "clickhouse : lignes JSONEachRow conformes (brut identique aux champs)")
    seqs = [e["seq"] for e in lignes_ch(faux)]
    verifie(seqs == list(range(1, 15)), "clickhouse : seq 1 à 14 dans l'ordre (%s)" % seqs)
    # Jeton de déduplication : « instance-premier-dernier » des événements du lot, un par lot.
    bons = True
    for x in ins:
        lignes = [json.loads(ligne) for ligne in x[2].decode("ascii").split("\n")[:-1]]
        bons = bons and jeton_ch(x) == "%s-%d-%d" % (lignes[0]["instance"], lignes[0]["seq"], lignes[-1]["seq"])
    verifie(bons and len({jeton_ch(x) for x in ins}) == len(ins), "clickhouse : jeton de chaque lot (%s)"
            % [jeton_ch(x) for x in ins])
    m = metriques_ch()
    verifie(m.get("caster_clickhouse_enabled") == 1 and m.get("caster_clickhouse_up") == 1 and
            m.get("caster_clickhouse_inserted_total") == 14 and m.get("caster_clickhouse_dropped_total") == 0 and
            m.get("caster_clickhouse_queue_events") == 0, "clickhouse : métriques après 14 envois (%s)" % m)

    # Serveur lent : pas de réponse dans le délai (2 s) ; requête en échec, service inchangé.
    faux.mode = "lent"
    refus_ch(1)
    verifie(attendre_ch(lambda: len(inserts_ch(faux, "lent")) >= 1, 3), "clickhouse : INSERT vers le serveur lent")
    service_rapide_ch("(serveur lent)")
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_failures_total", 0) >= 1, 5),
            "clickhouse : délai dépassé compté en échec")
    verifie(attendre_journal(travail, "ClickHouse: INSERT failed (no response), retrying with backoff"),
            "clickhouse : journal : échec sans réponse")

    # Panne 1 : le serveur répond 503. Les événements attendent ; nouvels essais espacés.
    faux.mode = "panne"
    refus_ch(3)
    verifie(attendre_ch(lambda: len(inserts_ch(faux, "panne")) >= 2, 5), "clickhouse : nouvel essai après un 503")
    service_rapide_ch("(réponses 503)")
    m = metriques_ch()
    verifie(m.get("caster_clickhouse_up") == 0 and m.get("caster_clickhouse_failures_total", 0) >= 1 and
            m.get("caster_clickhouse_queue_events") == 4, "clickhouse : métriques pendant la panne (%s)" % m)
    # Une seule ligne d'échec par panne (la première, sans réponse) : pas de journal noyé.
    verifie(journal(travail).count("ClickHouse: INSERT failed") == 1, "clickhouse : journal : échec dit une fois")
    # Espacement : entre deux essais, l'attente double (0,5 s, 1 s, 2 s…) : pas de boucle serrée.
    essais = [x for x in inserts_ch(faux, "panne")]
    verifie(len(essais) <= 4, "clickhouse : nouvels essais espacés (%d)" % len(essais))
    # Le lot réessayé est le même (seq 15 seul : formé avant les trois suivants).
    verifie(all(x[2] == essais[0][2] and x[2].count(b"\n") == 1 for x in essais), "clickhouse : même lot réessayé")
    # Même jeton que l'INSERT lent, que le serveur a pu écrire après le délai du caster.
    lents = inserts_ch(faux, "lent")
    verifie(len(lents) == 1 and lents[0][2] == essais[0][2] and all(jeton_ch(x) == jeton_ch(lents[0]) for x in essais),
            "clickhouse : lot réessayé sous le même jeton (%s)" % [jeton_ch(x) for x in lents + essais])

    # Panne 2 : serveur arrêté (connexion refusée), et file qui déborde : 20 en file au plus, plus
    # le lot gardé pour le nouvel essai (seq 15) ; les plus anciens de la file (seq 16 à 38) sont
    # jetés et comptés.
    faux.arreter()
    refus_ch(40)
    service_rapide_ch("(serveur arrêté, file pleine)")
    m = metriques_ch()
    total = 14 + 1 + 3 + 40
    verifie(m.get("caster_clickhouse_queue_events") == 21 and m.get("caster_clickhouse_dropped_total") == 23,
            "clickhouse : file pleine : 21 en attente, 23 jetés (%s)" % m)

    # Reprise : même port, réponses 200 ; tout ce qui attendait part, rien de plus n'est perdu.
    faux.mode = "ok"
    faux.demarrer()
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_queue_events") == 0, 40),
            "clickhouse : file vidée après la reprise")
    evts = lignes_ch(faux)
    seqs = [e["seq"] for e in evts]
    m = metriques_ch()
    verifie(len(seqs) == len(set(seqs)) and len(seqs) + m.get("caster_clickhouse_dropped_total", -1) == total and
            max(seqs) == total and m.get("caster_clickhouse_inserted_total") == len(seqs),
            "clickhouse : chaque événement inséré une fois ou compté jeté (%d reçus, %s)" % (len(seqs), m))
    # Le lot en échec (seq 15) est inséré, puis les 20 plus récents ; les jetés sont les plus
    # anciens de la file.
    verifie(seqs == list(range(1, 16)) + list(range(total - 19, total + 1)),
            "clickhouse : lot réessayé, puis les événements récents, dans l'ordre (%s)" % seqs)
    verifie(m.get("caster_clickhouse_up") == 1, "clickhouse : joignable de nouveau")
    # Le lot de seq 15 : lent, 503, puis accepté, toujours sous le même jeton ; écrit une fois.
    quinze = [x for x in inserts_ch(faux) if b',"seq":15,' in x[2]]
    verifie(len(quinze) >= 3 and {x[3] for x in quinze} == {"lent", "panne", "ok"} and
            len({jeton_ch(x) for x in quinze}) == 1 and seqs.count(15) == 1,
            "clickhouse : seq 15 réessayé sous un jeton, écrit une fois (%s)" % [(x[3], jeton_ch(x)) for x in quinze])
    verifie(m.get("caster_clickhouse_abandoned_total") == 0, "clickhouse : aucun lot abandonné (50 essais)")
    verifie(attendre_journal(travail, "ClickHouse: reachable again after"), "clickhouse : journal : reprise")
    verifie(attendre_journal(travail, "event(s) dropped so far"), "clickhouse : journal : jetés comptés")
    rechargement_ch(travail, proc, faux)
    courses_plafond_ch(travail, proc, faux)


def courses_plafond_ch(travail, proc, faux):
    """Plafond changé au rechargement pendant un contrôle de taille (relecture de la PR 63) :
    1. SELECT de system.parts en vol, plafond passé à 0 : la réponse ne décide rien, aucun DROP ;
    2. DROP en vol, plafond changé (4 Mio) : les DROP déjà décidés pour l'ancien plafond sont
       abandonnés ; le nouveau contrôle (sous 4 Mio) n'en demande pas d'autre."""
    def config(mo):
        return (CONFIG_CH % faux.port).replace("clickhouse_max_mb: 1\n",
                                               "clickhouse_max_mb: %d\nclickhouse_ttl_days: 0\n" % mo)
    aujourdhui = time.strftime("%Y%m%d", time.gmtime())
    # 5 Mo : trois jours anciens de 1 Mo, aujourd'hui 2 Mo.
    parts = ("20250201\t1000000\n20250202\t1000000\n20250203\t1000000\n%s\t2000000\n" % aujourdhui).encode()

    # 1. SELECT lent (1,5 s, sous le délai de 2 s) ; plafond 1 Mio puis 0 pendant qu'il est en vol.
    with faux.verrou:
        faux.parts = parts
    faux.delais = {b"SELECT partition_id": 1.5}
    selects = len(autres_ch(faux, "SELECT partition_id"))
    drops = len(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP"))
    ecrire(travail, "caster.yaml", config(1))
    verifie(recharger(travail, proc, "clickhouse_max_mb 1\n"), "clickhouse : course 1 : plafond 1 Mio lu")
    verifie(attendre_ch(lambda: len(autres_ch(faux, "SELECT partition_id")) == selects + 1, 3),
            "clickhouse : course 1 : SELECT de system.parts en vol")
    ecrire(travail, "caster.yaml", config(0))
    verifie(recharger(travail, proc, "clickhouse_max_mb 0\n"), "clickhouse : course 1 : plafond 0 lu")
    time.sleep(2.5)
    verifie(len(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP")) == drops,
            "clickhouse : course 1 : plafond 0 pendant le SELECT : aucun DROP (%r)"
            % autres_ch(faux, "ALTER")[-3:])
    verifie(len(autres_ch(faux, "SELECT partition_id")) == selects + 1, "clickhouse : course 1 : pas d'autre SELECT")

    # 2. DROP lent (1,5 s) ; plafond 1 Mio (trois jours à jeter), puis 4 Mio pendant le premier.
    faux.delais = {b"ALTER TABLE `essai_db`.`evts` DROP": 1.5}
    ecrire(travail, "caster.yaml", config(1))
    verifie(recharger(travail, proc, "clickhouse_max_mb 1\n"), "clickhouse : course 2 : plafond 1 Mio lu")
    verifie(attendre_ch(lambda: len(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP")) == drops + 1, 3),
            "clickhouse : course 2 : premier DROP en vol")
    ecrire(travail, "caster.yaml", config(4))
    verifie(recharger(travail, proc, "clickhouse_max_mb 4\n"), "clickhouse : course 2 : plafond 4 Mio lu")
    verifie(attendre_ch(lambda: len(autres_ch(faux, "SELECT partition_id")) == selects + 3, 5),
            "clickhouse : course 2 : nouveau contrôle avec le nouveau plafond")
    time.sleep(2.0)
    faux.delais = {}
    verifie(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP")[drops:] ==
            ["ALTER TABLE `essai_db`.`evts` DROP PARTITION ID '20250201'"],
            "clickhouse : course 2 : DROP décidés pour l'ancien plafond abandonnés (%r)"
            % autres_ch(faux, "ALTER")[drops:])

    # 3. DROP lent puis refusé (500), plafond changé pendant qu'il est en vol : le WARNING nomme la
    #    partition réellement envoyée (et non une case périmée ou hors du tableau des choix).
    with faux.verrou:
        faux.parts = parts
    faux.delais = {b"ALTER TABLE `essai_db`.`evts` DROP": 1.5}
    faux.refus = (b"ALTER TABLE `essai_db`.`evts` DROP",)
    drops = len(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP"))
    ecrire(travail, "caster.yaml", config(1))
    verifie(recharger(travail, proc, "clickhouse_max_mb 1\n"), "clickhouse : course 3 : plafond 1 Mio lu")
    verifie(attendre_ch(lambda: len(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP")) == drops + 1, 3),
            "clickhouse : course 3 : DROP en vol")
    ecrire(travail, "caster.yaml", config(5))
    verifie(recharger(travail, proc, "clickhouse_max_mb 5\n"), "clickhouse : course 3 : plafond 5 Mio lu")
    verifie(attendre_journal(travail, "ClickHouse: DROP PARTITION 20250201 failed (HTTP 500: Code: 497. "
                                      "DB::Exception: refus simule??), next check in an hour"),
            "clickhouse : course 3 : WARNING du DROP refusé avec la partition envoyée")
    time.sleep(0.5)
    faux.delais = {}
    faux.refus = ()
    verifie(autres_ch(faux, "ALTER TABLE `essai_db`.`evts` DROP")[drops:] ==
            ["ALTER TABLE `essai_db`.`evts` DROP PARTITION ID '20250201'"],
            "clickhouse : course 3 : un seul DROP (%r)" % autres_ch(faux, "ALTER")[drops:])


def rechargement_ch(travail, proc, faux):
    """clickhouse_ttl_days et clickhouse_max_mb changés au rechargement : appliqués sans
    redémarrer (durée de vie relue puis ALTER TABLE … MODIFY TTL ou REMOVE TTL ; contrôle de taille
    aussitôt avec le nouveau plafond). Mot de passe absent des métriques."""
    inseres = metriques_ch().get("caster_clickhouse_inserted_total", 0)
    alter_avant = len(autres_ch(faux, "ALTER"))
    ecrire(travail, "caster.yaml", (CONFIG_CH % faux.port).replace(
        "clickhouse_max_mb: 1\n", "clickhouse_max_mb: 2\nclickhouse_ttl_days: 30\n"))
    verifie(recharger(travail, proc, "ClickHouse: reloaded clickhouse_ttl_days 30, clickhouse_max_mb 2"),
            "clickhouse : rechargement : durée de vie et plafond lus")
    modif = "ALTER TABLE `essai_db`.`evts` MODIFY TTL toDateTime(heure) + INTERVAL 30 DAY DELETE"
    verifie(attendre_ch(lambda: modif in autres_ch(faux, "ALTER"), 5),
            "clickhouse : rechargement : MODIFY TTL de 30 jours (%r)" % autres_ch(faux, "ALTER")[alter_avant:])
    verifie(attendre_journal(travail, "ClickHouse: table TTL set to 30 day(s)"), "clickhouse : journal : TTL changé")
    verifie(attendre_ch(lambda: len(autres_ch(faux, "SELECT partition_id")) == 2, 5),
            "clickhouse : rechargement : contrôle de taille aussitôt")
    time.sleep(0.3)
    # Sous le nouveau plafond (2 Mio ; reste aujourd'hui, 2 Mo) : rien de plus n'est jeté.
    verifie(autres_ch(faux, "ALTER")[alter_avant:] == [modif],
            "clickhouse : rechargement : un seul ALTER (%r)" % autres_ch(faux, "ALTER")[alter_avant:])
    verifie(autres_ch(faux, "SELECT position").count(SELECT_TTL_CH) == 2, "clickhouse : durée de vie relue")
    # 0 : aucune durée de vie, la ligne TTL est retirée.
    ecrire(travail, "caster.yaml", (CONFIG_CH % faux.port).replace(
        "clickhouse_max_mb: 1\n", "clickhouse_max_mb: 2\nclickhouse_ttl_days: 0\n"))
    verifie(recharger(travail, proc, "ClickHouse: reloaded clickhouse_ttl_days 0, clickhouse_max_mb 2"),
            "clickhouse : rechargement : durée de vie 0")
    verifie(attendre_ch(lambda: "ALTER TABLE `essai_db`.`evts` REMOVE TTL" in autres_ch(faux, "ALTER"), 5),
            "clickhouse : rechargement : REMOVE TTL")
    verifie(attendre_journal(travail, "ClickHouse: table TTL removed, rows are no longer deleted by age"),
            "clickhouse : journal : TTL retiré")
    verifie(attendre_journal(travail, "ClickHouse: clickhouse_ttl_days is 0, rows are never deleted by age"),
            "clickhouse : journal : aucune durée de vie dite")
    verifie(len(autres_ch(faux, "SELECT partition_id")) == 2, "clickhouse : plafond inchangé : pas de contrôle")
    verifie("restart the caster" not in journal(travail), "clickhouse : rechargement sans redémarrage")
    # Les INSERT continuent : les deux événements de rechargement, puis le refus.
    refus_ch(1)
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_inserted_total") == inseres + 3, 5),
            "clickhouse : INSERT après les rechargements (%s)" % metriques_ch())
    types = [e["type"] for e in lignes_ch(faux)[-3:]]
    verifie(types[-1] == "acces.refus" and len(types) == 3, "clickhouse : derniers événements écrits (%s)" % types)
    # Secret : ni le mot de passe ni le chemin de son fichier dans les métriques.
    d, _ = requete("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Basic %s\r\n\r\n"
                   % b64("surveillant", MDP_ADMIN_CH), port=PORT + 3)
    verifie(b"caster_clickhouse_" in d and MDP_CH.encode() not in d and b"ch.mdp" not in d,
            "clickhouse : mot de passe absent des métriques")


def scenarios_clickhouse_essais(travail, proc, faux):
    """Délai total : une réponse au goutte-à-goutte (un octet toutes les 0,5 s, jamais 2 s sans
    rien) est coupée au bout de clickhouse_timeout (2 s), et le lot passe au nouvel essai. Essais
    épuisés (clickhouse_max_attempts: 2) : réponse trop longue pour le caster (100 Kio), deux
    essais sous le même jeton, puis lot abandonné et compté ; la suite passe."""
    verifie(attendre_ch(lambda: len(faux.copie()) >= 1, 5), "clickhouse-essais : CREATE TABLE reçu")
    time.sleep(0.3)
    verifie(autres_ch(faux, "SELECT partition_id") == [], "clickhouse-essais : pas de contrôle de taille sans plafond")

    faux.mode = "goutte"
    refus_ch(1)
    verifie(attendre_ch(lambda: len(inserts_ch(faux, "goutte")) == 1, 3), "clickhouse-essais : INSERT au goutte-à-goutte")
    t0 = time.monotonic()
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_failures_total", 0) >= 1, 6),
            "clickhouse-essais : réponse au goutte-à-goutte coupée")
    duree = time.monotonic() - t0
    verifie(duree < 3.0 * LENT, "clickhouse-essais : coupée au délai total (%.1f s, réponse de 7 s)" % duree)
    faux.mode = "ok"
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_inserted_total") == 1, 5),
            "clickhouse-essais : lot repris après le délai")
    ins = inserts_ch(faux)
    verifie(len(ins) == 2 and jeton_ch(ins[0]) == jeton_ch(ins[1]) and [e["seq"] for e in lignes_ch(faux)] == [1],
            "clickhouse-essais : même jeton après le délai, écrit une fois")

    faux.mode = "enorme"
    refus_ch(3)
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_abandoned_total") == 3, 10),
            "clickhouse-essais : lot de 3 abandonné")
    ins = inserts_ch(faux, "enorme")
    verifie(len(ins) == 2 and ins[0][2] == ins[1][2] and ins[0][2].count(b"\n") == 3 and
            jeton_ch(ins[0]) == jeton_ch(ins[1]) != "", "clickhouse-essais : deux essais du même lot, même jeton (%d)"
            % len(ins))
    m = metriques_ch()
    verifie(m.get("caster_clickhouse_dropped_total") == 3 and m.get("caster_clickhouse_queue_events") == 0,
            "clickhouse-essais : abandon compté dans les jetés (%s)" % m)
    verifie(attendre_journal(travail, "ClickHouse: batch of 3 event(s) dropped after 2 failed attempt(s)"),
            "clickhouse-essais : journal : lot abandonné")
    service_rapide_ch("(lot abandonné)")
    faux.mode = "ok"
    refus_ch(1)
    verifie(attendre_ch(lambda: [e["seq"] for e in lignes_ch(faux)] == [1, 5], 10),
            "clickhouse-essais : la suite est écrite (%s)" % [e["seq"] for e in lignes_ch(faux)])
    verifie(attendre_ch(lambda: metriques_ch().get("caster_clickhouse_inserted_total") == 2, 3),
            "clickhouse-essais : deux événements insérés")


def une_clickhouse(binaire, lanceur):
    faux = FauxClickHouse()
    # system.parts : trois jours anciens et aujourd'hui (UTC), 3,5 Mo en tout.
    faux.parts = ("20250101\t600000\n20250102\t600000\n20250103\t300000\n%s\t2000000\n"
                  % time.strftime("%Y%m%d", time.gmtime())).encode("ascii")
    try:
        executer(binaire, lanceur, "clickhouse",
                 [("caster.yaml", CONFIG_CH % faux.port), ("sourcetable.dat", SOURCETABLE),
                  ("source.auth", AUTH_CH), ("ch.mdp", MDP_CH + "\n")],
                 PORT + 3, lambda t, p: scenarios_clickhouse(t, p, faux), [MDP_CH, MDP_ADMIN_CH, "mdp-faux"])
    finally:
        faux.arreter()

    faux = FauxClickHouse()
    try:
        executer(binaire, lanceur, "clickhouse-essais",
                 [("caster.yaml", CONFIG_CH_ESSAIS % faux.port), ("sourcetable.dat", SOURCETABLE),
                  ("source.auth", AUTH_CH), ("ch.mdp", MDP_CH + "\n")],
                 PORT + 3, lambda t, p: scenarios_clickhouse_essais(t, p, faux), [MDP_CH, MDP_ADMIN_CH, "mdp-faux"])
    finally:
        faux.arreter()

    # Fichier du mot de passe illisible : ClickHouse éteint (ERR), le service tourne.
    faux = FauxClickHouse()

    def sans_mdp(travail, proc):
        verifie(attendre_journal(travail, "ClickHouse: password file refused (une seule ligne attendue), "
                                          "ClickHouse disabled"), "clickhouse : mot de passe refusé dit au journal")
        service_rapide_ch("(ClickHouse éteint)")
        time.sleep(0.5)
        verifie(faux.copie() == [], "clickhouse : rien envoyé sans mot de passe valable")
    try:
        executer(binaire, lanceur, "clickhouse-mdp",
                 [("caster.yaml", CONFIG_CH % faux.port), ("sourcetable.dat", SOURCETABLE),
                  ("source.auth", AUTH_CH), ("ch.mdp", MDP_CH + "\nsuite-secrete\n")],
                 PORT + 3, sans_mdp, [MDP_CH, "suite-secrete"])
    finally:
        faux.arreter()

    # Fichier du mot de passe absent : ClickHouse éteint ; le chemin (clé secrète) n'est pas recopié.
    faux = FauxClickHouse()

    def mdp_absent(travail, proc):
        verifie(attendre_journal(travail, "ClickHouse: password file refused (fichier absent, illisible ou trop "
                                          "gros), ClickHouse disabled"), "clickhouse : fichier absent dit au journal")
        service_rapide_ch("(fichier du mot de passe absent)")
        verifie(faux.copie() == [], "clickhouse : rien envoyé sans fichier du mot de passe")
    try:
        executer(binaire, lanceur, "clickhouse-mdp-absent",
                 [("caster.yaml", (CONFIG_CH % faux.port).replace("ch.mdp", "chemin-secret-7Rk2.mdp")),
                  ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH_CH)],
                 PORT + 3, mdp_absent, ["chemin-secret-7Rk2"])
    finally:
        faux.arreter()


def principal():
    global LENT
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        LENT = 8
    signal_au_demarrage(binaire, lanceur, 6 if lanceur else 21)
    check_interrompu(binaire, lanceur)
    demarrage_sans_marge(binaire, lanceur)
    executer(binaire, lanceur, "remplacement", [("caster.yaml", CONFIG_REMPLACEMENT % (PORT + 3, "")),
                                                 ("sourcetable.dat", SOURCETABLE)],
             PORT + 3, scenarios_remplacement, [], limite_fd=LIMITE_FD)
    executer(binaire, lanceur, "lentes", fichiers_lentes(), PORT + 3, scenarios_lentes, [])
    executer(binaire, lanceur, "cœur", [("caster.yaml", CONFIG), ("sourcetable.dat", SOURCETABLE),
                                         ("source.auth", AUTH), ("host.auth", ""), ("blocklist", BLOCKLIST)],
             PORT, scenarios, SECRETS)
    executer(binaire, lanceur, "adresses", FICHIERS_ADRESSES, PORT + 3, scenarios_adresses, [])
    executer(binaire, lanceur, "adresses-ffff", FICHIERS_ADRESSES_FFFF, PORT + 3, scenarios_adresses_ffff, [])
    executer(binaire, lanceur, "descripteurs", [("caster.yaml", CONFIG_DESCRIPTEURS), ("sourcetable.dat", SOURCETABLE)],
             PORT_DESCRIPTEURS, scenarios_descripteurs, [], limite_fd=LIMITE_FD)
    executer(binaire, lanceur, "descripteurs-auto", [("caster.yaml", CONFIG_AUTO), ("sourcetable.dat", SOURCETABLE),
                                                       ("source.auth", AUTH)],
             PORT_AUTO, scenarios_auto, [], limite_fd=LIMITE_FD)
    executer(binaire, lanceur, "inactif", fichiers_inactif(), PORT + 3, scenarios_inactif, [])
    executer(binaire, lanceur, "filtre", [("caster.yaml", config_filtre(FILTRE_NEAR4)),
                                           ("sourcetable.dat", SOURCETABLE_FILTRE), ("source.auth", AUTH)],
             PORT + 3, scenarios_filtre, [])
    executer(binaire, lanceur, "vidage", [("caster.yaml", CONFIG_VIDAGE), ("sourcetable.dat", SOURCETABLE),
                                           ("source.auth", AUTH), ("rover.auth", COMPTES)],
             PORT_VIDAGE, scenarios_vidage, [])
    executer(binaire, lanceur, "refus-journal", [("caster.yaml", CONFIG_REFUS_JOURNAL),
                                                  ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH)],
             PORT + 3, scenarios_refus_journal, [])
    executer(binaire, lanceur, "near-journal", [("caster.yaml", CONFIG_NEAR_JOURNAL), ("sourcetable.dat", SOURCETABLE),
                                                 ("source.auth", AUTH)],
             PORT + 3, scenarios_near_journal, [])
    executer(binaire, lanceur, "ppp-rtk", [("caster.yaml", config_ppp_rtk(["PPP1"])),
                                            ("sourcetable.dat", SOURCETABLE_PPP), ("source.auth", AUTH_PPP)],
             PORT + 3, scenarios_ppp_rtk, [])
    executer(binaire, lanceur, "flux-brut", [("caster.yaml", config_flux_brut(["BRUT"])),
                                              ("sourcetable.dat", SOURCETABLE_BRUT), ("source.auth", AUTH_BRUT)],
             PORT + 3, scenarios_flux_brut, [])
    executer(binaire, lanceur, "vbs", [("caster.yaml", CONFIG_VBS), ("sourcetable.dat", SOURCETABLE),
                                        ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs, [])
    executer(binaire, lanceur, "vbs-arrêt", [("caster.yaml", CONFIG_VBS), ("sourcetable.dat", SOURCETABLE),
                                             ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs_arret, [])
    for k in GARDE_VBS:
        k.close()
    executer(binaire, lanceur, "vbs-cas", [("caster.yaml", CONFIG_VBS_LONG), ("sourcetable.dat", SOURCETABLE),
                                            ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs_cas, [])
    executer(binaire, lanceur, "vbs-plafond", [("caster.yaml", CONFIG_VBS_PLAFOND), ("sourcetable.dat", SOURCETABLE),
                                                ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs_plafond, [])
    executer(binaire, lanceur, "vbs-1024", [("caster.yaml", CONFIG_VBS_LONG), ("sourcetable.dat", SOURCETABLE),
                                             ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs_1024, [])
    executer(binaire, lanceur, "vbs-reessai", [("caster.yaml", CONFIG_VBS_REESSAI), ("sourcetable.dat", SOURCETABLE),
                                                ("source.auth", AUTH)],
             PORT_VBS, scenarios_vbs_reessai, [])
    une_vbs_noms(binaire, lanceur)
    une_vbs_minuterie(binaire, lanceur)
    executer(binaire, lanceur, "ouvertes-avant", [("caster.yaml", CONFIG_OUVERTES), ("sourcetable.dat", SOURCETABLE),
                                                   ("source.auth", AUTH), ("rover.auth", COMPTES)],
             PORT + 3, scenarios_ouvertes_avant, SECRETS_ACCES + ["mdp-essai-deux", "mdp-faux-source"])
    une_historique(binaire, lanceur)
    une_clickhouse(binaire, lanceur)
    executer(binaire, lanceur, "accès", [("caster.yaml", config_acces("")), ("sourcetable.dat", SOURCETABLE_ACCES),
                                          ("source.auth", AUTH), ("rover.auth", COMPTES)],
             PORT_ACCES, scenarios_acces, SECRETS_ACCES, apres=apres_acces)
    executer(binaire, lanceur, "api-json", fichiers_api(), PORT_API, scenarios_api, SECRETS_API)
    executer(binaire, lanceur, "api-json-entête", fichiers_api("admin_header_auth: true\nadmin_url_credentials: false\n"),
             PORT_API, scenarios_api_entete, SECRETS_API)
    executer(binaire, lanceur, "api-json-ban", fichiers_api(ban="ban_failures: 2\n"), PORT_API, scenarios_api_ban,
             SECRETS_API)
    une_rotation(binaire, lanceur)
    une_tls(binaire, lanceur)
    print("service : %d vérification(s), %d échec(s)" % (nb, len(echecs)))
    sys.exit(1 if echecs else 0)


def une_historique(binaire, lanceur):
    """Instance « historique-gelf » : récepteur GELF sur 127.0.0.1 (port libre), vieux fichiers."""
    import datetime
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    j = datetime.date.today()
    fichiers = [("caster.yaml", CONFIG_HISTORIQUE % (PORT + 3, udp.getsockname()[1])),
                ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH),
                ("connexions.%s.csv" % (j - datetime.timedelta(100)), "vieux\n"),
                # Borne (décision du 05/12/2026 : aucune ligne au-delà de 90 jours) : avec 90, le
                # dernier jour gardé par l'âge est aujourd'hui moins 88 ; moins 89 et moins 90
                # (gardé avant cette décision) sont effacés.
                ("connexions.%s.csv" % (j - datetime.timedelta(90)), "ancienne limite\n"),
                ("connexions.%s.csv" % (j - datetime.timedelta(89)), "premier jour effacé\n"),
                ("connexions.%s.csv" % (j - datetime.timedelta(88)), "dernier jour gardé\n"),
                # Plafond de 1 Mio dépassé : les plus vieux partent d'abord (moins 88, puis gros).
                ("connexions.%s.csv" % (j - datetime.timedelta(60)), "g" * (1 << 20)),
                # Fichier d'hier : l'horloge est crue (garde contre un saut d'horloge en avant).
                ("connexions.%s.csv" % (j - datetime.timedelta(1)), "hier\n")]
    try:
        executer(binaire, lanceur, "historique-gelf", fichiers, PORT + 3,
                 lambda travail, proc: scenarios_historique(travail, proc, udp), ["mdp-essai-un", "mdp-essai-deux"])
    finally:
        udp.close()


def memoire(pid, motifs):
    """Motifs trouvés dans la mémoire inscriptible du processus (tas, piles, zones anonymes).
    Rend None si /proc/PID/mem n'est pas lisible (essai alors sauté)."""
    trouves = set()
    try:
        cartes = open("/proc/%d/maps" % pid).read().splitlines()
        mem = open("/proc/%d/mem" % pid, "rb", 0)
    except OSError:
        return None
    with mem:
        for ligne in cartes:
            champs = ligne.split()
            debut, fin = (int(x, 16) for x in champs[0].split("-"))
            chemin = champs[5] if len(champs) > 5 else ""
            if "rw" not in champs[1] or fin - debut > (256 << 20) or (chemin and not chemin.startswith("[")):
                continue
            try:
                mem.seek(debut)
                bloc = mem.read(fin - debut)
            except (OSError, ValueError, OverflowError):
                continue
            for m in motifs:
                if m.encode() in bloc:
                    trouves.add(m)
    return trouves


# Fichiers posés par l'essai au lancement, par dossier de travail (clé : chemin réel du dossier ;
# valeur : noms relatifs au dossier, normalisés). Rempli par lancer(), plus haut dans ce fichier,
# et remplacé à chaque nouveau lancement dans le même dossier : seuls les fichiers du dernier
# lancement comptent. Lu par lire_journal() : un « nom.AAAA-MM-JJ » qui en fait partie n'est pas
# un journal tourné par le caster de cette instance.
FICHIERS_POSES = {}
JOUR_TOURNE = re.compile(r"\d{4}-\d{2}-\d{2}")


def lire_journal(travail, nom, mode, tournes):
    """Contenu du journal `nom` dans l'ordre d'écriture : les fichiers que le caster a fait
    tourner à minuit (« nom.AAAA-MM-JJ », hors fichiers posés par l'essai), du plus vieux jour au
    plus récent, puis le fichier courant ; le fichier courant seul si `tournes` est faux. Une
    rotation pendant la lecture (liste des fichiers tournés changée) fait relire le tout : une
    ligne n'est ni perdue ni lue deux fois (échec en CI : essai passé à minuit, ligne cherchée
    dans le fichier de la veille)."""
    dossier, base = os.path.split(os.path.join(travail, nom))
    poses = FICHIERS_POSES.get(os.path.realpath(travail), set())

    def liste():
        if not tournes or not os.path.isdir(dossier):
            return []
        return sorted(n for n in os.listdir(dossier)
                      if n.startswith(base + ".") and JOUR_TOURNE.fullmatch(n[len(base) + 1:])
                      and os.path.relpath(os.path.join(dossier, n), travail) not in poses)

    vide = "" if mode == "r" else b""
    for _ in range(10):
        avant = liste()
        morceaux = []
        for n in avant + [base]:
            p = os.path.join(dossier, n)
            try:
                with open(p, mode, **({"errors": "replace"} if mode == "r" else {})) as f:
                    morceaux.append(f.read())
            except FileNotFoundError:
                pass
        if liste() == avant:
            break
    return vide.join(morceaux)


def journal(travail, nom="caster.log", tournes=True):
    return lire_journal(travail, nom, "r", tournes)


def journal_octets(travail, nom="caster.log"):
    """Même contenu que journal(), en octets : sa longueur ne fait que croître, rotation comprise
    (les essais lisent la suite à partir d'une longueur notée avant)."""
    return lire_journal(travail, nom, "rb", True)


def attendre_journal(travail, motif, delai=5, nom="caster.log"):
    fin = time.monotonic() + delai * LENT
    while time.monotonic() < fin:
        if motif in journal(travail, nom):
            return True
        time.sleep(0.1)
    return False


def scenarios(travail, proc):
    # Sourcetable : NTRIP 1, NTRIP 2, HTTP ; seule la base virtuelle sans source.
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    verifie(tete(d) == "SOURCETABLE 200 OK" and e == "EOF", "sourcetable NTRIP 1")
    verifie(b"Content-Type: text/plain\r\n" in d and corps_conforme(d), "sourcetable NTRIP 1 : en-têtes")
    verifie(b"STR;NEAR;" in d and b"STR;BASE1;" not in d and d.endswith(b"ENDSOURCETABLE\r\n"),
            "sourcetable : virtuelle seule")
    d, e = requete("GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type: gnss/sourcetable\r\n" in d, "sourcetable NTRIP 2")
    d, e = requete("GET / HTTP/1.1\r\nUser-Agent: curl/8\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type: text/plain\r\n" in d, "sourcetable HTTP")
    verifie(b"Server: NTRIP rtk-community-caster/0.1.0\r\n" in d and b"Ntrip-Version: Ntrip/2.0\r\n" in d,
            "en-têtes communs")

    # Erreurs.
    for req, code in [("\r\n\r\n", "400 Bad Request"), ("GET\r\n\r\n", "400 Bad Request"),
                      ("BREW /pot HTTP/1.1\r\n\r\n", "501 Not Implemented"),
                      ("GET / HTTP/1.1\r\nX: " + "a" * 600 + "\r\n\r\n", "431 Request Header Fields Too Large"),
                      ("GET / HTTP/1.1\r\n" + "X: y\r\n" * 101 + "\r\n", "431 Request Header Fields Too Large"),
                      ("GET / HTTP/1.1\r\nContent-Length: 201\r\n\r\n", "413 Content Too Large"),
                      ("GET /INCONNU HTTP/1.1\r\n\r\n", "404 Not Found"),
                      ("GET / HTTP/1.1\r\nEn-tete sans deux-points\r\n\r\n", "400 Bad Request"),
                      ("X" * 600, "400 Bad Request")]:
        d, e = requete(req)
        verifie(tete(d) == "HTTP/1.1 " + code and e == "EOF", "%r -> %s (obtenu %r)" % (req[:30], code, tete(d)))
    d, e = requete("GET / HTTP/1.1\r\n" + "X: y\r\n" * 100 + "\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "100 en-têtes admis")
    d, e = requete("GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    verifie(tete(d) == "SOURCETABLE 200 OK", "point de montage inconnu en NTRIP 1 : sourcetable")

    # Pas de relais ouvert : CONNECT et URL absolues refusés, aucune connexion sortante.
    piege = socket.socket()
    piege.bind(("127.0.0.1", 0))
    piege.listen(4)
    cible = "127.0.0.1:%d" % piege.getsockname()[1]
    for req, code in [("CONNECT %s HTTP/1.1\r\nHost: %s\r\n\r\n" % (cible, cible), "501 Not Implemented"),
                      ("GET http://%s/ HTTP/1.1\r\nHost: %s\r\n\r\n" % (cible, cible), "400 Bad Request"),
                      ("POST http://%s/BASE1 HTTP/1.1\r\n\r\n" % cible, "400 Bad Request"),
                      ("GET / HTTP/1.1\r\nHost: %s\r\n\r\n" % cible, "200 OK")]:
        d, e = requete(req)
        verifie(tete(d) == "HTTP/1.1 " + code, "pas de relais : %r -> %s" % (req[:28], code))
    r, _, _ = select.select([piege], [], [], 0.5)
    verifie(not r, "pas de relais : aucune connexion sortante du caster")
    piege.close()

    # Sources refusées.
    d, e = requete("SOURCE mdp-faux /BASE1\r\n\r\n")
    verifie(d == b"ERROR - Bad Password\r\n" and e == "EOF", "SOURCE mauvais mot de passe")
    d, e = requete("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base2", "mdp-faux"))
    verifie(tete(d) == "HTTP/1.1 401 Unauthorized", "POST mauvais mot de passe")

    # Source NTRIP 1 et rover NTRIP 2 : relais octet pour octet.
    s1 = cnx()
    s1.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, e = lire(s1, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "SOURCE acceptée")
    d, e = requete("SOURCE mdp-essai-un /BASE1\r\n\r\n")
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n", "deuxième SOURCE sur BASE1")
    d, e = requete("POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base1", "mdp-essai-un"))
    verifie(tete(d) == "HTTP/1.1 409 Conflict", "POST sur BASE1 vivante")
    r1 = cnx()
    r1.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, e = lire(r1, 2, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type: gnss/data\r\n" in d, "rover NTRIP 2 accepté")
    time.sleep(0.2)
    flux = b"texte\r\n" + b"".join(trame(1077, 100, k) for k in range(10))
    s1.sendall(flux)
    d, e = lire(r1, 3, n=len(flux))
    verifie(d == flux, "relais SOURCE -> rover (%d octets sur %d)" % (len(d), len(flux)))
    # Tout type de message RTCM est relayé tel quel, octet pour octet (flux SSR à venir) : SSR
    # 1057-1068 et 1240-1270, IGS SSR 4076, propriétaire 4095, et des numéros que le découpeur ne
    # connaît pas (0, 2047, 3999). Longueurs variées, jusqu'à 1 023 octets de charge utile.
    types = list(range(1057, 1069)) + list(range(1240, 1271)) + [4076, 4095, 0, 2047, 3999]
    ssr = b"".join(trame(t, (2 + 37 * k) % 1022 + 2, k % 16) for k, t in enumerate(types)) + trame(4076, 1023, 9)
    for k in range(0, len(ssr), 1500):  # envois coupés au milieu des trames
        s1.sendall(ssr[k:k + 1500])
        time.sleep(0.005)
    d, e = lire(r1, 5, n=len(ssr))
    verifie(d == ssr, "relais tel quel des types SSR, 4076, 4095 et inconnus (%d octets sur %d)" % (len(d), len(ssr)))

    # Flux opaque façon SSR-X (pas du RTCM : « SX » 0x10, longueur, blocs, CRC-32), avec beaucoup
    # d'octets 0xD3 au hasard. (1) Octets reçus tels quels, dans l'ordre ; (2) comportement actuel
    # du découpeur, celui de l'actuel (banc 08) : un 0xD3 commence une « trame » de 6 à 1 029
    # octets, retenue jusqu'à sa fin ; un faux 0xD3 en fin d'envoi retient donc au plus 1 029
    # octets jusqu'à l'envoi suivant ; (3) un rover qui arrive en cours de flux reçoit une suite
    # contiguë de ce que la source envoie après son arrivée.
    import random
    hasard = random.Random(7)

    def ssrx(n):
        corps = bytes(hasard.choice([0xD3, hasard.randrange(256)]) for _ in range(n - 7))
        return b"SX\x10" + n.to_bytes(4, "little") + corps
    vidage = b"\x00" * 1100  # sans 0xD3 : termine toute trame commencée
    opaque = b"".join(ssrx(3342) for _ in range(6)) + vidage
    for k in range(0, len(opaque), 3342):
        s1.sendall(opaque[k:k + 3342])
        time.sleep(0.01)
    d, e = lire(r1, 5, n=len(opaque))
    verifie(d == opaque, "flux opaque (SSR-X) relayé tel quel, dans l'ordre (%d octets sur %d)" % (len(d), len(opaque)))
    avant_d3 = bytes(hasard.randrange(256) for _ in range(200)).replace(b"\xd3", b"\x00")
    bloc = avant_d3 + b"\xd3\x03\xff" + b"\x01" * 20  # faux en-tête : « trame » de 1 029 octets
    s1.sendall(bloc)
    # Attentes en temps réel (pas × LENT) : la source se tait pendant ce temps, et son délai de
    # lecture (4 s) la fermerait.
    d, e = lire(r1, 2.5 / LENT, n=len(avant_d3))
    d += lire(r1, 0.5 / LENT)[0]
    verifie(d == avant_d3, "faux 0xD3 en fin d'envoi : octets d'avant relayés aussitôt, %d retenus (au plus 1 029)"
            % (len(bloc) - len(d)))
    s1.sendall(vidage)
    d2, e = lire(r1, 3, n=len(bloc) - len(d) + len(vidage))
    verifie(d + d2 == bloc + vidage, "faux 0xD3 : octets retenus rendus, intacts, à l'envoi suivant")
    tard = cnx()
    tard.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    lire(tard, 2, jusqua=b"\r\n\r\n")
    time.sleep(0.2 * LENT)
    suite = ssrx(3342) + vidage
    s1.sendall(suite)
    d, e = lire(tard, 3, n=len(suite))
    lire(r1, 3, n=len(suite))
    verifie(len(d) > 0 and d in suite, "rover tardif : une suite contiguë du flux (%d octets)" % len(d))
    tard.close()
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    verifie(b"STR;BASE1;" in d and corps_conforme(d), "sourcetable : base vivante listée")

    # Source NTRIP 2 chunked et rover NTRIP 1.
    s2 = cnx()
    s2.sendall(("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\nTransfer-Encoding: chunked\r\n\r\n"
                % b64("base2", "mdp-essai-deux")).encode())
    d, e = lire(s2, 2, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type" not in d, "POST chunked accepté")
    r2 = cnx()
    r2.sendall(b"GET /BASE2 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    d, e = lire(r2, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "rover NTRIP 1 accepté")
    time.sleep(0.2)
    t = trame(1005, 19, 1)
    s2.sendall(b"%x\r\n" % len(t) + t + b"\r\n")
    d, e = lire(r2, 3, n=len(t))
    verifie(d == t, "relais chunked décodé")
    s2.sendall(b"0\r\n\r\n")
    d, e = lire(r2, 3)
    verifie(e == "EOF", "fin chunked : rover fermé")
    d, e = lire(s2, 3)
    verifie(e == "EOF", "fin chunked : source fermée")

    # Rover lent : ne lit rien ; coupé quand sa file dépasse backlog_evbuffer (mémoire bornée).
    lent = cnx()
    lent.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    lent.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    time.sleep(0.3 * LENT)
    gros = trame(1077, 1000, 3)
    coupe = False
    for k in range(2000):
        s1.sendall(gros)
        lire(r1, 0.001)  # r1 lit (il reste servi)
        if k % 50 == 0 and attendre_journal(travail, "dropping due to backlog", 0.01):
            coupe = True
            break
    verifie(coupe or attendre_journal(travail, "dropping due to backlog"), "rover lent coupé (file bornée)")
    verifie(attendre_journal(travail, "backlogged clients dropped from BASE1"), "journal : rovers lents coupés")
    lent.close()

    # Quota : 127.0.0.9 bloquée, fermée sans un octet ; et via X-Forwarded-For d'un mandataire.
    d, e = requete("GET / HTTP/1.0\r\n\r\n", src="127.0.0.9")
    verifie(d == b"" and e == "EOF", "quota 0 : fermée sans réponse")
    d, e = requete("GET / HTTP/1.1\r\nX-Forwarded-For: 10.0.0.1, 127.0.0.9\r\n\r\n")
    verifie(d == b"" and e == "EOF", "quota 0 via X-Forwarded-For")
    # Ligne PROXY v1.
    d, e = requete("PROXY TCP4 192.0.2.10 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=PORT + 1)
    verifie(tete(d) == "HTTP/1.1 200 OK", "ligne PROXY acceptée")
    d, e = requete("GET / HTTP/1.0\r\n\r\n", port=PORT + 1)
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "ligne PROXY absente : 400")
    verifie(attendre_journal(travail, "192.0.2.10:0 ", nom="access.log"), "adresse annoncée par PROXY dans les journaux")

    # Mandataires : une ligne PROXY ou un X-Forwarded-For d'un pair hors trusted_http_proxy.
    d, e = requete("PROXY TCP4 192.0.2.11 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=PORT + 1,
                   src="127.0.0.2")
    verifie(d == b"" and e == "EOF", "ligne PROXY d'un pair non fiable : fermée sans réponse")
    verifie(attendre_journal(travail, "PROXY line from a peer outside trusted_http_proxy"),
            "journal : ligne PROXY d'un pair non fiable")
    d, e = requete("GET / HTTP/1.1\r\nX-Forwarded-For: 127.0.0.9\r\n\r\n", src="127.0.0.2")
    verifie(tete(d) == "HTTP/1.1 200 OK", "X-Forwarded-For d'un pair non fiable : ignoré")
    # Plusieurs X-Forwarded-For : le DERNIER est cru (décision du propriétaire du 02/12/2026). Un
    # frontal qui ajoute son en-tête (HAProxy « option forwardfor ») le met après celui que le
    # client a pu écrire lui-même : croire le premier laissait le client choisir son adresse.
    d, e = requete("GET / HTTP/1.1\r\nX-Forwarded-For: 10.0.0.1\r\nX-Forwarded-For: 127.0.0.9\r\n\r\n")
    verifie(d == b"" and e == "EOF", "deux X-Forwarded-For : le dernier (bloqué) est cru, fermée sans réponse")
    d, e = requete("GET / HTTP/1.1\r\nX-Forwarded-For: 127.0.0.9\r\nX-Forwarded-For: 10.0.0.2\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "deux X-Forwarded-For : un premier forgé (bloqué) n'est pas cru")
    verifie(attendre_journal(travail, "10.0.0.2:0 ", nom="access.log"), "dernier X-Forwarded-For appliqué")
    # Relecture de la PR 37, renforcée le 03/12/2026 : chaque requête est suivie par son port
    # source dans ce qui s'ajoute aux journaux pendant qu'elle est servie (une ligne déjà écrite
    # plus haut ne compte plus, et l'absence d'une adresse ne suffit plus : on regarde ce qui est
    # écrit, et avec quelle adresse).
    def suivie(texte, src=None):
        """(réponse, port source, ajout au journal général, ajout au journal d'accès)."""
        avant_g = len(journal_octets(travail))
        avant_a = len(journal_octets(travail, "access.log"))
        s = cnx(PORT, src)
        port = s.getsockname()[1]
        s.sendall(texte.encode("latin-1"))
        d, _ = lire(s)
        s.close()
        time.sleep(0.2 * LENT)
        return (d, port, journal_octets(travail)[avant_g:].decode(errors="replace"),
                journal_octets(travail, "access.log")[avant_a:].decode(errors="replace"))

    # Un en-tête valide puis un illisible : 400, sans AUCUNE ligne au journal d'accès (un en-tête
    # refusé : journaux.md § 2), ni sous l'adresse annoncée ni sous celle du mandataire.
    d, port, g, a = suivie("GET / HTTP/1.1\r\nX-Forwarded-For: 10.0.0.3\r\nX-Forwarded-For: pas-une-adresse\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "X-Forwarded-For valide puis illisible : 400 (reçu %r)" % d[:30])
    verifie(a == "", "X-Forwarded-For valide puis illisible : aucune ligne au journal d'accès (%r)" % a)
    verifie("10.0.0.3" not in g, "X-Forwarded-For valide puis illisible : le premier n'est pas appliqué (%r)" % g)
    # Un illisible puis un valide : 400 aussi (refusé dès qu'il est lu, le suivant n'y change rien).
    d, port, g, a = suivie("GET / HTTP/1.1\r\nX-Forwarded-For: pas-une-adresse\r\nX-Forwarded-For: 10.0.0.6\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "X-Forwarded-For illisible puis valide : 400 (reçu %r)" % d[:30])
    verifie(a == "" and "10.0.0.6" not in g,
            "X-Forwarded-For illisible puis valide : aucune ligne au journal d'accès (%r)" % a)
    # Deux en-têtes d'un pair hors trusted_http_proxy : ignorés tous les deux, même un illisible ;
    # la ligne d'accès de la requête porte l'adresse et le port du pair.
    for xff, quoi in (("127.0.0.9\r\nX-Forwarded-For: 10.0.0.4", "deux X-Forwarded-For"),
                      ("10.0.0.7\r\nX-Forwarded-For: pas-une-adresse", "X-Forwarded-For valide puis illisible")):
        d, port, g, a = suivie("GET / HTTP/1.1\r\nX-Forwarded-For: %s\r\n\r\n" % xff, src="127.0.0.2")
        verifie(tete(d) == "HTTP/1.1 200 OK", "pair non fiable, %s : ignorés, servie (reçu %r)" % (quoi, d[:30]))
        verifie(re.fullmatch(r"[-0-9]{10} [0-9:.]{12} 127\.0\.0\.2:%d \d+ GET / HTTP/1\.1\n" % port, a) is not None,
                "pair non fiable, %s : une ligne d'accès, à l'adresse du pair (%r)" % (quoi, a))
    # Une ligne écrite pendant les en-têtes porte l'adresse du pair (le mandataire) : l'adresse
    # annoncée n'est appliquée qu'à la fin des en-têtes (ntrip.md § 8). Cherchée dans ce que CETTE
    # connexion (son port) ajoute au journal : la même ligne existe plus haut.
    d, port, g, a = suivie("POST /BASE1 HTTP/1.1\r\nX-Forwarded-For: 10.0.0.5\r\nContent-Length: 201\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 413 Content Too Large", "X-Forwarded-For puis Content-Length trop grand : 413 (reçu %r)"
            % d[:40])
    verifie(re.search(r"[-0-9]{10} [0-9:.]{12} 127\.0\.0\.1:%d \d+ Content-Length 201: exceeds max configured value"
                      % port, g) is not None and "10.0.0.5" not in g,
            "ligne écrite pendant les en-têtes : adresse et port du mandataire, pas l'adresse annoncée (%r)" % g)
    verifie(a == "", "413 après X-Forwarded-For : aucune ligne au journal d'accès (%r)" % a)

    # Point de montage d'une source : son entrée propre décide ; hors sourcetable, seul le joker
    # l'admet (auth.md § 3.1).
    d, e = requete("SOURCE mdp-essai-nostr /NOSTR\r\n\r\n")
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n", "SOURCE avec entrée propre hors sourcetable")
    d, e = requete("POST /NOSTR HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("nostr", "mdp-essai-nostr"))
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "POST avec entrée propre hors sourcetable : 404")
    j = cnx()
    j.sendall(b"SOURCE mdp-essai-joker /JOK1\r\n\r\n")
    d, e = lire(j, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "SOURCE acceptée par le joker")
    j.close()
    # Noms admis par le joker (décision du propriétaire du 03/12/2026) : 3 à 5 caractères, lettres
    # majuscules et chiffres seulement ; tout autre nom est refusé (404, ou « ERROR - Mount Point
    # Taken or Invalid » en NTRIP 1).
    for nom, admis in (("ABC", True), ("AB12", True), ("ABC45", True), ("abc1", False), ("AB", False),
                       ("ABCDE6", False), ("A@BC", False), ("A:BC", False), ("AB@CD", False), ("AB:CD", False), ("A-BC", False), ("JoK1", False),
                       ("AB%40", False)):
        j = cnx()
        j.sendall(("POST /%s HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n"
                   % (nom, b64("joker", "mdp-essai-joker"))).encode())
        d, e = lire(j, 2, jusqua=b"\r\n\r\n")
        j.close()
        attendu = "HTTP/1.1 200 OK" if admis else "HTTP/1.1 404 Not Found"
        verifie(tete(d) == attendu, "POST, joker, nom « %s » : %s (reçu %r)" % (nom, attendu, d[:40]))
    for nom in ("XY", "abc", "ABCDEF"):
        j = cnx()
        j.sendall(("SOURCE mdp-essai-joker /%s\r\n\r\n" % nom).encode())
        d, e = lire(j, 2, jusqua=b"\r\n\r\n")
        j.close()
        verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n",
                "SOURCE, joker, nom « %s » hors règle : refusée (reçu %r)" % (nom, d[:40]))
    j = cnx()
    j.sendall(b"SOURCE mdp-essai-joker /XY9\r\n\r\n")
    d, e = lire(j, 2, jusqua=b"\r\n\r\n")
    j.close()
    verifie(d == b"ICY 200 OK\r\n\r\n", "SOURCE, joker, nom de 3 caractères : acceptée")
    # Un nom qui porte des identifiants (« nom:motdepasse@hôte », ou coupé au « ? » d'un mot de
    # passe : « nom:motde ») n'est pas admis par le joker : sinon une base vivante portait ce nom,
    # écrit au journal, publié dans les événements, connu du caster (suite du masquage, 03/12/2026).
    for chemin, texte in (("/X%s@caster.invalid/JX" % S_JOK1, "« @ » seul"),
                          ("/nom:%s?suite@caster.invalid/JX" % S_JOK2, "« : » coupé au « ? »")):
        j = cnx()
        j.sendall(("POST %s HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n"
                   % (chemin, b64("joker", "mdp-essai-joker"))).encode())
        d, e = lire(j, 2, jusqua=b"\r\n\r\n")
        j.close()
        verifie(tete(d) == "HTTP/1.1 404 Not Found", "POST, joker, nom avec identifiants (%s) : 404 (reçu %r)"
                % (texte, d[:40]))

    # Mot de passe NTRIP 1 jamais dans le journal d'accès, même si la méthode est mal écrite.
    d, e = requete("Source %s /BASE1\r\n\r\n" % S_CASSE)
    verifie(tete(d) == "HTTP/1.1 501 Not Implemented", "« Source » : 501")
    # « SOURCE » mal écrit en deux mots (protocole HTTP/0.9 implicite) : 2ᵉ mot masqué aussi.
    d, e = requete("SORUCE %s\r\n\r\n" % S_DEUX)
    verifie(tete(d) == "HTTP/1.1 501 Not Implemented", "« SORUCE mdp » : 501")
    d, e = requete("SOURCE %s /BASE2\r\n\r\n" % S_SOURCE)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE au mot de passe sentinelle refusée")
    d, e = requete("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base2", S_POST))
    verifie(tete(d) == "HTTP/1.1 401 Unauthorized", "POST au mot de passe sentinelle refusé")
    d, e = requete("GET /INCONNU HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("rover", S_ROVER))
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "rover avec Authorization sentinelle")
    d, e = requete("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\nAuthorization: Basic %s\r\n\r\n"
                   % (b64("base2", S_DOUBLE), b64("base2", "mdp-faux")))
    verifie(tete(d) == "HTTP/1.1 401 Unauthorized", "POST, Authorization sentinelle remplacé par un second")
    d, e = requete("GET / HTTP/1.1\r\nEn-tete sans deux-points\r\nAuthorization: Basic %s\r\n\r\n"
                   % b64("rover", S_NONLU))
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "requête refusée avant un Authorization sentinelle")
    d, e = requete(("BREW /pot HTTP/1.1\r\n\r\n" + "x" * 60000 + S_JETE + "\r\n").encode())
    verifie(tete(d) == "HTTP/1.1 501 Not Implemented", "requête suivie d'octets jetés après la réponse")
    # Mots à l'envers (« SOURCE /MOUNT motdepasse ») : le mot de passe est le 3ᵉ mot, masqué aussi.
    d, e = requete("SOURCE /BASE1 %s\r\n\r\n" % S_INVERSE)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE aux mots inversés : refusée")
    d, e = requete("Source /BASE1 %s\r\n\r\n" % S_INVERSE2)
    verifie(tete(d) == "HTTP/1.1 501 Not Implemented", "« Source » aux mots inversés : 501")
    verifie(attendre_journal(travail, "SOURCE *** ***", nom="access.log") and
            attendre_journal(travail, "Source *** ***", nom="access.log"),
            "journal d'accès : mots inversés, 3ᵉ mot masqué (« SOURCE *** *** »)")
    acces = journal(travail, "access.log")
    verifie(S_INVERSE not in acces and S_INVERSE2 not in acces, "journal d'accès : mot de passe en 3ᵉ mot jamais écrit")
    verifie("SOURCE *** /BASE2" in acces and "SOURCE *** /JOK1" in acces,
            "journal d'accès : le point de montage d'une ligne à l'endroit reste écrit")
    # Limite connue, du côté sûr : ligne à l'endroit, mot de passe qui commence par « / » et point
    # de montage écrit sans « / » : prise pour une ligne à l'envers, les deux mots sont masqués.
    d, e = requete("SOURCE %s BASE1\r\n\r\n" % S_INVERSE3)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE, mot de passe en « / » et point de montage sans « / » : refusée")
    time.sleep(0.2 * LENT)
    acces = journal(travail, "access.log")
    verifie(acces.count("SOURCE *** ***") == 2 and S_INVERSE3 not in acces,
            "journal d'accès : mot de passe en « / » : les deux mots masqués (%d ligne(s))"
            % acces.count("SOURCE *** ***"))
    # Identifiants dans le chemin (URL complète, ou adresse collée dans le champ du point de
    # montage) : masqués au journal d'accès.
    d, e = requete("GET http://alice:%s@127.0.0.1:2101/BASE1 HTTP/1.1\r\n\r\n" % S_URI)
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "URL absolue avec identifiants : 400")
    d, e = requete("GET /alice:%s@caster.invalid:2101/BASE1 HTTP/1.1\r\n\r\n" % S_URI2)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "adresse complète à la place du point de montage : 404")
    verifie(attendre_journal(travail, "GET http://***@127.0.0.1:2101/BASE1 HTTP/1.1", nom="access.log") and
            attendre_journal(travail, "GET /***@caster.invalid:2101/BASE1 HTTP/1.1", nom="access.log"),
            "journal d'accès : identifiants d'une URL masqués (« ***@hôte »)")
    # « :// » dans le mot de passe (relecture de la PR 31) : seul un vrai « schéma:// » en tête est
    # gardé ; avant, tout ce qui précédait le premier « :// » restait écrit (début du mot de passe).
    d, e = requete("GET /alice:%s://suite@caster.invalid/BASE1 HTTP/1.1\r\n\r\n" % S_SCHEMA)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "« :// » dans le mot de passe d'un chemin : 404")
    d, e = requete("GET http://alice:%s://suite@caster.invalid/BASE1 HTTP/1.1\r\n\r\n" % S_SCHEMA2)
    verifie(tete(d) == "HTTP/1.1 400 Bad Request", "URL absolue, « :// » dans le mot de passe : 400")
    # « ? » dans le mot de passe (relecture de la PR 42) : le « @ » était cherché avant le premier
    # « ? » seulement ; le début du mot de passe restait écrit (« GET /alice:motde »).
    d, e = requete("GET /alice:%s?suite@caster.invalid/BASE1 HTTP/1.1\r\n\r\n" % S_REQ)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "« ? » dans le mot de passe d'un chemin : 404")
    # Mot de passe en 3ᵉ mot écrit « /motdepasse », ou sans aucun « / » : masqué quand ce n'est pas
    # un point de montage connu ; « SOURCE motdepasse BASE1 » (connu, sans « / ») reste lisible.
    d, e = requete("SOURCE /BASE1 /%s\r\n\r\n" % S_BARRES)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE /BASE1 /motdepasse : refusée")
    d, e = requete("SOURCE BASE1 %s\r\n\r\n" % S_SANS)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE BASE1 motdepasse : refusée")
    d, e = requete("SOURCE mdp-faux BASE2\r\n\r\n")
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE motdepasse BASE2 (sans « / ») : refusée")
    # Point de montage connu sans « / » puis mot de passe en « / » (« SOURCE BASE1 /motdepasse ») ;
    # identifiants collés dans le 3ᵉ mot (« SOURCE mdp /alice:motdepasse@hôte/BASE1 ») : masqués
    # (suite du masquage, 03/12/2026).
    d, e = requete("SOURCE BASE1 /%s\r\n\r\n" % S_INV4)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE BASE1 /motdepasse : refusée")
    d, e = requete("SOURCE mdp-faux /alice:%s@caster.invalid/BASE1\r\n\r\n" % S_SRC_AT)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE, identifiants dans le 3ᵉ mot : refusée")
    # Relecture de la PR 48 : un 3ᵉ mot en « HTTP/ » ne protège plus des identifiants ; et un 2ᵉ mot
    # égal à un point de montage connu (« BASE1 », qui peut être le mot de passe du joker) suivi
    # d'un nom que le joker admet (« /JX1 ») n'est pas pris pour des mots à l'envers : écrit.
    d, e = requete("SOURCE mdp-faux HTTP/alice:%s@caster.invalid/BASE1\r\n\r\n" % S_HTTP)
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE, 3ᵉ mot « HTTP/ » avec identifiants : refusée")
    d, e = requete("SOURCE BASE1 /JX1\r\n\r\n")
    verifie(d == b"ERROR - Bad Password\r\n", "SOURCE BASE1 /JX1 : refusée (mot de passe faux ici)")
    verifie(attendre_journal(travail, "SOURCE *** /JX1", nom="access.log"),
            "journal d'accès : « SOURCE BASE1 /JX1 » écrit « SOURCE *** /JX1 » (nom admis par le joker)")
    # Même forme avec le bon mot de passe du joker : nom refusé (voir plus haut, POST).
    j = cnx()
    j.sendall(("SOURCE mdp-essai-joker /X%s@caster.invalid/JX\r\n\r\n" % S_JOK3).encode())
    d, e = lire(j, 2, jusqua=b"\r\n\r\n")
    j.close()
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n",
            "SOURCE, joker, nom avec identifiants : refusée (reçu %r)" % d[:40])
    # 3ᵉ mot avec « : » sans « @ », inconnu (relecture de la PR 48) : refusé par le joker, et
    # masqué au journal d'accès comme au journal général.
    j = cnx()
    j.sendall(("SOURCE mdp-essai-joker /nom:%s\r\n\r\n" % S_JOK4).encode())
    d, e = lire(j, 2, jusqua=b"\r\n\r\n")
    j.close()
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n",
            "SOURCE, joker, 3ᵉ mot avec « : » sans « @ » : refusée (reçu %r)" % d[:40])
    # « : » et « @ » encodés (« %3A », « %40 ») : traités comme écrits tels quels.
    d, e = requete("GET /alice%%3A%s%%40caster.invalid/BASE1 HTTP/1.1\r\n\r\n" % S_ENC)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "« %3A » et « %40 » dans le chemin : 404")
    # « : » sans « @ » ni « ? » dans un point de montage inconnu (décision du 03/12/2026) : masqué
    # au journal d'accès comme au journal général ; « %3a » en minuscules de même.
    d, e = requete("GET /alice:%s HTTP/1.1\r\n\r\n" % S_DPT)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "« : » sans « @ » ni « ? » : 404")
    d, e = requete("GET /alice%%3a%s?x=1 HTTP/1.1\r\n\r\n" % S_DEUX2)
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "« %3a » sans « @ » : 404")
    # Autres méthodes (relecture de la PR 48) : refusées en 501, même masque au journal d'accès.
    for meth in ("PUT", "HEAD", "OPTIONS"):
        d, e = requete("%s /alice:%s HTTP/1.1\r\n\r\n" % (meth, S_METH))
        verifie(tete(d) == "HTTP/1.1 501 Not Implemented", "%s avec « : » : 501 (%r)" % (meth, tete(d)))
    time.sleep(0.2 * LENT)
    verifie(S_DPT not in journal(travail, "access.log") and S_DEUX2 not in journal(travail, "access.log") and
            attendre_journal(travail, "GET /*** HTTP/1.1", nom="access.log"),
            "journal d'accès : point de montage inconnu avec « : » ou « %3a », sans « @ », écrit « /*** »")
    verifie(S_METH not in journal(travail, "access.log") and S_METH not in journal(travail) and
            attendre_journal(travail, "PUT /*** HTTP/1.1", nom="access.log") and
            attendre_journal(travail, "HEAD /*** HTTP/1.1", nom="access.log"),
            "journal d'accès : PUT, HEAD, OPTIONS avec « : » dans le chemin écrits « /*** »")
    verifie(S_JOK4 not in journal(travail, "access.log"),
            "journal d'accès : 3ᵉ mot inconnu avec « : » masqué")
    verifie(S_ENC not in journal(travail, "access.log") and
            attendre_journal(travail, "GET /***%40caster.invalid/BASE1 HTTP/1.1", nom="access.log"),
            "journal d'accès : identifiants encodés (« %40 ») masqués")
    verifie(attendre_journal(travail, "GET /***@caster.invalid/BASE1 HTTP/1.1", nom="access.log") and
            attendre_journal(travail, "GET http://***@caster.invalid/BASE1 HTTP/1.1", nom="access.log") and
            attendre_journal(travail, "SOURCE *** BASE2", nom="access.log"),
            "journal d'accès : « :// » dans le mot de passe masqué ; point de montage connu sans « / » gardé")
    acces = journal(travail, "access.log")
    verifie(all(x not in acces for x in (S_SCHEMA, S_SCHEMA2, S_BARRES, S_SANS, S_REQ, S_INV4, S_SRC_AT)) and
            "/alice:" not in acces and "http://alice" not in acces,
            "journal d'accès : ni « :// » du mot de passe, ni 3ᵉ mot « /motdepasse » ou sans « / » écrits")
    # Séparateur de ligne U+2028 et contrôle bidirectionnel U+202E (« RLO » : la suite de la ligne
    # s'affiche à l'envers) : échappés (relecture de la PR 31).
    d, e = requete("GET /BIDI\u2028faux\u202eLOG HTTP/1.1\r\n\r\n".encode())
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "chemin avec U+2028 et U+202E : 404")
    time.sleep(0.2 * LENT)
    brut = journal_octets(travail, "access.log")
    verifie(b"GET /BIDI\\xe2\\x80\\xa8faux\\xe2\\x80\\xaeLOG HTTP/1.1" in brut and
            "\u2028".encode() not in brut and "\u202e".encode() not in brut,
            "journal d'accès : U+2028 et U+202E échappés")
    # Commandes de terminal en C1 (0x9B, ou C2 9B en UTF-8) et octets hors UTF-8 : échappés ; un
    # nom accentué valide reste lisible.
    d, e = requete(b"GET /\xc2\x9b31mROUGE\x9b0m\xff/caf\xc3\xa9 HTTP/1.1\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "chemin avec des octets de commande : 404")
    time.sleep(0.2 * LENT)
    brut = journal_octets(travail, "access.log")
    verifie(b"GET /\\xc2\\x9b31mROUGE\\x9b0m\\xff/caf\xc3\xa9 HTTP/1.1" in brut and b"\x9b" not in brut and
            b"\xff" not in brut,
            "journal d'accès : commandes C1 et octets hors UTF-8 échappés, « é » gardé")
    verifie(attendre_journal(travail, "Source *** /BASE1", nom="access.log"), "journal d'accès : « Source *** »")
    verifie(attendre_journal(travail, "SORUCE *** HTTP/0.9", nom="access.log"),
            "journal d'accès : « SORUCE *** HTTP/0.9 »")
    time.sleep(0.3 * LENT)
    trouves = memoire(proc.pid, [m[MOTIF_DEBUT:] for m in SENTINELLES])
    if trouves is None:
        # En CI, la mémoire doit être lisible : un essai sauté y serait un essai perdu.
        verifie(not os.environ.get("CI"), "/proc/%d/mem lisible (exigé quand CI est défini)" % proc.pid)
        print("note : /proc/%d/mem illisible, essai de la mémoire sauté" % proc.pid)
    else:
        verifie(not trouves, "secrets effacés de la mémoire du caster (restes trouvés : %s)" % sorted(trouves))

    # Connexion muette : fermée au délai de lecture (2 s), pas à celui des sources (4 s).
    m = cnx()
    t0 = time.monotonic()
    d, e = lire(m, 10)
    ecoule = time.monotonic() - t0
    verifie(e == "EOF" and d == b"" and ecoule >= 1.5 and (LENT > 1 or ecoule < 3.5),
            "connexion muette fermée au délai de lecture (%.1f s)" % ecoule)
    verifie(attendre_journal(travail, "ntripsrv read timeout"), "journal : délai de lecture")

    # SIGHUP : source.auth invalide -> l'ancien est gardé ; puis valide -> appliqué.
    with open(os.path.join(travail, "source.auth"), "w") as f:
        f.write("BASE1:sans-mot-de-passe\n")
    proc.send_signal(signal.SIGHUP)
    verifie(attendre_journal(travail, "Can't read or parse source.auth, keeping the previous one"),
            "SIGHUP : source.auth invalide refusé")
    d, e = requete("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base2", "mdp-essai-deux"))
    verifie(tete(d) == "HTTP/1.1 200 OK", "SIGHUP invalide : anciens identifiants gardés")
    time.sleep(0.3)
    with open(os.path.join(travail, "source.auth"), "w") as f:
        f.write(AUTH2)
    proc.send_signal(signal.SIGHUP)
    time.sleep(0.5 * LENT)
    s1.close()
    lire(r1, 3)
    r1.close()
    time.sleep(0.3 * LENT)
    d, e = requete("SOURCE mdp-essai-un /BASE1\r\n\r\n")
    verifie(d == b"ERROR - Bad Password\r\n", "SIGHUP valide : ancien mot de passe refusé")
    s3 = cnx()
    s3.sendall(b"SOURCE mdp-essai-nouveau /BASE1\r\n\r\n")
    d, e = lire(s3, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "SIGHUP valide : nouveau mot de passe accepté")
    # Source muette : coupée à source_read_timeout (4 s, et non au délai de lecture de 2 s), son
    # rover aussitôt (idle_max_delay vaut 30 s : ce n'est pas lui qui coupe le rover).
    t0 = time.monotonic()
    r3 = cnx()
    r3.sendall(b"GET /BASE1 HTTP/1.0\r\n\r\n")
    lire(r3, 2, jusqua=b"\r\n\r\n")
    d, e = lire(s3, 12)
    ecoule = time.monotonic() - t0
    verifie(e == "EOF" and ecoule >= 3.5 and (LENT > 1 or ecoule < 7), "source muette fermée à 4 s (%.1f s)" % ecoule)
    t1 = time.monotonic()
    d, e = lire(r3, 5)
    verifie(e == "EOF" and time.monotonic() - t1 < 2 * LENT, "rover fermé dès la fin de la source")
    s3.close()
    r3.close()


def rover(montage, src=None, utilisateur=None, mdp=None, ntrip1=False, autre=""):
    """Requête de rover ; rend la socket (réponse non lue)."""
    s = cnx(PORT_ACCES, src)
    t = "GET /%s HTTP/1.1\r\n" % montage
    t += "User-Agent: NTRIP essai\r\n" if ntrip1 else "Ntrip-Version: Ntrip/2.0\r\n"
    if utilisateur is not None:
        t += "Authorization: Basic %s\r\n" % b64(utilisateur, mdp)
    s.sendall((t + autre + "\r\n").encode("latin-1"))
    return s


def refus_rover(d, code="401 Unauthorized"):
    """Réponse de refus seule : en-têtes complets, rien après (aucun octet du flux)."""
    t, sep, reste = d.partition(b"\r\n\r\n")
    ok = tete(d) == "HTTP/1.1 " + code and sep == b"\r\n\r\n" and reste == b""
    if code.startswith("401"):
        ok = ok and b"\r\nWWW-Authenticate: Basic realm=\"NTRIP\"\r\n" in t
    return ok


def essai_refus(texte, code, **k):
    r = rover(**k)
    t0 = time.monotonic()
    d, e = lire(r, 3)
    r.close()
    verifie(refus_rover(d, code) and e == "EOF", "%s : refus %s seul, puis fermeture (reçu %r)" % (texte, code, d[:60]))
    return time.monotonic() - t0


def accepte(r, n=1):
    """Le rover reçoit l'en-tête 200 puis au moins `n` octets du flux."""
    d, e = lire(r, 3, jusqua=b"\r\n\r\n")
    if tete(d) != "HTTP/1.1 200 OK":
        return False
    corps = d.partition(b"\r\n\r\n")[2]
    if len(corps) < n:
        c, e = lire(r, 3, n=n - len(corps))
        corps += c
    return len(corps) >= n


def refusee(src, requete=b"GET / HTTP/1.0\r\n\r\n", xff=None):
    """Aucun octet reçu en 1 s (connexion d'une adresse bannie : fermée ou gardée sans réponse)."""
    s = cnx(PORT_ACCES, src)
    if xff:
        requete = ("GET / HTTP/1.1\r\nX-Forwarded-For: %s\r\n\r\n" % xff).encode()
    try:
        s.sendall(requete)
    except OSError:
        pass
    d, e = lire(s, 1.0 / LENT)
    s.close()
    return d == b""


def servie(src, xff=None):
    s = cnx(PORT_ACCES, src)
    s.sendall(("GET / HTTP/1.1\r\nX-Forwarded-For: %s\r\n\r\n" % xff).encode() if xff else b"GET / HTTP/1.0\r\n\r\n")
    d, e = lire(s, 3)
    s.close()
    return tete(d) == "HTTP/1.1 200 OK"


def echouer(n, src, xff=None):
    """n authentifications fausses (compte existant, mauvais mot de passe)."""
    for _ in range(n):
        if xff:
            r = cnx(PORT_ACCES, src)
            r.sendall(("GET /BASE1 HTTP/1.1\r\nX-Forwarded-For: %s\r\nAuthorization: Basic %s\r\n\r\n"
                       % (xff, b64("alice", "mdp-faux-rover"))).encode())
        else:
            r = rover("BASE1", src, "alice", "mdp-faux-rover")
        lire(r, 3)
        r.close()


def ecrire(travail, nom, texte):
    """Remplace un fichier d'un coup (fichier temporaire puis rename) : le caster ne lit jamais
    un fichier à moitié écrit."""
    chemin = os.path.join(travail, nom)
    with open(chemin + ".tmp", "w") as f:
        f.write(texte)
        f.flush()
        os.fsync(f.fileno())
    os.replace(chemin + ".tmp", chemin)


def recharger(travail, proc, motif):
    avant = journal(travail).count(motif)
    proc.send_signal(signal.SIGHUP)
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and journal(travail).count(motif) <= avant:
        time.sleep(0.05)
    return journal(travail).count(motif) > avant


def scenarios_acces(travail, proc):
    import threading
    # Contrôle des rovers activé par rechargement (le démarrage sans clé est l'état par défaut).
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rover_auth_file lu au rechargement")
    # Une source vivante qui envoie sans cesse : un rover refusé ne doit en recevoir aucun octet.
    src = cnx(PORT_ACCES)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    d, e = lire(src, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "accès : source BASE1 acceptée")
    arret = threading.Event()

    def envoyer():
        k = 0
        while not arret.is_set():
            try:
                src.sendall(trame(1077, 60, k % 16))
            except OSError:
                return
            k += 1
            arret.wait(0.05)
    fil = threading.Thread(target=envoyer, daemon=True)
    fil.start()
    try:
        jouer_acces(travail, proc)
    finally:
        arret.set()
        fil.join(5)
        src.close()


def jouer_acces(travail, proc):
    # Sourcetable : publique, contrôle des rovers ou non.
    verifie(servie("127.0.0.1"), "accès : sourcetable sans identifiants")
    # Refus : un 401 (avec WWW-Authenticate) seul, aucun octet du flux. Depuis 127.0.0.20 : quatre
    # échecs comptés (nom inconnu, mot de passe faux, sans droit, désactivé), sous le seuil.
    essai_refus("sans Authorization", "401 Unauthorized", montage="BASE1", src="127.0.0.20")
    essai_refus("NTRIP 1 sans Authorization (pas de sourcetable)", "401 Unauthorized", montage="BASE1",
                src="127.0.0.20", ntrip1=True)
    essai_refus("NTRIP 1 point de montage inconnu sans Authorization", "401 Unauthorized", montage="INCONNU",
                src="127.0.0.20", ntrip1=True)
    essai_refus("mot de passe faux", "401 Unauthorized", montage="BASE1", src="127.0.0.20", utilisateur="alice",
                mdp=S_COMPTE)
    essai_refus("nom inconnu", "401 Unauthorized", montage="BASE1", src="127.0.0.20", utilisateur="mallory",
                mdp="mdp-rover-alice")
    essai_refus("sans droit sur ce point de montage", "401 Unauthorized", montage="BASE2", src="127.0.0.20",
                utilisateur="alice", mdp="mdp-rover-alice")
    essai_refus("compte désactivé", "401 Unauthorized", montage="BASE1", src="127.0.0.20", utilisateur="carole",
                mdp="mdp-rover-carole")
    r = cnx(PORT_ACCES, "127.0.0.20")
    r.sendall(b"GET /BASE1 HTTP/1.1\r\nAuthorization: Basic !!!!\r\n\r\n")
    d, e = lire(r, 3)
    r.close()
    verifie(refus_rover(d), "accès : Authorization non décodable : 401 seul")
    verifie(attendre_journal(travail, "rover authentication failed for BASE1"), "accès : journal d'un refus")
    verifie(not attendre_journal(travail, "127.0.0.20:0", 0.1) and "banned" not in journal(travail),
            "accès : 4 échecs : pas de bannissement")
    # Identifiants collés dans le chemin, contrôle des rovers actif (relecture de la PR 31) : le
    # point de montage demandé passe par le contrôle des rovers, dont les lignes de journal ne
    # doivent pas recopier le mot de passe (sans identifiants, mot de passe faux, sans droit).
    m3 = "alice:%s@caster.invalid:2101/BASE1" % S_URI3
    essai_refus("identifiants dans le chemin, sans Authorization", "401 Unauthorized", montage=m3, src="127.0.0.27")
    essai_refus("identifiants dans le chemin, mot de passe faux", "401 Unauthorized", montage=m3, src="127.0.0.27",
                utilisateur="alice", mdp="mdp-faux-rover")
    essai_refus("identifiants dans le chemin, sans droit", "401 Unauthorized", montage=m3, src="127.0.0.27",
                utilisateur="alice", mdp="mdp-rover-alice")
    for t in ("rover without credentials for", "rover authentication failed for", "has no right on"):
        verifie(attendre_journal(travail, "%s ***@caster.invalid:2101/BASE1" % t),
                "accès : identifiants dans le chemin masqués au journal (« %s ***@hôte »)" % t)
    # Mot de passe qui contient « ? » : le point de montage est « alice:début », sans « @ » ; un
    # point de montage inconnu qui contient « : » est masqué au journal général (« *** ») ; faux
    # schéma « :// » dans le mot de passe : masqué jusqu'au dernier « @ » (suite du masquage).
    mq = "alice:%s?suite@caster.invalid/BASE1" % S_QUEST
    essai_refus("« ? » dans le mot de passe, sans Authorization", "401 Unauthorized", montage=mq, src="127.0.0.29")
    essai_refus("« ? » dans le mot de passe, sans droit", "401 Unauthorized", montage=mq, src="127.0.0.29",
                utilisateur="alice", mdp="mdp-rover-alice")
    essai_refus("faux schéma dans le mot de passe, sans droit", "401 Unauthorized",
                montage="alice:%s://suite@caster.invalid/BASE1" % S_SCHEMA3, src="127.0.0.29",
                utilisateur="alice", mdp="mdp-rover-alice")
    essai_refus("« : » encodé (« %3A »), sans droit", "401 Unauthorized",
                montage="alice%%3A%s?suite@caster.invalid/BASE1" % S_ENC3, src="127.0.0.29",
                utilisateur="alice", mdp="mdp-rover-alice")
    # Relecture de la PR 48 : « @ » avant et après le « ? » (le nom, coupé au « ? », garde un « @ ») :
    # masqué entier, pas « ***@reste » ; nom connu « alice:secret » demandé par une adresse à « @ » :
    # masqué aussi, connu ou non.
    essai_refus("« @ » avant et après le « ? », sans droit", "401 Unauthorized",
                montage="alice:debut@%s?suite@caster.invalid/BASE1" % S_DEMI, src="127.0.0.36",
                utilisateur="alice", mdp="mdp-rover-alice")
    essai_refus("nom connu « alice:secret » et « @ » après le « ? », sans Authorization", "401 Unauthorized",
                montage="alice:%s?suite@caster.invalid/BASE1" % S_CONNU, src="127.0.0.36")
    # Encodage double (« %253A », « %2540 » : relecture de la PR 48) : « %25 » pris pour une marque
    # d'identifiants, masqué aux deux journaux.
    essai_refus("encodage double « %25 », sans droit", "401 Unauthorized",
                montage="alice%%253A%s%%2540caster.invalid/BASE1" % S_DOUBLE_ENC, src="127.0.0.37",
                utilisateur="alice", mdp="mdp-rover-alice")
    verifie(S_DOUBLE_ENC not in journal(travail) and S_DOUBLE_ENC not in journal(travail, "access.log"),
            "accès : encodage double « %25 » masqué aux deux journaux")
    verifie(S_DEMI not in journal(travail) and S_CONNU not in journal(travail),
            "accès : « @ » après le « ? » : nom masqué entier au journal général, connu ou non")
    rq = rover("eve:%s?suite@caster.invalid/BASE1" % S_QUEST, "127.0.0.31", "eve", "mdp-rover-eve")
    lire(rq, 3)
    rq.close()
    verifie(attendre_journal(travail, "rover without credentials for ***, refused") and
            attendre_journal(travail, "has no right on ***, refused") and
            attendre_journal(travail, "rover account eve accepted for ***\n") and
            attendre_journal(travail, "has no right on ***@caster.invalid/BASE1"),
            "accès : point de montage inconnu avec « : » masqué au journal (« *** »), faux schéma masqué")
    verifie(S_QUEST not in journal(travail) and S_SCHEMA3 not in journal(travail),
            "accès : début du mot de passe coupé au « ? », faux schéma : absents du journal général")
    # Bornes des noms admis par le joker relues au rechargement (caster.yaml, 3 et 5 par défaut ;
    # décision du propriétaire du 03/12/2026) : avec 4 à 6, un nom de 3 est refusé, un de 6 admis ;
    # bornes incohérentes (min > max) : refusées, les précédentes gardées.
    def post_joker(nom, src):
        x = cnx(PORT_ACCES, src)
        x.sendall(("POST /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                   % (nom, b64("joker", "mdp-essai-joker"))).encode())
        d, e = lire(x, 2, jusqua=b"\r\n\r\n")
        x.close()
        return tete(d)
    verifie(post_joker("ABC", "127.0.0.35") == "HTTP/1.1 200 OK" and
            post_joker("ABCDEF", "127.0.0.35") == "HTTP/1.1 404 Not Found",
            "accès : joker, bornes par défaut (3 à 5) : « ABC » admis, « ABCDEF » refusé")
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES + "mountpoint_name_min: 4\nmountpoint_name_max: 6\n"))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : bornes des noms changées au rechargement")
    verifie(post_joker("ABC", "127.0.0.35") == "HTTP/1.1 404 Not Found" and
            post_joker("ABCDEF", "127.0.0.35") == "HTTP/1.1 200 OK" and
            post_joker("ABCDEFG", "127.0.0.35") == "HTTP/1.1 404 Not Found",
            "accès : joker, bornes 4 à 6 relues : « ABC » refusé, « ABCDEF » admis, « ABCDEFG » refusé")
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES + "mountpoint_name_min: 6\nmountpoint_name_max: 2\n"))
    verifie(recharger(travail, proc, "Can't parse configuration"),
            "accès : bornes incohérentes refusées au rechargement")
    verifie(post_joker("ABCD", "127.0.0.35") == "HTTP/1.1 200 OK",
            "accès : bornes incohérentes : les précédentes (4 à 6) gardées")
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : bornes par défaut rétablies")
    verifie(post_joker("ABC", "127.0.0.35") == "HTTP/1.1 200 OK", "accès : bornes par défaut : « ABC » admis de nouveau")
    # Point de montage connu dont le nom contient « : » (« A:B », dans la sourcetable) : admis
    # pour une source (joker) et un rover, écrit en clair aux deux journaux (relecture de la PR 48).
    sab = cnx(PORT_ACCES, "127.0.0.32")
    sab.sendall(b"SOURCE mdp-essai-joker /A:B\r\n\r\n")
    d, e = lire(sab, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "accès : SOURCE sur un point de montage connu « A:B » : acceptée (reçu %r)"
            % d[:40])
    rab = rover("A:B", "127.0.0.33", "eve", "mdp-rover-eve")
    d, e = lire(rab, 3, jusqua=b"\r\n\r\n")
    sab.sendall(trame(1005, 20))
    c, e = lire(rab, 3, n=1)
    verifie(tete(d) == "HTTP/1.1 200 OK" and len(d.partition(b"\r\n\r\n")[2] + c) >= 1,
            "accès : rover sur « A:B » (connu) servi (reçu %r)" % d[:40])
    rab.close()
    sab.close()
    pab = cnx(PORT_ACCES, "127.0.0.34")
    pab.sendall(("POST /A:B HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                 % b64("joker", "mdp-essai-joker")).encode())
    d, e = lire(pab, 2, jusqua=b"\r\n\r\n")
    pab.close()
    verifie(tete(d) == "HTTP/1.1 200 OK" or tete(d) == "HTTP/1.1 409 Conflict",
            "accès : POST sur « A:B » (connu) : admis (reçu %r)" % d[:40])
    verifie(attendre_journal(travail, "rover account eve accepted for A:B") and
            attendre_journal(travail, "SOURCE *** /A:B", nom="access.log") and
            attendre_journal(travail, "POST /A:B HTTP/1.1", nom="access.log") and
            attendre_journal(travail, "GET /A:B HTTP/1.1", nom="access.log"),
            "accès : nom connu avec « : » écrit en clair (« accepted for A:B », « SOURCE *** /A:B »)")
    # Compte qui a droit sur tout : le contrôle admet le chemin et en garde une copie (point de montage
    # du compte) jusqu'à la fermeture ; elle doit être effacée elle aussi (vu plus bas, en mémoire).
    r4 = rover("eve:%s@caster.invalid/BASE1" % S_URI4, "127.0.0.28", "eve", "mdp-rover-eve")
    lire(r4, 3)
    r4.close()
    verifie(attendre_journal(travail, "rover account eve accepted for ***@caster.invalid/BASE1"),
            "accès : chemin à identifiants admis par le contrôle, masqué au journal")
    time.sleep(0.3 * LENT)
    trouves = memoire(proc.pid, [S_URI4[MOTIF_DEBUT:]])
    if trouves is not None:
        verifie(not trouves, "accès : copie du chemin à identifiants effacée de la mémoire à la fermeture")
    # Compte bcrypt (libxcrypt) : accepté avec son mot de passe, refusé sinon.
    b2 = rover("BASE1", "127.0.0.25", "bea", "pw-b")
    verifie(accepte(b2, 1), "accès : compte $2b$ (bcrypt) accepté")
    b2.close()
    essai_refus("compte $2b$, mot de passe faux", "401 Unauthorized", montage="BASE1", src="127.0.0.26",
                utilisateur="bea", mdp=S_BCRYPT)
    time.sleep(0.3 * LENT)
    trouves = memoire(proc.pid, [S_COMPTE[MOTIF_DEBUT:], S_BCRYPT[MOTIF_DEBUT:], S_URI3[MOTIF_DEBUT:],
                                    S_URI4[MOTIF_DEBUT:]])
    if trouves is not None:
        verifie(not trouves, "accès : mots de passe faux d'un rover ($6$, $2b$) et identifiants du chemin effacés de la mémoire (%s)"
                % sorted(trouves))

    # Acceptés : flux reçu. Plafond de sessions (alice : 1) : la 2ᵉ refusée sur le champ (403).
    a1 = rover("BASE1", "127.0.0.21", "alice", "mdp-rover-alice")
    verifie(accepte(a1, 60), "accès : alice sur BASE1 (groupe nord) : flux reçu")
    duree = essai_refus("2ᵉ session d'alice (plafond 1)", "403 Forbidden", montage="BASE1", src="127.0.0.22",
                        utilisateur="alice", mdp="mdp-rover-alice")
    verifie(duree < 1.0 * LENT, "accès : session de trop refusée sur le champ (%.2f s)" % duree)
    d, e = lire(a1, 2, n=60)
    verifie(len(d) >= 60, "accès : la 1ʳᵉ session d'alice continue")
    verifie(attendre_journal(travail, "rover account alice: session limit reached (1), refused"),
            "accès : journal du plafond de sessions")
    e1 = rover("NEAR", "127.0.0.23", "eve", "mdp-rover-eve")
    d, e = lire(e1, 3, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "accès : eve (droit « * ») sur le point virtuel NEAR")
    e1.close()
    b1 = rover("BASE2", "127.0.0.23", "bob", "mdp-rover-bob")
    d, e = lire(b1, 3)
    b1.close()
    verifie(tete(d) == "HTTP/1.1 404 Not Found", "accès : bob admis sur BASE2 sans source : 404")
    n1 = rover("BASE1", "127.0.0.23", "eve", "mdp-rover-eve", ntrip1=True)
    d, e = lire(n1, 3, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"ICY 200 OK\r\n\r\n"), "accès : eve en NTRIP 1 : ICY 200 OK")
    a1.close()
    time.sleep(0.3 * LENT)
    a2 = rover("BASE1", "127.0.0.21", "alice", "mdp-rover-alice")
    verifie(accepte(a2, 60), "accès : session d'alice libérée à la fermeture, nouvelle acceptée")

    # Pas d'indice sur l'existence d'un nom : un nom inconnu coûte un calcul d'empreinte comme
    # un compte existant (réglages les plus répandus du fichier : $6$, 20 000 tours). Adresses
    # toutes différentes (un échec chacune : pas de bannissement).
    temps = {"inconnu": [], "alice": []}
    for k in range(16):
        for nom in ("inconnu", "alice"):
            t0 = time.monotonic()
            r = rover("BASE1", "127.0.1.%d" % (2 * k + (nom == "alice") + 1), nom, "mdp-faux-rover")
            lire(r, 5)
            r.close()
            temps[nom].append(time.monotonic() - t0)
    mi = sorted(temps["inconnu"])[8]
    ma = sorted(temps["alice"])[8]
    verifie(mi >= 0.5 * ma, "accès : nom inconnu aussi long qu'un mot de passe faux (%.1f ms contre %.1f ms)"
            % (mi * 1000, ma * 1000))

    # Bannissement progressif depuis 127.0.0.50 : 5 échecs -> 2 s ; puis 4 s ; plafond 4 s.
    echouer(5, "127.0.0.50")
    verifie(attendre_journal(travail, "banned for %d seconds after 5 failed authentications" % ban1()),
            "accès : bannissement après 5 échecs (BAN1)")
    t_ban = time.monotonic()
    # Aussitôt après la ligne du journal : refusée même avec le bon mot de passe.
    verifie(refusee("127.0.0.50", rover_requete("eve", "mdp-rover-eve")), "accès : bannie même avec un bon mot de passe")
    g = cnx(PORT_ACCES, "127.0.0.50")
    g.sendall(b"GET / HTTP/1.0\r\n\r\n")
    d, e = lire(g, 1.0)
    verifie(d == b"" and e == "DÉLAI", "accès : adresse bannie : connexion gardée sans réponse")
    # Une seule gardée par adresse, la plus récente : la précédente est fermée, sans un octet.
    t0 = time.monotonic()
    h = cnx(PORT_ACCES, "127.0.0.50")
    d, e = lire(g, 2 * LENT)
    verifie(d == b"" and e == "EOF" and time.monotonic() - t0 < 1.5 * LENT,
            "accès : nouvelle connexion d'une adresse bannie : la précédente fermée, sans un octet")
    d, e = lire(h, 0.5)
    verifie(d == b"" and e == "DÉLAI", "accès : la plus récente est gardée")
    h.close()
    g.close()
    verifie(time.monotonic() - t_ban < ban1(), "accès : vérifications faites pendant le bannissement (%.1f s)"
            % (time.monotonic() - t_ban))
    verifie(servie("127.0.0.51"), "accès : une autre adresse est servie")
    time.sleep(max(0.0, t_ban + ban1() + 0.3 - time.monotonic()))
    e2 = rover("BASE1", "127.0.0.50", "eve", "mdp-rover-eve")
    verifie(accepte(e2, 1), "accès : fin du bannissement : servie de nouveau")
    e2.close()
    echouer(5, "127.0.0.50")
    verifie(attendre_journal(travail, "banned for %d seconds after 5 failed authentications" % (2 * ban1())),
            "accès : 2ᵉ bannissement : durée doublée (2 × BAN1)")
    verifie(refusee("127.0.0.50"), "accès : 2ᵉ bannissement en cours")
    time.sleep(2 * ban1() + 0.2)
    verifie(servie("127.0.0.50"), "accès : fin du 2ᵉ bannissement")
    echouer(5, "127.0.0.50")
    time.sleep(0.2)
    j = journal(travail)
    verifie(len(re.findall(r"127\.0\.0\.50:\d+ \d+ banned for %d seconds" % (2 * ban1()), j)) == 2 and
            "banned for %d seconds" % (4 * ban1()) not in j, "accès : 3ᵉ bannissement plafonné (ban_max_duration)")

    # Les échecs des sources comptent aussi : SOURCE (NTRIP 1) et POST (NTRIP 2).
    for k in range(5):
        requete_acces(b"SOURCE mdp-faux-source /BASE2\r\n\r\n", "127.0.0.40")
        requete_acces(("POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n"
                       % b64("base2", "mdp-faux-source")).encode(), "127.0.0.41")
    verifie(refusee("127.0.0.40") and refusee("127.0.0.41"), "accès : 5 SOURCE ou POST faux : adresse bannie")
    # Garde d'une connexion bannie : muette, puis fermée au bout de 10 s (vérifié en fin de scénario).
    garde = cnx(PORT_ACCES, "127.0.0.40")
    garde.sendall(b"GET / HTTP/1.0\r\n\r\n")
    garde_t0 = time.monotonic()
    # Bon mot de passe mais sans droit, ou compte désactivé : compté comme un échec (sinon le
    # compteur dirait si un lot d'essais contenait le bon mot de passe).
    for k in range(3):
        rover("BASE2", "127.0.0.43", "alice", "mdp-rover-alice").close()
    for k in range(2):
        r = rover("BASE1", "127.0.0.43", "carole", "mdp-rover-carole")
        lire(r, 3)
        r.close()
    time.sleep(0.2 * LENT)
    verifie(refusee("127.0.0.43"), "accès : sans droit ou désactivé avec le bon mot de passe : compté, adresse bannie")
    # Sans identifiants (POST sans Authorization, rover sans Authorization) : pas un échec compté.
    for k in range(6):
        requete_acces(b"POST /BASE2 HTTP/1.1\r\n\r\n", "127.0.0.42")
        rover("BASE1", "127.0.0.42").close()
    verifie(servie("127.0.0.42"), "accès : requêtes sans identifiants : pas de bannissement")

    # Derrière un mandataire de confiance (127.0.0.30) : l'adresse annoncée est bannie, pas le
    # mandataire ; un X-Forwarded-For venu d'un pair non fiable ne déplace rien.
    echouer(5, "127.0.0.30", xff="192.0.2.77")
    verifie(attendre_journal(travail, "192.0.2.77:0 ") and
            re.search(r"192\.0\.2\.77:0 \d+ banned for %d seconds" % ban1(), journal(travail)) is not None and
            re.search(r"127\.0\.0\.30:\d+ \d+ banned", journal(travail)) is None,
            "accès : adresse annoncée par X-Forwarded-For bannie (pas le mandataire)")
    verifie(refusee("127.0.0.30", xff="192.0.2.77"), "accès : adresse annoncée bannie : fermée sans un octet")
    verifie(servie("127.0.0.30", xff="192.0.2.78"), "accès : autre adresse annoncée par le mandataire : servie")
    verifie(servie("127.0.0.30"), "accès : le mandataire lui-même n'est pas banni")
    # Le mandataire qui se trompe lui-même (sans X-Forwarded-For) est banni pour ses requêtes sans
    # adresse annoncée, pas pour celles qu'il relaie.
    echouer(5, "127.0.0.30")
    verifie(refusee("127.0.0.30"), "accès : mandataire banni pour ses propres requêtes")
    verifie(servie("127.0.0.30", xff="192.0.2.79"), "accès : mandataire banni : ses clients restent servis")
    echouer(5, "127.0.0.60", xff="192.0.2.88")
    verifie(servie("127.0.0.30", xff="192.0.2.88"), "accès : X-Forwarded-For d'un pair non fiable : rien de déplacé")
    verifie(refusee("127.0.0.60"), "accès : le pair non fiable lui-même est banni")

    # Rechargement : mot de passe d'alice changé -> sa session fermée ; celle d'eve (NTRIP 1) reste.
    ecrire(travail, "rover.auth", COMPTES_MODELE % H_ALICE_NOUVEAU)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rechargement des comptes")
    d, e = lire(a2, 3 * LENT)
    verifie(e == "EOF", "accès : session d'alice fermée après le changement de son mot de passe")
    verifie(attendre_journal(travail, "rover session no longer allowed after reload, dropping"),
            "accès : journal de la session fermée au rechargement")
    d, e = lire(n1, 2, n=60)
    verifie(len(d) >= 60, "accès : session d'eve gardée au rechargement")
    a3 = rover("BASE1", "127.0.0.21", "alice", "mdp-rover-alice-nouveau")
    verifie(accepte(a3, 1), "accès : nouveau mot de passe d'alice accepté")
    # Droit retiré au rechargement (groupe nord sans BASE1) : la session d'alice est fermée.
    comptes = COMPTES_MODELE % H_ALICE_NOUVEAU
    ecrire(travail, "rover.auth", comptes.replace("group:nord:BASE1,NEAR", "group:nord:NEAR"))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rechargement (droit retiré)")
    d, e = lire(a3, 3 * LENT)
    verifie(e == "EOF", "accès : droit retiré au rechargement : session fermée")
    a3.close()
    d, e = lire(n1, 2, n=60)
    verifie(len(d) >= 60, "accès : session d'eve gardée (droit inchangé)")
    # Compte désactivé au rechargement (SESSIONS 0) : sa session est fermée.
    ecrire(travail, "rover.auth", comptes.replace(":2:*", ":0:*"))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rechargement (compte désactivé)")
    d, e = lire(n1, 3 * LENT)
    verifie(e == "EOF", "accès : compte désactivé au rechargement : session fermée")
    ecrire(travail, "rover.auth", comptes)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rechargement (comptes rétablis)")
    # Fichier invalide au rechargement : l'ancien gardé.
    ecrire(travail, "rover.auth", "user:alice:mdp-en-clair:1:*\n")
    verifie(recharger(travail, proc, "Can't read or parse rover accounts, keeping the previous ones"),
            "accès : comptes invalides refusés au rechargement")
    time.sleep(0.3 * LENT)
    a4 = rover("BASE1", "127.0.0.21", "alice", "mdp-rover-alice-nouveau")
    verifie(accepte(a4, 1), "accès : comptes invalides : les anciens gardés")
    a4.close()
    # Clé retirée : contrôle désactivé, rover anonyme servi ; remise : la session anonyme fermée.
    ecrire(travail, "caster.yaml", config_acces(""))
    verifie(recharger(travail, proc, "Reloading blocklist"), "accès : rechargement sans rover_auth_file")
    time.sleep(0.3 * LENT)
    anon = rover("BASE1", "127.0.0.24")
    verifie(accepte(anon, 1), "accès : sans rover_auth_file : rover anonyme servi (comme l'actuel)")
    # Clé remise avec un fichier encore invalide : l'état précédent (sans contrôle) est gardé.
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES))
    verifie(recharger(travail, proc, "Can't read or parse rover accounts, keeping the previous ones"),
            "accès : clé remise, fichier invalide : refusé")
    d, e = lire(anon, 0.5)
    verifie(e != "EOF", "accès : clé remise, fichier invalide : état précédent gardé")
    ecrire(travail, "rover.auth", COMPTES_MODELE % H_ALICE_NOUVEAU)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : rover_auth_file remis")
    d, e = lire(anon, 3 * LENT)
    verifie(e == "EOF", "accès : contrôle réactivé : la session anonyme est fermée")
    anon.close()
    n1.close()

    # Ligne « public » (points de montage servis sans compte, comme sans le contrôle) : BASE1
    # publique, BASE2 en exception.
    comptes = COMPTES_MODELE % H_ALICE_NOUVEAU
    ecrire(travail, "rover.auth", "public:*,!BASE2\n" + comptes)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "public : rechargement")
    time.sleep(0.3 * LENT)
    p1 = rover("BASE1", "127.0.0.91")
    verifie(accepte(p1, 1), "public : rover anonyme servi sur un point de montage public")
    # Identifiants quelconques ignorés sur un point public (la session y est anonyme) : ni refus, ni
    # échec compté (cinq de suite d'une même adresse ne la font pas bannir).
    for _ in range(5):
        x = rover("BASE1", "127.0.0.92", "mallory", "mdp-quelconque-public")
        verifie(accepte(x, 1), "public : identifiants inconnus ignorés")
        x.close()
    verifie(servie("127.0.0.92"), "public : identifiants ignorés, adresse pas bannie")
    essai_refus("public : point de montage en exception", "401 Unauthorized", montage="BASE2", src="127.0.0.91")
    # BASE1 retirée du public au rechargement : la session anonyme est fermée.
    ecrire(travail, "rover.auth", "public:BASE2\n" + comptes)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "public : rechargement (BASE1 réservée)")
    d, e = lire(p1, 3 * LENT)
    verifie(e == "EOF", "public : point de montage plus public : session anonyme fermée")
    p1.close()
    essai_refus("public : BASE1 réservée, sans identifiants", "401 Unauthorized", montage="BASE1", src="127.0.0.91")
    pe = rover("BASE1", "127.0.0.93", "eve", "mdp-rover-eve")
    verifie(accepte(pe, 1), "public : BASE1 réservée : compte (eve) servi")
    # BASE1 redevenue publique : la session du compte reste.
    ecrire(travail, "rover.auth", "public:BASE1\n" + comptes)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "public : rechargement (BASE1 publique)")
    d, e = lire(pe, 2, n=60)
    verifie(len(d) >= 60 and e != "EOF", "public : session d'eve gardée (BASE1 redevenue publique)")
    pe.close()
    # Contrôle activé avec « public:* » : une session ouverte sans contrôle reste (mise en service
    # du contrôle sans couper personne).
    ecrire(travail, "caster.yaml", config_acces(""))
    verifie(recharger(travail, proc, "Reloading blocklist"), "public : contrôle retiré")
    time.sleep(0.3 * LENT)
    p2 = rover("BASE1", "127.0.0.91")
    verifie(accepte(p2, 1), "public : sans contrôle : rover anonyme servi")
    ecrire(travail, "rover.auth", "public:*\n" + comptes)
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "public : contrôle remis avec « public:* »")
    d, e = lire(p2, 2, n=60)
    verifie(len(d) >= 60 and e != "EOF", "public : contrôle mis en service avec « public:* » : session anonyme gardée")
    p2.close()
    ecrire(travail, "rover.auth", comptes)
    verifie(recharger(travail, proc, "Reloading rover accounts"), "public : ligne « public » retirée")

    # Plafond global : max_clients 4 ; les connexions de trop sont fermées sans un octet.
    ecrire(travail, "caster.yaml", config_acces((AVEC_COMPTES + "max_clients: 4\n")))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : max_clients au rechargement")
    time.sleep(0.5 * LENT)
    # Une adresse bannie qui boucle (ouvrir, fermer) ne prend la place de personne : ses
    # connexions gardées ont leur budget à part, hors max_clients.
    echouer(5, "127.0.0.44")
    for k in range(60):
        cnx(PORT_ACCES, "127.0.0.44").close()
    time.sleep(0.2 * LENT)
    verifie(servie("127.0.0.78"), "accès : boucle d'une adresse bannie : un client légitime reste servi")
    # Huit connexions ouvertes d'un coup (sans attendre entre elles : sous valgrind, une attente
    # laisserait les premières atteindre leur délai de lecture) ; la source en occupe déjà une.
    ouvertes = [cnx(PORT_ACCES, "127.0.0.%d" % (70 + k)) for k in range(8)]
    fermees = []
    fin = time.monotonic() + 1.5
    while time.monotonic() < fin and len(fermees) < 5:
        prets, _, _ = select.select([c for c in ouvertes if c not in fermees], [], [], 0.1)
        for c in prets:
            try:
                d = c.recv(100)
            except OSError:
                d = b""
            fermees.append(c)
            verifie(d == b"", "accès : plafond global : connexion de trop fermée sans un octet")
    verifie(len(fermees) >= 5, "accès : plafond global (4, dont la source) : au moins 5 connexions sur 8 refusées "
            "(%d)" % len(fermees))
    verifie(attendre_journal(travail, "too many connections (max 4)"), "accès : journal du plafond global")
    for c in ouvertes:
        c.close()
    ecrire(travail, "caster.yaml", config_acces(AVEC_COMPTES))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "accès : max_clients retiré")
    time.sleep(0.5 * LENT)
    verifie(servie("127.0.0.79"), "accès : plafond retiré : servie")
    # Une connexion gardée encore ouverte à l'arrêt : fermée par le caster (apres_acces).
    echouer(5, "127.0.0.45")
    g = cnx(PORT_ACCES, "127.0.0.45")
    g.sendall(b"GET / HTTP/1.0\r\n\r\n")
    GARDES_FIN.append(g)
    reste = max(0.5, garde_t0 + 13 - time.monotonic())
    d, e = lire(garde, reste / LENT)
    verifie(d == b"" and e == "EOF" and time.monotonic() - garde_t0 >= 9,
            "accès : connexion bannie gardée puis fermée (%.1f s après)" % (time.monotonic() - garde_t0))
    garde.close()


def ban1():
    """Premier bannissement (s) : assez long pour les vérifications qui le suivent (≈ 3 s)."""
    return 4 * LENT


def config_acces(cles):
    return (CONFIG_ACCES % cles).replace("@BAN1@", str(ban1())).replace("@BAN2@", str(2 * ban1()))


def requete_acces(octets, src):
    s = cnx(PORT_ACCES, src)
    s.sendall(octets)
    d, e = lire(s, 3)
    s.close()
    return d


def delai_lentes():
    """Délais de lecture et d'écriture de l'instance « lentes » (s), plus longs sous valgrind."""
    return 2 if LENT == 1 else 6


def fichiers_lentes():
    """Instance « lentes » : délais courts ; sourcetable de 3 000 points de montage virtuels
    (toujours listés), bien plus grosse que les tampons du noyau (backlog_socket 4096)."""
    d = delai_lentes()
    config = ("listen:\n  - port: %d\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\nsource_auth_file: source.auth\n"
              "log: caster.log\nlog_level: INFO\nntripsrv_default_read_timeout: %d\n"
              "ntripsrv_default_write_timeout: %d\nbacklog_socket: 4096\nhttp_header_max_size: 512\n" % (PORT + 3, d, d))
    table = "".join("STR;V%04d;Virtuelle;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n" % k for k in range(3000))
    table += "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
    return [("caster.yaml", config), ("sourcetable.dat", table), ("source.auth", "BASE1:base1:mdp-essai-un\n")]


def rss_kio(pid):
    """Mémoire résidente du processus (Kio)."""
    with open("/proc/%d/status" % pid) as f:
        for ligne in f:
            if ligne.startswith("VmRSS:"):
                return int(ligne.split()[1])
    return 0


def scenarios_lentes(travail, proc):
    """Connexions lentes (relecture du 02/12/2026). Le délai de lecture seul repart à chaque octet
    reçu, le délai d'écriture à chaque octet parti : un client qui envoie sa requête, ou lit sa
    réponse, au goutte-à-goutte gardait sa connexion sans fin. La requête entière doit maintenant
    arriver en `ntripsrv_default_read_timeout` secondes, la réponse entière partir en
    `ntripsrv_default_write_timeout` secondes."""
    port = PORT + 3
    d = delai_lentes()

    def fermee_apres(s, t0, duree, goutte=None):
        """Secondes écoulées quand le caster a fermé `s` (None s'il ne l'a pas fait en `duree`) ;
        `goutte` : octets envoyés tous les d / 8."""
        while time.monotonic() - t0 < duree:
            if select.select([s], [], [], d / 8)[0]:
                try:
                    if s.recv(100) == b"":
                        return time.monotonic() - t0
                except OSError:
                    return time.monotonic() - t0
            elif goutte is not None:
                try:
                    s.sendall(goutte)
                except OSError:
                    return time.monotonic() - t0
        return None
    # 1. Requête au goutte-à-goutte : un octet tous les d / 8, jamais de fin.
    s = cnx(port)
    t0 = time.monotonic()
    s.sendall(b"GET / HTTP/1.1\r\n")
    ferme = fermee_apres(s, t0, 3 * d, goutte=b"X")
    s.close()
    verifie(ferme is not None and 0.9 * d <= ferme <= 1.5 * d + 1,
            "lentes : requête au goutte-à-goutte fermée au délai de lecture (%s s, délai %d s)"
            % ("jamais en %d" % (3 * d) if ferme is None else "%.1f" % ferme, d))
    verifie(attendre_journal(travail, "ntripsrv read timeout"), "lentes : journal : ntripsrv read timeout")
    # 2. Requête en trois envois, finie avant le délai : servie (le délai n'est pas raccourci).
    s = cnx(port)
    s.sendall(b"GET / HTTP/1.1\r\n")
    time.sleep(d / 2)
    s.sendall(b"User-Agent: essai\r\n")
    time.sleep(d / 4)
    s.sendall(b"\r\n")
    r, e = lire(s, 3, jusqua=b"\r\n")
    s.close()
    verifie(tete(r) == "HTTP/1.1 200 OK", "lentes : requête en trois envois, finie avant le délai : servie (%r)" % tete(r))
    # 3. Connexion muette : fermée au délai de lecture, comme avant.
    s = cnx(port)
    t0 = time.monotonic()
    ferme = fermee_apres(s, t0, 3 * d)
    s.close()
    verifie(ferme is not None and 0.9 * d <= ferme <= 1.5 * d + 1,
            "lentes : connexion muette fermée au délai de lecture (%s)" % ferme)
    # 4. Réponse lue au goutte-à-goutte : abandonnée au délai d'écriture. Le client lit 512 octets
    # tous les d / 8 pendant 1,25 délai, puis tout ce qui reste : la réponse doit être coupée.
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
    s.settimeout(5 * LENT)
    s.connect(("127.0.0.1", port))
    s.sendall(b"GET / HTTP/1.0\r\n\r\n")
    t0 = time.monotonic()
    recu = b""
    while time.monotonic() - t0 < 1.25 * d:
        time.sleep(d / 8)
        recu += s.recv(512)
    fin = "DÉLAI"
    try:
        while True:
            bloc = s.recv(65536)
            if not bloc:
                fin = "EOF"
                break
            recu += bloc
    except ConnectionResetError:
        fin = "EOF"
    except OSError:
        pass
    s.close()
    m = re.search(rb"Content-Length: (\d+)\r\n", recu)
    total = int(m.group(1)) if m else -1
    corps = len(recu.partition(b"\r\n\r\n")[2])
    verifie(total > 100000 and fin == "EOF" and corps < total,
            "lentes : réponse lue au goutte-à-goutte abandonnée au délai d'écriture (%s, %d octets reçus sur %d)"
            % (fin, corps, total))
    # Une réponse lue normalement arrive entière.
    entiere, e = requete(b"GET / HTTP/1.0\r\n\r\n", port)
    verifie(e == "EOF" and corps_conforme(entiere), "lentes : réponse lue normalement : entière")

    # Bornes exactes d'une ligne (http_header_max_size 512 ; sonde p9) : 512 octets acceptés, 513
    # refusés (431 pour un en-tête, 400 pour la ligne de requête). (Essai absent jusqu'ici : la
    # mutation « une ligne d'un octet de trop acceptée » survivait.)
    for octets, code in ((512, "200 OK"), (513, "431 Request Header Fields Too Large")):
        r, e = requete("GET / HTTP/1.0\r\nX: %s\r\n\r\n" % ("a" * (octets - 3)), port)
        verifie(tete(r) == "HTTP/1.1 " + code, "lentes : en-tête de %d octets : %s (reçu %r)" % (octets, code, tete(r)))
    for octets, code in ((512, "200 OK"), (513, "400 Bad Request")):
        r, e = requete("GET /?%s HTTP/1.0\r\n\r\n" % ("a" * (octets - 15)), port)
        verifie(tete(r) == "HTTP/1.1 " + code, "lentes : ligne de requête de %d octets : %s (reçu %r)"
                % (octets, code, tete(r)))

    # 5. Amplification de sourcetable (objectif 2 de docs/conception.md). 300 clients demandent la
    # sourcetable (18 octets chacun) et ne lisent rien : le caster n'en garde pas une copie par
    # client (avant : 198 Kio chacun, 58 Mio pour 300), le corps est partagé.
    taille = len(entiere.partition(b"\r\n\r\n")[2])
    nb_muets = 300
    time.sleep(d + 0.5)  # les réponses des essais précédents sont parties ou abandonnées
    repos = rss_kio(proc.pid)
    muets = []
    for k in range(nb_muets):
        c = socket.socket()
        c.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
        c.settimeout(5 * LENT)
        c.connect(("127.0.0.1", port))
        c.sendall(b"GET / HTTP/1.0\r\n\r\n")
        muets.append(c)
    pointe = repos
    fin = time.monotonic() + 0.8 * d
    while time.monotonic() < fin:
        pointe = max(pointe, rss_kio(proc.pid))
        time.sleep(0.05)
    for c in muets:
        c.close()
    verifie(taille > 100000 and (pointe - repos) * 1024 < nb_muets * taille / 4,
            "lentes : %d clients qui demandent la sourcetable sans la lire : pas une copie par client "
            "(%d Kio de plus dans le caster ; une copie par client ferait %d Kio)"
            % (nb_muets, pointe - repos, nb_muets * taille // 1024))
    # 6. Le corps partagé suit la liste des bases (arrivée, départ) et le fichier (rechargement) ;
    # une réponse commencée avant le changement arrive entière, avec son contenu d'avant.

    def table():
        return requete(b"GET / HTTP/1.0\r\n\r\n", port)[0]
    avant = table()
    verifie(b"STR;BASE1;" not in avant and corps_conforme(avant), "lentes : sourcetable : base sans source non listée")
    ancien = cnx(port)
    ancien.sendall(b"GET / HTTP/1.0\r\n\r\n")
    tete_ancien, e = lire(ancien, 2, n=64)
    src = cnx(port)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    apres = table()
    verifie(b"STR;BASE1;" in apres and corps_conforme(apres), "lentes : sourcetable : base arrivée listée aussitôt")
    suite, e = lire(ancien, 3)
    ancien.close()
    verifie(e == "EOF" and corps_conforme(tete_ancien + suite) and b"STR;BASE1;" not in tete_ancien + suite,
            "lentes : réponse commencée avant l'arrivée de la base : entière, avec son contenu d'avant")
    src.close()
    verifie(attendre_journal(travail, "Unregistered livesource BASE1"), "lentes : source partie")
    apres = table()
    verifie(b"STR;BASE1;" not in apres and corps_conforme(apres), "lentes : sourcetable : base partie retirée aussitôt")
    ecrire(travail, "sourcetable.dat", "STR;VNOUVEAU;Virtuelle;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n")
    verifie(recharger(travail, proc, "Reloading blocklist"), "lentes : rechargement de la sourcetable")
    apres = table()
    verifie(b"STR;VNOUVEAU;" in apres and b"STR;V0001;" not in apres and corps_conforme(apres),
            "lentes : sourcetable rechargée : le nouveau contenu est servi")


def scenarios_descripteurs(travail, proc):
    """Plus de descripteurs (limite basse, max_clients au-delà) : l'écoute est suspendue une
    seconde au lieu de tourner à vide ; le caster reprend quand des connexions se ferment."""
    ouvertes = []
    for k in range(60):
        try:
            ouvertes.append(cnx(PORT_DESCRIPTEURS, "127.0.0.%d" % (100 + k % 50)))
        except OSError:
            break
    verifie(attendre_journal(travail, "paused for 1 second"), "descripteurs : écoute suspendue (EMFILE)")
    t0 = cpu(proc.pid)
    time.sleep(1.5)
    conso = (cpu(proc.pid) - t0) / 1.5
    verifie(conso < 0.5, "descripteurs : pas de boucle à vide (%.0f %% d'un cœur)" % (100 * conso))
    for c in ouvertes:
        c.close()
    time.sleep(2.5 * LENT)
    d, e = requete(b"GET / HTTP/1.0\r\n\r\n", port=PORT_DESCRIPTEURS)
    verifie(tete(d) == "HTTP/1.1 200 OK", "descripteurs : reprise après fermeture des connexions")


def nb_fd(pid):
    return len(os.listdir("/proc/%d/fd" % pid))


def scenarios_auto(travail, proc):
    """Limite de 48 descripteurs, 5 écoutes, plafond automatique. La part du caster est mesurée
    (descripteurs ouverts au repos) plus une marge de 6 ; le reste r va pour r // 8 aux gardes et
    le reste aux clients. 32 adresses bannies n'en prennent que le budget des gardes, les clients
    ont exactement leurs places, et le caster ne manque jamais de descripteurs, même quand un
    rechargement ajoute des écoutes alors qu'il est à son plafond."""
    # Au repos : le plus petit nombre vu sur une seconde (une connexion de sonde du lancement peut
    # être encore ouverte au premier coup d'œil).
    avant = nb_fd(proc.pid)
    for k in range(10):
        time.sleep(0.1)
        avant = min(avant, nb_fd(proc.pid))
    reste = LIMITE_FD - (avant + 6)
    attendu = reste - reste // 8
    for k in range(32):
        d, e = requete(b"SOURCE mdp-faux /BASE1\r\n\r\n", port=PORT_AUTO, src="127.0.1.%d" % (k + 1))
    gardees = [cnx(PORT_AUTO, "127.0.1.%d" % (k + 1)) for k in range(32)]
    time.sleep(0.5 * LENT)
    plus = nb_fd(proc.pid) - avant
    verifie(plus <= LIMITE_FD // 8, "descripteurs-auto : gardes bornées par la limite (%d de plus)" % plus)
    # 31 clients : le plafond automatique en admet exactement `attendu` (sous valgrind, qui garde
    # pour lui une partie des descripteurs, le caster en voit moins : seule la cohérence compte),
    # le reste est fermé sans un octet.
    clients = [cnx(PORT_AUTO, "127.0.0.%d" % (100 + k)) for k in range(31)]
    time.sleep(1.0)
    fermes = []
    prets, _, _ = select.select(clients, [], [], 0.5)
    for c in prets:
        try:
            d = c.recv(100)
        except OSError:
            d = b""
        verifie(d == b"", "descripteurs-auto : client au-delà du plafond fermé sans un octet")
        fermes.append(c)
    ouverts = [c for c in clients if c not in fermes]
    m = re.search(r"too many connections \(max (\d+)\)", journal(travail))
    plafond = int(m.group(1)) if m else -1
    verifie(len(ouverts) == plafond and len(fermes) == 31 - plafond,
            "descripteurs-auto : plafond automatique respecté (%d admis, plafond %d)" % (len(ouverts), plafond))
    verifie(LENT > 1 or plafond == attendu, "descripteurs-auto : plafond automatique exact (%d, attendu %d)"
            % (plafond, attendu))
    # Une place reste libre pour l'accept() qui refuse : la limite n'est jamais atteinte.
    verifie(nb_fd(proc.pid) < LIMITE_FD, "descripteurs-auto : sous la limite, une place libre (%d)" % nb_fd(proc.pid))
    if ouverts:
        ouverts[-1].sendall(b"GET / HTTP/1.0\r\n\r\n")
        d, e = lire(ouverts[-1], 3)
        verifie(tete(d) == "HTTP/1.1 200 OK", "descripteurs-auto : dernier client admis servi malgré 32 adresses bannies")
    verifie("paused for 1 second" not in journal(travail) and "Error on listener" not in journal(travail),
            "descripteurs-auto : jamais à court de descripteurs (5 écoutes)")
    # Rechargement qui ajoute 8 écoutes alors que le caster est à son plafond (plus que sa marge) :
    # elles ne sont ouvertes que si la marge le permet (sinon : une ligne par écoute), jamais
    # d'EMFILE.
    plus_ecoutes = "".join("  - port: %d\n    ip: 127.0.0.%d\n" % (PORT_AUTO, 3 + k) for k in range(8))
    ecrire(travail, "caster.yaml", CONFIG_AUTO.replace("source_auth_file", plus_ecoutes + "source_auth_file", 1))
    verifie(recharger(travail, proc, "Reloading blocklist"), "descripteurs-auto : rechargement (8 écoutes de plus)")
    supplementaires = []
    for k in range(5):
        try:
            supplementaires.append(cnx(PORT_AUTO, "127.0.0.%d" % (150 + k)))
        except OSError:
            pass
    time.sleep(1.5 * LENT)
    j = journal(travail)
    verifie("paused for 1 second" not in j and "Error on listener" not in j,
            "descripteurs-auto : écoutes ajoutées à plafond atteint : jamais à court de descripteurs")
    verifie(nb_fd(proc.pid) < LIMITE_FD, "descripteurs-auto : après le rechargement, une place libre (%d)" % nb_fd(proc.pid))
    ouvertes = j.count("Opening listener 127.0.0.") - 5
    sautees = j.count("not opened: file descriptor limit reached")
    verifie(ouvertes + sautees == 8 and sautees > 0 and "Can't open listener" not in j,
            "descripteurs-auto : à plafond, écoutes nouvelles ouvertes ou signalées, au moins une signalée (%d + %d)"
            % (ouvertes, sautees))

    def ecoute_ouverte(ip, port):
        try:
            socket.create_connection((ip, port), timeout=1).close()
            return True
        except OSError:
            return False
    # Remplacement à plafond atteint : l'écoute 127.0.0.1:PORT+9 devient 127.0.0.2:PORT+9 (et les 8
    # ajoutées partent). La place des écoutes fermées compte : la nouvelle est ouverte.
    remplacee = CONFIG_AUTO.replace("  - port: %d\n    ip: 127.0.0.1\n" % (PORT + 9),
                                    "  - port: %d\n    ip: 127.0.0.2\n" % (PORT + 9))
    ecrire(travail, "caster.yaml", remplacee)
    avant_rech = journal(travail).count("not opened: file descriptor limit reached")
    verifie(recharger(travail, proc, "Reloading blocklist"), "descripteurs-auto : rechargement (une écoute remplacée)")
    time.sleep(0.3 * LENT)
    verifie(journal(travail).count("not opened: file descriptor limit reached") == avant_rech and
            ecoute_ouverte("127.0.0.2", PORT + 9) and not ecoute_ouverte("127.0.0.1", PORT + 9),
            "descripteurs-auto : écoute remplacée à plafond atteint : la nouvelle ouverte, l'ancienne fermée")
    # Aucune écoute nouvelle ne peut s'ouvrir (port déjà pris) : les anciennes restent.
    piege = socket.socket()
    piege.bind(("127.0.0.3", PORT_AUTO))
    piege.listen(1)
    seule = "listen:\n  - port: %d\n    ip: 127.0.0.3\n" % PORT_AUTO + remplacee[remplacee.index("source_auth_file"):]
    ecrire(travail, "caster.yaml", seule)
    verifie(recharger(travail, proc, "Reloading blocklist"), "descripteurs-auto : rechargement (écoute impossible)")
    time.sleep(0.3 * LENT)
    verifie("No new listener could be opened, keeping the previous listeners" in journal(travail) and
            ecoute_ouverte("127.0.0.1", PORT_AUTO) and ecoute_ouverte("127.0.0.2", PORT + 9),
            "descripteurs-auto : jamais zéro écoute après un rechargement : les anciennes gardées")
    piege.close()
    for c in clients + gardees + supplementaires:
        c.close()


# Instance « adresses » : écoute PROXY (PORT + 3) et écoute ordinaire avec X-Forwarded-For
# (PORT + 4), mandataire de confiance 127.0.0.1, liste de blocage en IPv4 et en IPv6.
FICHIERS_ADRESSES = [
    ("caster.yaml", ("listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n  - port: %d\n    ip: 127.0.0.1\n"
                     "trusted_http_proxy: [ \"127.0.0.1\" ]\ntrusted_http_ip_header: \"X-Forwarded-For\"\n"
                     "sourcetable_file: sourcetable.dat\nblocklist_file: blocklist\nlog: caster.log\nlog_level: INFO\n"
                     % (PORT + 3, PORT + 4))),
    ("sourcetable.dat", SOURCETABLE),
    ("blocklist", "192.0.2.9 0\n::ffff:192.0.2.66 0\n2001:db8::/32 1\n"),
]


def scenarios_adresses(travail, proc):
    """Adresses annoncées par un mandataire de confiance (relecture du 02/12/2026). Une adresse
    IPv4 écrite en IPv6 (« ::ffff:a.b.c.d », par une ligne PROXY TCP6 ou un X-Forwarded-For) est
    la même adresse que a.b.c.d : les règles IPv4 de la liste de blocage s'y appliquent (avant,
    elle passait). En IPv6, le quota de connexions compte par préfixe /64 (avant, par adresse : un
    client en changeait dans son /64 et n'avait plus de limite)."""
    port = PORT + 3

    def par_proxy(ligne):
        return requete((ligne + "\r\nGET / HTTP/1.0\r\n\r\n").encode(), port)

    def par_xff(adresse):
        return requete(("GET / HTTP/1.0\r\nX-Forwarded-For: %s\r\n\r\n" % adresse).encode(), PORT + 4)
    d, e = par_proxy("PROXY TCP4 192.0.2.8 127.0.0.1 40000 2101")
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses : adresse sans règle servie")
    d, e = par_proxy("PROXY TCP4 192.0.2.9 127.0.0.1 40000 2101")
    verifie(d == b"" and e == "EOF", "adresses : IPv4 bloquée (PROXY TCP4) : fermée sans réponse")
    # Sur une écoute PROXY, X-Forwarded-For est ignoré, même après « PROXY UNKNOWN » (l'adresse du
    # pair, un mandataire de confiance, est gardée) : l'adresse bloquée annoncée là ne ferme rien.
    # (Essai absent jusqu'ici : la mutation « X-Forwarded-For lu sur une écoute PROXY » survivait.)
    d, e = requete(b"PROXY UNKNOWN\r\nGET / HTTP/1.0\r\nX-Forwarded-For: 192.0.2.9\r\n\r\n", port)
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses : écoute PROXY, PROXY UNKNOWN : X-Forwarded-For ignoré (reçu %r)" % d[:20])
    d, e = par_proxy("PROXY TCP6 ::ffff:192.0.2.9 ::1 40000 2101")
    verifie(d == b"" and e == "EOF", "adresses : la même écrite en IPv6 (PROXY TCP6 ::ffff:…) : bloquée aussi (reçu %r)"
            % d[:20])
    d, e = par_xff("192.0.2.9")
    verifie(d == b"" and e == "EOF", "adresses : IPv4 bloquée (X-Forwarded-For) : fermée sans réponse")
    d, e = par_xff("::ffff:192.0.2.9")
    verifie(d == b"" and e == "EOF", "adresses : la même écrite en IPv6 (X-Forwarded-For) : bloquée aussi (reçu %r)"
            % d[:20])
    # Règle écrite « ::ffff:192.0.2.66 » : c'est la règle de 192.0.2.66, sous ses deux écritures.
    d, e = par_proxy("PROXY TCP4 192.0.2.66 127.0.0.1 40000 2101")
    verifie(d == b"" and e == "EOF", "adresses : règle écrite en ::ffff: : s'applique à l'IPv4 (reçu %r)" % d[:20])
    d, e = par_proxy("PROXY TCP6 ::ffff:192.0.2.66 ::1 40000 2101")
    verifie(d == b"" and e == "EOF", "adresses : règle écrite en ::ffff: : s'applique à l'adresse écrite de même")
    time.sleep(0.2 * LENT)
    j = journal(travail)
    verifie(len(re.findall(r" 192\.0\.2\.9:0 \d+ over quota \(1 connections, max 0\), dropping", j)) == 4 and
            "::ffff:" not in j,
            "adresses : journal : l'adresse y est écrite en IPv4 dans les quatre cas (%d)"
            % len(re.findall(r" 192\.0\.2\.9:0 \d+ over quota", j)))
    # Quota 1 sur 2001:db8::/32. Deux adresses du même /64 comptent ensemble ; un autre /64 à part.
    c1 = cnx(port)
    c1.sendall(b"PROXY TCP6 2001:db8:1:2::1 ::1 40000 2101\r\n")
    time.sleep(0.2 * LENT)
    d, e = par_proxy("PROXY TCP6 2001:db8:1:2::2 ::1 40000 2101")
    verifie(d == b"" and e == "EOF", "adresses : IPv6, quota 1 : 2ᵉ connexion du même /64 (autre adresse) refusée "
            "(reçu %r)" % d[:20])
    verifie(attendre_journal(travail, "over quota (2 connections, max 1), dropping"),
            "adresses : journal : over quota (2 connections, max 1)")
    d, e = par_proxy("PROXY TCP6 2001:db8:1:3::1 ::1 40000 2101")
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses : IPv6, quota 1 : un autre /64 est servi")
    c1.sendall(b"GET / HTTP/1.0\r\n\r\n")
    d, e = lire(c1, 3)
    c1.close()
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses : IPv6, quota 1 : la 1ʳᵉ connexion est servie")
    time.sleep(0.2 * LENT)
    d, e = par_proxy("PROXY TCP6 2001:db8:1:2::3 ::1 40000 2101")
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses : IPv6 : place rendue à la fermeture, le même /64 est servi de nouveau")



# Instance « adresses-ffff » : mandataire de confiance et hôte VBS écrits en IPv6
# (« ::ffff:a.b.c.d ») dans caster.yaml ; 127.0.0.5 bloquée (quota 0).
FICHIERS_ADRESSES_FFFF = [
    ("caster.yaml", ("listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n  - port: %d\n    ip: 127.0.0.1\n"
                     "trusted_http_proxy: [ \"::ffff:127.0.0.1\", \"2001:db8::/32\", \"::/0\" ]\ntrusted_http_ip_header: \"X-Forwarded-For\"\n"
                     "sourcetable_file: sourcetable.dat\nblocklist_file: blocklist\nlog: caster.log\nlog_level: INFO\naccess_log: access.log\n"
                     "vbs:\n  - host: \"::ffff:127.0.0.5\"\n    port: %d\n    vbs_min_km: 13\n    vbs_max_km: 60\n"
                     "    vbs_mountpoint: VBS\n" % (PORT + 3, PORT + 4, PORT + 5))),
    ("sourcetable.dat", SOURCETABLE),
    ("blocklist", "127.0.0.5 0\n2001:db8::/32 -1\n::/8 -1\n"),
]


def scenarios_adresses_ffff(travail, proc):
    """Adresses de caster.yaml écrites « ::ffff:a.b.c.d » (relecture de la PR 29) : ramenées à
    l'IPv4 à la lecture, comme celles des clients. Avant, le mandataire de confiance et
    l'exemption de l'hôte VBS étaient perdus sans un mot (comparés en IPv6 à des adresses
    ramenées à l'IPv4)."""
    d, e = requete(b"PROXY TCP4 192.0.2.8 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", PORT + 3)
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses-ffff : mandataire écrit ::ffff:127.0.0.1 : ligne PROXY admise "
            "(reçu %r)" % d[:30])
    verifie("PROXY line from a peer outside trusted_http_proxy" not in journal(travail),
            "adresses-ffff : mandataire écrit ::ffff:127.0.0.1 : pas « hors de trusted_http_proxy »")
    d, e = requete(b"GET / HTTP/1.1\r\nX-Forwarded-For: 192.0.2.77\r\n\r\n", PORT + 4)
    verifie(tete(d) == "HTTP/1.1 200 OK" and attendre_journal(travail, "192.0.2.77:0 ", nom="access.log"),
            "adresses-ffff : mandataire écrit ::ffff:127.0.0.1 : X-Forwarded-For appliqué")
    verifie(attendre_journal(travail, "vbs: ::ffff:127.0.0.5 (127.0.0.5) exempted from the connection quota"),
            "adresses-ffff : hôte VBS écrit ::ffff:127.0.0.5 : exempté sous son adresse IPv4 (journal)")
    d, e = requete(b"GET / HTTP/1.0\r\n\r\n", PORT + 4, src="127.0.0.5")
    verifie(tete(d) == "HTTP/1.1 200 OK", "adresses-ffff : hôte VBS écrit ::ffff:127.0.0.5 : exempté du quota 0 "
            "(reçu %r)" % d[:30])
    # Préfixes IPv6 de moins de /96 qui contiennent ::ffff:0.0.0.0/96 : avertissement au
    # chargement (ils ne couvrent pas les IPv4 écrites en IPv6) ; « 2001:db8::/32 » : rien.
    j = journal(travail)
    verifie("trusted_http_proxy entry 3: IPv6 prefix shorter than /96 does not cover IPv4 peers" in j
            and "trusted_http_proxy entry 2:" not in j,
            "adresses-ffff : avertissement pour « ::/0 » dans trusted_http_proxy, pas pour 2001:db8::/32")
    verifie("blocklist line 3: IPv6 prefix shorter than /96 does not cover IPv4 addresses" in j
            and "blocklist line 2:" not in j,
            "adresses-ffff : avertissement pour « ::/8 » dans la liste de blocage, pas pour 2001:db8::/32")


def scenarios_vidage(travail, proc):
    """Un rover qui ne lit plus vide encore sa file après la fin de sa source : sa place dans le
    plafond de sessions est rendue tout de suite, et un rechargement qui retire son droit le
    ferme (le reste de sa file n'est plus envoyé)."""
    src = cnx(PORT_VIDAGE)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    lire(src, 2, jusqua=b"\r\n\r\n")
    r = socket.socket()
    r.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
    r.settimeout(5)
    r.connect(("127.0.0.1", PORT_VIDAGE))
    r.sendall(("GET /BASE1 HTTP/1.0\r\nAuthorization: Basic %s\r\n\r\n" % b64("alice", "mdp-rover-alice")).encode())
    time.sleep(0.3 * LENT)
    verifie(r.recv(17) == b"HTTP/1.1 200 OK\r\n", "vidage : rover d'alice accepté")
    gros = trame(1077, 1000, 5)
    for k in range(14):
        src.sendall(gros)
        time.sleep(0.02 * LENT)
    time.sleep(0.5 * LENT)
    src.close()
    verifie(attendre_journal(travail, "dropping due to closed source"), "vidage : fin de la source")
    # alice a 1 session au plus : la précédente se vide encore, sa place est déjà rendue.
    d, e = requete(("GET /NEAR HTTP/1.0\r\nAuthorization: Basic %s\r\n\r\n"
                    % b64("alice", "mdp-rover-alice")).encode(), port=PORT_VIDAGE)
    verifie(tete(d) == "HTTP/1.1 200 OK", "vidage : place de session rendue dès le début de la fermeture (%r)" % tete(d))
    ecrire(travail, "rover.auth", COMPTES.replace("group:nord:BASE1,NEAR", "group:nord:NEAR"))
    verifie(recharger(travail, proc, "Reloading rover accounts"), "vidage : rechargement")
    verifie(attendre_journal(travail, "rover session no longer allowed after reload, dropping"),
            "vidage : rover en train de vider sa file, droit retiré : fermé")
    r.close()


# Instance « ouvertes-avant » : réglages par défaut du bannissement (5 échecs en 60 s, 60 s) et du
# délai de lecture (60 s : les connexions ouvertes d'avance restent ouvertes pendant l'essai).
CONFIG_OUVERTES = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
rover_auth_file: rover.auth
log: caster.log
log_level: INFO
""" % (PORT + 3)


def scenarios_ouvertes_avant(travail, proc):
    """Bannissement et connexions ouvertes d'avance (relecture du 02/12/2026). Une adresse ouvre
    ses connexions AVANT de se tromper 5 fois : une fois bannie, ses requêtes sur ces connexions
    sont fermées sans réponse et sans calcul d'empreinte, bon mot de passe ou non. Avant la
    correction, chacune restait un essai de mot de passe de plus (une empreinte calculée par
    essai : de quoi geler le caster depuis une seule adresse) et un bon mot de passe était servi
    pendant le bannissement."""
    port = PORT + 3
    adresse = "127.0.0.46"

    def faux_rover():
        return ("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                % b64("alice", "mdp-faux-rover")).encode()
    src = cnx(port)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    d, e = lire(src, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "ouvertes-avant : source BASE1 acceptée")
    src.sendall(trame(1077, 60, 1))
    nb_rafale = 40
    avant = [cnx(port, adresse) for _ in range(nb_rafale + 4)]
    # L'une d'elles a déjà commencé sa requête (en-têtes en cours) avant le bannissement.
    avant[nb_rafale + 3].sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n")
    time.sleep(0.3 * LENT)
    c0 = cpu(proc.pid)
    for k in range(5):
        d, e = requete(faux_rover(), port, adresse)
        verifie(refus_rover(d), "ouvertes-avant : échec %d : 401" % (k + 1))
    verifie(attendre_journal(travail, "banned for 60 seconds after 5 failed authentications"),
            "ouvertes-avant : adresse bannie après 5 échecs")
    c5 = cpu(proc.pid) - c0
    # 40 mots de passe faux d'un coup sur des connexions ouvertes avant : aucune réponse, et aucun
    # calcul d'empreinte (processeur : moins que pour les 5 échecs, qui en ont coûté 5).
    c0 = cpu(proc.pid)
    for s in avant[:nb_rafale]:
        s.sendall(faux_rover())
    muettes = 0
    for s in avant[:nb_rafale]:
        d, e = lire(s, 5)
        muettes += d == b"" and e == "EOF"
        s.close()
    c40 = cpu(proc.pid) - c0
    verifie(muettes == nb_rafale, "ouvertes-avant : %d requêtes d'une adresse bannie sur des connexions ouvertes avant : "
            "fermées sans réponse (%d)" % (nb_rafale, muettes))
    verifie(c40 < c5, "ouvertes-avant : aucun calcul d'empreinte pour ces %d requêtes (%.0f ms de processeur, "
            "%.0f ms pour les 5 échecs)" % (nb_rafale, c40 * 1000, c5 * 1000))
    essais = (("source, mot de passe faux", b"SOURCE mdp-faux-source /BASE2\r\n\r\n"),
              ("source, bon mot de passe", b"SOURCE mdp-essai-deux /BASE2\r\n\r\n"),
              ("rover, bon compte", ("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                                     % b64("eve", "mdp-rover-eve")).encode()),
              ("rover, bon compte, requête commencée avant", ("Authorization: Basic %s\r\n\r\n"
                                                              % b64("eve", "mdp-rover-eve")).encode()))
    for k, (nom, octets) in enumerate(essais):
        s = avant[nb_rafale + k]
        s.sendall(octets)
        d, e = lire(s, 2)
        s.close()
        verifie(d == b"" and e == "EOF", "ouvertes-avant : %s, sur une connexion ouverte avant le bannissement : "
                "fermée sans un octet (reçu %r, %s)" % (nom, d[:40], e))
    src.sendall(trame(1077, 60, 2))
    time.sleep(0.2 * LENT)
    j = journal(travail)
    verifie("livesource BASE2" not in j and "rover account eve accepted" not in j and "subscription done" not in j,
            "ouvertes-avant : journal : aucune source ni aucun rover de l'adresse bannie accepté")
    verifie(j.count("rover authentication failed for BASE1") == 5,
            "ouvertes-avant : journal : 5 contrôles d'identifiants en tout, aucun après le bannissement (%d)"
            % j.count("rover authentication failed for BASE1"))
    # Les autres adresses sont servies ; la source, connectée avant, continue.
    r = cnx(port, "127.0.0.47")
    r.sendall(("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
               % b64("eve", "mdp-rover-eve")).encode())
    d, e = lire(r, 3, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "ouvertes-avant : une autre adresse reste servie")
    r.close()
    src.close()


GARDES_FIN = []


def apres_acces(journaux):
    verifie(re.search(r"Closing \d+ held connection\(s\) of banned addresses", journaux) is not None,
            "accès : connexion gardée fermée par le caster à l'arrêt")
    for c in GARDES_FIN:
        c.close()


def cpu(pid):
    """Secondes de processeur (utilisateur + système) consommées par le processus."""
    champs = open("/proc/%d/stat" % pid).read().rsplit(")", 1)[1].split()
    return (int(champs[11]) + int(champs[12])) / os.sysconf("SC_CLK_TCK")


def delai_inactif():
    """idle_max_delay de l'instance « inactif » (s), plus long sous valgrind."""
    return 2 if LENT == 1 else 8


def fichiers_inactif():
    config = ("listen:\n  - port: %d\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\nlog: caster.log\n"
              "log_level: INFO\nidle_max_delay: %d\n" % (PORT + 3, delai_inactif()))
    # Journaux des jours passés (journaux.md § 6) : effacés au démarrage pour qu'aucune ligne ne dépasse 182 jours
    # (log_retention_days par défaut) ; les autres noms et les jours récents sont gardés.
    # Aucune ligne ne doit dépasser 182 jours (décision du propriétaire du 05/12/2026) : le
    # dernier jour gardé est aujourd'hui moins 180 (ses lignes ont au plus 181 jours à la purge
    # suivante) ; aujourd'hui moins 181, moins 182 (gardé avant cette décision) et moins 183
    # sont effacés. Le journal laissé avant-hier (caster arrêté à minuit) prend son nom daté au
    # démarrage.
    hier = jour_local(1)
    return [("caster.yaml", config), ("sourcetable.dat", SOURCETABLE),
            ("caster.log", "avant-hier\n", midi_local(2)),
            ("caster.log.2020-01-01", "ancien\n"), ("caster.log." + hier, "hier\n"),
            ("caster.log." + jour_local(180), "dernier jour gardé\n"),
            ("caster.log." + jour_local(181), "premier jour effacé\n"),
            ("caster.log." + jour_local(182), "ancienne limite\n"), ("caster.log." + jour_local(183), "trop vieux\n"),
            ("caster.log.2020-1-01", "autre nom\n"), ("autre.log.2020-01-01", "autre journal\n")]


def midi_local(jours):
    """Midi local, `jours` jours avant aujourd'hui (horodatage)."""
    d = datetime.date.today() - datetime.timedelta(days=jours)
    return time.mktime((d.year, d.month, d.day, 12, 0, 0, 0, 0, -1))


def jour_local(jours):
    """« AAAA-MM-JJ » du jour local, `jours` jours avant aujourd'hui."""
    return (datetime.date.today() - datetime.timedelta(days=jours)).isoformat()


def scenarios_inactif(travail, proc):
    """Deux règles que seuls le banc et ses sondes essayaient (trous relevés par mutation à la
    relecture du 02/12/2026 : « rover inactif jamais coupé » et « ligne GGA sans borne »
    passaient tous les essais du dépôt). Rovers sur le point de montage virtuel NEAR, qui
    n'envoie rien tant qu'aucune base n'est choisie."""
    port = PORT + 3
    d = delai_inactif()
    demande = b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
    # Ligne montante : 512 octets acceptés, le 513ᵉ ferme la connexion (ntrip.md § 2.3).
    r = cnx(port)
    r.sendall(demande)
    t, e = lire(r, 3, jusqua=b"\r\n\r\n")
    verifie(tete(t) == "HTTP/1.1 200 OK", "inactif : rover sur le point de montage virtuel : 200")
    r.sendall(b"a" * 512 + b"\n")
    t, e = lire(r, 0.5)
    verifie(e == "DÉLAI" and "client line exceeds" not in journal(travail),
            "inactif : ligne montante de 512 octets : acceptée")
    r.sendall(b"b" * 513)
    t, e = lire(r, 2)
    r.close()
    verifie(e == "EOF" and attendre_journal(travail, "client line exceeds 512 bytes"),
            "inactif : ligne montante de 513 octets : connexion fermée")
    # Rover à qui rien n'est envoyé : coupé après idle_max_delay (à la seconde suivante).
    r = cnx(port)
    r.sendall(demande)
    t0 = time.monotonic()
    t, e = lire(r, 3, jusqua=b"\r\n\r\n")
    ferme = None
    while time.monotonic() - t0 < 3 * d + 4:
        if select.select([r], [], [], 0.2)[0]:
            try:
                if r.recv(100) == b"":
                    ferme = time.monotonic() - t0
                    break
            except OSError:
                ferme = time.monotonic() - t0
                break
    r.close()
    verifie(ferme is not None and d <= ferme <= d + 3 + (LENT > 1) * d,
            "inactif : rover sans envoi coupé après idle_max_delay (%s s, délai %d s)"
            % ("jamais" if ferme is None else "%.1f" % ferme, d))
    verifie(re.search(r"last_send: \d+ seconds ago, max %d, dropping" % d, journal(travail)) is not None,
            "inactif : journal : last_send … dropping")
    # Effacement des vieux journaux au démarrage (journaux.md § 6).
    restes = sorted(os.listdir(travail))
    verifie("caster.log.2020-01-01" not in restes and "caster.log." + jour_local(183) not in restes
            and "caster.log." + jour_local(1) in restes
            and "caster.log.2020-1-01" in restes and "autre.log.2020-01-01" in restes,
            "inactif : journaux de plus de 182 jours effacés au démarrage, les autres gardés (%s)"
            % ", ".join(n for n in restes if ".log." in n))
    # La borne : aucune ligne ne dépasse 182 jours.
    verifie("caster.log." + jour_local(180) in restes,
            "inactif : borne : le journal d'aujourd'hui moins 180 jours est gardé")
    verifie("caster.log." + jour_local(181) not in restes,
            "inactif : borne : le journal d'aujourd'hui moins 181 jours est effacé")
    verifie("caster.log." + jour_local(182) not in restes,
            "inactif : borne : le journal d'aujourd'hui moins 182 jours (ancienne limite) est effacé")
    verifie("Log files: 4 file(s) older than 182 days removed" in journal(travail),
            "inactif : journal : Log files: 4 file(s) older than 182 days removed")
    avant_hier = journal(travail, "caster.log." + jour_local(2)) if "caster.log." + jour_local(2) in restes else ""
    verifie(avant_hier == "avant-hier\n" and "avant-hier" not in journal(travail, tournes=False),
            "inactif : journal laissé d'avant-hier renommé au démarrage (%r)" % avant_hier)
    # Chemins des journaux changés au rechargement : pas appliqués (redémarrage), une ligne
    # WARNING à chaque rechargement qui les change encore ; le chemin de départ reste la référence.
    config = fichiers_inactif()[0][1]
    motif = "log or access_log path changed: restart the caster to apply it"
    ecrire(travail, "caster.yaml", config.replace("log: caster.log", "log: autre.log\naccess_log: acces.log"))
    verifie(recharger(travail, proc, motif) and not os.path.exists(os.path.join(travail, "autre.log"))
            and not os.path.exists(os.path.join(travail, "acces.log")),
            "inactif : log et access_log changés au rechargement : WARNING, journaux gardés")
    verifie(recharger(travail, proc, motif), "inactif : rechargé encore changé : WARNING de nouveau")
    ecrire(travail, "caster.yaml", config)
    verifie(recharger(travail, proc, "Reloading blocklist") and journal(travail).count(motif) == 2,
            "inactif : chemins revenus à ceux du démarrage : plus de WARNING (%d)" % journal(travail).count(motif))


# Instance « filtre » : rtcm_filter sur NEAR4 (docs/contrats/rtcm-filtre.md), port PORT + 3.
FILTRE_NEAR4 = """rtcm_filter:
  - apply: NEAR4
    pass: 1005,1006,1033,1074
    convert:
      - types: 1077,1087,1097,1107,1117,1127,1137,1075
        conversion: msm7_4
"""
SOURCETABLE_FILTRE = SOURCETABLE + "STR;NEAR4;Proche MSM4;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n"


def config_filtre(filtre):
    return ("listen:\n  - port: %d\n    ip: 127.0.0.1\nsource_auth_file: source.auth\nsourcetable_file: sourcetable.dat\n"
            "log: caster.log\nlog_level: INFO\nidle_max_delay: 30\nban_failures: 0\n%s" % (PORT + 3, filtre))


def vecteurs_msm():
    """Paires (MSM7, MSM4 attendu ou None) enregistrées sur l'actuel (tests/donnees/msm7-msm4.txt)."""
    paires = []
    chemin = os.path.join(os.path.dirname(os.path.abspath(__file__)), "donnees", "msm7-msm4.txt")
    for ligne in open(chemin):
        if ligne.startswith("#") or not ligne.strip():
            continue
        e, s = ligne.split()
        paires.append((bytes.fromhex(e), None if s == "-" else bytes.fromhex(s)))
    return paires


def saturer_msm4(e7, e4):
    """Écart voulu (rtcm-filtre.md § 3.3) : le MSM4 de l'actuel `e4`, où chaque pseudo-distance,
    phase ou C/N0 que l'actuel a tronquée hors de la plage MSM4 est remplacée par la valeur
    saturée de ce caster ; CRC refait. Rend (trame, nombre de valeurs remplacées)."""
    if e4 is None:
        return None, 0
    m7 = int.from_bytes(e7[3:-3], "big")
    l7 = 8 * (len(e7) - 6)
    m4 = bytearray(e4[3:-3])

    def lire(pos, nb):
        return (m7 >> (l7 - pos - nb)) & ((1 << nb) - 1)

    def signe(v, nb):
        return v - (1 << nb) if v >> (nb - 1) else v

    def ecrire(pos, nb, v):
        for k in range(nb):
            o, b = divmod(pos + k, 8)
            m4[o] = (m4[o] & ~(0x80 >> b)) | ((v >> (nb - 1 - k)) & 1) << (7 - b)

    def arrondi(x, d):
        return (2 * x + d) // (2 * d)

    nsat = sum(lire(73 + k, 1) for k in range(64))
    nsig = sum(lire(137 + k, 1) for k in range(32))
    ncel = sum(lire(169 + k, 1) for k in range(nsat * nsig))
    cel7 = 169 + nsat * nsig + 36 * nsat
    cel4 = 169 + nsat * nsig + 18 * nsat
    n = 0
    for k in range(ncel):
        for p7, nb7, p4, nb4, d in ((cel7 + 20 * k, 20, cel4 + 15 * k, 15, 32),
                                    (cel7 + 20 * ncel + 24 * k, 24, cel4 + 15 * ncel + 22 * k, 22, 4)):
            v = signe(lire(p7, nb7), nb7)
            borne = (1 << (nb4 - 1)) - 1
            r = -borne - 1 if v == -(1 << (nb7 - 1)) else max(-borne, min(borne, arrondi(v, d)))
            if (arrondi(v, d) - r) % (1 << nb4):
                ecrire(p4, nb4, r & ((1 << nb4) - 1))
                n += 1
        v = lire(cel7 + 55 * ncel + 10 * k, 10)
        r = 0 if v == 0 else max(1, min(63, arrondi(v, 16)))
        if (arrondi(v, 16) - r) % 64:
            ecrire(cel4 + 42 * ncel + 6 * k, 6, r)
            n += 1
    t = e4[:3] + bytes(m4)
    c = crc24q(t)
    return t + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF]), n


def scenarios_filtre(travail, proc):
    """NEAR4 : base la plus proche (GGA), MSM7 converti en MSM4 octet pour octet comme l'actuel,
    types gardés ou jetés ; rovers sans filtre inchangés ; filtre gardé par un rover au
    rechargement ; rtcm_filter en double refusé au rechargement."""
    port = PORT + 3
    paires = vecteurs_msm()
    s = cnx(port)
    s.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
    d, e = lire(s, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"ICY 200 OK"), "filtre : source BASE1 acceptée")
    p1005 = trame(1005, 19)
    s.sendall(p1005)
    time.sleep(0.2)

    def rover_filtre(montage, gga_entete):
        r = cnx(port)
        entete = "Ntrip-GGA: %s\r\n" % gga_vbs(48.85, 2.35).decode().strip() if gga_entete else ""
        r.sendall(("GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n%s\r\n" % (montage, entete)).encode())
        d, e = lire(r, 2, jusqua=b"\r\n\r\n")
        verifie(tete(d) == "HTTP/1.1 200 OK", "filtre : rover %s : 200" % montage)
        if montage.startswith("NEAR") and not gga_entete:
            r.sendall(gga_vbs(48.86, 2.36))
        return r, d.partition(b"\r\n\r\n")[2]  # la 1005 suit parfois la réponse dans la même lecture
    a, debut_a = rover_filtre("NEAR4", True)    # GGA dans l'en-tête
    b, debut_b = rover_filtre("NEAR4", False)   # GGA dans le flux
    n, _ = rover_filtre("BASE1", False)         # sans filtre
    for r, debut, nom in ((a, debut_a, "en-tête"), (b, debut_b, "flux")):
        d, e = lire(r, 2, n=len(p1005) - len(debut))
        verifie(debut + d == p1005, "filtre : NEAR4 (GGA dans le %s) : base choisie, sa 1005 d'abord" % nom)
    # MSM7 connus : MSM4 de l'actuel, octet pour octet, hors l'écart voulu de saturation
    # (rtcm-filtre.md § 3.3 : 144 + 192 + 247 valeurs, comme tests/test_msm.c) ; rien quand
    # l'actuel n'envoie rien.
    envoye = b""
    attendu = b""
    satures = 0
    for e7, e4 in paires:
        s.sendall(e7)
        envoye += e7
        x, nb = saturer_msm4(e7, e4)
        attendu += x or b""
        satures += nb
    verifie(satures == 144 + 192 + 247, "filtre : écart voulu : %d valeurs saturées dans les vecteurs" % satures)
    for r, nom in ((a, "en-tête"), (b, "flux")):
        d, e = lire(r, 3, n=len(attendu))
        verifie(d == attendu, "filtre : NEAR4 (%s) : %d MSM7 convertis comme l'actuel, saturation à part "
                "(%d octets sur %d)" % (nom, sum(1 for _, x in paires if x), len(d), len(attendu)))
    d, e = lire(n, 3, n=len(envoye))
    verifie(d == envoye, "filtre : rover de BASE1 (sans filtre) : flux inchangé")
    echecs_attendus = sum(1 for _, x in paires if x is None)
    verifie(attendre_journal(travail, "Unable to convert MSM7 packet to MSM4") and
            journal(travail).count("Unable to convert MSM7 packet to MSM4") == 2 * echecs_attendus,
            "filtre : une ligne « Unable to convert » par rover et par MSM7 non convertible")
    # Types gardés, jetés ; CRC faux ; octets hors trame.
    t1033, t1013, t1074 = trame(1033, 30), trame(1013, 20), trame(1074, 40)
    faux_msm7 = paires[0][0][:-1] + bytes([paires[0][0][-1] ^ 1])
    faux_1005 = p1005[:-1] + bytes([p1005[-1] ^ 1])
    s.sendall(t1013 + t1033 + b"pas du RTCM\r\n" + faux_msm7 + faux_1005 + t1074)
    d, e = lire(a, 2, n=len(t1033) + len(faux_1005) + len(t1074))
    verifie(d == t1033 + faux_1005 + t1074,
            "filtre : 1033 et 1074 gardés, 1005 au CRC faux gardée, 1013, hors trame et MSM7 au CRC faux jetés")
    lire(b, 0.5)
    lire(n, 0.5)
    # Une trame illisible pour 19 rovers filtrés : 16 lignes au plus, puis une ligne de bilan
    # (écart voulu, rtcm-filtre.md § 4).
    autres = [rover_filtre("NEAR4", True)[0] for _ in range(17)]
    time.sleep(0.3)
    avant = journal(travail).count("Unable to convert MSM7 packet to MSM4")
    illisible = next(x for x, y in paires if y is None and x[3] == 0x43)
    s.sendall(illisible)
    verifie(attendre_journal(travail, "RTCM: unable to convert MSM7 packet for 3 more clients of BASE1") and
            journal(travail).count("Unable to convert MSM7 packet to MSM4") == avant + 16,
            "filtre : trame illisible pour 19 rovers : 16 lignes et une ligne de bilan")
    for r in autres:
        r.close()
    # Rechargement : filtre retiré ; a garde le sien, un nouveau rover NEAR4 reçoit le MSM7.
    ecrire(travail, "caster.yaml", config_filtre(""))
    verifie(recharger(travail, proc, "Reloading configuration"), "filtre : rechargement sans rtcm_filter")
    time.sleep(0.2)
    c, debut_c = rover_filtre("NEAR4", True)
    lire(c, 1, n=len(p1005) - len(debut_c))
    e7, e4 = paires[0][0], saturer_msm4(*paires[0])[0]
    s.sendall(e7)
    d, e = lire(a, 2, n=len(e4))
    verifie(d == e4, "filtre : rechargement : le rover déjà servi garde son filtre (comme l'actuel)")
    d, e = lire(c, 2, n=len(e7))
    verifie(d == e7, "filtre : rechargement : un nouveau rover NEAR4 n'a plus de filtre")
    # Deux rtcm_filter sur le même point de montage : configuration refusée, la précédente reste.
    ecrire(travail, "caster.yaml", config_filtre(FILTRE_NEAR4 + FILTRE_NEAR4.replace("rtcm_filter:\n", "")))
    verifie(recharger(travail, proc, "Can't parse configuration"), "filtre : rtcm_filter en double : refusé")
    for r in (a, b, n, c, s):
        r.close()


def rover_requete(utilisateur, mdp):
    return ("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
            % b64(utilisateur, mdp)).encode()


# ---- API d'administration JSON (docs/contrats/admin-api.md § 1 à § 3). Ports PORT + 3 (admin
# permise) et PORT + 4 (no_adm). Le mot de passe d'administration contient « + » et « - » : il
# est lu sans décodage (« + » reste « + », « %2D » n'est pas « - »), comme l'actuel.
PORT_API = PORT + 3
MDP_API = "mdp+essai-api-adm"
CONFIG_API = """listen:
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
%s""" % (PORT_API, PORT_API + 1, "%s")
AUTH_API = "chef:surveillant:%s\nBASE1:base1:mdp-essai-un\n" % MDP_API
SECRETS_API = [MDP_API, "mdp-essai-un", "mdp-faux-api", "mdp-rover-factice", "jeton-factice"]
JSON_PAGES = ("net", "rtcm", "sourcetables", "livesources", "nodes", "mem")


def fichiers_api(cles="", ban="ban_failures: 0\n"):
    return [("caster.yaml", CONFIG_API % (ban + cles)), ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH_API)]


def api_get(chemin, entete="", port=PORT_API):
    return requete("GET /%s HTTP/1.1\r\nHost: essai\r\n%s\r\n" % (chemin, entete), port=port)


def api_post(chemin, corps="", entete="", port=PORT_API, delai=1.5):
    """POST ; rend (réponse, état) lus pendant `delai` s (reload, drop : connexion laissée ouverte)."""
    s = cnx(port)
    s.sendall(("POST /%s HTTP/1.1\r\nHost: essai\r\nContent-Type: application/x-www-form-urlencoded\r\n"
               "Content-Length: %d\r\n%s\r\n%s" % (chemin, len(corps), entete, corps)).encode("latin-1"))
    d, e = lire(s, delai)
    s.close()
    return d, e


def entetes(d):
    return d.partition(b"\r\n\r\n")[0].decode("latin-1")


def refus_api(d, e, code, defi, texte):
    t = entetes(d)
    verifie(tete(d) == "HTTP/1.1 %s" % code and e == "EOF", "%s : %s, fermée (%r, %s)" % (texte, code, d[:40], e))
    verifie(t.endswith("Connection: close\r\nWWW-Authenticate: Basic realm=\"/adm\"") if defi
            else "WWW-Authenticate" not in t and t.endswith("Connection: close"),
            "%s : WWW-Authenticate %s" % (texte, "présent, après Connection" if defi else "absent"))
    verifie(d.endswith(b"\r\n\r\n"), "%s : en-têtes seuls" % texte)


def json_api(d, texte):
    """Réponse 200 JSON : en-têtes de l'actuel, longueur juste, corps relu ; rend l'objet."""
    t = entetes(d)
    verifie(tete(d) == "HTTP/1.1 200 OK", "%s : 200 (%r)" % (texte, d[:40]))
    verifie(re.search(r"\r\nContent-Length: \d+\r\nContent-Type: application/json\r\nConnection: close$", t)
            is not None, "%s : en-têtes (%r)" % (texte, t))
    verifie(corps_conforme(d), "%s : Content-Length" % texte)
    try:
        return json.loads(d.partition(b"\r\n\r\n")[2])
    except ValueError:
        verifie(False, "%s : JSON lisible" % texte)
        return None


def scenarios_api(travail, proc):
    q = "user=surveillant&password=%s" % MDP_API
    # L'API répond : le démarrage ne doit pas avoir annoncé le contraire sur la sortie d'erreur
    # (ancien message « API d'administration non servie à cette étape », périmé depuis l'étape 7).
    d, e = api_get("adm/api/v1/net?%s" % q)
    json_api(d, "api : servie dès le démarrage")
    verifie("API d'administration non servie" not in journal(travail, "sortie.txt"),
            "api : la sortie d'erreur du démarrage ne dit pas que l'API d'administration n'est pas servie")
    # Sans identifiants : 401 avec WWW-Authenticate ; mauvais mot de passe : 401 sans.
    d, e = api_get("adm/api/v1/net")
    refus_api(d, e, "401 Unauthorized", True, "api : sans identifiants")
    d, e = api_get("adm/api/v1/net?user=surveillant&password=mdp-faux-api")
    refus_api(d, e, "401 Unauthorized", False, "api : mauvais mot de passe")
    d, e = api_get("adm/api/v1/net?user=autre&password=%s" % MDP_API)
    refus_api(d, e, "401 Unauthorized", False, "api : mauvais utilisateur")
    # Aucun décodage : « %2D » n'est pas « - », « + » reste « + ».
    d, e = api_get("adm/api/v1/net?user=surveillant&password=%s" % MDP_API.replace("-", "%2D"))
    refus_api(d, e, "401 Unauthorized", False, "api : %2D non décodé")
    d, e = api_get("adm/api/v1/net?user=surveillant&password=%s" % MDP_API.replace("+", "%2B"))
    refus_api(d, e, "401 Unauthorized", False, "api : %2B non décodé")
    # Une source et un rover, pour /net, /rtcm, /livesources.
    src = cnx(PORT_API)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai-api\r\n\r\n")
    d, e = lire(src, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "api : SOURCE acceptée")
    src.sendall(trame(1005, 19) + trame(1077, 40) + trame(1077, 40))
    vivante = []

    def post(chemin, corps="", entete=""):
        """api_post qui nourrit d'abord la source (une trame 1077 après les relevés) : drop et
        reload laissent la connexion ouverte, chaque POST dure 1,5 s × LENT (12 s sous valgrind),
        et une source muette serait coupée au bout de ntripsrv_default_read_timeout (60 s),
        emportant le rover avec elle avant le drop."""
        if vivante:
            src.sendall(vivante[0])
        return api_post(chemin, corps, entete)
    rov = cnx(PORT_API)
    rov.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP rover-api\r\n"
                b"Ntrip-GGA: $GPGGA,120000.00,4851.000,N,00221.000,E,1,08,0.9,35.0,M,47.0,M,,*52\r\n\r\n")
    d, e = lire(rov, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "api : rover accepté")
    recu_rover = len(d)
    rov.sendall(b"$GPGGA,120000.00,4851.000,N,00221.000,E,1,08,0.9,35.0,M,47.0,M,,*00\r\n"
                b"$GPGGA,120001.00,4851.000,N,00221.000,E,1,08,0.9,35.0,M,47.0,M,,*53\r\n")
    time.sleep(0.2 * LENT)
    t1077 = trame(1077, 40, 3)
    src.sendall(t1077)
    d, e = lire(rov, 1, n=len(t1077))
    verifie(d == t1077, "api : rover : trame reçue")
    recu_rover += len(d)
    time.sleep(0.2 * LENT)
    vivante.append(t1077)
    pages = {}
    for p in JSON_PAGES:
        d, e = api_get("adm/api/v1/%s?%s" % (p, q))
        pages[p] = json_api(d, "api : GET %s" % p)
        verifie(e == "EOF", "api : GET %s : fermée" % p)
        verifie(not d.endswith(b"\n"), "api : GET %s : pas de fin de ligne" % p)
    verifie(pages["nodes"] == {}, "api : nodes vide")
    verifie(pages["mem"] == {"err": "no malloc stats available"}, "api : mem (%r)" % pages["mem"])
    net = pages["net"] or {}
    sources = [v for v in net.values() if v.get("type") == "source"]
    clients = [v for v in net.values() if v.get("type") == "client"]
    verifie(len(sources) == 1 and sources[0].get("mountpoint") == "BASE1"
            and sources[0].get("wildcard") is False and sources[0].get("sent_bytes") == 0,
            "api : net : la source (%r)" % sources)
    verifie(len(clients) == 1 and clients[0].get("mountpoint") == "BASE1"
            and clients[0].get("user_agent") == "NTRIP rover-api" and clients[0].get("gga", {}).get("count") == 2
            and clients[0].get("gga", {}).get("bad_count") == 1 and clients[0].get("gga", {}).get("nsats") == 8
            and clients[0].get("gga", {}).get("utc") == "120001.00", "api : net : le rover et sa GGA (%r)" % clients)
    # sent_bytes d'un client : en-têtes de la réponse et données, à l'octet (ecarts-voulus.txt).
    verifie(len(clients) == 1 and clients[0].get("sent_bytes") == recu_rover,
            "api : net : sent_bytes du rover = %d octets reçus (%r)" % (recu_rover, clients and clients[0].get("sent_bytes")))
    verifie(all(str(v.get("id")) == k for k, v in net.items()), "api : net : clés = id")
    verifie(list(net.keys()) == sorted(net.keys(), key=int), "api : net : ordre croissant")
    verifie(all(v.get("local", {}).get("port") == PORT_API and v.get("ip") == "127.0.0.1"
                and str(v.get("start", "")).endswith("Z") for v in net.values()), "api : net : adresses, heure")
    verifie(not any("password" in json.dumps(v) or MDP_API in json.dumps(v) for v in net.values()),
            "api : net : aucun secret")
    rtcm = (pages["rtcm"] or {}).get("BASE1", {})
    verifie(rtcm.get("types") == "1005,1077" and rtcm.get("counts") == {"1005": 1, "1077": 3}
            and rtcm.get("packets") == 4 and "pos" in rtcm, "api : rtcm (%r)" % rtcm)
    tab = pages["sourcetables"] or [{}]
    verifie(len(tab) == 1 and tab[0].get("host") == "LOCAL" and tab[0].get("priority") == 90
            and set(tab[0].get("mountpoints", {})) == {"BASE1", "BASE2", "NEAR"}
            and tab[0]["mountpoints"]["NEAR"].get("virtual") is True, "api : sourcetables (%r)" % tab)
    vives = (pages["livesources"] or {}).get("LOCAL", {})
    verifie(vives.get("livesources", {}).get("BASE1", {}).get("nsubscribers") == 1
            and vives.get("livesources", {}).get("BASE1", {}).get("state") == "RUNNING"
            and vives.get("endpoints") == [], "api : livesources (%r)" % vives)
    # Nom annoncé par un rover (en-tête Authorization: Basic), sans contrôle des rovers : /net le
    # rend dans « user », tel quel et non vérifié (admin-api.md § 2.1, patch 0005) ; c'est par lui
    # que le hub relie l'appareil d'un rover à sa session. Le mot de passe n'apparaît jamais. Un
    # rover sans Authorization, ou dont l'Authorization n'est pas un Basic lisible, n'a pas de
    # « user » (et reste servi).
    verifie(len(clients) == 1 and "user" not in clients[0], "api : net : rover anonyme sans user (%r)" % clients)
    autres = []
    # Noms de la forme du hub (« rv-… » d'un appareil, « ws-… » de la passerelle WebSocket, 23
    # caractères au moins), en NTRIP 1 comme en NTRIP 2 : toujours par l'en-tête Authorization:
    # Basic, jamais par l'adresse. Valeurs factices.
    hub = {"rv1": ("rv-0123456789abcdef0123", 1), "rv2": ("rv-fedcba9876543210fedc", 2),
           "ws2": ("ws-00112233445566778899aabb", 2)}
    cas = [("nomme", 2, "Authorization: Basic %s\r\n" % b64("rover-essai-7", "mdp-rover-factice")),
           ("bearer", 2, "Authorization: Bearer jeton-factice\r\n"),
           ("illisible", 2, "Authorization: Basic !!!\r\n")]
    cas += [(k, v, "Authorization: Basic %s\r\n" % b64(u, "mdp-rover-factice")) for k, (u, v) in hub.items()]
    for nom, version, entete in cas:
        r = cnx(PORT_API)
        if version == 2:
            t = "GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP rover-%s\r\n%s\r\n"
        else:
            t = "GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP rover-%s\r\n%s\r\n"
        r.sendall((t % (nom, entete)).encode("latin-1"))
        d, e = lire(r, jusqua=b"\r\n\r\n" if version == 2 else b"\r\n")
        verifie(tete(d) == ("HTTP/1.1 200 OK" if version == 2 else "ICY 200 OK"),
                "api : rover %s (NTRIP %d) accepté sans contrôle des rovers (%r)" % (nom, version, d[:20]))
        autres.append(r)
    d, e = api_get("adm/api/v1/net?%s" % q)
    net2 = json_api(d, "api : net avec rovers nommés") or {}
    par_agent = {v.get("user_agent"): v for v in net2.values() if v.get("type") == "client"}
    nomme = par_agent.get("NTRIP rover-nomme", {})
    verifie(nomme.get("user") == "rover-essai-7",
            "api : net : user = nom annoncé par le rover (%r)" % {k: nomme.get(k) for k in ("id", "user", "mountpoint")})
    for k, (u, v) in hub.items():
        x = par_agent.get("NTRIP rover-%s" % k, {})
        verifie(x.get("user") == u and len(x.get("user") or "") >= 23,
                "api : net : user du hub en NTRIP %d (%r)" % (v, {c: x.get(c) for c in ("id", "user", "mountpoint")}))
    verifie("user" not in par_agent.get("NTRIP rover-bearer", {"user": 1})
            and "user" not in par_agent.get("NTRIP rover-illisible", {"user": 1}),
            "api : net : pas de user sans Basic lisible")
    verifie("user" not in par_agent.get("NTRIP rover-api", {"user": 1}), "api : net : rover anonyme toujours sans user")
    verifie("mdp-rover-factice" not in d.decode("latin-1") and "jeton-factice" not in d.decode("latin-1"),
            "api : net : aucun mot de passe de rover")
    for r in autres:
        r.close()
    # Retour à un seul rover avant la suite (compteurs d'abonnés).
    fin = time.time() + 5 * LENT
    while time.time() < fin:
        d, e = api_get("adm/api/v1/net?%s" % q)
        n = json_api(d, "api : net après départ des rovers nommés") or {}
        if sum(1 for v in n.values() if v.get("type") == "client") == 1:
            break
        time.sleep(0.1)
    verifie(sum(1 for v in n.values() if v.get("type") == "client") == 1, "api : rovers nommés partis")
    # Chemin inconnu : 404 ; page POST demandée en GET : 405 ; page GET en POST : 405.
    d, e = api_get("adm/api/v1/inconnu?%s" % q)
    refus_api(d, e, "404 Not Found", False, "api : chemin inconnu")
    d, e = api_get("adm/api/v1/reload?%s" % q)
    refus_api(d, e, "405 Method Not Allowed", False, "api : GET reload")
    d, e = post("adm/api/v1/net", q)
    refus_api(d, e, "405 Method Not Allowed", False, "api : POST net")
    # Authorization non admise (admin_header_auth éteint) : Basic juste → 404, faux → 401 + défi.
    d, e = api_get("adm/api/v1/net", "Authorization: Basic %s\r\n" % b64("surveillant", MDP_API))
    refus_api(d, e, "404 Not Found", False, "api : Basic juste, en-tête non admis")
    d, e = api_get("adm/api/v1/net", "Authorization: Basic %s\r\n" % b64("surveillant", "mdp-faux-api"))
    refus_api(d, e, "401 Unauthorized", True, "api : Basic faux")
    # /adm/net : Basic seulement.
    d, e = api_get("adm/net", "Authorization: Basic %s\r\n" % b64("surveillant", MDP_API))
    ancienne = json_api(d, "api : /adm/net")
    hors_adm = {k for k, v in net.items() if v.get("type") != "adm"}
    verifie(ancienne is not None and hors_adm == {k for k, v in ancienne.items() if v.get("type") != "adm"},
            "api : /adm/net : mêmes connexions")
    d, e = api_get("adm/net")
    refus_api(d, e, "401 Unauthorized", True, "api : /adm/net sans identifiants")
    d, e = api_get("adm/net?%s" % q)
    refus_api(d, e, "401 Unauthorized", True, "api : /adm/net, identifiants dans l'adresse ignorés")
    d, e = api_get("adm/net", "Authorization: Basic %s\r\n" % b64("surveillant", "mdp-faux-api"))
    refus_api(d, e, "401 Unauthorized", True, "api : /adm/net, Basic faux")
    d, e = post("adm/net", q)
    refus_api(d, e, "405 Method Not Allowed", False, "api : POST /adm/net")
    # POST : identifiants dans l'adresse, en Basic, ou absents → 400 ; mauvais → 401 ; sync → 401.
    d, e = post("adm/api/v1/reload?%s" % q)
    refus_api(d, e, "400 Bad Request", False, "api : POST, identifiants dans l'adresse")
    d, e = post("adm/api/v1/reload", "", "Authorization: Basic %s\r\n" % b64("surveillant", MDP_API))
    refus_api(d, e, "400 Bad Request", False, "api : POST, identifiants en Basic")
    d, e = post("adm/api/v1/reload")
    refus_api(d, e, "400 Bad Request", False, "api : POST sans identifiants")
    d, e = post("adm/api/v1/reload", "user=surveillant&password=mdp-faux-api")
    refus_api(d, e, "401 Unauthorized", False, "api : POST, mauvais mot de passe")
    d, e = post("adm/api/v1/sync", q)
    refus_api(d, e, "401 Unauthorized", False, "api : POST sync")
    d, e = post("adm/api/v1/inconnu", q)
    refus_api(d, e, "404 Not Found", False, "api : POST chemin inconnu")
    # Paramètre en double : le premier compte (admin-api.md § 1.1).
    d, e = api_get("adm/api/v1/mem?user=surveillant&user=autre&password=%s" % MDP_API)
    json_api(d, "api : user en double, le premier juste")
    d, e = api_get("adm/api/v1/mem?user=autre&user=surveillant&password=%s" % MDP_API)
    refus_api(d, e, "401 Unauthorized", False, "api : user en double, le premier faux")
    d, e = api_get("adm/api/v1/mem?user=surveillant&password=%s&password=x" % MDP_API)
    json_api(d, "api : password en double, le premier juste")
    # Valeurs très longues : refusées sans plus.
    d, e = api_get("adm/api/v1/mem?user=surveillant&password=%s" % ("x" * 3000))
    refus_api(d, e, "401 Unauthorized", False, "api : mot de passe de 3000 octets")
    d, e = post("adm/api/v1/drop", q + "&id=" + "9" * 3000)
    verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api : drop, identifiant de 3000 chiffres : 0")
    # Corps d'un POST : 4096 octets admis, 4097 refusés (413) sans être lus.
    bourre = q + "&x="
    d, e = post("adm/api/v1/drop", bourre + "y" * (4096 - len(bourre)))
    verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api : corps de 4096 octets admis (%r)" % d[:30])
    d, e = post("adm/api/v1/drop", bourre + "y" * (4097 - len(bourre)))
    refus_api(d, e, "413 Content Too Large", False, "api : corps de 4097 octets")
    # drop de la connexion de la requête elle-même : 0, et la réponse arrive.
    d, e = api_get("adm/api/v1/net?%s" % q)
    moi = [v["id"] for v in (json_api(d, "api : net avant drop de soi") or {}).values() if v.get("type") == "adm"]
    if len(moi) == 1:
        d, e = post("adm/api/v1/drop", q + "&id=%d" % (moi[0] + 1))
        verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api : drop de sa propre connexion : 0 (%r)" % d[-20:])
    else:
        verifie(False, "api : une seule connexion adm (%r)" % moi)
    # reload : {"result": 0}, connexion laissée ouverte (comme l'actuel).
    d, e = post("adm/api/v1/reload", q)
    verifie(tete(d) == "HTTP/1.1 200 OK" and d.endswith(b"\r\n\r\n{\"result\": 0}\n") and corps_conforme(d),
            "api : reload (%r)" % d[-30:])
    verifie(e == "DÉLAI", "api : reload : connexion laissée ouverte (%s)" % e)
    # drop : identifiant inconnu, illisible, absent → 0 ; le rover → 1, coupé.
    for corps in ("&id=999999", "&id=abc", "", "&id=", "&id=-1"):
        d, e = post("adm/api/v1/drop", q + corps)
        verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api : drop %r : 0 (%r)" % (corps, d[-20:]))
    rid = clients[0]["id"] if clients else 0
    d, e = api_get("adm/api/v1/net?%s" % q)
    verifie(str(rid) in (json_api(d, "api : net avant drop du rover") or {}),
            "api : net avant drop : rover toujours là")
    d, e = post("adm/api/v1/drop", q + "&id=%d" % rid)
    verifie(d.endswith(b"\r\n\r\n{\"result\": 1}\n") and e == "DÉLAI", "api : drop du rover : 1 (%r, %s)" % (d[-20:], e))
    _, e = lire(rov, 2)
    verifie(e == "EOF", "api : rover coupé par drop")
    d, e = post("adm/api/v1/drop", q + "&id=%d" % rid)
    verifie(d.endswith(b"{\"result\": 0}\n"), "api : drop d'un rover déjà coupé : 0")
    d, e = api_get("adm/api/v1/net?%s" % q)
    net2 = json_api(d, "api : net après drop") or {}
    verifie(str(rid) not in net2 and len([v for v in net2.values() if v.get("type") == "source"]) == 1,
            "api : net après drop : rover parti, source restée")
    # Écoute no_adm : 404, journal.
    d, e = api_get("adm/api/v1/net?%s" % q, port=PORT_API + 1)
    refus_api(d, e, "404 Not Found", False, "api : écoute no_adm")
    verifie(attendre_journal(travail, "administration API refused on this listener"), "api : no_adm : journal")
    verifie("administration authentication failed" in journal(travail), "api : Basic faux : journal")
    verifie("Reloading configuration" not in journal(travail), "api : reload : pas de ligne « Reloading »")
    src.close()
    rov.close()


def scenarios_api_entete(travail, proc):
    # admin_header_auth: true, admin_url_credentials: false.
    bon = "Authorization: Basic %s\r\n" % b64("surveillant", MDP_API)
    for p in JSON_PAGES:
        d, e = api_get("adm/api/v1/%s" % p, bon)
        json_api(d, "api-entête : Basic, %s" % p)
    d, e = api_get("adm/api/v1/net", "Authorization: Bearer %s\r\n" % MDP_API)
    json_api(d, "api-entête : Bearer")
    d, e = api_get("adm/api/v1/net", "Authorization: Bearer mdp-faux-api\r\n")
    refus_api(d, e, "401 Unauthorized", True, "api-entête : Bearer faux")
    d, e = api_get("adm/api/v1/net", "Authorization: Basic %s\r\n" % b64("surveillant", "mdp-faux-api"))
    refus_api(d, e, "401 Unauthorized", True, "api-entête : Basic faux")
    d, e = api_get("adm/api/v1/net?user=surveillant&password=%s" % MDP_API)
    refus_api(d, e, "401 Unauthorized", False, "api-entête : identifiants dans l'adresse refusés")
    d, e = api_post("adm/api/v1/reload", "", "Authorization: Bearer %s\r\n" % MDP_API)
    verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api-entête : reload par Bearer (%r)" % d[-20:])
    d, e = api_post("adm/api/v1/drop", "id=424242", bon)
    verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api-entête : drop par Basic (%r)" % d[-20:])
    d, e = api_post("adm/api/v1/reload", "user=surveillant&password=%s" % MDP_API)
    refus_api(d, e, "401 Unauthorized", False, "api-entête : identifiants dans le corps refusés")
    # En-tête juste : un user= ou password= resté dans l'adresse ou le corps est ignoré.
    d, e = api_get("adm/api/v1/mem?user=x&password=mdp-faux-api", bon)
    json_api(d, "api-entête : user= de l'adresse ignoré avec un en-tête juste")
    d, e = api_post("adm/api/v1/drop", "user=x&id=424242", "Authorization: Bearer %s\r\n" % MDP_API)
    verifie(d.endswith(b"\r\n\r\n{\"result\": 0}\n"), "api-entête : user= du corps ignoré (%r)" % d[-20:])
    d, e = api_post("adm/api/v1/drop", "id=1" + "y" * 4097, bon)
    refus_api(d, e, "413 Content Too Large", False, "api-entête : corps de 4101 octets")
    j = journal(travail)
    verifie("administration authentication failed" in j, "api-entête : échec au journal")
    verifie("administration credentials in the URL or body refused" in j, "api-entête : refus au journal")


def scenarios_api_ban(travail, proc):
    # ban_failures: 2 : deux échecs du compte d'administration bannissent l'adresse ; le bon
    # compte n'a alors plus un octet (connexion retenue puis fermée), l'API comme le reste. Une autre adresse est servie.
    q = "user=surveillant&password=%s" % MDP_API
    d, e = api_get("adm/api/v1/mem?%s" % q)
    json_api(d, "api-ban : bon compte avant")
    for k in range(2):
        d, e = api_get("adm/api/v1/mem?user=surveillant&password=mdp-faux-api")
        refus_api(d, e, "401 Unauthorized", False, "api-ban : échec %d" % (k + 1))
    d, e = api_get("adm/api/v1/mem?%s" % q)
    verifie(d == b"", "api-ban : adresse bannie, bon compte sans réponse (%r, %s)" % (d[:30], e))
    d, e = api_post("adm/api/v1/reload", q)
    verifie(d == b"", "api-ban : POST d'une adresse bannie : rien (%r)" % d[:30])
    s = cnx(PORT_API, "127.0.0.2")
    s.sendall(("GET /adm/api/v1/mem?%s HTTP/1.1\r\n\r\n" % q).encode())
    d, e = lire(s)
    s.close()
    json_api(d, "api-ban : autre adresse servie")
    verifie(attendre_journal(travail, "banned"), "api-ban : bannissement au journal")


# ---------------------------------------------------------------------------------------------
# TLS (étape 9) : écoute TLS sur PORT + 3, écoute en clair sur PORT + 2. Certificats auto-signés
# faits ici, à chaque essai, par la commande openssl, dans un dossier temporaire effacé ensuite
# (jamais dans Git) ; le caster les lit dans son dossier de travail temporaire.
PORT_TLS = PORT + 3
PORT_TLS_CLAIR = PORT + 2
MDP_ADMIN_TLS = "mdp-essai-admin-tls"
# Instance « rotation » : les journaux tournent à minuit local pendant l'essai, entre l'événement
# et sa lecture (échec en CI de « api : Basic faux : journal », passé à minuit UTC). Ni SIGHUP ni
# option d'essai ne font tourner les journaux : seul le passage au lendemain local, vu par la
# minuterie d'une minute du caster. Le fuseau TZ du caster est donc choisi pour que minuit local
# tombe peu après le démarrage ; la première minute écoulée, les journaux tournent.
def tz_minuit_dans(secondes):
    """Fuseau POSIX (TZ) où il sera minuit local dans `secondes` s ; rend (TZ, jour local qui
    finit, « AAAA-MM-JJ »)."""
    maintenant = time.time()
    ecart = int(round((86400 - secondes - maintenant % 86400) % 86400))  # heure locale - UTC
    if ecart > 43200:
        ecart -= 86400
    a = abs(ecart)
    tz = "ESS%s%d:%02d:%02d" % ("-" if ecart > 0 else "+", a // 3600, a % 3600 // 60, a % 60)
    jour = datetime.datetime.fromtimestamp(maintenant + ecart, datetime.timezone.utc).date().isoformat()
    return tz, jour


def scenarios_rotation(travail, proc, jour):
    faux = "Authorization: Basic %s\r\n" % b64("surveillant", "mdp-faux-api")
    motif = "administration authentication failed"
    d, e = api_get("adm/api/v1/net", faux)
    refus_api(d, e, "401 Unauthorized", True, "rotation : Basic faux")
    verifie(attendre_journal(travail, motif), "rotation : Basic faux : journal, avant minuit")
    tourne = os.path.join(travail, "caster.log." + jour)
    verifie(not os.path.exists(tourne), "rotation : pas encore tourné à l'événement")
    avant_txt = journal(travail)
    avant_octets = len(journal_octets(travail))
    tourne_motif = "Log files rotated, previous day kept with suffix .%s" % jour
    verifie(attendre_journal(travail, tourne_motif, 120), "rotation : journaux tournés à minuit local (%s)" % jour)
    # La ligne est maintenant dans le fichier de la veille, plus dans le fichier courant.
    verifie(os.path.exists(tourne) and motif in open(tourne, errors="replace").read()
            and motif not in journal(travail, tournes=False),
            "rotation : la ligne est passée dans caster.log.%s" % jour)
    verifie(os.path.exists(os.path.join(travail, "access.log." + jour))
            and "GET /adm/api/v1/net" in journal(travail, "access.log")
            and "GET /adm/api/v1/net" not in journal(travail, "access.log", tournes=False),
            "rotation : journal d'accès tourné, sa ligne toujours lue")
    # journal() la lit toujours, dans l'ordre d'écriture ; journal_octets n'a fait que croître ;
    # attendre_journal la trouve.
    j = journal(travail)
    verifie(motif in j and j.startswith(avant_txt) and j.index(motif) < j.index(tourne_motif),
            "rotation : journal() lit la veille puis le fichier courant")
    suite = journal_octets(travail)[avant_octets:].decode(errors="replace")
    verifie(tourne_motif in suite and motif not in suite, "rotation : journal_octets lu à partir d'avant : la suite")
    verifie(attendre_journal(travail, motif, 0.1), "rotation : attendre_journal trouve la ligne de la veille")
    # Après la rotation, une nouvelle ligne va au fichier courant ; les deux sont comptées.
    d, e = api_get("adm/api/v1/net", faux)
    refus_api(d, e, "401 Unauthorized", True, "rotation : Basic faux après minuit")
    verifie(attendre_journal_n(travail, motif, 2) and journal(travail, tournes=False).count(motif) == 1,
            "rotation : ligne d'après minuit au fichier courant, les deux lues")


def une_rotation(binaire, lanceur):
    # Minuit local 45 s après le lancement : avant la première minute du caster, même sous valgrind.
    tz, jour = tz_minuit_dans(45)
    executer(binaire, lanceur, "rotation", fichiers_api(), PORT_API,
             lambda travail, proc: scenarios_rotation(travail, proc, jour), SECRETS_API,
             env=dict(os.environ, TZ=tz))


CONFIG_TLS = """listen:
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
metrics: true
ntripsrv_default_read_timeout: 3
ban_failures: 0
events_socket: evenements.sock
events_key_file: cles
events_name: essai-tls
""" % (PORT_TLS, PORT_TLS_CLAIR)
AUTH_TLS = AUTH + "admin:admin:%s\n" % MDP_ADMIN_TLS


def certificat(nom, cle="ec"):
    """Clé et certificat auto-signé (PEM), faits par openssl dans un dossier temporaire effacé
    aussitôt. Rend (chaîne, clé)."""
    d = tempfile.mkdtemp(prefix="caster-tls-cert-")
    try:
        algo = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1"] if cle == "ec" else ["-newkey", "rsa:2048"]
        subprocess.run(["openssl", "req", "-x509"] + algo + ["-nodes", "-keyout", os.path.join(d, "k.pem"),
                        "-out", os.path.join(d, "c.pem"), "-days", "2", "-subj", "/CN=" + nom],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return open(os.path.join(d, "c.pem")).read(), open(os.path.join(d, "k.pem")).read()
    finally:
        shutil.rmtree(d, ignore_errors=True)


def der(pem):
    """Certificat PEM -> DER (pour comparer avec celui que présente le caster)."""
    corps = "".join(l for l in pem.splitlines() if l and not l.startswith("-----"))
    return base64.b64decode(corps)


def contexte_client(version_max=None):
    import ssl
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    c.check_hostname = False
    c.verify_mode = ssl.CERT_NONE  # auto-signé : vérifié à part (DER comparé)
    if version_max is not None:
        c.maximum_version = version_max
    return c


def cnx_tls(version_max=None):
    s = socket.create_connection(("127.0.0.1", PORT_TLS), timeout=5 * LENT)
    return contexte_client(version_max).wrap_socket(s)


def lire_tls(s, delai=3.0, jusqua=None, n=None):
    """lire() pour une prise TLS : les octets déjà déchiffrés (pending) sont pris sans select."""
    import ssl
    fin = time.monotonic() + delai * LENT
    data = b""
    while True:
        if jusqua is not None and jusqua in data:
            return data, "OK"
        if n is not None and len(data) >= n:
            return data, "OK"
        reste = fin - time.monotonic()
        if reste <= 0:
            return data, "DÉLAI"
        if s.pending() == 0:
            r, _, _ = select.select([s], [], [], reste)
            if not r:
                return data, "DÉLAI"
        try:
            d = s.recv(65536)
        except ssl.SSLWantReadError:
            continue
        except (ConnectionResetError, ssl.SSLError):
            return data, "EOF"
        if not d:
            return data, "EOF"
        data += d


def requete_tls(texte, version_max=None):
    s = cnx_tls(version_max)
    s.sendall(texte if isinstance(texte, bytes) else texte.encode("latin-1"))
    d, e = lire_tls(s)
    s.close()
    return d, e


def hello_tls11():
    """ClientHello TLS 1.1 écrit à la main (sans extension supported_versions) : le refus vient
    du caster, quelle que soit la version d'OpenSSL de Python."""
    corps = (b"\x03\x02" + bytes(range(32)) + b"\x00" + b"\x00\x04\xc0\x09\x00\x2f" + b"\x01\x00")
    hs = b"\x01" + len(corps).to_bytes(3, "big") + corps
    return b"\x16\x03\x01" + len(hs).to_bytes(2, "big") + hs


def goutte_a_goutte(pas=2.0, duree=14.0):
    """Envoie un ClientHello un octet toutes les `pas` secondes ; rend le temps écoulé à la
    fermeture par le caster, ou None s'il garde la connexion plus de `duree` secondes."""
    c = cnx(PORT_TLS)
    t0 = time.monotonic()
    try:
        for o in hello_tls11():
            if time.monotonic() - t0 > duree:
                return None
            try:
                c.sendall(bytes([o]))
            except OSError:
                return time.monotonic() - t0
            r, _, _ = select.select([c], [], [], pas)
            if r:
                try:
                    if not c.recv(100):
                        return time.monotonic() - t0
                except OSError:
                    return time.monotonic() - t0
        return None
    finally:
        c.close()


def compte_alertes_tls(texte):
    m = re.search(r'^caster_alerts_total\{reason="tls_poignee"\} (\d+)$', texte, re.M)
    return int(m.group(1)) if m else None


def scenarios_tls(travail, proc, certs):
    chaine1, _, chaine2, cle2 = certs
    # Sourcetable en NTRIP 1 et 2 sur TLS ; le certificat présenté est celui du fichier.
    s = cnx_tls()
    verifie(s.getpeercert(binary_form=True) == der(chaine1), "tls : certificat présenté = tls/chaine.pem")
    verifie(s.version() in ("TLSv1.2", "TLSv1.3"), "tls : version %s" % s.version())
    # Clé lisible par le groupe ou les autres (umask du test) : avertissement au journal.
    if os.stat(os.path.join(travail, "tls/cle.pem")).st_mode & 0o077:
        verifie("is readable by group or others" in journal(travail), "tls : clé lisible par d'autres : avertie")
    s.sendall(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    d, e = lire_tls(s)
    s.close()
    verifie(tete(d) == "SOURCETABLE 200 OK" and d.endswith(b"ENDSOURCETABLE\r\n"), "tls : sourcetable NTRIP 1")
    d, e = requete_tls("GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type: gnss/sourcetable\r\n" in d, "tls : sourcetable NTRIP 2")
    d, e = requete_tls("GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n", version_max=__import__("ssl").TLSVersion.TLSv1_2)
    verifie(tete(d) == "HTTP/1.1 200 OK", "tls : TLS 1.2 admis")
    # L'écoute en clair reste en clair.
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n", port=PORT_TLS_CLAIR)
    verifie(tete(d) == "SOURCETABLE 200 OK", "tls : écoute en clair à côté")

    # Source NTRIP 2 et rover NTRIP 2 sur TLS : relais octet pour octet.
    s2 = cnx_tls()
    s2.sendall(("POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
                % b64("base2", "mdp-essai-deux")).encode())
    d, e = lire_tls(s2, 2, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK", "tls : source NTRIP 2 acceptée (%r)" % tete(d))
    r2 = cnx_tls()
    r2.sendall(b"GET /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, e = lire_tls(r2, 2, jusqua=b"\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 200 OK" and b"Content-Type: gnss/data\r\n" in d, "tls : rover NTRIP 2 accepté")
    time.sleep(0.2 * LENT)
    flux2 = b"".join(trame(1077, 300, k) for k in range(40))  # plus d'un enregistrement TLS
    s2.sendall(flux2)
    d, e = lire_tls(r2, 5, n=len(flux2))
    verifie(d == flux2, "tls : relais NTRIP 2 (%d octets sur %d)" % (len(d), len(flux2)))

    # Source NTRIP 1 et rover NTRIP 1 sur TLS.
    s1 = cnx_tls()
    s1.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, e = lire_tls(s1, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "tls : SOURCE NTRIP 1 acceptée (%r)" % d)
    r1 = cnx_tls()
    r1.sendall(b"GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    d, e = lire_tls(r1, 2, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "tls : rover NTRIP 1 accepté (%r)" % d)
    time.sleep(0.2 * LENT)
    flux1 = b"".join(trame(1005, 19, k) for k in range(5))
    s1.sendall(flux1)
    d, e = lire_tls(r1, 3, n=len(flux1))
    verifie(d == flux1, "tls : relais NTRIP 1 (%d octets sur %d)" % (len(d), len(flux1)))

    # Client sans TLS sur l'écoute TLS : aucune réponse HTTP, connexion fermée, poignée de main
    # ratée au journal.
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n", port=PORT_TLS)
    verifie(b"SOURCETABLE" not in d and b"HTTP/1." not in d and e == "EOF",
            "tls : client en clair sur l'écoute TLS : refusé sans réponse (%r, %s)" % (d[:40], e))
    verifie(attendre_journal(travail, "TLS handshake failed: http request"),
            "tls : client en clair : « TLS handshake failed: http request » au journal")
    # TLS 1.1 refusé par le caster : alerte protocol_version (70) en réponse au ClientHello.
    c = cnx(PORT_TLS)
    c.sendall(hello_tls11())
    d, e = lire(c, 3)
    c.close()
    verifie(d[:1] == b"\x15" and d[5:7] == b"\x02\x46",
            "tls : TLS 1.1 refusé : alerte protocol_version (%r)" % d[:8])
    verifie(attendre_journal(travail, "TLS handshake failed: unsupported protocol"),
            "tls : TLS 1.1 : « TLS handshake failed: unsupported protocol » au journal")
    # Python lui-même en TLS 1.1, s'il sait encore le parler : refusé aussi.
    import ssl
    import warnings
    try:
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", DeprecationWarning)  # TLS 1.1 : déconseillé, c'est l'essai
            ctx = contexte_client(ssl.TLSVersion.TLSv1_1)
            ctx.minimum_version = ssl.TLSVersion.TLSv1_1
        ctx.set_ciphers("DEFAULT:@SECLEVEL=0")
        t = ctx.wrap_socket(socket.create_connection(("127.0.0.1", PORT_TLS), timeout=5 * LENT))
        verifie(False, "tls : client Python en TLS 1.1 accepté (%s)" % t.version())
        t.close()
        nb_python = 0
    except ssl.SSLError as x:
        envoye = "PROTOCOL_VERSION" in str(x).upper()  # sinon : Python n'a rien envoyé
        nb_python = 1 if envoye else 0
    # Poignée de main commencée puis laissée en plan : fermée au délai de lecture (3 s), comptée.
    c = cnx(PORT_TLS)
    c.sendall(hello_tls11()[:5])
    t0 = time.monotonic()
    d, e = lire(c, 3 + 3)
    c.close()
    verifie(e == "EOF" and d == b"" and time.monotonic() - t0 >= 2.5,
            "tls : poignée de main inachevée : fermée au délai (%s, %r)" % (e, d[:8]))
    verifie(attendre_journal(travail, "TLS handshake failed: timeout"), "tls : poignée inachevée : « timeout » au journal")
    # Poignée de main au goutte-à-goutte (un octet toutes les 2 s, le délai de lecture de 3 s ne
    # s'écoule jamais) : fermée au délai total de la requête (3 s depuis l'ouverture), comptée.
    verifie(goutte_a_goutte() is not None, "tls : poignée de main au goutte-à-goutte : fermée au délai total")
    verifie(journal(travail).count("TLS handshake failed: timeout") >= 2, "tls : goutte-à-goutte : « timeout » au journal")
    # RST TCP au milieu de la poignée de main : ni alerte ni compte (pas une faute de protocole).
    # (libevent le rend en fin de flux ou en erreur sans cause OpenSSL, selon le moment.)
    avant = journal(travail)
    c = cnx(PORT_TLS)
    c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    c.sendall(hello_tls11()[:5])
    time.sleep(0.2 * LENT)
    c.close()
    fin = time.monotonic() + 5 * LENT
    while time.monotonic() < fin and not any(journal(travail).count(m) > avant.count(m) for m in (
            "Connection reset during TLS handshake", "Connection closed (EOF)")):
        time.sleep(0.05)
    apres = journal(travail)
    verifie(any(apres.count(m) > avant.count(m) for m in ("Connection reset during TLS handshake",
                                                           "Connection closed (EOF)"))
            and apres.count("TLS handshake failed") == avant.count("TLS handshake failed"),
            "tls : RST pendant la poignée : fermée, pas une poignée ratée")
    # Sonde TCP (connexion ouverte puis fermée sans un octet) : pas une poignée de main ratée.
    cnx(PORT_TLS).close()
    verifie(attendre_journal(travail, "Connection closed (EOF)"), "tls : sonde TCP : fin lue")

    # Administration sur TLS : page des métriques, poignées ratées comptées une à une (client en
    # clair, ClientHello 1.1, poignée inachevée, goutte-à-goutte, Python 1.1 s'il a parlé ; ni la
    # sonde, ni le RST, ni l'essai de démarrage).
    entetes = "Authorization: Basic %s\r\n" % b64("admin", MDP_ADMIN_TLS)
    d, e = requete_tls("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % entetes)
    verifie(tete(d) == "HTTP/1.1 200 OK", "tls : métriques sur TLS (%r)" % tete(d))
    n = compte_alertes_tls(d.decode("latin-1"))
    verifie(n == 4 + nb_python, "tls : caster_alerts_total{reason=\"tls_poignee\"} = %r (attendu %d)" % (n, 4 + nb_python))
    d, e = requete_tls("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    verifie(tete(d) == "HTTP/1.1 401 Unauthorized", "tls : métriques sans compte : 401")

    # Rechargement : nouveau certificat pour les connexions nouvelles ; les connexions ouvertes
    # continuent (rover NTRIP 2 servi pendant et après).
    ecrire(travail, "tls/chaine.pem", chaine2)
    ecrire(travail, "tls/cle.pem", cle2)
    verifie(recharger(travail, proc, "TLS certificate reloaded"), "tls : rechargement : certificat relu")
    t = cnx_tls()
    verifie(t.getpeercert(binary_form=True) == der(chaine2), "tls : rechargement : nouveau certificat présenté")
    t.sendall(b"GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, e = lire_tls(t)
    t.close()
    verifie(tete(d) == "HTTP/1.1 200 OK", "tls : rechargement : connexion nouvelle servie")
    s2.sendall(flux2)
    d, e = lire_tls(r2, 5, n=len(flux2))
    verifie(d == flux2, "tls : rechargement : rover ouvert avant toujours servi (%d octets)" % len(d))
    verifie(r2.getpeercert(binary_form=True) == der(chaine1), "tls : rover ouvert avant : ancien certificat")
    # Certificat illisible au rechargement : l'ancien est gardé, le service continue.
    ecrire(travail, "tls/chaine.pem", "pas un certificat\n")
    verifie(recharger(travail, proc, "Can't reload TLS certificate"), "tls : certificat illisible : refusé")
    verifie("keeping the previous one" in journal(travail), "tls : certificat illisible : l'ancien est gardé")
    t = cnx_tls()
    verifie(t.getpeercert(binary_form=True) == der(chaine2), "tls : certificat illisible : le précédent présenté")
    t.close()
    s1.sendall(flux1)
    d, e = lire_tls(r1, 3, n=len(flux1))
    verifie(d == flux1, "tls : après les rechargements : rover NTRIP 1 servi")
    # Écoute en clair passée à tls: true sans certificat lisible : le rechargement est refusé en
    # entier (jamais servie en clair sous une config qui la dit TLS) ; l'ancienne config reste.
    ecrire(travail, "caster.yaml", CONFIG_TLS.replace(
        "  - port: %d\n    ip: 127.0.0.1\nsource_auth_file" % PORT_TLS_CLAIR,
        "  - port: %d\n    ip: 127.0.0.1\n    tls: true\n    tls_full_certificate_chain: tls/absente.pem\n"
        "    tls_private_key: tls/cle.pem\nsource_auth_file" % PORT_TLS_CLAIR))
    verifie(recharger(travail, proc, "Can't reload configuration: TLS listener"),
            "tls : clair -> tls sans certificat : rechargement refusé")
    verifie("tls/absente.pem" in journal(travail), "tls : clair -> tls sans certificat : fichier nommé au journal")
    d, e = requete("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n", port=PORT_TLS_CLAIR)
    verifie(tete(d) == "SOURCETABLE 200 OK", "tls : rechargement refusé : l'ancienne config reste (écoute en clair)")
    t = cnx_tls()
    verifie(t.getpeercert(binary_form=True) == der(chaine2), "tls : rechargement refusé : écoute TLS inchangée")
    t.close()
    # Même refus, avec en plus des clés lues au démarrage seulement (events_*, log, access_log,
    # clickhouse_*), que le rechargement garde telles qu'au démarrage en les passant de la config
    # en cours à la nouvelle : le refus TLS doit venir avant ce passage, sinon la config en cours
    # les perd (relecture du train 2). Preuve : le fichier d'origine, relu ensuite, est vu
    # inchangé (aucun « changed: restart »).
    gardees = ("events_* keys changed", "log or access_log path changed", "clickhouse_* keys changed")
    avant = journal(travail)
    ecrire(travail, "caster.yaml", CONFIG_TLS.replace(
        "  - port: %d\n    ip: 127.0.0.1\nsource_auth_file" % PORT_TLS_CLAIR,
        "  - port: %d\n    ip: 127.0.0.1\n    tls: true\n    tls_full_certificate_chain: tls/absente.pem\n"
        "    tls_private_key: tls/cle.pem\nsource_auth_file" % PORT_TLS_CLAIR)
        .replace("events_socket: evenements.sock", "events_socket: autre.sock")
        .replace("events_name: essai-tls", "events_name: autre-nom")
        .replace("\nlog: caster.log", "\nlog: autre.log").replace("access_log: access.log", "access_log: autre-acces.log")
        + "clickhouse_url: http://127.0.0.1:9/\n")
    verifie(recharger(travail, proc, "Can't reload configuration: TLS listener"),
            "tls : refus TLS avec clés gardées changées : rechargement refusé")
    ecrire(travail, "caster.yaml", CONFIG_TLS)
    # (chaine.pem est encore illisible : la ligne vient après le contrôle des clés gardées.)
    verifie(recharger(travail, proc, "Can't reload TLS certificate"), "tls : fichier d'origine relu après le refus")
    apres = journal(travail)
    for m in gardees:
        verifie(apres.count(m) == avant.count(m),
                "tls : refus TLS : config en cours entière, « %s » jamais écrit (%d -> %d)"
                % (m, avant.count(m), apres.count(m)))
    verifie(not os.path.exists(os.path.join(travail, "autre.log")), "tls : refus TLS : aucun journal autre.log")
    for x in (s1, s2, r1, r2):
        x.close()


def tls_refus_demarrage(binaire, lanceur, chaine, cle, autre_cle):
    """Certificat illisible, clé qui ne va pas avec le certificat, clé chiffrée : refus de
    démarrer (code 1), message clair ; --check le dit aussi."""
    travail = tempfile.mkdtemp(prefix="caster-service-tls-refus-")
    try:
        os.mkdir(os.path.join(travail, "tls"))
        for nom, texte in (("sourcetable.dat", SOURCETABLE), ("tls/cle.pem", cle), ("tls/autre.pem", autre_cle),
                           ("tls/chaine.pem", chaine), ("tls/vide.pem", "")):
            with open(os.path.join(travail, nom), "w") as f:
                f.write(texte)
        cas = [("tls/absente.pem", "tls/cle.pem", "tls/absente.pem", "chaîne de certificats"),
               ("tls/vide.pem", "tls/cle.pem", "tls/vide.pem", "chaîne de certificats illisible"),
               ("tls/chaine.pem", "tls/autre.pem", "tls/autre.pem", "ne correspond pas au certificat"),
               ("tls/chaine.pem", "tls/absente.pem", "tls/absente.pem", "clé privée")]
        for ch, cl, fautif, motif in cas:
            with open(os.path.join(travail, "caster.yaml"), "w") as f:
                f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\n    tls: true\n"
                        "    tls_full_certificate_chain: %s\n    tls_private_key: %s\n"
                        "sourcetable_file: sourcetable.dat\nlog: caster.log\naccess_log: access.log\n"
                        % (PORT_TLS, ch, cl))
            for option in ([], ["--check"]):
                p = subprocess.run(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml")] + option,
                                   cwd=travail, capture_output=True, timeout=60 * LENT)
                err = p.stderr.decode(errors="replace")
                verifie(p.returncode == 1 and fautif in err and motif in err,
                        "tls : %s / %s %s : refus (code %d, %r)" % (ch, cl, " ".join(option), p.returncode, err[-200:]))
                verifie("PRIVATE KEY" not in err and cle.splitlines()[1] not in err,
                        "tls : refus : rien de la clé dans le message")
        # Clé lisible par le groupe ou les autres : avertie (--check), pas refusée ; 0600 : silence.
        with open(os.path.join(travail, "caster.yaml"), "w") as f:
            f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\n    tls: true\n"
                    "    tls_full_certificate_chain: tls/chaine.pem\n    tls_private_key: tls/cle.pem\n"
                    "sourcetable_file: sourcetable.dat\n" % PORT_TLS)
        for mode, averti in ((0o644, True), (0o640, True), (0o600, False)):
            os.chmod(os.path.join(travail, "tls/cle.pem"), mode)
            p = subprocess.run(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml"), "--check"],
                               cwd=travail, capture_output=True, timeout=60 * LENT)
            err = p.stderr.decode(errors="replace")
            verifie(p.returncode == 0 and ("lisible par le groupe ou les autres" in err) == averti
                    and (("%03o" % mode) in err) == averti,
                    "tls : clé en %03o : %s (code %d, %r)" % (mode, "avertie" if averti else "silence",
                                                               p.returncode, err[-200:]))
        # tls et proxy_protocol ensemble : refusés (pas encore lus).
        with open(os.path.join(travail, "caster.yaml"), "w") as f:
            f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\n    tls: true\n    proxy_protocol: true\n"
                    "    tls_full_certificate_chain: tls/chaine.pem\n    tls_private_key: tls/cle.pem\n"
                    "sourcetable_file: sourcetable.dat\n" % PORT_TLS)
        p = subprocess.run(lanceur + [binaire, "-c", os.path.join(travail, "caster.yaml"), "--check"],
                           cwd=travail, capture_output=True, timeout=60 * LENT)
        verifie(p.returncode == 1 and "proxy_protocol" in p.stderr.decode(errors="replace"),
                "tls : tls avec proxy_protocol refusé")
    finally:
        shutil.rmtree(travail, ignore_errors=True)


def une_tls(binaire, lanceur):
    chaine1, cle1 = certificat("essai-un.invalid")
    chaine2, cle2 = certificat("essai-deux.invalid", cle="rsa")
    _, autre = certificat("essai-autre.invalid")
    tls_refus_demarrage(binaire, lanceur, chaine1, cle1, autre)
    secrets = [cle1.splitlines()[1], cle2.splitlines()[1], "PRIVATE KEY", MDP_ADMIN_TLS]
    os.environ.pop("SSLKEYLOGFILE", None)
    fichiers = [("caster.yaml", CONFIG_TLS), ("sourcetable.dat", SOURCETABLE), ("source.auth", AUTH_TLS),
                ("tls/chaine.pem", chaine1), ("tls/cle.pem", cle1)]
    executer(binaire, lanceur, "tls", fichiers, PORT_TLS,
             lambda travail, proc: scenarios_tls(travail, proc, (chaine1, cle1, chaine2, cle2)), secrets)


if __name__ == "__main__":
    principal()
