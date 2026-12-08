#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Résistance du caster aux abus venus du réseau (127.0.0.1 seulement, caster en boîte noire).

    python3 resistance.py [--port 25400] [--seulement MOT] [--fuzz 6000]

Chaque abus est joué contre un caster neuf, avec deux rovers témoins honnêtes. Pour chacun, trois
vérifications : (1) les témoins continuent d'être servis ; (2) la mémoire du caster reste bornée ;
(3) une ligne claire apparaît au journal. Écrit resultats/resistance.json et resistance.md.
Aucune attaque ne sort de la machine.
"""
import argparse
import json
import os
import random
import re
import select
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

import commun

RESULTATS = os.path.join(commun.ICI, "resultats")
SILENCE_MAX = 3.5      # un témoin reçoit un lot par seconde : plus de 3,5 s sans rien, il n'est plus « servi »
MEMOIRE_MAX_KO = 200000  # borne large : un caster au repos tient en 8 Mo


class Scene:
    """Un caster neuf, ses deux bases, deux témoins (un par base), et les relevés communs."""

    ouvertes = []  # scènes pas encore fermées par bilan() : main() les ferme si un essai casse

    def __init__(self, port, comptes=False, options="", tls=False):
        self.travail = tempfile.mkdtemp(prefix="essais-resistance-")
        Scene.ouvertes.append(self)
        self.caster = commun.Caster(port, comptes=comptes, options=options, tls=tls,
                                    hors_near=["ABUS1", "ABUS2"], dossier=os.path.join(self.travail, "caster"))
        self.caster.lancer()
        self.port = port
        self.sources = commun.lancer_sources(port)
        self.temoins = [commun.Temoin(port, "BASE1", compte=comptes), commun.Temoin(port, "BASE2", compte=comptes)]
        for t in self.temoins:
            t.start()
        for t in self.temoins:
            t.pret.wait(5)
        time.sleep(1.5)
        self.pid = self.caster.pid()
        self.rss_avant = commun.rss_ko(self.pid)
        self.rss_max = self.rss_avant
        self.cpu_avant = commun.cpu_s(self.pid)
        self.debut = time.time()
        self.journal_debut = self.caster.taille_journal()
        self.acces_debut = len(self.caster.lire("access.log"))
        self._j, self._a = self.journal_debut, self.acces_debut
        for t in self.temoins:
            t.plus_long_silence = 0.0
        self.fin_releve = threading.Event()
        self.releveur = threading.Thread(target=self.relever, daemon=True)
        self.releveur.start()

    def relever(self):
        while not self.fin_releve.wait(0.2):
            self.rss_max = max(self.rss_max, commun.rss_ko(self.pid))

    def journal(self):
        return self.caster.journal_depuis(self.journal_debut)

    def depuis(self):
        """Formes des lignes écrites depuis le dernier appel, hors bruit de fond : (journal, accès)."""
        time.sleep(0.4)
        journal = self.caster.journal_depuis(self._j)
        acces = self.caster.lire("access.log")[self._a:]
        self._j += len(journal.encode(errors="replace"))
        self._a += len(acces)
        sorties = []
        for texte in (journal, acces):
            formes = {}
            for l in texte.splitlines():
                f = re.sub(r"\d+", "N", nettoyer(l))[:120].replace("ADRESSE ID ", "")
                if f in ("New connection",) or f.startswith("RTCM: N packets sent"):
                    continue
                formes[f] = formes.get(f, 0) + 1
            sorties.append(sorted(formes.items(), key=lambda kv: -kv[1])[:4])
        return sorties

    def bilan(self, attendu, observe, motifs_journal, repos=3.0):
        """Ferme la scène et rend la ligne du tableau. `motifs_journal` : expressions dont une au moins
        doit apparaître au journal pendant l'abus."""
        time.sleep(repos)
        vivant = self.caster.vivant()
        rss_apres = commun.rss_ko(self.pid) if vivant else 0
        self.fin_releve.set()
        self.releveur.join(1)
        cpu = commun.cpu_s(self.pid) - self.cpu_avant if vivant else 0.0
        duree = time.time() - self.debut
        journal = self.journal()
        silences = [t.plus_long_silence for t in self.temoins]
        coupes = [t.coupe for t in self.temoins]
        octets = [t.octets for t in self.temoins]
        rebut = sum(t.rebut for t in self.temoins)
        for t in self.temoins:
            t.arreter()
        for s in self.sources:
            s.arreter()
        code = self.caster.arreter()
        lignes_vues = []
        for motif in motifs_journal:
            trouvees = [l for l in journal.splitlines() if re.search(motif, l)]
            if trouvees:
                lignes_vues.append((motif, len(trouvees), nettoyer(trouvees[0])))
        formes = {}
        for l in journal.splitlines():
            f = re.sub(r"\d+", "N", nettoyer(l))[:110]
            formes[f] = formes.get(f, 0) + 1
        acces = self.caster.lire("access.log")[self.acces_debut:]
        formes_acces = {}
        for l in acces.splitlines():
            f = re.sub(r"\d+", "N", nettoyer(l))[:110]
            formes_acces[f] = formes_acces.get(f, 0) + 1
        servis = vivant and not any(coupes) and max(silences) <= SILENCE_MAX and min(octets) > 0 and rebut == 0
        memoire = vivant and self.rss_max <= MEMOIRE_MAX_KO
        journal_ok = bool(lignes_vues) or not motifs_journal
        res = {
            "attendu": attendu, "observe": observe, "caster_vivant": vivant, "code_arret": code,
            "temoins_servis": servis, "silence_max_s": round(max(silences), 1), "temoins_coupes": sum(coupes),
            "memoire_bornee": memoire, "rss_avant_ko": self.rss_avant, "rss_max_ko": self.rss_max,
            "rss_apres_ko": rss_apres, "cpu_caster_pc": round(100.0 * cpu / duree, 1),
            "journal_ok": journal_ok, "journal_exemples": lignes_vues, "journal_lignes": journal.count("\n"),
            "journal_octets": len(journal), "temoins_rebut": rebut, "temoins_octets": octets,
            "journal_formes": sorted(formes.items(), key=lambda kv: -kv[1])[:14],
            "acces_formes": sorted(formes_acces.items(), key=lambda kv: -kv[1])[:14], "acces_lignes": acces.count("\n"),
        }
        res["defauts"] = ([] if servis else ["rovers gênés"]) + ([] if memoire else ["mémoire"]) \
            + ([] if journal_ok else ["journal muet"]) + ([] if code == 0 else ["arrêt du caster"])
        shutil.rmtree(self.travail, ignore_errors=True)
        Scene.ouvertes.remove(self)
        return res

    def abandonner(self):
        """Ferme tout après un essai cassé, pour que l'essai suivant trouve le port libre."""
        # La scène peut avoir cassé pendant sa création : chaque étape tient compte de ce qui manque.
        Scene.ouvertes.remove(self)
        if hasattr(self, "fin_releve"):
            self.fin_releve.set()
        for objet in list(getattr(self, "temoins", [])) + list(getattr(self, "sources", [])):
            try:
                objet.arreter()
            except Exception:
                pass
        if hasattr(self, "caster"):
            try:
                self.caster.arreter()
            except Exception:
                pass
        shutil.rmtree(self.travail, ignore_errors=True)


