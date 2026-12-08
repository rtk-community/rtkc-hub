#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Compatibilité du caster avec de vrais logiciels de rovers et de bases, vue de l'extérieur.

    python3 essais/exterieurs/compatibilite.py [--port 25100] [--seulement MOT] [--sans-redirection]

Lance deux casters sur 127.0.0.1 (sans comptes, avec comptes), en clair et en TLS, puis chaque
client de clients.py dans chaque cas. Écrit resultats/compatibilite.json et compatibilite.md.
Code de sortie 1 s'il y a un ÉCHEC (un défaut du caster ou de l'essai, pas une limite d'un client).
"""
import argparse
import concurrent.futures
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

import clients
import commun

LYON = (45.76, 4.84)
MAUVAIS_MDP = "mdp-factice-faux"
POINTS_RECONNEXION = ["R%02d" % i for i in range(1, 100)]
POINTS_SOURCES = ["S%02d" % i for i in range(1, 30)]


# --------------------------------------------------------------------------- espion et redirecteur

class Espion(threading.Thread):
    """Relais TCP transparent devant le caster : note la requête de chaque connexion et le début de
    la réponse. Sert à écrire dans le tableau ce que chaque client envoie vraiment."""

    def __init__(self, cible):
        super().__init__(daemon=True)
        self.cible = cible
        self.ecoute = socket.socket()
        self.ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ecoute.bind((commun.HOTE, 0))
        self.ecoute.listen(64)
        self.port = self.ecoute.getsockname()[1]
        self.connexions = []
        self.fin = False
        self.start()

    def run(self):
        while not self.fin:
            try:
                client, _ = self.ecoute.accept()
            except OSError:
                break
            note = {"t": time.time(), "requete": b"", "reponse": b"", "descendu": 0, "prises": []}
            self.connexions.append(note)
            try:
                amont = socket.create_connection((commun.HOTE, self.cible), timeout=5)
                amont.settimeout(None)
            except OSError:
                client.close()
                continue
            note["prises"] = [client, amont]
            threading.Thread(target=self.pompe, args=(client, amont, note, "requete"), daemon=True).start()
            threading.Thread(target=self.pompe, args=(amont, client, note, "reponse"), daemon=True).start()

    @staticmethod
    def pompe(de, vers, note, cle):
        try:
            while True:
                x = de.recv(65536)
                if not x:
                    break
                if len(note[cle]) < 2048:
                    note[cle] += x[:2048 - len(note[cle])]
                if cle == "reponse":
                    note["descendu"] += len(x)
                vers.sendall(x)
        except OSError:
            pass
        for s in (de, vers):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()

    def couper_tout(self):
        """Coupe les connexions en cours (simule un lien qui tombe)."""
        for note in list(self.connexions):
            for s in note["prises"]:
                try:
                    s.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

    def fermer(self):
        self.fin = True
        try:
            self.ecoute.close()
        except OSError:
            pass
        self.couper_tout()


class EspionTLS(Espion):
    """Le même relais pour un client en TLS : il termine TLS avec le certificat du caster d'essai, note la
    requête, et la passe en clair au caster. Sert aux redirections, où seule la requête du client et le flux
    qui redescend comptent : ce que le client envoie après sa requête n'est pas relayé."""

    def __init__(self, cible, cert, cle):
        self.contexte = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.contexte.load_cert_chain(cert, cle)
        super().__init__(cible)

    def run(self):
        while not self.fin:
            try:
                client, _ = self.ecoute.accept()
            except OSError:
                break
            threading.Thread(target=self.servir, args=(client,), daemon=True).start()

    def servir(self, client):
        note = {"t": time.time(), "requete": b"", "reponse": b"", "descendu": 0, "prises": [client]}
        try:
            client.settimeout(10)
            client = self.contexte.wrap_socket(client, server_side=True)
            note["prises"] = [client]
            while b"\r\n\r\n" not in note["requete"] and len(note["requete"]) < 8192:
                x = client.recv(4096)
                if not x:
                    break
                note["requete"] += x
            if not note["requete"]:
                client.close()
                return
            self.connexions.append(note)
            amont = socket.create_connection((commun.HOTE, self.cible), timeout=5)
            note["prises"].append(amont)
            amont.sendall(note["requete"])
            amont.settimeout(None)
            client.settimeout(None)
            self.pompe(amont, client, note, "reponse")
        except (OSError, ssl.SSLError):
            try:
                client.close()
            except OSError:
                pass


