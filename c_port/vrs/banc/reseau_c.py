#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrats NTRIP du binaire C sur boucle locale. Le banc différentiel reste distinct."""
import json
import math
import os
from pathlib import Path
import signal
import socket
import stat
import subprocess
import sys
import tempfile

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parents[1] / "tools")]
from corpus_igs_norme import crc24q
from reseau import OPTIONS_REFUSEES, attendre_fichier, echange, lancer, port_libre, scenarios

LAT, LON = 43.6 - 2 / 111.2, 1.4 + 3 / 80.6
CHEMINS = {"chemin", "chemin-v2", "silence", "trop-long", "utf8-invalide"}
V2 = {"point-v2", "point-gga-autre-tuile", "gga-dans-requete"}
MOTIFS = {b"CHEMIN": b"le chemin doit etre /LAT/LON/ALT", b"VIDE": b"pas de reseau",
          b"HORS": b"point hors du triangle"}


def exiger(ok, raison):
    if not ok:
        raise ValueError(raison)


def position(t, lat, lon, alt):
    """RTCM 1005, coordonnées signées sur 38 bits en dixièmes de mm."""
    exiger(len(t) == 19 and t[4] & 0x40, "1005 virtuelle attendue")
    phi, lam = (math.radians(round(a * 20) / 20) for a in (lat, lon))
    f = 1 / 298.257223563
    e2 = f * (2 - f)
    n = 6378137 / math.sqrt(1 - e2 * math.sin(phi) ** 2)
    r = (n + alt) * math.cos(phi)
    xyz = r * math.cos(lam), r * math.sin(lam), (n * (1 - e2) + alt) * math.sin(phi)
    for fin, attendu in zip((9, 14, 19), xyz):
        v = int.from_bytes(t[fin-5:fin], "big") & ((1 << 38) - 1)
        if v >= 1 << 37:
            v -= 1 << 38
        exiger(v == round(attendu * 10000), f"1005 : coordonnée {v} au lieu de {round(attendu * 10000)}")


def trames(b, points):
    stations = []
    for lat, lon, alt in points:
        for type_rtcm in (1005, 1077, 1097):
            exiger(len(b) >= 9 and b[0] == 0xd3 and not b[1] & 0xfc, "début de trame")
            n = int.from_bytes(b[1:3], "big")
            exiger(n >= 3 and n + 6 <= len(b), "longueur RTCM")
            t, crc = b[3:n+3], b[n+3:n+6]
            exiger(crc == crc24q(b[:n+3]), "CRC RTCM")
            b = b[n+6:]
            numero = int.from_bytes(t[:2], "big") >> 4
            station = int.from_bytes(t[1:3], "big") & 4095
            exiger(numero == type_rtcm, f"message {numero} au lieu de {type_rtcm}")
            if numero == 1005:
                position(t, lat, lon, alt)
                exiger(0 < station < 4095 and station not in stations, "identifiant de tuile")
                stations.append(station)
            else:
                exiger(station == stations[-1], "identifiant MSM différent de la 1005")
    exiger(not b, "octets après la dernière trame")
    return stations[0]


def verifier(mode, nom, reponse, fin):
    exiger(fin == ("reset" if nom == "trop-long" else "eof"), f"fin {fin}")
    tete, sep, corps = reponse.partition(b"\r\n\r\n")
    exiger(sep, "en-tête incomplet")
    lignes = tete.split(b"\r\n")
    champs = dict(l.split(b": ", 1) for l in lignes[1:])
    exiger(len(champs) == len(lignes) - 1, "en-tête répété")
    if nom.startswith("table-"):
        exiger(lignes[0] == b"SOURCETABLE 200 OK" and champs[b"Content-Type"] == b"text/plain", "table")
        exiger(corps.startswith(b"STR;<LAT>/<LON>/<ALT>;VRS;RTCM 3.3;1005(1),1077(1),1097(1);")
               and corps.endswith(b"\r\nENDSOURCETABLE\r\n"), "formats de la table")
        return corps
    regle = (b"CHEMIN" if nom in CHEMINS else b"VIDE" if mode == "ecoute"
             else b"HORS" if nom == "dehors" else None)
    if regle:
        exiger(lignes[0] == b"HTTP/1.1 404 Not Found" and champs[b"X-VBS-Rule"] == regle, "refus")
        exiger(champs[b"X-VBS-Reason"] == MOTIFS[regle] and champs[b"Content-Length"] == b"0"
               and champs[b"Connection"] == b"close" and not corps, "motif ou données après refus")
        return None
    points = [(LAT, LON, 150)]
    if nom == "point-gga-autre-tuile":
        points.append((LAT + 0.06, LON - 0.02, 150))
    elif nom == "entete-partiel":
        points = [(43.5, 1.5, 100)]
    station = trames(corps, points)
    if nom in V2:
        exiger(lignes[0] == b"HTTP/1.1 200 OK" and champs[b"Ntrip-Version"] == b"Ntrip/2.0"
               and champs[b"Content-Type"] == b"gnss/data" and champs[b"X-VBS-Rule"] == b"VRS"
               and champs[b"X-VBS-Station"] == str(station).encode()
               and champs[b"X-VBS-Quality"].startswith(b"interieur=1;ferme=1;"), "réponse NTRIP 2")
    else:
        exiger(tete == b"ICY 200 OK", "réponse NTRIP 1")
    return corps