def nettoyer(ligne):
    """Une ligne de journal pour le tableau : sans l'heure, coupée à 160 caractères."""
    ligne = re.sub(r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d+ ", "", ligne)
    ligne = re.sub(r"127\.0\.0\.1:\d+ \d+ ", "ADRESSE ID ", ligne)
    return ligne[:160]


def prise(port, delai=5):
    s = socket.create_connection((commun.HOTE, port), timeout=delai)
    return s


def reponse(s, delai=3, maxi=4096):
    """Lit ce que le caster répond, `delai` secondes au plus en tout. Rend (octets, fermé) ; une
    connexion remise à zéro par le caster (RST) est une connexion fermée."""
    fin = time.time() + delai
    d = b""
    try:
        while len(d) < maxi:
            reste = fin - time.time()
            if reste <= 0:
                return d, False
            s.settimeout(reste)
            x = s.recv(4096)
            if not x:
                return d, True
            d += x
    except (ConnectionResetError, BrokenPipeError):
        return d, True
    except (socket.timeout, OSError):
        return d, False
    return d, False


def descripteurs(pid):
    """Nombre de descripteurs ouverts par le caster (lu dans /proc : la boîte reste noire)."""
    try:
        return len(os.listdir("/proc/%d/fd" % pid))
    except OSError:
        return 0


def source_acceptee(source, point="ABUS1"):
    """Annonce la source d'abus ; un refus du caster casse l'essai (il ne mesurerait plus rien)."""
    source.sendall(("SOURCE %s /%s\r\n\r\n" % (commun.SOURCE_MDP, point)).encode())
    d, _ = reponse(source, 2, 64)
    if not d.startswith(b"ICY 200"):
        raise RuntimeError("source d'abus refusée par le caster : %r" % d[:40])


def premiere_ligne(d):
    return d.split(b"\r\n")[0].decode(errors="replace")[:60] if d else "(rien)"


# --------------------------------------------------------------------------- les abus

def abus_slowloris(port):
    """500 connexions qui envoient leur en-tête un octet toutes les 5 s, sans jamais finir."""
    sc = Scene(port)
    n, duree = 500, 80
    prises = []
    for _ in range(n):
        s = prise(port)
        s.setblocking(False)
        s.send(b"GET /BASE1 HTTP/1.1\r\nUser-Agent: NTRIP lent\r\nX-Lent: ")
        prises.append(s)
    debut = time.time()
    fermees_a = {}
    while time.time() - debut < duree:
        time.sleep(5)
        for i, s in enumerate(prises):
            if i in fermees_a:
                continue
            try:
                if s.recv(4096) == b"":
                    fermees_a[i] = time.time() - debut
                    continue
            except BlockingIOError:
                pass
            except OSError:
                fermees_a[i] = time.time() - debut
                continue
            try:
                s.send(b"a")
            except OSError:
                fermees_a[i] = time.time() - debut
    for s in prises:
        s.close()
    delais = sorted(fermees_a.values())
    observe = "%d connexions lentes sur %d fermées par le caster" % (len(delais), n)
    if delais:
        observe += ", entre %.0f et %.0f s après leur ouverture" % (delais[0], delais[-1])
    res = sc.bilan("fermées au délai total d'une requête (60 s par défaut), même si un octet arrive encore",
                   observe, [r"timeout", r"request.*too long|read timeout"])
    if len(delais) < n:
        res.setdefault("defauts", []).append("connexions gardées")
    return res


def abus_tls(port):
    """Sur le port TLS : 300 connexions muettes, 300 débuts de poignée de main abandonnés, 300 poignées de
    main complètes puis plus rien, puis 2 000 poignées de main complètes à la suite (coût en processeur)."""
    sc = Scene(port, tls=True)
    port_tls = sc.caster.port_tls
    contexte = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    contexte.check_hostname = False
    contexte.verify_mode = ssl.CERT_NONE
    # Début d'une vraie poignée de main (ClientHello), coupé à 100 octets.
    entree, sortie = ssl.MemoryBIO(), ssl.MemoryBIO()
    objet = contexte.wrap_bio(entree, sortie)
    try:
        objet.do_handshake()
    except ssl.SSLWantReadError:
        pass
    bonjour = sortie.read()
    groupes = {"muettes": [], "poignée de main coupée": [], "poignée de main faite puis silence": []}
    debut = time.time()
    for _ in range(300):
        groupes["muettes"].append(prise(port_tls))
        s = prise(port_tls)
        s.sendall(bonjour[:100])
        groupes["poignée de main coupée"].append(s)
        try:
            groupes["poignée de main faite puis silence"].append(commun.ouvrir(port_tls, tls=True, delai=5))
        except (OSError, ssl.SSLError):
            pass
    faites = len(groupes["poignée de main faite puis silence"])
    fermees = {nom: {} for nom in groupes}
    while time.time() - debut < 80:
        time.sleep(2)
        for nom, prises in groupes.items():
            for i, s in enumerate(prises):
                if i in fermees[nom]:
                    continue
                s.setblocking(False)
                try:
                    if s.recv(4096) == b"":
                        fermees[nom][i] = time.time() - debut
                except (BlockingIOError, ssl.SSLWantReadError):
                    pass
                except (OSError, ssl.SSLError):
                    fermees[nom][i] = time.time() - debut
    for prises in groupes.values():
        for s in prises:
            s.close()
    morceaux = []
    restees = 0
    for nom, prises in groupes.items():
        d = sorted(fermees[nom].values())
        restees += len(prises) - len(d)
        morceaux.append("%s : %d sur %d fermées par le caster%s" % (
            nom, len(d), len(prises), ", entre %.0f et %.0f s" % (d[0], d[-1]) if d else ""))
    # Coût : 2 000 poignées de main complètes à la suite, par 8 fils.
    cpu0, t0 = commun.cpu_s(sc.pid), time.time()
    reussies = [0]
    verrou = threading.Lock()

    def ouvrier():
        for _ in range(250):
            try:
                s = commun.ouvrir(port_tls, tls=True, delai=5)
                s.close()
                with verrou:
                    reussies[0] += 1
            except (OSError, ssl.SSLError):
                pass

    fils = [threading.Thread(target=ouvrier, daemon=True) for _ in range(8)]
    for f in fils:
        f.start()
    for f in fils:
        f.join(120)
    duree, cpu = time.time() - t0, commun.cpu_s(sc.pid) - cpu0
    res = sc.bilan("une connexion TLS qui n'aboutit pas à une requête est fermée au délai de lecture (60 s) ; une "
                   "rafale de poignées de main ne prive pas les rovers servis",
                   "%s ; puis %d poignées de main complètes en %.1f s (%.0f par seconde, %.1f ms de processeur du "
                   "caster chacune)" % (" ; ".join(morceaux), reussies[0], duree, reussies[0] / max(duree, 0.001),
                                        1000.0 * cpu / max(reussies[0], 1)),
                   [r"timeout", r"TLS|SSL|ssl|handshake"])
    res["poignees_faites"] = faites
    if faites < 300 or reussies[0] < 1980:
        res.setdefault("defauts", []).append("poignées de main TLS échouées (%d sur 300, %d sur 2000)"
                                             % (faites, reussies[0]))
    if restees:
        res.setdefault("defauts", []).append("connexions gardées")
    return res


def abus_rover_muet(port):
    """300 rovers s'abonnent et ne lisent jamais ; la base envoie 200 ko/s pendant 25 s."""
    sc = Scene(port)
    n = 300
    repos = descripteurs(sc.pid)
    source = prise(port)
    source_acceptee(source)
    muets = []
    for _ in range(n):
        s = prise(port)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        s.sendall(b"GET /ABUS1 HTTP/1.0\r\nUser-Agent: NTRIP muet\r\n\r\n")
        muets.append(s)
    time.sleep(1)
    lot = b"".join(commun.rtcm_msm4(1074, 9, k * 1000, graine=k) for k in range(60))
    trame_seule = commun.rtcm_msm4(1074, 9, 0, graine=0)
    debut = time.time()
    envoyes = 0
    source.settimeout(5)
    while time.time() - debut < 25:
        try:
            source.sendall(lot * 2)
            envoyes += 2 * len(lot)
        except OSError:
            break
        time.sleep(0.1)
    # Le caster garde-t-il la connexion d'un rover écarté ? On compte ses descripteurs pendant que la base
    # continue d'émettre doucement (si elle partait, ses abonnés seraient fermés avec elle).
    restes = []
    for attente in (0, 30, 60, 90):
        while time.time() - debut < 25 + attente:
            try:
                source.sendall(trame_seule)
            except OSError:
                break
            time.sleep(1)
        restes.append((attente, max(0, descripteurs(sc.pid) - repos - 1)))
    for s in muets:
        s.close()
    source.close()
    dernier = restes[-1][1]
    res = sc.bilan("chaque rover qui ne lit pas est écarté quand sa file dépasse `backlog_evbuffer`, puis sa "
                   "connexion est fermée ; mémoire par rover bornée",
                   "%d rovers muets ; %.1f Mo envoyés par la base en 25 s ; connexions de rovers muets encore "
                   "tenues par le caster : %s" % (n, envoyes / 1e6, " ; ".join(
                       "%d après %d s" % (r, t) if t else "%d à la fin de la rafale" % r for t, r in restes)),
                   [r"backlog", r"dropping"])
    res["connexions_restantes"] = restes
    if dernier > 0:
        res.setdefault("defauts", []).append("connexions gardées")
    return res


def abus_connexions(port):
    """12 000 connexions ouvertes d'un coup, muettes, gardées 20 s ; puis un rover honnête demande un flux."""
    limite = commun.lever_limite_fichiers()
    sc = Scene(port)
    n = min(12000, limite - 200)
    prises, refusees = [], 0
    debut = time.time()
    for _ in range(n):
        try:
            s = socket.socket()
            s.settimeout(2)
            s.connect((commun.HOTE, port))
            prises.append(s)
        except OSError:
            refusees += 1
    ouverture = time.time() - debut
    # Un rover honnête pendant l'inondation.
    t0 = time.time()
    honnete = "refusé"
    try:
        s = prise(port, 5)
        s.sendall(b"GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP honnete\r\n\r\n")
        tete, _ = commun.lire_tete(s, 5)
        if tete.startswith(b"ICY 200"):
            honnete = "servi en %.2f s" % (time.time() - t0)
        s.close()
    except OSError:
        pass
    time.sleep(20)
    fermees = 0
    for s in prises:
        s.setblocking(False)
        try:
            if s.recv(1) == b"":
                fermees += 1
        except BlockingIOError:
            pass
        except OSError:
            fermees += 1
    for s in prises:
        s.close()
    res = sc.bilan("connexions muettes acceptées sans gêner les rovers servis (leur fermeture au délai de "
                   "lecture est vérifiée par l'abus Slowloris ; le plafond `max_clients` n'est pas atteint ici)",
                   "%d connexions ouvertes en %.1f s (%d refusées à l'ouverture, %d déjà fermées par le caster "
                   "après 20 s) ; un rover honnête arrivé pendant ce temps : %s" % (len(prises), ouverture,
                                                                                 refusees, fermees, honnete),
                   [r" New connection$"], repos=5.0)
    res["rover_honnete"] = honnete
    if honnete == "refusé":
        res.setdefault("defauts", []).append("rover honnête refusé")
    return res


def essai_mdp(port, i, delai=1.5):
    """Un mot de passe faux (rover si i pair, source sinon). Rend la première ligne de la réponse."""
    try:
        s = prise(port, 3)
        if i % 2 == 0:
            s.sendall(("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP rafale\r\n"
                       "Authorization: Basic %s\r\n\r\n" % commun.basic(commun.ROVER_NOM, "faux-%d" % i)).encode())
        else:
            s.sendall(("SOURCE faux-%d /ABUS1\r\n\r\n" % i).encode())
        d, ferme = reponse(s, delai, 512)
        s.close()
        if d:
            return premiere_ligne(d)
        return "fermée sans réponse" if ferme else "aucune réponse (connexion gardée muette)"
    except OSError as e:
        return "connexion refusée (%s)" % type(e).__name__


def abus_mots_de_passe(port):
    """Mots de passe faux en rafale (rovers et sources), bannissement par défaut : 60 essais à la suite,
    puis 300 connexions ouvertes d'avance qui envoient toutes un mot de passe faux au même instant."""
    sc = Scene(port, comptes=True)
    codes = {}
    cpu0 = commun.cpu_s(sc.pid)
    debut = time.time()
    for i in range(60):
        cle = essai_mdp(port, i, 0.5)
        codes[cle] = codes.get(cle, 0) + 1
    duree = time.time() - debut
    cpu_suite = commun.cpu_s(sc.pid) - cpu0
    # Un rover au bon mot de passe, depuis la même adresse, pendant le bannissement.
    bon = "?"
    try:
        s = prise(port, 3)
        s.sendall(("GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP honnete\r\nAuthorization: Basic %s\r\n\r\n"
                   % commun.basic(commun.ROVER_NOM, commun.ROVER_MDP)).encode())
        d, ferme = reponse(s, 1.5, 64)
        bon = premiere_ligne(d) if d else ("fermée sans réponse" if ferme else "aucune réponse (connexion gardée muette)")
        s.close()
    except OSError as e:
        bon = "connexion refusée (%s)" % type(e).__name__
    # Rafale : 300 connexions ouvertes, puis 300 mots de passe faux d'un coup.
    cpu1 = commun.cpu_s(sc.pid)
    prises = []
    for _ in range(300):
        try:
            prises.append(prise(port, 3))
        except OSError:
            pass
    for i, s in enumerate(prises):
        try:
            s.sendall(("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP rafale\r\n"
                       "Authorization: Basic %s\r\n\r\n" % commun.basic(commun.ROVER_NOM, "rafale-%d" % i)).encode())
        except OSError:
            pass
    time.sleep(2)
    rafale = {}
    for s in prises:
        s.setblocking(False)
        try:
            d = s.recv(512)
            cle = premiere_ligne(d) if d else "fermée sans réponse"
        except BlockingIOError:
            cle = "aucune réponse (connexion gardée muette)"
        except OSError:
            cle = "fermée sans réponse"
        rafale[cle] = rafale.get(cle, 0) + 1
        s.close()
    cpu_rafale = commun.cpu_s(sc.pid) - cpu1

    def texte(c):
        return " ; ".join("%d × `%s`" % (v, k) for k, v in sorted(c.items(), key=lambda kv: -kv[1]))

    res = sc.bilan("après 5 mots de passe faux en une minute, l'adresse est bannie 60 s : plus aucune réponse ni "
                   "calcul d'empreinte ; les rovers déjà servis restent servis",
                   "60 essais à la suite en %.0f s : %s (processeur du caster : %.2f s) ; pendant le bannissement, le "
                   "bon mot de passe depuis la même adresse : %s ; puis 300 mots de passe faux d'un coup sur des "
                   "connexions ouvertes d'avance : %s (processeur : %.2f s)"
                   % (duree, texte(codes), cpu_suite, bon, texte(rafale), cpu_rafale),
                   [r"banned for \d+ seconds"])
    res["reponses"] = codes
    res["rafale"] = rafale
    repondus = sum(v for k, v in codes.items() if "401" in k or "Bad Password" in k)
    if "200" in bon:
        res.setdefault("defauts", []).append("adresse bannie servie")
    if any("200" in k or "401" in k or "Bad Password" in k for k in rafale):
        res.setdefault("defauts", []).append("réponse pendant le bannissement")
    if repondus != 5:
        res.setdefault("defauts", []).append("bannissement")
        res["observe"] += " ; ATTENDU : 5 réponses avant le bannissement, vu : %d" % repondus
    return res


REQUETES_MAL_FORMEES = [
    ("ligne de requête de 1 Mo", b"GET /" + b"A" * 1000000 + b" HTTP/1.1\r\n\r\n"),
    ("en-tête de 1 Mo", b"GET /BASE1 HTTP/1.1\r\nX: " + b"B" * 1000000 + b"\r\n\r\n"),
    ("50 000 en-têtes", b"GET /BASE1 HTTP/1.1\r\n" + b"X-A: b\r\n" * 50000 + b"\r\n"),
    ("1 Mo sans fin de ligne", b"\x00\xff\x7f" * 350000),
    ("binaire au hasard (64 ko)", bytes(random.Random(1).getrandbits(8) for _ in range(65536))),
    ("octets nuls", b"\x00" * 4096 + b"\r\n\r\n"),
    ("méthode inconnue", b"BREW /BASE1 HTTP/1.1\r\n\r\n"),
    ("ligne vide puis requête", b"\r\n\r\nGET /BASE1 HTTP/1.1\r\n\r\n"),
    ("Content-Length énorme", b"POST /BASE1 HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n"),
    ("Content-Length négatif", b"POST /BASE1 HTTP/1.1\r\nContent-Length: -1\r\n\r\n"),
    ("Authorization de 100 ko", b"GET /BASE1 HTTP/1.1\r\nAuthorization: Basic " + b"QUJD" * 25000 + b"\r\n\r\n"),
    ("chemin avec ../", b"GET /../../etc/passwd HTTP/1.1\r\nUser-Agent: NTRIP x\r\n\r\n"),
    ("chemin %00 et espaces", b"GET /BASE1%00 /x  HTTP/1.1\r\n\r\n"),
    ("poignée de main TLS sur le port en clair", bytes.fromhex("160301020001000001fc0303") + b"\x11" * 500),
    ("requête HTTP/2", b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"),
    ("SOURCE sans mot de passe", b"SOURCE\r\n\r\n"),
    ("SOURCE avec mot de passe de 100 ko", b"SOURCE " + b"p" * 100000 + b" /BASE1\r\n\r\n"),
    ("chunked à taille invalide", b"POST /ABUS1 HTTP/1.1\r\nAuthorization: Basic " +
     commun.basic("source", commun.SOURCE_MDP).encode() + b"\r\nTransfer-Encoding: chunked\r\n\r\nzzzz\r\nabc\r\n"),
    ("chunked à taille géante", b"POST /ABUS1 HTTP/1.1\r\nAuthorization: Basic " +
     commun.basic("source", commun.SOURCE_MDP).encode() +
     b"\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFFFFFFFFFFFFFFFF\r\nabc\r\n"),
    ("administration sans compte", b"GET /adm/api/v1/net HTTP/1.1\r\n\r\n"),
    ("fins de ligne \\n seules, 10 000 lignes", b"GET /BASE1 HTTP/1.1\n" + b"A: b\n" * 10000 + b"\n"),
]


# Formes que le caster a le droit de servir : un chemin inconnu donne la liste des points de montage
# (convention NTRIP), et les deux « chunked » portent le bon mot de passe de source.
FORMES_VALIDES = ("chemin avec ../", "chunked à taille invalide", "chunked à taille géante")


def abus_requetes(port):
    """Requêtes mal formées, trop longues ou en binaire, une par connexion, chacune 20 fois."""
    sc = Scene(port, options="ban_failures: 0\n")
    details = []
    sc.depuis()
    for nom, requete in REQUETES_MAL_FORMEES:
        reponses = {}
        for _ in range(20):
            try:
                s = prise(port, 3)
                s.settimeout(3)
                try:
                    s.sendall(requete)
                except OSError:
                    pass
                d, ferme = reponse(s, 3, 1024)
                cle = premiere_ligne(d) + ("" if ferme else " (connexion laissée ouverte)")
                s.close()
            except OSError as e:
                cle = "connexion refusée (%s)" % type(e).__name__
            reponses[cle] = reponses.get(cle, 0) + 1
        journal, acces = sc.depuis()
        details.append((nom, len(requete), reponses, journal, acces))
        if not sc.caster.vivant():
            break
    ouvertes = [d for d in details if any("laissée ouverte" in k for k in d[2])]
    # Une connexion laissée ouverte doit tomber au délai de lecture (60 s par défaut) : on le mesure.
    delais = {}
    en_attente = []
    for d in ouvertes:
        requete = dict(REQUETES_MAL_FORMEES)[d[0]]
        try:
            s = prise(port, 3)
            s.sendall(requete)
            en_attente.append((d[0], s, time.time()))
        except OSError:
            delais[d[0]] = 0
    fin = time.time() + 75
    while en_attente and time.time() < fin:
        for nom, s, t0 in list(en_attente):
            _, ferme = reponse(s, 0.2, 1 << 16)
            if ferme:
                delais[nom] = round(time.time() - t0)
                s.close()
                en_attente.remove((nom, s, t0))
    jamais = [nom for nom, s, _ in en_attente]
    for _, s, _ in en_attente:
        s.close()
    sc.depuis()
    muettes = [d for d in details if not d[3] and not d[4]]
    # Chaque réponse est classée ; une réponse d'une autre sorte est un défaut.
    refusees, servies, sans_reponse, inattendues = [], [], [], []
    for d in details:
        for cle in d[2]:
            if cle.startswith("HTTP/1.1 4") or cle.startswith("HTTP/1.1 5"):
                sorte = refusees
            elif (cle.startswith("HTTP/1.1 200") or cle.startswith("SOURCETABLE 200")) and d[0] in FORMES_VALIDES:
                sorte = servies
            elif cle.startswith("(rien)"):
                sorte = sans_reponse
            else:
                sorte = inattendues
            if d[0] not in sorte:
                sorte.append(d[0])
    res = sc.bilan("chaque requête reçoit une erreur nette (400, 401, 404, 413, 431, 501), est servie si elle est "
                   "en fait valide, ou est fermée au délai de lecture ; jamais un plantage ni une connexion qui "
                   "reste (le contrat ne promet pas de ligne au journal pour un refus)",
                   "%d formes × 20 envois : %d refusées par une erreur 4xx ou 5xx, %d servies (requête valide pour "
                   "le caster : liste, ou source au bon mot de passe), %d sans réponse%s ; %d forme(s) gardent la "
                   "connexion ouverte%s ; %d forme(s) refusées sans aucune ligne, ni au journal général (seulement "
                   "« New connection »), ni au journal d'accès"
                   % (len(details), len(refusees), len(servies), len(sans_reponse),
                      " ; RÉPONSE INATTENDUE pour : %s" % ", ".join(inattendues) if inattendues else "",
                      len(ouvertes),
                      (" (fermées par le caster après %s s)" % ", ".join(str(v) for v in delais.values())
                       if delais else "") + (" ; JAMAIS fermées en 75 s : %s" % ", ".join(jamais) if jamais else ""),
                      len(muettes)), [])
    res["details"] = [{"forme": n, "octets": o, "reponses": r, "journal": j, "acces": a,
                       "fermee_apres_s": delais.get(n)} for n, o, r, j, a in details]
    res["formes_sans_ligne"] = [d[0] for d in muettes]
    if muettes:
        # Conforme au contrat docs/contrats/journaux.md (« Rien n'est écrit pour une erreur 400/… ») :
        # ce n'est pas une panne du caster, mais l'exploitant ne voit pas l'abus. Remarque, pas défaut.
        res.setdefault("remarques", []).append("refus sans ligne au journal")
    if jamais:
        res.setdefault("defauts", []).append("connexions gardées")
    if inattendues:
        res.setdefault("defauts", []).append("réponse inattendue")
    return res


def abus_rtcm_corrompu(port):
    """Une source envoie des trames RTCM au CRC faux, coupées, de longueur fausse, et du bruit, 30 s."""
    sc = Scene(port)
    source = prise(port)
    source_acceptee(source)
    rover = prise(port)
    rover.sendall(b"GET /ABUS1 HTTP/1.0\r\nUser-Agent: NTRIP victime\r\n\r\n")
    commun.lire_tete(rover, 3)
    rover.setblocking(False)
    hasard = random.Random(2)
    envoyes = recus = 0
    debut = time.time()
    source.settimeout(5)
    coupee = False
    while time.time() - debut < 30 and not coupee:
        bonne = commun.rtcm_msm4(1074, 9, int(time.time() * 1000) % 604800000)
        formes = [
            bonne[:-1] + bytes([bonne[-1] ^ 0x55]),                    # CRC faux
            bonne[:len(bonne) // 2],                                    # trame coupée
            b"\xd3\xff\xff" + bytes(hasard.getrandbits(8) for _ in range(40)),  # longueur 1023 annoncée, 40 octets
            b"\xd3\x00\x00" + b"\x00\x00\x00",                          # longueur 0
            bytes(hasard.getrandbits(8) for _ in range(300)),           # bruit
            b"\xd3" * 500,                                              # rafale de préambules
            bonne,
        ]
        try:
            for f in formes:
                source.sendall(f)
                envoyes += len(f)
        except OSError:
            coupee = True
        try:
            while True:
                x = rover.recv(65536)
                if not x:
                    break
                recus += len(x)
        except (BlockingIOError, OSError):
            pass
        time.sleep(0.05)
    source.close()
    rover.close()
    return sc.bilan("les octets sont relayés tels quels aux rovers de ce point de montage (contrat : le caster ne "
                    "corrige pas un flux) ; les autres points de montage ne voient rien ; le journal le dit sans "
                    "s'emballer",
                    "%.1f Mo de trames abîmées envoyés en 30 s%s ; le rover de ce point de montage a reçu %.1f Mo"
                    % (envoyes / 1e6, " (source coupée par le caster)" if coupee else "", recus / 1e6),
                    [r"RTCM: bad checksum"])


def abus_inondation(port):
    """Une source envoie autant qu'elle peut pendant 20 s ; un rover de ce point de montage lit normalement."""
    sc = Scene(port)
    source = prise(port)
    source_acceptee(source)
    rover = prise(port)
    rover.sendall(b"GET /ABUS1 HTTP/1.0\r\nUser-Agent: NTRIP lecteur\r\n\r\n")
    commun.lire_tete(rover, 3)
    rover.setblocking(False)
    lot = b"".join(commun.rtcm_msm4(1074, 9, k * 1000, graine=k) for k in range(400))
    envoyes = recus = 0
    rover_ferme = False
    source.setblocking(False)
    debut = time.time()
    while time.time() - debut < 20:
        _, pret, _ = select.select([], [source], [], 0.05)
        if pret:
            try:
                envoyes += source.send(lot)
            except BlockingIOError:
                pass
            except OSError:
                break
        if not rover_ferme:
            try:
                while True:
                    x = rover.recv(1 << 20)
                    if not x:
                        rover_ferme = True
                        break
                    recus += len(x)
            except (BlockingIOError, OSError):
                pass
    source.close()
    rover.close()
    res = sc.bilan("le caster ne garde pas en mémoire ce qu'il ne peut pas relayer ; les autres points de montage "
                    "restent servis",
                    "%.0f Mo envoyés par la source en 20 s (%.0f Mo/s) ; son rover a reçu %.0f Mo%s"
                    % (envoyes / 1e6, envoyes / 20e6, recus / 1e6,
                       ", puis a été coupé par le caster" if rover_ferme else ""),
                    [r"dropping due to backlog"])
    res["observe"] += " ; processeur du caster : %s %% d'un cœur en moyenne sur l'essai" % (
        ("%.0f" % res["cpu_caster_pc"]))
    return res


def _gga_brute(corps):
    somme = 0
    for c in corps.encode():
        somme ^= c
    return ("$%s*%02X\r\n" % (corps, somme)).encode()


GGA_FAUSSES = [
    ("somme de contrôle fausse", b"$GPGGA,120000.00,4545.6000,N,00450.4000,E,1,10,1.0,100.0,M,0.0,M,,*00\r\n"),
    ("latitude 91°", _gga_brute("GPGGA,120000.00,9100.0000,N,00450.4000,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("longitude 181°", _gga_brute("GPGGA,120000.00,4545.6000,N,18100.0000,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("minutes 99", _gga_brute("GPGGA,120000.00,4599.0000,N,00499.0000,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("latitude nan", _gga_brute("GPGGA,120000.00,nan,N,inf,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("champs vides", _gga_brute("GPGGA,,,,,,,,,,,,,,")),
    ("nombres de 300 chiffres", _gga_brute("GPGGA,120000.00," + "9" * 300 + ",N," + "9" * 300 + ",E,1,10,1.0,1,M,0,M,,")),
    ("exposants", _gga_brute("GPGGA,120000.00,1e308,N,1e-308,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("signes", _gga_brute("GPGGA,120000.00,-4545.6000,N,-00450.4000,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("pôle Nord", _gga_brute("GPGGA,120000.00,9000.0000,N,00000.0000,E,1,10,1.0,100.0,M,0.0,M,,")),
    ("pôle Sud, méridien 180°", _gga_brute("GPGGA,120000.00,9000.0000,S,18000.0000,W,1,10,1.0,100.0,M,0.0,M,,")),
    ("antipodes de la France", _gga_brute("GPGGA,120000.00,4600.0000,S,17800.0000,W,1,10,1.0,100.0,M,0.0,M,,")),
    ("altitude 1e9", _gga_brute("GPGGA,120000.00,4545.6000,N,00450.4000,E,1,10,1.0,999999999.9,M,0.0,M,,")),
    ("qualité 0", _gga_brute("GPGGA,120000.00,4545.6000,N,00450.4000,E,0,10,1.0,100.0,M,0.0,M,,")),
    ("qualité 99", _gga_brute("GPGGA,120000.00,4545.6000,N,00450.4000,E,99,10,1.0,100.0,M,0.0,M,,")),
    ("octets nuls dans la ligne", b"$GPGGA,1200\x0000.00,4545.6000,N,00450.4000,E,1,10,1.0,100.0,M,0.0,M,,*51\r\n"),
    ("binaire", bytes(random.Random(3).getrandbits(8) for _ in range(400)) + b"\r\n"),
    ("ligne de 100 ko sans fin", b"$GPGGA," + b"1" * 100000),
    ("autre phrase NMEA", _gga_brute("GPRMC,120000.00,A,4545.6000,N,00450.4000,E,0.0,0.0,051226,,,A")),
]


GGA_SERVIES = ("pôle Nord", "pôle Sud, méridien 180°", "antipodes de la France", "altitude 1e9")  # valides
GGA_TROP_LONGUES = ("nombres de 300 chiffres", "ligne de 100 ko sans fin")  # plus de 512 octets : fermée


def abus_gga(port):
    """GGA fausses ou extrêmes sur NEAR : chaque forme, puis une rafale, puis un rover qui saute sans cesse."""
    sc = Scene(port)
    details = []
    sc.depuis()
    for nom, ligne in GGA_FAUSSES:
        etat = "?"
        try:
            s = prise(port)
            s.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP gga\r\n\r\n")
            commun.lire_tete(s, 3)
            for _ in range(3):
                s.sendall(ligne)
                time.sleep(0.1)
            d, ferme = reponse(s, 2.5, 200000)
            trames, _ = commun.decoupe(d)
            if trames:
                etat = "une base est servie (station %d)" % trames[0][1]
            elif ferme:
                etat = "connexion fermée" + (" après `%s`" % premiere_ligne(d) if d else "")
            else:
                etat = "ignorée (aucune base choisie)"
            s.close()
        except (BrokenPipeError, ConnectionResetError):
            etat = "connexion fermée par le caster"
        except OSError as e:
            etat = "erreur %s" % type(e).__name__
        details.append((nom, etat, sc.depuis()[0]))
        if not sc.caster.vivant():
            break
    # Rafale : 20 rovers envoient chacun 20 000 GGA valides sans pause, en changeant de ville à chaque fois.
    rafale = 0
    villes = [(48.85, 2.35), (45.76, 4.84)]
    prises = []
    try:
        for _ in range(20):
            s = prise(port)
            s.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP rafale-gga\r\n\r\n")
            commun.lire_tete(s, 3)
            s.setblocking(False)
            prises.append(s)
        lot = b"".join((commun.gga(*villes[k % 2]) + "\r\n").encode() for k in range(200))
        debut = time.time()
        while time.time() - debut < 15:
            for s in prises:
                try:
                    rafale += s.send(lot) // 76
                except (BlockingIOError, OSError):
                    pass
                try:
                    while s.recv(65536):
                        pass
                except (BlockingIOError, OSError):
                    pass
            time.sleep(0.01)
    except OSError:
        pass
    for s in prises:
        s.close()
    res = sc.bilan("GGA fausse : ignorée sans un mot, ou connexion fermée si la ligne est trop longue ; GGA extrême "
                   "mais valide : une base est choisie ; une rafale ne fait pas écrire une ligne par GGA (moins de "
                   "2 000 lignes de journal pour tout l'essai)",
                   "%d formes essayées ; rafale : environ %d GGA valides envoyées en 15 s par 20 rovers qui sautent de Paris "
                   "à Lyon" % (len(details), rafale), [r"dist_table|Switching virtual source|client line exceeds"])
    res["details"] = [{"forme": n, "effet": e, "journal": j} for n, e, j in details]
    # Effet attendu de chaque forme : une GGA fausse qui ferait servir une base serait un défaut.
    ecarts = []
    for nom, effet, _ in details:
        attendu = "servie" if nom in GGA_SERVIES else "fermée" if nom in GGA_TROP_LONGUES else "ignorée"
        vu = "servie" if "servie" in effet else "fermée" if "fermée" in effet else "ignorée" if "ignorée" in effet else effet
        if vu != attendu:
            ecarts.append("%s (attendu : %s, vu : %s)" % (nom, attendu, vu))
    if ecarts:
        res.setdefault("defauts", []).append("GGA : " + " ; ".join(ecarts))
    if res["journal_lignes"] > 2000:
        res.setdefault("defauts", []).append("journal emballé (%d lignes)" % res["journal_lignes"])
    return res


# --------------------------------------------------------------------------- fuzz par le réseau

GRAINES = [
    b"GET /BASE1 HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP fuzz/1.0\r\n\r\n",
    b"GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP fuzz/1.0\r\nAuthorization: Basic cm92ZXI6bWRw\r\n\r\n",
    b"GET / HTTP/1.1\r\nUser-Agent: NTRIP fuzz\r\n\r\n",
    b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP fuzz\r\n"
    b"Ntrip-GGA: $GPGGA,120000.00,4545.6000,N,00450.4000,E,1,10,1.0,100.0,M,0.0,M,,*51\r\n\r\n",
    b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP fuzz\r\n\r\n$GPGGA,120000.00,4545.6000,N,00450.4000,E,1,10,1.0,100.0,M,0.0,M,,*51\r\n",
    b"SOURCE mdp-factice-source /ABUS1\r\nSource-Agent: NTRIP fuzz\r\n\r\n\xd3\x00\x13\x3e\xd0\x00\x03",
    b"SOURCE faux /ABUS2\r\n\r\n",
    b"POST /ABUS2 HTTP/1.1\r\nAuthorization: Basic c291cmNlOm1kcC1mYWN0aWNlLXNvdXJjZQ==\r\nNtrip-Version: Ntrip/2.0\r\n"
    b"Transfer-Encoding: chunked\r\n\r\n5\r\nabcde\r\n0\r\n\r\n",
    b"POST /ABUS2 HTTP/1.1\r\nAuthorization: Basic c291cmNlOmZhdXg=\r\nContent-Length: 10\r\n\r\n0123456789",
    b"GET /adm/api/v1/net?user=admin&password=faux HTTP/1.1\r\n\r\n",
    b"GET /adm/api/v1/metrics HTTP/1.1\r\nAuthorization: Basic YWRtaW46ZmF1eA==\r\n\r\n",
    b"POST /adm/api/v1/reload HTTP/1.1\r\nContent-Length: 24\r\n\r\nuser=admin&password=faux",
    b"POST /adm/api/pb/v1 HTTP/1.1\r\nContent-Type: application/x-protobuf\r\nContent-Length: 4\r\n\r\n\x08\x01\x10\x02",
    b"HEAD /BASE1 HTTP/1.1\r\n\r\n",
    b"OPTIONS * HTTP/1.1\r\n\r\n",
]
MOTS = [b"\r\n", b"\n", b"\r", b"\x00", b" ", b"\t", b":", b"/", b"%", b"%00", b"..", b"HTTP/1.1", b"HTTP/0.9", b"HTTP/9.9",
        b"Ntrip-Version: Ntrip/2.0\r\n", b"Transfer-Encoding: chunked\r\n", b"Content-Length: ", b"Authorization: Basic ",
        b"Authorization: Bearer ", b"User-Agent: NTRIP", b"Ntrip-GGA: ", b"$GPGGA,", b"*", b"-1", b"0", b"4294967296",
        b"99999999999999999999", b"\xd3", b"\xff", b"A" * 600, b"A" * 9000, b"=", b"==", b"SOURCE ", b"GET ", b"POST ",
        b"/adm/", b"/adm/api/v1/", b"NEAR", b"BASE1", b"Expect: 100-continue\r\n", b"Connection: keep-alive\r\n",
        b"X-Forwarded-For: 10.0.0.1\r\n", b"PROXY TCP4 10.0.0.1 10.0.0.2 1 2\r\n", b"\xc3\xa9", b"\x7f", b"\x80"]


def muter(hasard, requete):
    d = bytearray(requete)
    for _ in range(hasard.randint(1, 4)):
        choix = hasard.randint(0, 9)
        position = hasard.randint(0, len(d)) if d else 0
        if choix == 0 and d:        # bit retourné
            i = hasard.randrange(len(d))
            d[i] ^= 1 << hasard.randrange(8)
        elif choix == 1 and d:      # octet au hasard
            d[hasard.randrange(len(d))] = hasard.getrandbits(8)
        elif choix == 2 and d:      # coupe à la fin
            del d[hasard.randrange(len(d)):]
        elif choix == 3 and d:      # retire un morceau
            i = hasard.randrange(len(d))
            del d[i:i + hasard.randint(1, 20)]
        elif choix == 4:            # répète un morceau
            i = hasard.randrange(len(d)) if d else 0
            morceau = bytes(d[i:i + hasard.randint(1, 30)])
            d[position:position] = morceau * hasard.choice([2, 10, 300])
        elif choix in (5, 6, 7):    # insère un mot connu
            d[position:position] = hasard.choice(MOTS)
        elif choix == 8:            # insère du bruit
            d[position:position] = bytes(hasard.getrandbits(8) for _ in range(hasard.randint(1, 64)))
        else:                       # croise avec une autre graine
            autre = hasard.choice(GRAINES)
            d[position:] = autre[hasard.randint(0, len(autre)):]
    return bytes(d)


def fuzz(port, nombre, graine=20261205):
    """`nombre` requêtes mutées, une par connexion, par 32 fils. Rend la ligne du tableau."""
    sc = Scene(port, options="ban_failures: 0\n")
    hasard = random.Random(graine)
    cas = [muter(hasard, hasard.choice(GRAINES)) for _ in range(nombre)]
    classes, verrou = {}, threading.Lock()
    suivant = [0]
    arret = threading.Event()
    dernier = [None]

    def ouvrier():
        while not arret.is_set():
            with verrou:
                i = suivant[0]
                suivant[0] += 1
            if i >= nombre:
                return
            try:
                s = prise(port, 3)
                dernier[0] = i
                try:
                    s.sendall(cas[i])
                except OSError:
                    pass
                d, ferme = reponse(s, 0.6, 512)
                s.close()
                if d.startswith(b"HTTP/1.1 "):
                    cle = d[9:12].decode(errors="replace")
                elif d.startswith(b"ICY 200"):
                    cle = "ICY 200"
                elif d.startswith(b"SOURCETABLE 200"):
                    cle = "SOURCETABLE 200"
                elif d.startswith(b"ERROR"):
                    cle = d.split(b"\r\n")[0].decode(errors="replace")[:40]
                elif d:
                    cle = "autre réponse"
                else:
                    cle = "fermée sans réponse" if ferme else "aucune réponse en 0,6 s"
            except OSError as e:
                cle = "connexion refusée (%s)" % type(e).__name__
            with verrou:
                classes[cle] = classes.get(cle, 0) + 1

    debut = time.time()
    fils = [threading.Thread(target=ouvrier, daemon=True) for _ in range(32)]
    for f in fils:
        f.start()
    while any(f.is_alive() for f in fils):
        time.sleep(0.5)
        if not sc.caster.vivant():
            arret.set()
            break
    for f in fils:
        f.join(5)
    duree = time.time() - debut
    faits = min(suivant[0], nombre)
    plante = not sc.caster.vivant()
    if plante:
        os.makedirs(RESULTATS, exist_ok=True)
        for i in range(max(0, faits - 64), faits):
            with open(os.path.join(RESULTATS, "fuzz-plantage-%05d.bin" % i), "wb") as f:
                f.write(cas[i])
    res = sc.bilan("aucun plantage, aucune fuite ; chaque connexion reçoit une réponse ou est fermée",
                   "%d requêtes mutées (graine %d, %d graines valides) en %.0f s ; %s"
                   % (faits, graine, len(GRAINES), duree,
                      "LE CASTER S'EST ARRÊTÉ (derniers cas gardés dans resultats/)" if plante else
                      " ; ".join("%d × %s" % (v, k) for k, v in sorted(classes.items(), key=lambda kv: -kv[1]))),
                   [], repos=4.0)
    res["classes"] = classes
    res["cas"] = faits
    if res["rss_max_ko"] - res["rss_avant_ko"] > 20000:
        res.setdefault("defauts", []).append("mémoire (plus de 20 Mo pris pendant le fuzz)")
    return res


ABUS = [
    ("Slowloris (en-têtes au goutte-à-goutte)", abus_slowloris),
    ("TLS : connexions muettes, poignées de main abandonnées ou en rafale", abus_tls),
    ("Rovers qui ne lisent pas", abus_rover_muet),
    ("Milliers de connexions d'un coup", abus_connexions),
    ("Mots de passe en rafale", abus_mots_de_passe),
    ("Requêtes mal formées, trop longues, binaires", abus_requetes),
    ("Trames RTCM corrompues par une source", abus_rtcm_corrompu),
    ("Source qui inonde le caster", abus_inondation),
    ("GGA fausse ou extrême (NEAR)", abus_gga),
]


def commit_caster():
    """Dernier commit qui touche le code du caster essayé (dépôt où se trouve le binaire)."""
    depot = os.path.dirname(os.path.dirname(os.path.abspath(commun.BINAIRE)))
    r = subprocess.run(["git", "-C", depot, "log", "-1", "--format=%h", "--", "src", "Makefile", "proto"],
                       capture_output=True, text=True)
    return r.stdout.strip() or "inconnu"


def cellule(texte):
    return str(texte).replace("|", "\\|").replace("\n", " ")


def ecrire_rapport():
    """resistance.md : l'en-tête écrit à la main (resistance.entete.md), puis les tableaux des relevés."""
    with open(os.path.join(RESULTATS, "resistance.json")) as f:
        donnees = json.load(f)
    with open(os.path.join(commun.ICI, "resistance.entete.md")) as f:
        entete = f.read().replace("@COMMIT@", donnees.get("commit", "?")).replace("@DATE@", donnees["date"])
    mauvais = [r["abus"] for r in donnees["abus"] if not r["verdict"].startswith("OK")]
    alerte = (["", "**Attention : ce relevé contient %d abus au verdict mauvais (%s). Le § 1 a été écrit pour un "
               "relevé sans défaut : il ne vaut plus tel quel, lire le tableau du § 2.**"
               % (len(mauvais), " ; ".join(mauvais))] if mauvais else [])
    o = [entete.rstrip()] + alerte + ["", "## 2. Un abus par ligne", "",
         "« Rovers servis » : les deux rovers témoins honnêtes ont reçu leur lot chaque seconde pendant tout "
         "l'abus (plus long silence toléré : %.1f s), sans une trame abîmée. « Mémoire » : mémoire résidente du "
         "caster avant l'abus → au plus haut pendant l'abus." % SILENCE_MAX, "",
         "| Abus | Attendu | Observé | Rovers servis | Mémoire | Ligne au journal | Verdict |",
         "|---|---|---|---|---|---|---|"]
    for r in donnees["abus"]:
        if "rss_avant_ko" not in r:
            o.append("| %s | %s | %s | ? | ? | ? | **%s** |" % (r["abus"], cellule(r["attendu"]),
                                                              cellule(r["observe"]), r["verdict"]))
            continue
        exemples = r.get("journal_exemples") or []
        if r.get("formes_sans_ligne"):
            journal = "**aucune** pour %d formes sur %d (§ 3)" % (len(r["formes_sans_ligne"]), len(r["details"]))
        elif exemples:
            journal = "oui, par exemple `%s` (%d ligne(s) de ce genre)" % (cellule(exemples[0][2]), exemples[0][1])
        elif r["journal_ok"]:
            journal = "non vérifié pour cet abus (formes au § 6)"
        else:
            journal = "**non**"
        o.append("| %s | %s | %s | %s (silence max %s s) | %s → %s Mo | %s | **%s** |" % (
            r["abus"], cellule(r["attendu"]), cellule(r["observe"]),
            "oui" if r["temoins_servis"] else "**NON**", ("%.1f" % r["silence_max_s"]).replace(".", ","),
            ("%.1f" % (r["rss_avant_ko"] / 1024)).replace(".", ","),
            ("%.1f" % (r["rss_max_ko"] / 1024)).replace(".", ","), journal, r["verdict"]))
    par_nom = {r["abus"]: r for r in donnees["abus"]}
    r = par_nom.get("Requêtes mal formées, trop longues, binaires")
    if r and "details" in r:
        o += ["", "## 3. Requêtes mal formées : forme par forme", "",
              "Chaque forme est envoyée 20 fois, une par connexion. « Journal » : lignes du journal général en "
              "plus de « New connection ». « Accès » : nombre de lignes au journal d'accès pour les 20 envois.", "",
              "| Forme | Octets | Réponse du caster | Journal | Accès |", "|---|---|---|---|---|"]
        for d in r["details"]:
            rep = " ; ".join("%d × `%s`" % (v, cellule(k)) for k, v in d["reponses"].items())
            if d.get("fermee_apres_s") is not None:
                rep += " ; fermée par le caster après %d s" % d["fermee_apres_s"]
            jl = " ; ".join("`%s`" % cellule(j[0]) for j in d["journal"]) or "**aucune ligne**"
            o.append("| %s | %d | %s | %s | %d |" % (d["forme"], d["octets"], rep, jl,
                                                    sum(x[1] for x in d["acces"])))
    r = par_nom.get("GGA fausse ou extrême (NEAR)")
    if r and "details" in r:
        o += ["", "## 4. GGA fausses ou extrêmes : forme par forme", "",
              "Chaque GGA est envoyée trois fois à un rover connecté sur `NEAR`.", "",
              "| GGA | Effet | Journal |", "|---|---|---|"]
        for d in r["details"]:
            jl = " ; ".join("`%s`" % cellule(j[0]) for j in d["journal"]
                            if "New connection" not in j[0] and "Connection closed" not in j[0]) or "rien"
            o.append("| %s | %s | %s |" % (d["forme"], cellule(d["effet"]), jl))
    r = par_nom.get("Fuzz par le réseau (une requête par connexion)")
    if r and "classes" in r:
        o += ["", "## 5. Fuzz par le réseau : réponses du caster", "",
              "%d requêtes, chacune tirée d'une des %d requêtes valides puis abîmée (octets changés, morceaux "
              "coupés, répétés, mots du protocole insérés). Une requête par connexion, 32 connexions à la fois. "
              "« Aucune réponse en 0,6 s » : requête incomplète (le caster attend la suite, puis ferme au délai "
              "de lecture) ou source acceptée qui n'envoie rien." % (r["cas"], len(GRAINES)), "",
              "| Réponse | Nombre |", "|---|---|"]
        for k, v in sorted(r["classes"].items(), key=lambda kv: -kv[1]):
            o.append("| `%s` | %d |" % (cellule(k), v))
    o += ["", "## 6. Ce que le journal a écrit, abus par abus", "",
          "Formes de lignes du journal général (heure, adresse et nombres retirés), les plus fréquentes d'abord.", ""]
    for r in donnees["abus"]:
        if "journal_formes" not in r:
            continue
        o.append("- **%s** (%d lignes, %d ko en %d s) : %s" % (
            r["abus"], r["journal_lignes"], r["journal_octets"] // 1000, r["duree_s"],
            " ; ".join("`%s` × %d" % (cellule(f), n) for f, n in r["journal_formes"][:8])))
    with open(os.path.join(commun.ICI, "resistance.md"), "w") as f:
        f.write("\n".join(o) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=25400)
    ap.add_argument("--seulement", help="mots séparés par des virgules : ne rejoue que ces abus")
    ap.add_argument("--fuzz", type=int, default=6000)
    ap.add_argument("--rapport", action="store_true", help="écrit seulement resistance.md depuis resultats/")
    a = ap.parse_args()
    if a.rapport:
        ecrire_rapport()
        return 0
    commun.lever_limite_fichiers()
    os.makedirs(RESULTATS, exist_ok=True)
    resultats = []
    essais = ABUS + [("Fuzz par le réseau (une requête par connexion)", lambda port: fuzz(port, a.fuzz))]
    for nom, fonction in essais:
        if a.seulement and not any(m.strip().lower() in nom.lower() for m in a.seulement.split(",")):
            continue
        commun.port_libre_base(a.port, 1)
        debut = time.time()
        try:
            res = fonction(a.port)
        except Exception as erreur:  # un essai qui casse est un ÉCHEC visible
            res = {"verdict": "ESSAI CASSÉ", "attendu": "", "observe": "essai interrompu : %r" % (erreur,)}
            for scene in list(Scene.ouvertes):
                scene.abandonner()
        res["abus"] = nom
        res["duree_s"] = round(time.time() - debut)
        res["date"] = time.strftime("%d/%m/%Y")
        res["commit"] = commit_caster()
        resultats.append(res)
        court = {k: v for k, v in res.items() if k not in ("details", "classes", "reponses")}
        print(json.dumps(court, ensure_ascii=False))
        sys.stdout.flush()
        time.sleep(2)
    for r in resultats:
        if "verdict" not in r:
            if r.get("defauts"):
                r["verdict"] = "DÉFAUT (%s)" % ", ".join(r["defauts"])
            elif r.get("remarques"):
                r["verdict"] = "OK, avec remarque (%s)" % ", ".join(r["remarques"])
            else:
                r["verdict"] = "OK"
    sortie = os.path.join(RESULTATS, "resistance.json")
    if a.seulement and os.path.exists(sortie):
        # Essais rejoués un par un : ils remplacent leur ligne dans le relevé complet.
        with open(sortie) as f:
            anciens = json.load(f)["abus"]
        nouveaux = {r["abus"]: r for r in resultats}
        tous = [nouveaux.pop(r["abus"], r) for r in anciens] + list(nouveaux.values())
        ordre = [nom for nom, _ in essais]
        tous.sort(key=lambda r: ordre.index(r["abus"]) if r["abus"] in ordre else len(ordre))
    else:
        tous = resultats
    with open(sortie, "w") as f:
        json.dump({"date": time.strftime("%d/%m/%Y"), "commit": commit_caster(), "abus": tous}, f, indent=1,
                  ensure_ascii=False)
    ecrire_rapport()
    return 1 if any(not r["verdict"].startswith("OK") for r in resultats) else 0


if __name__ == "__main__":
    sys.exit(main())