def resume_requete(note):
    """« GET /BASE1 HTTP/1.0 », agent, Ntrip-Version → première ligne de la réponse. Jamais le mot de passe."""
    lignes = note["requete"].split(b"\r\n\r\n")[0].decode(errors="replace").split("\r\n")
    premiere = lignes[0]
    if premiere.startswith("SOURCE "):
        mots = premiere.split(" ")
        premiere = " ".join(["SOURCE", "***"] + mots[2:])
    morceaux = ["`%s`" % premiere]
    entetes = {}
    for ligne in lignes[1:]:
        nom, _, valeur = ligne.partition(":")
        entetes[nom.strip().lower()] = valeur.strip()
    for nom in ("user-agent", "source-agent"):
        if nom in entetes:
            morceaux.append("agent `%s`" % entetes[nom])
    if "ntrip-version" in entetes:
        morceaux.append("`Ntrip-Version: %s`" % entetes["ntrip-version"])
    if "ntrip-gga" in entetes:
        morceaux.append("en-tête `Ntrip-GGA`")
    if "transfer-encoding" in entetes:
        morceaux.append("`Transfer-Encoding: %s`" % entetes["transfer-encoding"])
    if "authorization" in entetes:
        morceaux.append("avec `Authorization`")
    reponse = note["reponse"].split(b"\r\n")[0].decode(errors="replace")
    return ", ".join(morceaux) + " → `%s`" % (reponse or "(rien)")