def etat(fichier):
    exiger(fichier.stat().st_size <= 4 * 1024**2, "taille de l'état")
    exiger(stat.S_IMODE(fichier.stat().st_mode) == 0o640, "droits de l'état")
    valeur = json.loads(fichier.read_bytes())
    exiger(valeur["schema"] == "rtkc.reseau.etat/1", "schéma du contrat 22")
    return valeur


def entrelacees(port, table, flux):
    # Une requête incomplète ne doit pas bloquer la connexion suivante.
    with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
        s.sendall(b"GET /43.5")
        exiger(echange(port, [("envoi", b"GET / HTTP/1.0\r\n\r\n")]) == table, "table entrelacée")
        s.sendall(b"/1.5/100 HTTP/1.1\r\n\r\n")
        with s.makefile("rb") as lecture:
            exiger((lecture.read(), "eof") == flux, "réponse entrelacée")


def contre_epreuves(reponse):
    # Le CRC reste juste dans le dernier cas, seule une coordonnée change.
    h, sep, donnees = reponse.partition(b"\r\n\r\n")
    faux = bytearray(donnees)
    faux[11] ^= 1
    faux[22:25] = crc24q(faux[:22])
    for flux, cause in ((donnees[25:], "message"), (donnees[:-1], "longueur"),
                        (donnees[:-1] + bytes([donnees[-1] ^ 1]), "CRC"), (faux, "1005 : coordonnée")):
        try:
            verifier("simule", "point-v1", h + sep + flux, "eof")
        except ValueError as e:
            if not str(e).startswith(cause):
                raise
        else:
            raise ValueError(f"erreur non détectée : {cause}")
    print("Quatre défauts RTCM détectés, dont une position fausse avec CRC correct")


def arreter(proc):
    proc.terminate()
    try:
        sortie, erreurs = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        raise
    exiger(proc.returncode == -signal.SIGTERM and not sortie, f"arrêt anormal : {erreurs!r}")
    return erreurs.decode()


def refus(binaire, d):
    sans = "--etat-cadence-s sans --etat-service"
    cadence = "--etat-cadence-s : secondes entières de 2 à 60, lu « {} »"
    option = "option inconnue ou sans valeur : "
    motifs = (sans, cadence.format("1"), cadence.format("61"), cadence.format("+7x"),
              option + "--etat-service", option + "--inconnue", sans)
    for opts, motif in zip(OPTIONS_REFUSEES, motifs, strict=True):
        test = subprocess.run([binaire, "simule", "127.0.0.1:0", *opts], capture_output=True,
                              text=True, timeout=10, cwd=d)
        exiger((test.returncode, test.stdout, test.stderr) == (2, "", f"gnss-vrs : {motif}\n"),
               f"options {opts} : {test}")
    # La sonde de démarrage de lancer attend au moins une deuxième tentative d'écriture.
    absent = d / "absent" / "etat.json"
    proc = lancer([binaire], "ecoute", port_libre(), options=("--etat-service", str(absent), "--etat-cadence-s", "2"))
    journal = arreter(proc)
    exiger(journal.count("état du moteur : ") == 1 and not list(d.iterdir()), "erreur de fichier non signalée une fois")
    print(f"{len(motifs)} options refusées et un dossier absent signalé une seule fois")


def exercer(binaire, mode, d):
    port = port_libre()
    f = d / "etat.json"
    masque = os.umask(0o077)
    try:
        proc = lancer([binaire], mode, port, options=("--etat-service", str(f), "--etat-cadence-s", "2"))
    finally:
        os.umask(masque)
    try:
        exiger(attendre_fichier(f), "état initial absent")
        avant = etat(f)
        cas = scenarios(LAT, LON)
        exiger(len(cas) == len(dict(cas)) == 19, "liste des scénarios réseau")
        recus = {}
        bruts = {}
        for nom, etapes in cas:
            try:
                reponse, fin = echange(port, etapes)
                bruts[nom] = (reponse, fin)
                recus[nom] = verifier(mode, nom, reponse, fin)
            except (ValueError, KeyError) as e:
                raise ValueError(f"{mode}/{nom} : {e}") from e
        exiger(recus["table-v1"] == recus["table-v2"], "tables différentes")
        entrelacees(port, bruts["table-v1"], bruts["entete-partiel"])
        if mode == "simule":
            contre_epreuves(bruts["point-v1"][0])
            for nom in ("point-v2", "point-gga-meme-tuile", "point-gga-dehors", "point-suite-illisible",
                        "point-fin-ecriture", "gga-dans-requete", "lent", "deux-requetes"):
                exiger(recus[nom] == recus["point-v1"], f"{nom} : flux différent dans la même tuile")
            exiger(recus["point-gga-autre-tuile"].startswith(recus["point-v1"]), "première tuile modifiée")
        exiger(attendre_fichier(f, f.stat().st_mtime, 10), "état non renouvelé")
        apres = etat(f)
        exiger(apres["ecrit_le"] > avant["ecrit_le"] and apres["moteur"] == avant["moteur"], "horodatage")
        exiger(avant["rovers"] == apres["rovers"] == [], "rover restant après déconnexion")
    finally:
        journal = arreter(proc)
    exiger("état du moteur : " not in journal, "erreur d'écriture de l'état")
    exiger(list(d.iterdir()) == [f], "fichier provisoire restant")
    print(f"{mode} : {len(cas)} échanges, deux connexions entrelacées et deux états du moteur conformes")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as dossier:
        refus(str(Path(sys.argv[1]).resolve()), Path(dossier))
    for service in ("ecoute", "simule"):
        with tempfile.TemporaryDirectory() as dossier:
            exercer(sys.argv[1], service, Path(dossier))
