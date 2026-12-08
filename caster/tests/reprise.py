#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais de bout en bout de caster-reprise (docs/reprise.md).

Utilisation : python3 -I tests/reprise.py CASTER-REPRISE CASTER [ENVELOPPE…]
(ENVELOPPE : valgrind et ses options, devant chaque lancement des deux programmes.)

Jeux d'essai faits à la main d'après les contrats (docs/contrats/), dans un dossier temporaire :
aucune donnée réelle, mots de passe et jetons factices. Vérifie : l'ancien dossier n'est jamais
modifié (contenu, date, droits) ; chaque compte, point de montage, règle et réglage est retrouvé
ou nommé comme écart ; aucun secret sur les sorties ni dans les fichiers écrits ; le nouveau
dossier est accepté par le nouveau caster, qui sert les sources avec les mots de passe repris
(127.0.0.1, port CASTER_ESSAI_PORT) ; retour arrière ; refus sans rien laisser. Bibliothèque
standard seulement.
"""

import base64
import hashlib
import os
import signal
import socket
import subprocess
import sys
import tempfile
import time

REPRISE = sys.argv[1]
CASTER = sys.argv[2]
ENVELOPPE = sys.argv[3:]
PORT = int(os.environ.get("CASTER_ESSAI_PORT", "24200"))

# Empreinte $6$ de « mdp-factice-6 » (sel « selfactice », openssl passwd -6).
EMPREINTE_6 = ("$6$selfactice$FDhJzwvp010ZiIvsMKw2I08/I4tir4I5EHMUesipvXh2vDSdk."
               "VOiqTfPH9c6GVbCrSy0mXFSVoT14TCnRbTO0")
# $2b$ (coût 05) de « mdp-factice-2b » et $y$ de « mdp-factice-y » (libxcrypt, crypt()).
EMPREINTE_2B = "$2b$05$abcdefghijklmnopqrstuuTb8LRjVGgzOWrhaQNwEPUYX2Hhze1uq"
EMPREINTE_Y = "$y$j9T$k2XAnEHBqQ1Ct2aMXFKNa/$2Dq1T7igKaadSw/QKOcUxamcl/Ex5ZaBgpZclCHKdq9"
SECRETS = ["mdp-factice", "jeton-factice", "selfactice", "FDhJzwvp", "CLE-PRIVEE-FACTICE",
           "abcdefgh$gTBB", "Tb8LRjVG", "k2XAnEHB"]

echecs = 0
verifications = 0


def verifie(condition, texte):
    global echecs, verifications
    verifications += 1
    if not condition:
        echecs += 1
        print(f"  ÉCHEC : {texte}")


def lancer(*args, attendre=300, env=None):
    r = subprocess.run(ENVELOPPE + [REPRISE, *args], capture_output=True, timeout=attendre,
                       env=None if env is None else {**os.environ, **env})
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def ecrire(chemin, contenu, mode=0o644):
    os.makedirs(os.path.dirname(chemin), exist_ok=True)
    with open(chemin, "wb") as f:
        f.write(contenu if isinstance(contenu, bytes) else contenu.encode())
    os.chmod(chemin, mode)


def instantane(dossier):
    """Contenu, date et droits de chaque fichier et dossier, pour prouver qu'ils n'ont pas bougé."""
    vu = {}
    for racine, dossiers, fichiers in os.walk(dossier):
        for nom in dossiers + fichiers:
            c = os.path.join(racine, nom)
            st = os.lstat(c)
            h = ""
            if os.path.isfile(c):
                with open(c, "rb") as f:
                    h = hashlib.sha256(f.read()).hexdigest()
            vu[os.path.relpath(c, dossier)] = (h, st.st_mtime_ns, st.st_mode)
    st = os.lstat(dossier)
    vu["."] = ("", st.st_mtime_ns, st.st_mode)
    return vu


def lire(chemin):
    with open(chemin, "rb") as f:
        return f.read()


def sans_secret(nom, *textes):
    for t in textes:
        if isinstance(t, bytes):
            t = t.decode("utf-8", "replace")
        for s in SECRETS:
            verifie(s not in t, f"{nom} : un secret (« {s[:6]}… ») est écrit")


def fichiers_ecrits_sans_secret(nouveau):
    for nom in ("RAPPORT-REPRISE.txt", "RETOUR-ARRIERE.txt", "retour-arriere.sh",
                "empreintes-ancien.sha256", "empreintes-nouveau.sha256"):
        sans_secret(nom, lire(os.path.join(nouveau, nom)))


def ligne_statut(texte, statut, objet):
    return any(l.startswith(f"[{statut}]") and f"« {objet} »" in l for l in texte.splitlines())


# --- jeu d'essai propre ------------------------------------------------------------------------

def dossier_propre(ancien):
    ecrire(f"{ancien}/caster.yaml", f"""# Essai de reprise : configuration factice (aucune donnée réelle).