class Redirecteur(threading.Thread):
    """Faux caster qui ne sait dire qu'une chose : « allez voir ailleurs » (302 ou 307)."""

    def __init__(self, code, destination, cert=None, cle=None):
        super().__init__(daemon=True)
        self.code, self.destination = code, destination
        self.ecoute = socket.socket()
        self.ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ecoute.bind((commun.HOTE, 0))
        self.ecoute.listen(64)
        self.port = self.ecoute.getsockname()[1]
        self.contexte = None
        if cert:
            self.contexte = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            self.contexte.load_cert_chain(cert, cle)
        self.demandes = []
        self.fin = False
        self.start()

    def run(self):
        while not self.fin:
            try:
                client, _ = self.ecoute.accept()
            except OSError:
                break
            threading.Thread(target=self.servir, args=(client,), daemon=True).start()

    def servir(self, client):
        try:
            client.settimeout(5)
            if self.contexte:
                client = self.contexte.wrap_socket(client, server_side=True)
            d = b""
            while b"\r\n\r\n" not in d and len(d) < 8192:
                x = client.recv(4096)
                if not x:
                    break
                d += x
            if d:
                self.demandes.append((time.time(), d))
                texte = "Found" if self.code == 302 else "Temporary Redirect"
                client.sendall(("HTTP/1.1 %d %s\r\nServer: NTRIP faux-secours/essai\r\nNtrip-Version: Ntrip/2.0\r\n"
                                "Location: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                                % (self.code, texte, self.destination)).encode())
            client.close()
        except (OSError, ssl.SSLError):
            pass

    def fermer(self):
        self.fin = True
        try:
            self.ecoute.close()
        except OSError:
            pass


# --------------------------------------------------------------------------- analyse d'une sortie

def lire(chemin):
    try:
        with open(chemin, "rb") as f:
            return f.read()
    except OSError:
        return b""


def analyse(chemin):
    """Trames valides du fichier écrit par le client. `milieu` : octets hors trame entre la première et
    la dernière trame (un vrai défaut du flux) ; `debut` : octets avant la première trame (certains
    clients y laissent la ligne `ICY 200 OK` ou un `\\r\\n`) ; la dernière trame peut être coupée par l'arrêt."""
    donnees = lire(chemin)
    # pygnssutils recopie dans son fichier les GGA qu'il envoie : on les retire avant de compter.
    donnees, gga_du_client = re.subn(rb"\$G[A-Z]GGA,[^\r\n*]{0,120}\*[0-9A-Fa-f]{2}\r\n", b"", donnees)
    trames, rebut = commun.decoupe(donnees)
    stations = {}
    for _, station, _ in trames:
        stations[station] = stations.get(station, 0) + 1
    debut = fin = 0
    if trames:
        debut = donnees.find(trames[0][2])
        fin = len(donnees) - (donnees.rfind(trames[-1][2]) + len(trames[-1][2]))
    else:
        debut = len(donnees)
    return {"octets": len(donnees), "trames": len(trames), "rebut": rebut, "stations": stations, "liste": trames,
            "debut": debut, "milieu": max(0, rebut - debut - fin), "tete": donnees[:debut][:40],
            "gga_du_client": gga_du_client}


def texte_trames(a):
    t = "%d trames RTCM valides, %d octet hors trame dans le flux" % (a["trames"], a["milieu"])
    if a["debut"] and a["trames"]:
        t += " (%d octets laissés par le client en tête de son fichier : `%s`)" % (
            a["debut"], a["tete"].decode(errors="replace").replace("\r", "\\r").replace("\n", "\\n"))
    if a["gga_du_client"]:
        t += " (plus %d GGA que le client recopie lui-même dans son fichier)" % a["gga_du_client"]
    return t


# --------------------------------------------------------------------------- essais des rovers

class Banc:
    def __init__(self, port, travail):
        self.travail = travail
        self.sans = commun.Caster(port, comptes=False, options="ban_failures: 0\n",
                                  hors_near=POINTS_RECONNEXION + POINTS_SOURCES,
                                  dossier=os.path.join(travail, "caster-sans-comptes"))
        self.avec = commun.Caster(port + 10, comptes=True, options="ban_failures: 0\n",
                                  hors_near=POINTS_RECONNEXION + POINTS_SOURCES,
                                  dossier=os.path.join(travail, "caster-avec-comptes"))
        self.verrou = threading.Lock()
        self.numero = 0
        self.points = {id(self.sans): list(POINTS_RECONNEXION), id(self.avec): list(POINTS_RECONNEXION)}
        self.points_sources = list(POINTS_SOURCES)

    def lancer(self):
        self.sans.lancer()
        self.avec.lancer()
        self.sources = commun.lancer_sources(self.sans.port) + commun.lancer_sources(self.avec.port)

    def arreter(self):
        for s in self.sources:
            s.arreter()
        return self.sans.arreter(), self.avec.arreter()

    def dossier(self, nom):
        with self.verrou:
            self.numero += 1
            n = self.numero
        d = os.path.join(self.travail, "%03d-%s" % (n, re.sub(r"[^A-Za-z0-9.]+", "-", nom)))
        os.makedirs(d)
        return d

    def point(self, caster):
        with self.verrou:
            return self.points[id(caster)].pop(0)


def essai_rover(banc, client, ntrip, tls, compte, cas):
    """Un essai. Rend la ligne du tableau (dictionnaire)."""
    ligne = {"client": client.nom, "version": client.version, "ntrip": ntrip, "tls": tls, "compte": compte,
             "cas": cas, "verdict": "", "observe": ""}
    caster = banc.avec if compte else banc.sans
    dossier = banc.dossier("%s-%s-n%d-%s-%s-%s" % (client.nom, client.version, ntrip, "tls" if tls else "clair",
                                                    "compte" if compte else "libre", cas))
    espion = None if tls else Espion(caster.port)
    port = caster.port_tls if tls else espion.port
    identifiants = (commun.ROVER_NOM, commun.ROVER_MDP) if compte else None
    source = None
    lance = None
    try:
        if cas == "mot de passe faux":
            identifiants = (commun.ROVER_NOM, MAUVAIS_MDP)
        point = "BASE1"
        if cas == "NEAR avec GGA":
            point = "NEAR"
        elif cas == "reconnexion" or (cas == "mot de passe faux" and tls):
            # Point de montage réservé à cet essai. Pour le mot de passe faux en TLS (réponse invisible sur le
            # réseau), il permet de retrouver au journal du caster le refus de cet essai et de lui seul.
            point = banc.point(caster)
            source = commun.Source(caster.port, point, 77, 48.85, 2.35)
            source.start()
            if not source.acceptee.wait(5):
                raise RuntimeError("source d'essai refusée")
        e = clients.Essai(port, dossier, ntrip=ntrip, tls=tls, cert=caster.cert, compte=identifiants, point=point,
                          gga=LYON if cas == "NEAR avec GGA" else None, table=(cas == "liste"))
        try:
            lance = client.lancer(e)
        except clients.NonPrisEnCharge as raison:
            ligne["verdict"] = "non pris en charge par le client"
            ligne["observe"] = str(raison)
            return ligne

        retour = None
        if cas == "liste":
            fin = time.time() + 8
            while time.time() < fin and lance.vivant():
                if b"ENDSOURCETABLE" in lire(e.sortie) + lire(e.console):
                    break
                time.sleep(0.2)
            time.sleep(0.5)
        elif cas == "reconnexion":
            time.sleep(6)
            source.arreter()
            time.sleep(8)
            source = commun.Source(caster.port, point, 77, 48.85, 2.35)
            source.start()
            if not source.acceptee.wait(5):
                raise RuntimeError("source d'essai refusée à son retour")
            retour = commun.epoque_maintenant()
            motif = "GET /%s " % point
            avant = caster.lire("access.log").count(motif)
            fin = time.time() + 50
            vu = None
            while time.time() < fin:
                if caster.lire("access.log").count(motif) > avant:
                    vu = vu or time.time()
                    if time.time() - vu > 5:
                        break
                elif not lance.vivant():
                    break
                time.sleep(0.5)
        else:
            time.sleep(9 if cas == "NEAR avec GGA" else 7)
        vivant = lance.vivant()
        code = lance.arreter()
        time.sleep(0.2)
        a = analyse(e.sortie)
        console = lire(e.console)
        requete = ""
        nombre_connexions = None
        if espion:
            nombre_connexions = len(espion.connexions)
            if espion.connexions:
                requete = resume_requete(espion.connexions[0]) + " ; "
        if espion and nombre_connexions == 0:
            ligne["verdict"] = "client en panne"
            ligne["observe"] = "le client n'a ouvert aucune connexion vers le caster (code de sortie %s)" % code
            return ligne

        if cas == "point fixe":
            bon = a["stations"].get(1, 0) >= 9 and a["milieu"] == 0 and set(a["stations"]) == {1}
            ligne["verdict"] = "OK" if bon else "ÉCHEC"
            ligne["observe"] = requete + texte_trames(a) + " de BASE1 en 7 s"
        elif cas == "NEAR avec GGA":
            bon = a["stations"].get(2, 0) >= 6 and a["milieu"] == 0 and set(a["stations"]) == {2}
            ligne["verdict"] = "OK" if bon else "ÉCHEC"
            ligne["observe"] = requete + texte_trames(a) + ", station(s) reçue(s) : %s (attendu : BASE2, Lyon)" % (
                ", ".join("BASE%d × %d" % (k, v) for k, v in sorted(a["stations"].items())) or "aucune")
        elif cas == "liste":
            tout = lire(e.sortie) + console
            bon = b"STR;BASE1;" in tout and b"STR;NEAR;" in tout
            ligne["verdict"] = "OK" if bon else "ÉCHEC"
            ligne["observe"] = requete + ("liste reçue (%d lignes STR)" % tout.count(b"STR;") if bon
                                          else "liste non affichée par le client")
            if not bon and espion and espion.connexions and b"STR;NEAR;" in espion.connexions[0]["reponse"]:
                # La liste est bien partie du caster (vue sur le réseau) : c'est le client qui la perd.
                ligne["verdict"] = "limite du client"
                ligne["observe"] = requete + ("le caster envoie la liste entière (vue sur le réseau), le client ne "
                                              "l'affiche pas")
        elif cas == "mot de passe faux":
            bon = a["trames"] == 0
            refus = caster.lire("caster.log").count("rover authentication failed for %s" % point)
            if espion and espion.connexions:
                bon = bon and b" 401 " in espion.connexions[0]["reponse"].split(b"\r\n")[0]
                preuve = "refus 401 vu sur le réseau"
            else:
                # En TLS on ne voit pas la réponse : le refus doit être écrit au journal du caster.
                bon = bon and refus > 0
                preuve = "%d refus d'identifiants au journal du caster pour le point de montage de cet essai" % refus
            ligne["verdict"] = "OK" if bon else "ÉCHEC"
            ligne["observe"] = requete + "%d trame reçue, %s (attendu : refus 401, aucune trame)" % (a["trames"],
                                                                                                   preuve)
        elif cas == "reconnexion":
            apres = [t for t in a["liste"] if t[0] == 1074 and (commun.epoque_de(t[2]) - retour) % 604800000 < 3600000]
            connexions = caster.lire("access.log").count("GET /%s " % point)
            if apres:
                delai = ((commun.epoque_de(apres[0][2]) - retour) % 604800000) / 1000.0
                ligne["verdict"] = "OK"
                ligne["observe"] = ("source coupée 8 s puis revenue : le client se reconnecte seul, flux repris "
                                    "%.0f s après le retour (%d connexions du client)" % (delai, connexions))
            elif connexions > avant:
                # Le client a redemandé le flux APRÈS le retour de la source et n'a rien reçu de frais.
                # (Une demande faite pendant la coupure ne compte pas : la source n'était pas là.)
                ligne["verdict"] = "ÉCHEC"
                ligne["observe"] = ("source coupée 8 s puis revenue : le client a redemandé le flux après le "
                                    "retour (%d connexions en tout) mais n'a reçu aucune trame fraîche"
                                    % connexions)
            else:
                ligne["verdict"] = "limite du client"
                ligne["observe"] = ("source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le "
                                    "client ne reprend pas le flux seul (%d connexion(s) en tout ; 50 s après le "
                                    "retour il est %s)"
                                    % (connexions, "encore en marche, sans rien redemander" if vivant
                                       else "arrêté, code %s" % code))
        return ligne
    except Exception as erreur:  # un essai qui casse est un ÉCHEC visible, pas un arrêt du banc
        ligne["verdict"] = "ÉCHEC"
        ligne["observe"] = "essai interrompu : %r" % (erreur,)
        return ligne
    finally:
        if lance:
            lance.arreter()
        if source:
            source.arreter()
        if espion:
            espion.fermer()


def plan_rovers(liste, seulement=None):
    plan = []
    for client in liste:
        for ntrip in (1, 2):
            for tls in (False, True):
                for compte in (False, True):
                    cas = ["point fixe", "NEAR avec GGA", "liste", "reconnexion"]
                    if compte:
                        cas.append("mot de passe faux")
                    for c in cas:
                        if seulement and seulement not in "%s %s %s" % (client.nom, client.version, c):
                            continue
                        plan.append((client, ntrip, tls, compte, c))
    return plan


def regrouper(lignes):
    """Un client qui ne sait pas NTRIP 2, ou pas TLS, donne une seule ligne par combinaison, pas cinq."""
    sortie, vus = [], set()
    for ligne in lignes:
        if ligne["verdict"] == "non pris en charge par le client" and ("NTRIP" in ligne["observe"]
                                                                       or "TLS" in ligne["observe"]):
            cle = (ligne["client"], ligne["version"], ligne["ntrip"], ligne["tls"], ligne["compte"])
            if cle in vus:
                continue
            vus.add(cle)
            ligne = dict(ligne, cas="tous")
        sortie.append(ligne)
    return sortie


# --------------------------------------------------------------------------- essais des sources

class Nourrice(threading.Thread):
    """Serveur TCP local qui donne à str2str le flux d'une base (ce que ferait un récepteur)."""

    def __init__(self, station):
        super().__init__(daemon=True)
        self.station = station
        self.ecoute = socket.socket()
        self.ecoute.bind((commun.HOTE, 0))
        self.ecoute.listen(4)
        self.port = self.ecoute.getsockname()[1]
        self.fin = False
        self.start()

    def run(self):
        while not self.fin:
            try:
                client, _ = self.ecoute.accept()
            except OSError:
                break
            threading.Thread(target=self.nourrir, args=(client,), daemon=True).start()

    def nourrir(self, client):
        seconde = 0
        try:
            while not self.fin:
                client.sendall(commun.lot_base(self.station, 48.85, 2.35, seconde))
                seconde += 1
                time.sleep(1)
        except OSError:
            pass

    def fermer(self):
        self.fin = True
        self.ecoute.close()


def attendre_flux(port, point, delai):
    """Attend qu'un rover témoin reçoive des trames valides de `point`. Rend le délai, ou None."""
    debut = time.time()
    while time.time() - debut < delai:
        try:
            s = commun.ouvrir(port)
            s.sendall(("GET /%s HTTP/1.0\r\nUser-Agent: NTRIP temoin/1.0\r\n\r\n" % point).encode())
            tete, reste = commun.lire_tete(s, 3)
            if tete.startswith(b"ICY 200"):
                s.settimeout(3)
                d = reste
                fin = time.time() + 4
                while time.time() < fin:
                    try:
                        x = s.recv(65536)
                    except socket.timeout:
                        break
                    if not x:
                        break
                    d += x
                    if commun.decoupe(d)[0]:
                        s.close()
                        return time.time() - debut
            s.close()
        except OSError:
            pass
        time.sleep(0.5)
    return None


def essai_source(banc, nom, version, ntrip, fabrique, note_version=""):
    """Une source : acceptée, relayée, puis deux coupures. `fabrique(port, point, dossier)` lance la source
    et rend (Popen, fonction de fin)."""
    lignes = []

    def ligne(cas, verdict, observe):
        lignes.append({"client": nom, "version": version, "ntrip": ntrip, "tls": False, "compte": True, "cas": cas,
                       "verdict": verdict, "observe": observe})

    caster = banc.sans
    with banc.verrou:
        point = banc.points_sources.pop(0)
    dossier = banc.dossier("source-%s-%s-n%d" % (nom, version, ntrip))
    espion = Espion(caster.port)
    proc, finir = fabrique(espion.port, point, dossier)
    try:
        d = attendre_flux(caster.port, point, 15)
        requete = resume_requete(espion.connexions[0]) if espion.connexions else "aucune connexion"
        if d is None:
            ligne("source acceptée et relayée", "ÉCHEC", requete + " ; aucun rover témoin servi en 15 s")
            return lignes
        ligne("source acceptée et relayée", "OK", requete + " ; un rover témoin reçoit ses trames")

        # Coupure 1 : le lien tombe, le logiciel de la base reste en marche.
        avant = len(espion.connexions)
        espion.couper_tout()
        time.sleep(1.0)
        d = attendre_flux(caster.port, point, 45)
        if d is None:
            vivant = proc.poll() is None
            revenues = len(espion.connexions) - avant
            # Si la source est revenue au caster et n'est pas relayée, ce n'est pas la faute du client.
            ligne("lien coupé, la source reste en marche", "ÉCHEC" if revenues else "limite du client",
                  "la source ne revient pas seule en 45 s (%s)" % ("encore en marche" if vivant else "arrêtée")
                  if not revenues else
                  "la source est revenue (%d connexion(s) de plus) mais n'est pas relayée en 45 s" % revenues)
        else:
            ligne("lien coupé, la source reste en marche", "OK",
                  "la source se reconnecte seule, flux repris %.0f s après la coupure (%d connexion(s) de plus)"
                  % (d + 1.0, len(espion.connexions) - avant))

        # Coupure 2 : la source est arrêtée puis relancée (même point de montage).
        finir()
        time.sleep(2.0)
        libre = attendre_flux(caster.port, point, 1.5) is None
        proc, finir = fabrique(espion.port, point, dossier)
        d = attendre_flux(caster.port, point, 20)
        if d is None:
            ligne("source arrêtée puis relancée", "ÉCHEC", "la source relancée n'est pas relayée en 20 s")
        else:
            ligne("source arrêtée puis relancée", "OK" if libre else "ÉCHEC",
                  ("point de montage libéré à l'arrêt" if libre else "point de montage ENCORE SERVI après l'arrêt")
                  + ", repris par la source relancée, flux %.0f s après" % d)
        return lignes
    except Exception as erreur:
        ligne("essai", "ÉCHEC", "essai interrompu : %r" % (erreur,))
        return lignes
    finally:
        finir()
        espion.fermer()


def sources_a_essayer(banc, liste):
    """Rend [(nom, version, ntrip, fabrique ou raison)]."""
    essais = []
    for c in liste:
        if c.nom != "str2str":
            continue

        def fabrique(port, point, dossier, binaire=c.binaire):
            nourrice = Nourrice(88)
            console = open(os.path.join(dossier, "console.txt"), "ab")
            proc = subprocess.Popen([binaire, "-in", "tcpcli://127.0.0.1:%d" % nourrice.port, "-out",
                                     "ntrips://:%s@127.0.0.1:%d/%s" % (commun.SOURCE_MDP, port, point)],
                                    stdin=subprocess.DEVNULL, stdout=console, stderr=console, cwd=dossier,
                                    start_new_session=True)

            def finir():
                clients.Lance(proc).arreter()
                nourrice.fermer()
            return proc, finir

        essais.append(("str2str (source)", c.version, 1, fabrique))
        essais.append(("str2str (source)", c.version, 2,
                       "str2str n'a que `ntrips://` (NTRIP 1, `SOURCE`) : aucune option pour une source NTRIP 2"))

    def curl_source(port, point, dossier):
        console = open(os.path.join(dossier, "console.txt"), "ab")
        proc = subprocess.Popen(["curl", "-sS", "-N", "-X", "POST", "-T", "-", "-H", "Ntrip-Version: Ntrip/2.0",
                                 "-A", "NTRIP curl-source", "-H", "Expect:", "-u",
                                 "source:%s" % commun.SOURCE_MDP, "http://127.0.0.1:%d/%s" % (port, point)],
                                stdin=subprocess.PIPE, stdout=console, stderr=console, cwd=dossier,
                                start_new_session=True)
        fin = threading.Event()

        def nourrir():
            seconde = 0
            try:
                while not fin.wait(1):
                    proc.stdin.write(commun.lot_base(88, 48.85, 2.35, seconde))
                    proc.stdin.flush()
                    seconde += 1
            except (OSError, ValueError):
                pass

        threading.Thread(target=nourrir, daemon=True).start()

        def finir():
            fin.set()
            clients.Lance(proc).arreter()
            try:
                proc.stdin.close()
            except OSError:
                pass
        return proc, finir

    essais.append(("curl (source)", clients.Curl().version, 2, curl_source))
    return essais


# --------------------------------------------------------------------------- redirections

class CurlL(clients.Curl):
    nom = "curl -L"

    def commande(self, e):
        e.redirection = True
        return super().commande(e)


def essai_redirection(banc, client, ntrip, tls, code, numero):
    ligne = {"client": client.nom, "version": client.version, "ntrip": ntrip, "tls": tls, "code": code,
             "verdict": "", "observe": ""}
    caster = banc.sans
    jeton = "essai%04d" % numero
    dossier = banc.dossier("redir-%s-%s-n%d-%s-%d" % (client.nom, client.version, ntrip, "tls" if tls else "clair",
                                                       code))
    lance = None
    if tls:
        # En TLS aussi le client est observé : le relais termine TLS avec le certificat du caster d'essai.
        cle = os.path.join(caster.dossier, "cle.pem")
        espion = EspionTLS(caster.port, caster.cert, cle)
        destination = "https://127.0.0.1:%d/BASE1?jeton=%s" % (espion.port, jeton)
        redirecteur = Redirecteur(code, destination, caster.cert, cle)
    else:
        espion = Espion(caster.port)
        destination = "http://127.0.0.1:%d/BASE1?jeton=%s" % (espion.port, jeton)
        redirecteur = Redirecteur(code, destination)
    try:
        e = clients.Essai(redirecteur.port, dossier, ntrip=ntrip, tls=tls, cert=caster.cert,
                          compte=(commun.ROVER_NOM, commun.ROVER_MDP), point="BASE1")
        try:
            lance = client.lancer(e)
        except clients.NonPrisEnCharge as raison:
            ligne["verdict"] = "non pris en charge par le client"
            ligne["observe"] = str(raison)
            return ligne
        time.sleep(30)
        vivant = lance.vivant()
        code_sortie = lance.arreter()
        time.sleep(0.2)
        a = analyse(e.sortie)
        demandes = len(redirecteur.demandes)
        # Le flux de BASE1 ne peut venir que du vrai caster : le recevoir prouve que le client a suivi.
        # (Le journal d'accès du caster n'écrit pas la partie « ?jeton=… » de l'adresse.)
        arrive = a["stations"].get(1, 0) >= 3 or bool(espion.connexions)
        if demandes == 0:
            ligne["verdict"] = "client en panne"
            ligne["observe"] = "le client n'a ouvert aucune connexion"
        elif arrive and a["stations"].get(1, 0) >= 3:
            ligne["verdict"] = "suit"
            detail = ""
            if espion and espion.connexions:
                suite = espion.connexions[0]["requete"].decode(errors="replace")
                detail = " ; au nouveau caster : %s, identifiants %s, jeton de l'adresse %s" % (
                    resume_requete(espion.connexions[0]),
                    "renvoyés" if "authorization:" in suite.lower() else "non renvoyés",
                    "gardé" if ("jeton=%s" % jeton) in suite else "perdu")
            ligne["observe"] = "%d demande(s) au faux secours, puis %s du caster visé%s" % (
                demandes, texte_trames(a), detail)
        elif arrive:
            ligne["verdict"] = "suit mal"
            ligne["observe"] = "arrive au caster visé mais sans flux utilisable (%s)" % texte_trames(a)
        elif not vivant:
            ligne["verdict"] = "ne suit pas : abandonne"
            ligne["observe"] = "%d demande(s) au faux secours, puis le client s'arrête (code %s)" % (demandes,
                                                                                                 code_sortie)
        elif demandes > 1:
            ligne["verdict"] = "ne suit pas : boucle"
            ecart = (redirecteur.demandes[-1][0] - redirecteur.demandes[0][0]) / (demandes - 1)
            ligne["observe"] = "%d demandes au faux secours en 30 s (une toutes les %.1f s), jamais au caster visé" % (
                demandes, ecart)
        else:
            ligne["verdict"] = "ne suit pas : attend"
            ligne["observe"] = "1 demande au faux secours, puis plus rien en 30 s (client encore en marche)"
        return ligne
    except Exception as erreur:
        ligne["verdict"] = "ÉCHEC"
        ligne["observe"] = "essai interrompu : %r" % (erreur,)
        return ligne
    finally:
        if lance:
            lance.arreter()
        redirecteur.fermer()
        if espion:
            espion.fermer()


# --------------------------------------------------------------------------- compte rendu

def oui_non(v):
    return "oui" if v else "non"


def ecrire_rapport(chemin, resultats):
    rovers, sources, redirections = resultats["rovers"], resultats["sources"], resultats["redirections"]
    with open(os.path.join(commun.ICI, "compatibilite.entete.md")) as f:
        entete = f.read()
    t = []
    t.append(entete.rstrip() + "\n")
    t.append("## 2. Résumé chiffré\n")
    t.append("Relevé du %s, caster `%s` (commit `%s`).\n" % (resultats["date"], resultats["caster"],
                                                               resultats["commit"]))
    compte = {}
    for l in rovers + sources:
        compte[l["verdict"]] = compte.get(l["verdict"], 0) + 1
    t.append("| Verdict (rovers et sources) | Lignes |\n|---|---|")
    for v in sorted(compte, key=lambda k: -compte[k]):
        t.append("| %s | %d |" % (v, compte[v]))
    t.append("")
    compte_redir = {}
    for l in redirections:
        compte_redir[l["verdict"]] = compte_redir.get(l["verdict"], 0) + 1
    t.append("| Verdict (redirections) | Lignes |\n|---|---|")
    for v in sorted(compte_redir, key=lambda k: -compte_redir[k]):
        t.append("| %s | %d |" % (v, compte_redir[v]))
    t.append("")
    echecs = sum(1 for l in rovers + sources + redirections if l["verdict"] == "ÉCHEC")
    if echecs:
        t.append("**Attention : ce relevé contient %d ligne(s) « ÉCHEC ». Le § 1 a été écrit pour un relevé "
                 "sans échec : il ne vaut plus tel quel, lire les tableaux.**\n" % echecs)
    else:
        t.append("Aucune ligne « ÉCHEC » dans ce relevé.\n")
    t.append("## 3. Rovers : une ligne par client et par cas\n")
    t.append("| Client | Version | NTRIP | TLS | Compte | Cas | Verdict | Observé |\n|---|---|---|---|---|---|---|---|")
    for l in rovers:
        t.append("| %s | %s | %d | %s | %s | %s | **%s** | %s |" % (
            l["client"], l["version"], l["ntrip"], oui_non(l["tls"]), oui_non(l["compte"]), l["cas"], l["verdict"],
            l["observe"].replace("|", "\\|")))
    t.append("")
    t.append("## 4. Sources (bases)\n")
    t.append("| Logiciel | Version | NTRIP | Cas | Verdict | Observé |\n|---|---|---|---|---|---|")
    for l in sources:
        t.append("| %s | %s | %d | %s | **%s** | %s |" % (l["client"], l["version"], l["ntrip"], l["cas"],
                                                         l["verdict"], l["observe"].replace("|", "\\|")))
    t.append("")
    t.append("## 5. Redirections 302 et 307 : qui les suit ?\n")
    t.append("Un faux caster de secours répond `302` ou `307` avec `Location:` vers le vrai caster "
             "(même machine, autre port, chemin `/BASE1?jeton=…`). On regarde pendant 30 s si le client "
             "arrive au vrai caster et reçoit le flux.\n")
    t.append("| Client | Version | NTRIP | TLS | Code | Verdict | Observé |\n|---|---|---|---|---|---|---|")
    for l in redirections:
        t.append("| %s | %s | %d | %s | %d | **%s** | %s |" % (
            l["client"], l["version"], l["ntrip"], oui_non(l["tls"]), l["code"], l["verdict"],
            l["observe"].replace("|", "\\|")))
    t.append("")
    with open(chemin, "w") as f:
        f.write("\n".join(t))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=25100)
    ap.add_argument("--seulement", help="ne joue que les essais dont le nom contient ce mot")
    ap.add_argument("--sans-redirection", action="store_true")
    ap.add_argument("--sans-rovers", action="store_true")
    ap.add_argument("--sans-sources", action="store_true")
    ap.add_argument("--parallele", type=int, default=8)
    ap.add_argument("--garder", action="store_true", help="garde le dossier de travail")
    a = ap.parse_args()

    liste = clients.tous()
    commun.port_libre_base(a.port, 12)
    travail = tempfile.mkdtemp(prefix="essais-compat-")
    banc = Banc(a.port, travail)
    banc.lancer()
    resultats = {"date": time.strftime("%d/%m/%Y"), "caster": "", "commit": "", "rovers": [], "sources": [],
                 "redirections": []}
    tete, _ = commun.lire_tete(_demande(banc.sans.port), 3)
    m = re.search(rb"Server: ([^\r\n]+)", tete)
    resultats["caster"] = m.group(1).decode() if m else "?"
    depot = os.path.dirname(os.path.dirname(os.path.abspath(commun.BINAIRE)))  # dépôt du caster essayé
    r = subprocess.run(["git", "-C", depot, "log", "-1", "--format=%h", "--", "src", "Makefile", "proto"],
                       capture_output=True, text=True)
    resultats["commit"] = os.environ.get("CASTER_COMMIT") or r.stdout.strip()
    try:
        with concurrent.futures.ThreadPoolExecutor(a.parallele) as lot:
            if not a.sans_rovers:
                plan = plan_rovers(liste, a.seulement)
                resultats["rovers"] = regrouper(list(lot.map(lambda p: essai_rover(banc, *p), plan)))
            if not a.sans_sources:
                futurs = []
                for nom, version, ntrip, fabrique in sources_a_essayer(banc, liste):
                    if a.seulement and a.seulement not in nom + " " + version:
                        continue
                    if callable(fabrique):
                        futurs.append(lot.submit(essai_source, banc, nom, version, ntrip, fabrique))
                    else:
                        futurs.append({"client": nom, "version": version, "ntrip": ntrip, "tls": False,
                                       "compte": True, "cas": "tous", "verdict": "non pris en charge par le client",
                                       "observe": fabrique})
                for f in futurs:
                    resultats["sources"] += [f] if isinstance(f, dict) else f.result()
            if not a.sans_redirection:
                plan = []
                numero = 0
                for client in liste + [CurlL()]:
                    for ntrip in (1, 2):
                        for tls in (False, True):
                            for code in (302, 307):
                                if a.seulement and a.seulement not in "%s %s" % (client.nom, client.version):
                                    continue
                                numero += 1
                                plan.append((client, ntrip, tls, code, numero))
                lignes = list(lot.map(lambda p: essai_redirection(banc, *p), plan))
                vus = set()
                for l in lignes:
                    if l["verdict"] == "non pris en charge par le client":
                        cle = (l["client"], l["version"], l["ntrip"], l["tls"])
                        if cle in vus:
                            continue
                        vus.add(cle)
                    resultats["redirections"].append(l)
    finally:
        codes = banc.arreter()
    resultats["arret_casters"] = codes
    os.makedirs(os.path.join(commun.ICI, "resultats"), exist_ok=True)
    with open(os.path.join(commun.ICI, "resultats", "compatibilite.json"), "w") as f:
        json.dump(resultats, f, indent=1, ensure_ascii=False)
    if not a.seulement and not (a.sans_rovers or a.sans_sources or a.sans_redirection):
        ecrire_rapport(os.path.join(commun.ICI, "compatibilite.md"), resultats)
    echecs = [l for l in resultats["rovers"] + resultats["sources"] + resultats["redirections"]
              if l["verdict"] == "ÉCHEC"]
    for l in resultats["rovers"] + resultats["sources"] + resultats["redirections"]:
        print("%-30s %-34s n%d %-5s %-18s %-34s %s" % (l["client"], l["version"], l["ntrip"],
                                                      "tls" if l["tls"] else "clair",
                                                      l.get("cas", l.get("code")), l["verdict"], l["observe"][:150]))
    print("casters arrêtés avec les codes %s ; %d ÉCHEC ; dossier de travail : %s" % (codes, len(echecs), travail))
    if codes != (0, 0):
        print("ÉCHEC : un caster ne s'est pas arrêté proprement")
    if not a.garder and not echecs and codes == (0, 0):
        shutil.rmtree(travail, ignore_errors=True)
    return 1 if echecs or codes != (0, 0) else 0


def _demande(port):
    s = commun.ouvrir(port)
    s.sendall(b"GET / HTTP/1.1\r\nHost: essai\r\n\r\n")
    return s


if __name__ == "__main__":
    sys.exit(main())