listen:
  - port:\t\t{PORT}
    ip:\t\t\t127.0.0.1
    tls_full_certificate_chain:\tcert.pem
    tls_private_key:\tcle.pem
trusted_http_proxy:\t[ "127.0.0.1" ]
trusted_http_ip_header:\t"X-Forwarded-For"
host_auth_file:\t\thost.auth
source_auth_file:\tsource.auth
sourcetable_file:\tsourcetable.dat
blocklist_file:\t\tblocklist
access_log:\t\taccess.log
log:\t\t\tcaster.log
log_level:\t\tINFO
admin_user:\t\tadmin
hysteresis_m:\t\t500.0
source_read_timeout:\t15
idle_max_delay:\t\t30
proxy:
  - host: 127.0.0.1
    port: {PORT + 1}
    table_refresh_delay: 600
    filter_file: filtre.json
graylog:
  - host: 127.0.0.1
    port: {PORT + 2}
    uri: '/gelf'
    authorization: "Basic jeton-factice-graylog"
rtcm_filter:
  - apply: NEAR4
    pass: 1005,1006
    convert:
      - types: 1077,1087
        conversion: msm7_4
""", 0o640)
    ecrire(f"{ancien}/source.auth", "# Comptes factices\n"
           "BASE1:base1:mdp-factice-base1\n"
           f"BASE2:base2:{EMPREINTE_6}\n"
           f"BASE3:base3:{EMPREINTE_2B}\n"
           f"BASE4:base4:{EMPREINTE_Y}\n"
           "admin:admin:mdp-factice-admin\n", 0o644)  # trop ouvert : resserré à 0600
    ecrire(f"{ancien}/host.auth", "127.0.0.1:hu:mdp-factice-hote\n", 0o600)
    ecrire(f"{ancien}/blocklist", "# Préfixe, quota\n0.0.0.0/0\t-1\n127.0.0.9\t0\n2001:db8::/32\t4\n")
    ecrire(f"{ancien}/sourcetable.dat",
           "CAS;essai.invalid;2101;Essai;Essai;0;FRA;48.85;2.35;0.0.0.0;0;http://essai.invalid/\n"
           "NET;ESSAI;Essai;B;N;http://essai.invalid;http://essai.invalid;essai@essai.invalid;none\n"
           "STR;BASE1;Paris;RTCM 3.3;1004(1),1005(10);2;GPS;ESSAI;FRA;48.85;2.35;0;0;Essai;none;B;N;9600;\n"
           "STR;BASE2;Lyon;RTCM 3.3;1004(1),1005(10);2;GPS;ESSAI;FRA;45.76;4.84;0;0;Essai;none;B;N;9600;\n"
           "STR;BASE3;Lille;RTCM 3.3;1004(1);2;GPS;ESSAI;FRA;50.63;3.06;0;0;Essai;none;B;N;9600;\n"
           "STR;BASE4;Nice;RTCM 3.3;1004(1);2;GPS;ESSAI;FRA;43.70;7.27;0;0;Essai;none;B;N;9600;\n"
           "STR;NEAR;Base la plus proche;RTCM 3.3;;2;GPS;ESSAI;FRA;46.00;2.00;1;0;Essai;none;B;N;0;\n"
           "STR;NEAR4;MSM4;RTCM 3.3;;2;GPS;ESSAI;FRA;46.00;2.00;1;0;Essai;none;B;N;0;\n")
    ecrire(f"{ancien}/filtre.json", '{ "sources": { "*": { "action": "keep" },\n'
           '  "AM1": { "user": "fu", "password": "mdp-factice-filtre", "action": "keep" } } }\n')
    ecrire(f"{ancien}/cert.pem", "-----BEGIN CERTIFICATE-----\nFACTICE\n-----END CERTIFICATE-----\n")
    ecrire(f"{ancien}/cle.pem", "-----BEGIN PRIVATE KEY-----\nCLE-PRIVEE-FACTICE\n"
           "-----END PRIVATE KEY-----\n", 0o600)
    ecrire(f"{ancien}/access.log", "journal d'avant, non repris\n")


def requete(donnees, attente=5.0):
    with socket.create_connection(("127.0.0.1", PORT), timeout=attente) as s:
        s.sendall(donnees)
        recu = b""
        fin = time.time() + attente
        while time.time() < fin:
            try:
                b = s.recv(65536)
            except socket.timeout:
                break
            if not b:
                break
            recu += b
            if b"\r\n\r\n" in recu and not donnees.startswith(b"GET / "):
                break
        return recu


def post(mountpoint, utilisateur, mdp):
    jeton = base64.b64encode(f"{utilisateur}:{mdp}".encode()).decode()
    return requete(f"POST /{mountpoint} HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                   f"User-Agent: NTRIP essai\r\nAuthorization: Basic {jeton}\r\n\r\n".encode())


def servir(nouveau):
    """Le nouveau caster sert le dossier repris : sources acceptées avec les mots de passe repris."""
    journal = open(os.path.join(nouveau, "sortie-caster.txt"), "wb")
    p = subprocess.Popen(ENVELOPPE + [CASTER, "-c", os.path.join(nouveau, "caster.yaml")],
                         stdout=journal, stderr=subprocess.STDOUT)
    try:
        pret = False
        for _ in range(600):
            try:
                with socket.create_connection(("127.0.0.1", PORT), timeout=0.2):
                    pret = True
                    break
            except OSError:
                time.sleep(0.1)
        verifie(pret, "le nouveau caster écoute sur le dossier repris")
        if not pret:
            return
        r1 = post("BASE1", "base1", "mdp-factice-base1")
        verifie(r1.startswith(b"HTTP/1.1 200"), "source BASE1 (mot de passe en clair repris) acceptée")
        r2 = post("BASE2", "base2", "mdp-factice-6")
        verifie(r2.startswith(b"HTTP/1.1 200"), "source BASE2 (empreinte $6$ reprise) acceptée")
        r4 = post("BASE3", "base3", "mdp-factice-2b")
        verifie(r4.startswith(b"HTTP/1.1 200"), "source BASE3 (empreinte $2b$ reprise telle quelle) acceptée")
        r5 = post("BASE4", "base4", "mdp-factice-y")
        verifie(r5.startswith(b"HTTP/1.1 200"), "source BASE4 (empreinte $y$ reprise telle quelle) acceptée")
        r3 = post("BASE1", "base1", "mauvais")
        verifie(r3.startswith(b"HTTP/1.1 401") or r3.startswith(b"HTTP/1.1 409"),
                "mauvais mot de passe refusé")
        t = requete(b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        verifie(b"STR;NEAR;" in t and b"CAS;essai.invalid;" in t, "sourcetable reprise servie")
    finally:
        p.send_signal(signal.SIGTERM)
        try:
            code = p.wait(timeout=60)
        except subprocess.TimeoutExpired:
            p.kill()
            code = p.wait()
        journal.close()
        verifie(code == 0, f"arrêt propre du nouveau caster (code {code})")
        sans_secret("journaux du nouveau caster", lire(os.path.join(nouveau, "sortie-caster.txt")))


def essai_propre(base):
    print("== reprise d'un dossier propre")
    ancien = f"{base}/propre/ancien"
    nouveau = f"{base}/propre/nouveau"
    dossier_propre(ancien)
    avant = instantane(ancien)
    code, out, err = lancer(ancien, nouveau)
    verifie(code == 0, f"code de sortie 0 (obtenu {code}) ; {err.strip()[:300]}")
    verifie("AUCUN ÉCART" in out, "verdict « aucun écart »")
    verifie(instantane(ancien) == avant, "ancien dossier intact (contenu, dates, droits)")
    sans_secret("sorties", out, err)
    fichiers_ecrits_sans_secret(nouveau)
    for nom in ("caster.yaml", "source.auth", "host.auth", "blocklist", "sourcetable.dat",
                "filtre.json", "cert.pem", "cle.pem"):
        verifie(lire(f"{ancien}/{nom}") == lire(f"{nouveau}/{nom}"), f"{nom} recopié à l'octet près")
    verifie(not os.path.exists(f"{nouveau}/access.log"), "journal de l'ancien non copié")
    verifie(os.stat(f"{nouveau}/cle.pem").st_mode & 0o777 == 0o600, "droits de la clé privée gardés")
    # Fichiers qui portent des secrets : toujours 0600, et dit au rapport si la source était plus
    # ouverte ; les autres gardent leurs droits.
    for nom, avant in (("caster.yaml", "0640"), ("source.auth", "0644"), ("filtre.json", "0644")):
        verifie(os.stat(f"{nouveau}/{nom}").st_mode & 0o777 == 0o600, f"droits de {nom} resserrés à 0600")
        verifie(any(l.startswith("[REMARQUE] droits resserrés") and f"« {nom} »" in l and avant in l
                    for l in lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode().splitlines()),
                f"{nom} : « droits resserrés » ({avant} → 0600) au rapport")
    verifie(os.stat(f"{nouveau}/host.auth").st_mode & 0o777 == 0o600, "droits de host.auth (déjà 0600) gardés")
    verifie(not any(l.startswith("[REMARQUE] droits resserrés") and "« host.auth »" in l
                    for l in lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode().splitlines()),
            "host.auth déjà en 0600 : rien à signaler")
    verifie(os.stat(f"{nouveau}/sourcetable.dat").st_mode & 0o777 == 0o644, "droits de sourcetable.dat gardés")
    verifie(os.stat(nouveau).st_mode & 0o777 == 0o700, "nouveau dossier réservé à son propriétaire")
    rapport = lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode()
    for objet in ("BASE1", "BASE2", "BASE3", "BASE4", "admin"):
        verifie(ligne_statut(rapport, "IDENTIQUE", objet) and "compte source.auth" in rapport,
                f"compte {objet} retrouvé à l'identique")
    verifie(ligne_statut(rapport, "IDENTIQUE", "127.0.0.1"), "compte host.auth retrouvé")
    for objet in ("NEAR", "NEAR4"):
        verifie(ligne_statut(rapport, "IDENTIQUE", objet), f"point de montage {objet} retrouvé")
    for objet in ("0.0.0.0/0", "127.0.0.9/32", "2001:db8::/32"):
        verifie(ligne_statut(rapport, "IDENTIQUE", objet), f"règle {objet} retrouvée")
    for objet in ("listen[0].port", "graylog[0].authorization", "rtcm_filter[0].convert[0].types",
                  "proxy[0].filter_file", "trusted_http_proxy[0]"):
        verifie(ligne_statut(rapport, "IDENTIQUE", objet), f"réglage {objet} retrouvé")
    verifie(ligne_statut(rapport, "REMARQUE", "access.log"), "fichier non repris nommé")
    verifie(ligne_statut(rapport, "REMARQUE", "ban_failures"), "défaut du nouveau caster signalé")
    for objet in ("filtre.json", "cert.pem", "cle.pem"):
        verifie(ligne_statut(rapport, "IDENTIQUE", objet), f"{objet} vérifié par empreinte")
    # Empreintes : l'outil standard les relit.
    r = subprocess.run(["sha256sum", "--quiet", "--strict", "-c", "empreintes-nouveau.sha256"], cwd=nouveau,
                       capture_output=True)
    verifie(r.returncode == 0, "empreintes du nouveau dossier vérifiées par sha256sum")
    r = subprocess.run(["sha256sum", "--quiet", "--strict", "-c", f"{nouveau}/empreintes-ancien.sha256"],
                       capture_output=True)
    verifie(r.returncode == 0, "empreintes de l'ancien dossier vérifiées par sha256sum")
    # Le nouveau caster accepte et sert le dossier.
    r = subprocess.run(ENVELOPPE + [CASTER, "-c", f"{nouveau}/caster.yaml", "--check"], capture_output=True)
    verifie(r.returncode == 0, f"caster --check accepte le dossier repris ({r.stderr.decode()[:200]})")
    servir(nouveau)
    # Vérification refaite : rien n'a changé.
    code, out, err = lancer("--verifier", ancien, nouveau)
    verifie(code == 0, f"--verifier : aucun écart (code {code})")
    sans_secret("sorties de --verifier", out, err)
    # Retour arrière : ancien intact.
    r = subprocess.run(["sh", f"{nouveau}/retour-arriere.sh"], capture_output=True)
    verifie(r.returncode == 0 and "intact" in r.stdout.decode(), "retour arrière : ancien dossier intact")
    marque = f"{base}/propre/marque"
    r = subprocess.run(["sh", f"{nouveau}/retour-arriere.sh", "true", f"touch {marque}"], capture_output=True)
    verifie(r.returncode == 0 and os.path.exists(marque), "retour arrière : les deux commandes sont lancées")
    # L'ancien change après la reprise (un compte ajouté) : vu par --verifier et par le retour.
    contenu = lire(f"{ancien}/source.auth")
    with open(f"{ancien}/source.auth", "ab") as f:
        f.write(b"BASE9:base9:mdp-factice-base9\n")
    code, out, err = lancer("--verifier", ancien, nouveau)
    verifie(code == 1, f"--verifier : ancien changé, code 1 (obtenu {code})")
    verifie(ligne_statut(out, "ABSENT", "BASE9"), "--verifier : compte ajouté dans l'ancien vu absent")
    verifie(ligne_statut(out, "DIFFÉRENT", f"{os.path.realpath(ancien)}/source.auth"),
            "--verifier : fichier de l'ancien modifié depuis la reprise")
    sans_secret("sorties de --verifier", out, err)
    os.remove(marque)
    r = subprocess.run(["sh", f"{nouveau}/retour-arriere.sh", "true", f"touch {marque}"], capture_output=True)
    verifie(r.returncode == 1 and not os.path.exists(marque), "retour arrière refusé si l'ancien a changé")
    ecrire(f"{ancien}/source.auth", contenu, 0o600)


def essai_abime(base):
    print("== reprise d'un dossier abîmé (doublons, lignes ignorées, encodages, CRLF)")
    ancien = f"{base}/abime/ancien"
    nouveau = f"{base}/abime/nouveau"
    ecrire(f"{ancien}/caster.yaml", ("\ufeff# Abîmé, factice\r\n"
                                     "listen:\r\n"
                                     "  - port: 0\r\n"
                                     "    ip: 127.0.0.1\r\n"
                                     "    no_adm: n\r\n"
                                     f"blocklist_file: {ancien}/listes/blocklist\r\n"
                                     "source_auth_file: ./source.auth\r\n"
                                     "host_auth_file: host.auth\r\n"
                                     "sourcetable_file: sourcetable.dat\r\n"
                                     "node:\r\n"
                                     "  - host: 127.0.0.1\r\n"
                                     "    port: 1\r\n"
                                     "    authorization: jeton-factice-noeud\r\n"
                                     "syncer_auth: jeton-factice-sync\r\n"
                                     "webroots:\r\n"
                                     "  - uri: /x\r\n"
                                     "    path: /nulle-part\r\n"
                                     "cle_inventee: jeton-factice-inconnu\r\n"
                                     "graylog:\r\n"
                                     "  - host: 127.0.0.1\r\n"
                                     "    port: 12201\r\n"
                                     "    authorization: \"Basic jeton-factice-graylog\"\r\n").encode())
    ecrire(f"{ancien}/source.auth", b"BASE1:base1:mdp-factice-1\r\n"
           b"BASE1:autre:mdp-factice-doublon\r\n"
           b"MD5:m:$1$abcdefgh$gTBBabcdefghijklmnopq0\r\n"
           b"QUATRE:a:mdp-factice:x\r\n"
           b"VIDE:v:\r\n"
           b"   \r\n"
           b"B\xc3\xa9:u:mdp-factice-utf8\r\n", 0o600)
    ecrire(f"{ancien}/host.auth", b"127.0.0.1:hu:mdp-factice-hote\r\n", 0o600)
    ecrire(f"{ancien}/listes/blocklist", b"0.0.0.0/0 -1\r\n"
           b"pas-une-ip 3\r\n"
           b"127.0.0.5/24 0\r\n"
           b"10.0.0.0/8 -2\r\n"
           b"10.1.0.0/16 2x\r\n"
           b"172.16.0.0/12 1\r\n"
           b"172.16.0.0/12 3\r\n")
    ecrire(f"{ancien}/sourcetable.dat",
           b"CAS;essai.invalid;2101;Montr\xe9al;E;0;FRA;48.85;2.35;0.0.0.0;0;http://essai.invalid/\r\n"
           b"STR;BASE1;a;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\r\n"
           b"STR;MAL;b;RTCM 3.3;;2;GPS;E;FRA;48.85x;2.35;0;0;E;none;B;N;0;\r\n"
           b"STR;BASE1;doublon;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\r\n")
    avant = instantane(ancien)
    code, out, err = lancer(ancien, nouveau)
    verifie(code == 1, f"écarts à décider : code 1 (obtenu {code}) ; {err.strip()[:300]}")
    verifie(instantane(ancien) == avant, "ancien dossier intact")
    sans_secret("sorties", out, err)
    fichiers_ecrits_sans_secret(nouveau)
    for statut, objet in (("CONVERTI", "listen[0].port"), ("CONVERTI", "listen[0].no_adm"),
                          ("CONVERTI", "blocklist_file"), ("SANS-ÉQUIVALENT", "node"),
                          ("SANS-ÉQUIVALENT", "syncer_auth"), ("SANS-ÉQUIVALENT", "webroots"),
                          ("INCONNU", "cle_inventee"), ("REMARQUE", "BASE1"),
                          ("CONVERTI", "10.0.0.0/8"), ("CONVERTI", "10.1.0.0/16"),
                          ("REMARQUE", "172.16.0.0/12"), ("IDENTIQUE", "graylog[0].authorization")):
        verifie(ligne_statut(out, statut, objet) or ligne_statut(lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode(),
                                                                 statut, objet),
                f"{objet} : {statut}")
    verifie(ligne_statut(out, "REFUSÉ", "ligne 3") and ligne_statut(out, "REFUSÉ", "ligne 4"),
            "lignes de source.auth refusées nommées ($1$, quatre champs)")
    verifie(not any(l.startswith("[REMARQUE] fichier non repris") and "« source.auth »" in l
                    for l in lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode().splitlines()),
            "« ./source.auth » repris : pas listé aussi comme « fichier non repris »")
    rapport = lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode()
    verifie(any(l.startswith("[SANS-ÉQUIVALENT]") and "« node »" in l and "BLOQUANT" in l
                and "étape 9" in l for l in rapport.splitlines()),
            "synchronisation de nœuds : écart BLOQUANT, la bascule attend l'étape 9")
    verifie(ligne_statut(out, "REFUSÉ", "ligne 3") and "sourcetable" in out, "lignes de sourcetable refusées")
    verifie("B\\xc3\\xa9" in lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode(), "nom non ASCII échappé")
    verifie("\r" not in out and "\x1b" not in out, "aucun caractère de contrôle sur la sortie")
    # caster.yaml : marque d'ordre et CRLF gardés ; seules les lignes converties changent.
    a = lire(f"{ancien}/caster.yaml").split(b"\n")
    n = lire(f"{nouveau}/caster.yaml").split(b"\n")
    verifie(n[0].startswith(b"\xef\xbb\xbf") and all(l.endswith(b"\r") for l in n[:-1]),
            "marque d'ordre et fins de ligne CRLF gardées")
    changees = [k + 1 for k in range(len(a)) if a[k] != n[k]]
    # 3 : port 0 ; 5 : no_adm n ; 6 : chemin absolu de la blocklist ; 7 : « ./source.auth ».
    verifie(len(a) == len(n) and changees == [3, 5, 6, 7], f"seules les lignes 3, 5, 6, 7 changent ({changees})")
    verifie(os.path.exists(f"{nouveau}/blocklist"), "blocklist d'un sous-dossier copiée dans le nouveau")
    b = lire(f"{nouveau}/blocklist")
    verifie(b"#pas-une-ip 3\r\n" in b and b"10.0.0.0/8\t-1\r\n" in b, "blocklist convertie, CRLF gardé")
    # source.auth recopié tel quel (le refus est nommé, rien n'est retiré en silence).
    verifie(lire(f"{ancien}/source.auth") == lire(f"{nouveau}/source.auth"), "source.auth recopié tel quel")
    r = subprocess.run(ENVELOPPE + [CASTER, "-c", f"{nouveau}/caster.yaml", "--check"], capture_output=True)
    verifie(r.returncode == 1, "caster --check refuse aussi ce dossier (cohérent avec le rapport)")
    sans_secret("caster --check", r.stdout, r.stderr)


def essai_refus(base):
    print("== refus sans rien laisser")
    ancien = f"{base}/refus/ancien"
    dossier_propre(ancien)
    avant = instantane(ancien)
    existe = f"{base}/refus/existe"
    os.makedirs(existe)
    code, _, err = lancer(ancien, existe)
    verifie(code == 3 and os.listdir(existe) == [], f"nouveau dossier existant : code 3, rien écrit ({code})")
    code, _, _ = lancer(ancien, f"{ancien}/dedans")
    verifie(code == 3 and not os.path.exists(f"{ancien}/dedans"), "nouveau dossier dans l'ancien : refusé")
    code, _, _ = lancer(f"{base}/refus/absent", f"{base}/refus/n1")
    verifie(code == 3 and not os.path.exists(f"{base}/refus/n1"), "ancien dossier absent : code 3")
    code, _, _ = lancer("--config", "a/b.yaml", ancien, f"{base}/refus/n2")
    verifie(code == 2, "--config avec un « / » : mauvaise utilisation")
    code, _, _ = lancer(ancien)
    verifie(code == 2, "un seul dossier : mauvaise utilisation")
    verifie(instantane(ancien) == avant, "ancien dossier intact après les refus")
    # caster.yaml hors du sous-ensemble YAML, fichier nommé absent : rien n'est créé.
    a2 = f"{base}/refus/ancre"
    ecrire(f"{a2}/caster.yaml", "listen: &a\n  - ip: 127.0.0.1\n")
    code, _, err = lancer(a2, f"{base}/refus/n3")
    verifie(code == 3 and not os.path.exists(f"{base}/refus/n3") and "caster.yaml:1:" in err,
            "caster.yaml illisible : code 3, ligne nommée, rien créé")
    a3 = f"{base}/refus/manque"
    ecrire(f"{a3}/caster.yaml", "listen:\n  - ip: 127.0.0.1\nsource_auth_file: absent.auth\n")
    code, _, err = lancer(a3, f"{base}/refus/n4")
    verifie(code == 3 and not os.path.exists(f"{base}/refus/n4"), "fichier nommé absent : code 3, rien créé")
    # Nouveau dossier placé dans l'ancien par un lien symbolique (le parent, ou lui-même).
    os.symlink(ancien, f"{base}/refus/lien")
    code, _, err = lancer(ancien, f"{base}/refus/lien/dedans")
    verifie(code == 3 and not os.path.exists(f"{ancien}/dedans"),
            f"nouveau dossier dans l'ancien par un lien symbolique : refusé (code {code})")
    os.symlink(f"{ancien}/dedans2", f"{base}/refus/lien2")
    code, _, err = lancer(ancien, f"{base}/refus/lien2")
    verifie(code == 3 and not os.path.lexists(f"{ancien}/dedans2"),
            f"nouveau dossier = lien vers l'ancien : refusé (code {code})")
    verifie(instantane(ancien) == avant, "ancien dossier intact après les liens")
    verifie(not [n for n in os.listdir(f"{base}/refus") if ".reprise-" in n],
            "aucun dossier temporaire laissé par les refus")
    # Un dossier en lecture seule pour tous reste lisible : l'outil n'a besoin que de lire.
    # En root, les droits ne s'appliquent pas : l'essai ne prouverait rien, il est sauté.
    if os.geteuid() == 0:
        print("  sauté : ancien dossier en lecture seule (essai lancé en root, les droits ne "
              "s'appliquent pas)")
    else:
        a4 = f"{base}/refus/lecture-seule"
        dossier_propre(a4)
        for racine, _, fichiers in os.walk(a4):
            for nom in fichiers:
                os.chmod(os.path.join(racine, nom), 0o444)
        os.chmod(a4, 0o555)
        code, _, err = lancer(a4, f"{base}/refus/n5")
        verifie(code == 0, f"ancien dossier en lecture seule : repris (code {code}) {err[:200]}")
        os.chmod(a4, 0o755)


def essai_atomique(base):
    print("== reprise atomique (arrêt brutal, échec juste avant la fin)")
    ancien = f"{base}/atomique/ancien"
    dossier_propre(ancien)
    avant = instantane(ancien)
    parent = f"{base}/atomique"
    # Échec simulé juste avant le rename : rien ne reste, ni le dossier final ni le temporaire.
    code, _, err = lancer(ancien, f"{parent}/n1", env={"CASTER_REPRISE_ESSAI": "echec"})
    if code == 0:
        print("  sauté : binaire sans crochet d'essai (construit sans CASTER_ESSAIS)")
        return
    verifie(code == 3 and not os.path.exists(f"{parent}/n1"), f"échec avant la fin : code 3, rien publié ({code})")
    verifie(not [n for n in os.listdir(parent) if ".reprise-" in n], "échec : dossier temporaire retiré")
    # Arrêt brutal (SIGKILL) après le rapport, juste avant le rename : le dossier final n'existe
    # pas ; seul reste le dossier temporaire caché « .n2.reprise-XXXXXX », complet ou non.
    code, _, err = lancer(ancien, f"{parent}/n2", env={"CASTER_REPRISE_ESSAI": "arret"})
    verifie(code in (-9, 137), f"arrêt brutal simulé (code {code})")
    verifie(not os.path.exists(f"{parent}/n2"), "arrêt brutal : le dossier final n'existe pas")
    restes = [n for n in os.listdir(parent) if n.startswith(".n2.reprise-")]
    verifie(len(restes) == 1, f"arrêt brutal : le dossier temporaire caché reste seul ({restes})")
    if restes:
        verifie(os.stat(f"{parent}/{restes[0]}").st_mode & 0o777 == 0o700, "dossier temporaire en 0700")
    verifie(instantane(ancien) == avant, "ancien dossier intact après l'arrêt brutal")
    # Après coup, une reprise normale publie le dossier final en entier.
    code, out, err = lancer(ancien, f"{parent}/n3")
    verifie(code == 0 and os.path.exists(f"{parent}/n3/RAPPORT-REPRISE.txt"), f"reprise suivante publiée ({code})")
    verifie(f"{parent}/n3/RAPPORT-REPRISE.txt" in out or os.path.realpath(f"{parent}/n3") in out,
            "la sortie nomme le dossier final, pas le temporaire")
    verifie(".reprise-" not in lire(f"{parent}/n3/RETOUR-ARRIERE.txt").decode()
            and ".reprise-" not in lire(f"{parent}/n3/RAPPORT-REPRISE.txt").decode(),
            "note et rapport nomment le dossier final, pas le temporaire")


def essai_volume(base):
    print("== volume : 5 000 comptes, 2 000 points de montage, 1 000 règles")
    ancien = f"{base}/volume/ancien"
    nouveau = f"{base}/volume/nouveau"
    ecrire(f"{ancien}/caster.yaml", "listen:\n  - ip: 127.0.0.1\nsource_auth_file: source.auth\n"
           "sourcetable_file: sourcetable.dat\nblocklist_file: blocklist\n")
    ecrire(f"{ancien}/source.auth", "".join(f"B{k:05d}:u{k}:mdp-factice-{k}\n" for k in range(5000)))
    ecrire(f"{ancien}/sourcetable.dat", "".join(
        f"STR;B{k:05d};x;RTCM 3.3;;2;GPS;E;FRA;{40 + k % 10}.5;{k % 7}.25;0;0;E;none;B;N;0;\n"
        for k in range(2000)))
    ecrire(f"{ancien}/blocklist", "".join(f"10.{k // 256}.{k % 256}.0/24 {k % 5}\n" for k in range(1000)))
    debut = time.time()
    code, out, err = lancer(ancien, nouveau, attendre=1200)
    duree = time.time() - debut
    verifie(code == 0, f"volume : code 0 (obtenu {code}) {err[:200]}")
    rapport = lire(f"{nouveau}/RAPPORT-REPRISE.txt").decode()
    verifie(rapport.count("[IDENTIQUE] compte source.auth") == 5000, "5 000 comptes retrouvés")
    verifie(rapport.count("[IDENTIQUE] point de montage") == 2000, "2 000 points de montage retrouvés")
    verifie(rapport.count("[IDENTIQUE] règle blocklist") == 1000, "1 000 règles retrouvées")
    sans_secret("volume", out, err, rapport)
    print(f"  ({duree:.1f} s)")


def main():
    with tempfile.TemporaryDirectory(prefix="caster-reprise-") as base:
        essai_propre(base)
        essai_abime(base)
        essai_refus(base)
        essai_atomique(base)
        essai_volume(base)
    print(f"reprise : {verifications} vérification(s), {echecs} échec(s)")
    sys.exit(1 if echecs else 0)


if __name__ == "__main__":
    main()
