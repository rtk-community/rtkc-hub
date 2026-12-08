#!/usr/bin/env python3
"""Banc « lignes de base réelles » (chantier C-4, étape 1) : gnss-engine et MRTKLIB sur des paires
de stations de référence publiques (RGP, EPN), à 10, 30, 60 et 100 km.

  lignes_de_base.py tout      --catalogue jeux/lignes-de-base.json --work DOSSIER [options]
  lignes_de_base.py preparer  …   télécharge les fichiers d'un jour et vérifie chaque station
  lignes_de_base.py calculer  …   lance les deux moteurs sur chaque cas
  lignes_de_base.py resumer   …   refait les tableaux du dernier calcul (autres seuils, sous-ensemble)
  lignes_de_base.py distances FICHIER… [--centre lat,lon --rayon km] [--cibles 10,30,60,100]
                                  « carte de densité » : distances entre stations d'un ensemble

Un « cas » = une paire (base → rover), un jour, un mode (statique ou cinématique), un jeu de
constellations (G, E ou G,E) et une session (tranche du jour, départ à froid). Les deux moteurs
lisent les mêmes fichiers RINEX, les mêmes éphémérides radiodiffusées et le même ANTEX, et partent
de la même position publiée de la base. Chaque position calculée est comparée à la position
**publiée** du rover (SINEX), jamais à celle de l'autre moteur.

Par cas, puis regroupé par paire : taux de fixation, fausses fixations (époques fixées à plus de
5 cm en plan ou 10 cm en hauteur de la position publiée), délai de première fixation, biais et
dispersion en plan et en hauteur. Le tout rangé par distance.

Variables d'environnement : GNSS_PPP (défaut : gnss-ppp), MRTK (mrtk), MRTKLIB_SRC (/opt/mrtklib),
MRTK_CONF (configuration RTK de départ), MOTEUR_COMMIT (commit du dépôt dont vient gnss-ppp).

Bibliothèque standard seulement (plus le module « hatanaka » pour les RINEX compressés .crx).
"""
import argparse
import concurrent.futures
import datetime as dt
import gzip
import json
import math
import os
import re
import shutil
import subprocess
import sys
import urllib.request

from compare import ecef_to_llh, enu, read_gnss, read_mrtk
from systemes import appliquer as appliquer_systemes

GPS_EPOCH = dt.datetime(1980, 1, 6)
# Constellations : liste et masque attendus par MRTKLIB (GPS = 1, Galileo = 8), comme ppp.sh.
SYSTEMES = {
    "G": ('["GPS"]', 1),
    "E": ('["Galileo"]', 8),
    "G,E": ('["GPS", "Galileo"]', 9),
}
# Modes : (option --q de gnss-ppp ppk, mode MRTKLIB). En cinématique, la position est libre à
# chaque époque pour les deux moteurs (q = 1500 m²/s, la valeur par défaut de `ppk`).
MODES = {"statique": ("0", "static"), "cinematique": ("1500", "kinematic")}
# Profils d'atmosphère de MRTKLIB (ionosphère, troposphère) selon la longueur de la ligne.
PROFILS = {"courte": ("brdc", "saas"), "longue": ("est-stec", "est-ztd")}
# Phrase que seul un gnss-ppp sachant lire des RINEX en `ppk` écrit (voir verifier_moteur).
SIGNE_PPK_RINEX = "--nav requis"


# --------------------------------------------------------------------------------------------
# Temps

def jour_date(jour):
    """« 2026-299 » → date."""
    m = re.fullmatch(r"(\d{4})-(\d{1,3})", jour)
    if not m:
        raise ValueError("jour attendu sous la forme AAAA-JJJ : %r" % jour)
    return dt.date(int(m.group(1)), 1, 1) + dt.timedelta(int(m.group(2)) - 1)


def secondes_gps(t):
    """Date et heure GPS (sans seconde intercalaire) → secondes depuis le 6/01/1980."""
    return (t - GPS_EPOCH).total_seconds()


def champs_url(jour, station="", semaines_arriere=0):
    """Champs utilisables dans les adresses du catalogue, pour un jour et une station.

    `semaines_arriere` recule la semaine GPS (SINEX hebdomadaire pas encore publié : on prend
    celui d'une semaine précédente, les coordonnées d'une station bougeant de moins de 1 mm par
    semaine).
    """
    d = jour_date(jour)
    jours_gps = (d - GPS_EPOCH.date()).days - 7 * semaines_arriere
    dimanche = GPS_EPOCH.date() + dt.timedelta(jours_gps - jours_gps % 7)
    return {
        "aaaa": "%04d" % d.year,
        "aa": "%02d" % (d.year % 100),
        "jjj": d.strftime("%j"),
        "station": station.upper(),
        "sta4": station[:4].lower(),
        "STA4": station[:4].upper(),
        "semaine": "%04d" % (jours_gps // 7),
        "jour_semaine": "%d" % (jours_gps % 7),
        "aaaa_sem": "%04d" % dimanche.year,
        "jjj_sem": dimanche.strftime("%j"),
    }


def sessions(jour, heures, maximum=None):
    """Tranches du jour (début, fin) en dates GPS, sans recouvrement : chaque tranche s'arrête une
    seconde avant le début de la suivante (les fichiers ont une cadence d'une seconde au mieux)."""
    if heures <= 0 or heures > 24:
        raise ValueError("durée de session entre 0 et 24 h")
    debut = dt.datetime.combine(jour_date(jour), dt.time())
    pas = dt.timedelta(hours=heures)
    out = []
    t = debut
    while t + pas <= debut + dt.timedelta(days=1) + dt.timedelta(seconds=1e-6):
        out.append((t, t + pas - dt.timedelta(seconds=1)))
        t += pas
    return out[:maximum] if maximum else out


# --------------------------------------------------------------------------------------------
# Coordonnées publiées (SINEX), distances

def lire_sinex(chemin):
    """Coordonnées ECEF (m) par code de station à 4 caractères, lues dans SOLUTION/ESTIMATE.

    Rend {code: {"xyz": (x, y, z), "epoque": "AA:JJJ:SSSSS", "solutions": n}}. Si une station a
    plusieurs solutions dans le fichier, la dernière écrite est gardée et leur nombre est noté.
    Si SITE/ECCENTRICITY donne la hauteur de l'antenne au-dessus du point publié (UNE), elle est
    rendue dans « excentricite_haut_m » : elle sert à contrôler celle de l'en-tête RINEX.
    """
    stations, excentricites, dans, bloc_exc = {}, {}, False, False
    with open(chemin, encoding="latin-1") as f:
        for ligne in f:
            if ligne.startswith("+SITE/ECCENTRICITY"):
                bloc_exc = True
            elif ligne.startswith("-SITE/ECCENTRICITY"):
                bloc_exc = False
            elif bloc_exc and not ligne.startswith("*"):
                p = ligne.split()
                if len(p) >= 8 and p[6] == "UNE":
                    try:
                        excentricites[p[0].upper()] = float(p[7])
                    except ValueError:
                        pass
            elif ligne.startswith("+SOLUTION/ESTIMATE"):
                dans = True
            elif ligne.startswith("-SOLUTION/ESTIMATE"):
                break
            elif dans and not ligne.startswith("*"):
                p = ligne.split()
                if len(p) >= 9 and p[1] in ("STAX", "STAY", "STAZ"):
                    try:
                        valeur = float(p[8])
                    except ValueError:
                        continue
                    s = stations.setdefault(p[2].upper(), {"_": {}, "epoque": p[5], "vues": set()})
                    s["_"][p[1]] = valeur
                    s["vues"].add((p[3], p[4]))
                    s["epoque"] = p[5]
    out = {}
    for code, s in stations.items():
        if all(k in s["_"] for k in ("STAX", "STAY", "STAZ")):
            out[code] = {
                "xyz": (s["_"]["STAX"], s["_"]["STAY"], s["_"]["STAZ"]),
                "epoque": s["epoque"],
                "solutions": len(s["vues"]),
            }
            if code in excentricites:
                out[code]["excentricite_haut_m"] = excentricites[code]
    return out


# Écart toléré entre la hauteur d'antenne de l'en-tête RINEX et celle de la référence (m).
TOLERANCE_HAUTEUR_M = 0.01


def accorder_hauteur(pub, hauteur_rinex, repere=None):
    """Ramène la position publiée au repère du RINEX, ou dit pourquoi on ne peut pas.

    Les moteurs rendent la position du repère de l'en-tête RINEX (l'antenne est à
    `hauteur_rinex` au-dessus). La référence publie un point dont l'antenne est à
    `excentricite_haut_m` au-dessus (SITE/ECCENTRICITY du SINEX). Les deux décrivent la même
    antenne : le repère du RINEX est donc à (excentricité − hauteur RINEX) du point publié, sur la
    verticale. Un écart de plus de 1 cm n'est appliqué que s'il est inscrit au catalogue
    (`repere` : {"decalage_m": …, "source": …}) et qu'il correspond, au centimètre, à celui
    constaté ; sinon la station est signalée et ses paires ne sont pas calculées.

    Rend (position publiée, éventuellement corrigée ; problème bloquant ou None ; note ou None).
    """
    exc = pub.get("excentricite_haut_m")
    if repere is not None:
        attendu = float(repere["decalage_m"])
        if exc is not None and hauteur_rinex is not None and abs((exc - hauteur_rinex) - attendu) > TOLERANCE_HAUTEUR_M:
            return pub, ("repère : le catalogue décale de %+.4f m, la référence et le RINEX de %+.4f m "
                         "(antenne à %.4f m dans la référence, %.4f m dans le RINEX)"
                         % (attendu, exc - hauteur_rinex, exc, hauteur_rinex)), None
        lat, lon, _ = ecef_to_llh(*pub["xyz"])
        haut = (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))  # radians
        corrigee = dict(pub, xyz=tuple(x + attendu * u for x, u in zip(pub["xyz"], haut)),
                        xyz_publiee=tuple(pub["xyz"]), decalage_m=attendu)
        return corrigee, None, "référence ramenée au repère du RINEX (%+.4f m sur la verticale ; %s)" % (
            attendu, repere.get("source", "source non dite"))
    if exc is None or hauteur_rinex is None:
        return pub, None, None
    if abs(exc - hauteur_rinex) > TOLERANCE_HAUTEUR_M:
        return pub, ("hauteur d'antenne : %.4f m dans le RINEX, %.4f m dans la référence (écart %+.4f m) : "
                     "vérifier, puis inscrire le décalage dans « reperes » du catalogue"
                     % (hauteur_rinex, exc, exc - hauteur_rinex)), None
    return pub, None, None


def lire_coordonnees_csv(chemin):
    """Coordonnées données à la main : lignes « station,x,y,z » (ECEF, m, ITRF2020 à l'époque des
    mesures). Les lignes vides ou commençant par # sont ignorées."""
    out = {}
    with open(chemin, encoding="utf-8") as f:
        for ligne in f:
            ligne = ligne.split("#", 1)[0].strip()
            if not ligne:
                continue
            p = [c.strip() for c in ligne.split(",")]
            if p[0].lower() in ("station", "nom"):
                continue  # ligne de titre
            try:
                xyz = tuple(float(v) for v in p[1:4])
            except ValueError:
                xyz = ()
            if len(xyz) != 3:
                raise ValueError("ligne illisible dans %s : %r (attendu : station,x,y,z)" % (chemin, ligne))
            out[p[0][:4].upper()] = {"xyz": xyz, "epoque": "", "solutions": 1}
    return out


def distance_km(a, b):
    """Distance en ligne droite entre deux positions ECEF (km) : la longueur de la ligne de base."""
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b))) / 1000.0


def paires_proches(stations, cibles_km, tolerance=0.35, centre=None):
    """Pour chaque distance cible, les paires de stations dont la distance en est proche (écart
    relatif ≤ tolérance), triées par écart à la cible, puis par distance au centre s'il est donné.

    `stations` : {nom: (x, y, z)}. Rend {cible: [(nom_a, nom_b, km, km_au_centre ou None)]}.
    """
    noms = sorted(stations)
    out = {c: [] for c in cibles_km}
    for i, a in enumerate(noms):
        for b in noms[i + 1:]:
            km = distance_km(stations[a], stations[b])
            for c in cibles_km:
                if abs(km - c) <= tolerance * c:
                    loin = None
                    if centre is not None:
                        milieu = tuple((x + y) / 2 for x, y in zip(stations[a], stations[b]))
                        loin = distance_km(milieu, centre)
                    out[c].append((a, b, km, loin))
    for c in out:
        out[c].sort(key=lambda p: (round(abs(p[2] - c) / c, 1), p[3] if p[3] is not None else 0.0, p[0], p[1]))
    return out


def densite(stations):
    """Distance de chaque station à sa plus proche voisine (km), et résumé : c'est la « carte de
    densité » d'un ensemble de bases. Rend (liste triée de (nom, voisine, km), résumé)."""
    noms = sorted(stations)
    proches = []
    for a in noms:
        autres = [(distance_km(stations[a], stations[b]), b) for b in noms if b != a]
        if autres:
            km, b = min(autres)
            proches.append((a, b, km))
    proches.sort(key=lambda p: p[2])
    v = [p[2] for p in proches]
    resume = None
    if v:
        resume = {"stations": len(noms), "min_km": v[0], "mediane_km": centile(v, 50),
                  "p90_km": centile(v, 90), "max_km": v[-1]}
    return proches, resume


def llh_vers_ecef(lat_deg, lon_deg, h):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    lat, lon = math.radians(lat_deg), math.radians(lon_deg)
    n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return ((n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - e2) + h) * math.sin(lat))


# --------------------------------------------------------------------------------------------
# Fichiers RINEX et ANTEX : ce qu'il faut vérifier avant de calculer

def entete_rinex(chemin):
    """Ce que l'en-tête d'un RINEX d'observations dit de la station. Un fichier qui n'en est pas un
    rend une version `None`."""
    h = {"version": None, "repere": "", "recepteur": "", "antenne": "", "antenne_serie": "",
         "delta_hen": [0.0, 0.0, 0.0], "approx_xyz": None, "intervalle": None, "types": {}}
    sys_courant = None
    with open(chemin, encoding="latin-1") as f:
        for ligne in f:
            etiquette = ligne[60:].strip()
            if etiquette == "RINEX VERSION / TYPE":
                try:
                    h["version"] = float(ligne[:9])
                except ValueError:
                    break
            elif etiquette == "MARKER NAME":
                h["repere"] = ligne[:60].strip()
            elif etiquette == "REC # / TYPE / VERS":
                h["recepteur"] = ligne[20:40].strip()
            elif etiquette == "ANT # / TYPE":
                h["antenne_serie"] = ligne[:20].strip()
                h["antenne"] = ligne[20:40].rstrip()
            elif etiquette == "ANTENNA: DELTA H/E/N":
                h["delta_hen"] = [float(ligne[i:i + 14]) for i in (0, 14, 28)]
            elif etiquette == "APPROX POSITION XYZ":
                h["approx_xyz"] = [float(ligne[i:i + 14]) for i in (0, 14, 28)]
            elif etiquette == "INTERVAL":
                h["intervalle"] = float(ligne[:10])
            elif etiquette == "SYS / # / OBS TYPES":
                if ligne[0] != " ":
                    sys_courant = ligne[0]
                    h["types"][sys_courant] = []
                if sys_courant:
                    h["types"][sys_courant] += ligne[7:60].split()
            elif etiquette == "END OF HEADER":
                break
    return h


def epoques_rinex(chemin):
    """Secondes GPS de chaque époque d'observation d'un RINEX 3 (lignes « > »), hors événements."""
    out = []
    with open(chemin, encoding="latin-1") as f:
        for ligne in f:
            if ligne.startswith(">"):
                p = ligne[1:].split()
                if len(p) >= 7 and p[6] in ("0", "1"):
                    s = float(p[5])
                    t = dt.datetime(int(p[0]), int(p[1]), int(p[2]), int(p[3]), int(p[4])) + dt.timedelta(seconds=s)
                    out.append(secondes_gps(t))
    return out


def types_antex(chemin):
    """Antennes récepteur d'un fichier ANTEX : ensemble des noms sur 20 caractères (type et radôme)
    des calibrations génériques (sans numéro de série)."""
    out = set()
    with open(chemin, encoding="latin-1") as f:
        for ligne in f:
            if ligne[60:].strip() == "TYPE / SERIAL NO" and not ligne[20:40].strip():
                out.add(ligne[:20].rstrip())
    return out


def calibration(antenne, types):
    """Où en est la calibration d'une antenne de station : « exacte » (type et radôme présents),
    « sans radôme » (seule la version NONE existe : les deux moteurs s'en servent, gnss-engine
    le signale dans `gnss.json`, `setup.*.antenna_calibration` = `no_radome`) ou
    « absente »."""
    modele, radome = antenne[:16].strip(), antenne[16:20].strip() or "NONE"
    if not modele:
        return "absente"
    connus = {(t[:16].strip(), t[16:20].strip() or "NONE") for t in types}
    if (modele, radome) in connus:
        return "exacte"
    if (modele, "NONE") in connus:
        return "sans radôme"
    return "absente"


# --------------------------------------------------------------------------------------------
# Téléchargement

def decompresser(brut, nom):
    """Octets téléchargés → texte RINEX/SINEX/ANTEX : gzip, puis Hatanaka (.crx) si besoin."""
    if brut[:2] == b"\x1f\x8b":
        brut = gzip.decompress(brut)
        nom = nom[:-3] if nom.endswith(".gz") else nom
    if nom.lower().endswith((".crx", ".d")) or b"COMPACT RINEX FORMAT" in brut[:200]:
        try:
            import hatanaka
        except ImportError:
            raise RuntimeError("fichier Hatanaka (%s) : installer le module « hatanaka » (pip install hatanaka)" % nom)
        brut = hatanaka.decompress(brut)
    return brut


def telecharger(urls, destination, journal=print):
    """Essaie chaque adresse dans l'ordre et écrit le fichier décompressé. Un fichier déjà présent
    est gardé. Rend l'adresse qui a servi (« déjà présent » sinon), ou None si aucune ne répond."""
    if os.path.exists(destination) and os.path.getsize(destination) > 0:
        return "déjà présent"
    os.makedirs(os.path.dirname(destination), exist_ok=True)
    curl = shutil.which("curl")
    for url in urls:
        try:
            if curl and not url.startswith("file:"):
                r = subprocess.run([curl, "-fsSL", "--retry", "2", "--max-time", "600", url],
                                   capture_output=True, check=False)
                if r.returncode != 0:
                    raise RuntimeError("curl : code %d" % r.returncode)
                brut = r.stdout
            else:
                with urllib.request.urlopen(url, timeout=600) as rep:
                    brut = rep.read()
            if not brut:
                raise RuntimeError("fichier vide")
            texte = decompresser(brut, url.rsplit("/", 1)[-1])
        except Exception as e:  # réseau, fichier absent, décompression : on passe à l'adresse suivante
            journal("  absent ou illisible : %s (%s)" % (url, e))
            continue
        with open(destination + ".part", "wb") as f:
            f.write(texte)
        os.replace(destination + ".part", destination)
        journal("  téléchargé : %s" % url)
        return url
    return None


def adresses(modeles, jour, station="", semaines_arriere=0):
    """Adresses candidates d'un fichier, dans l'ordre du catalogue ; pour un fichier hebdomadaire,
    la semaine du jour puis les précédentes."""
    out = []
    for arriere in range(semaines_arriere + 1):
        c = champs_url(jour, station, arriere)
        for m in modeles:
            u = m.format(**c)
            if u not in out:
                out.append(u)
    return out


# --------------------------------------------------------------------------------------------
# Catalogue

def lire_catalogue(chemin, seulement=None):
    """Lit le catalogue. Sans `seulement`, les paires principales ; avec, les paires nommées,
    prises parmi les principales et les remplaçantes."""
    with open(chemin, encoding="utf-8") as f:
        cat = json.load(f)
    for cle in ("paires", "sources"):
        if cle not in cat:
            raise ValueError("catalogue sans « %s » : %s" % (cle, chemin))
    toutes = cat["paires"] + cat.get("remplacantes", [])
    for p in toutes:
        for cle in ("base", "rover"):
            if len(p.get(cle, "")) < 4:
                raise ValueError("paire sans « %s » valide : %r" % (cle, p))
        p.setdefault("nom", "%s-%s" % (p["base"][:4].upper(), p["rover"][:4].upper()))
    if seulement:
        inconnues = sorted(set(seulement) - {p["nom"] for p in toutes})
        if inconnues:
            raise ValueError("paire inconnue du catalogue : %s" % ", ".join(inconnues))
        cat["paires"] = [p for p in toutes if p["nom"] in seulement]
    return cat


def stations_du_catalogue(cat):
    out = []
    for p in cat["paires"]:
        for s in (p["base"], p["rover"]):
            if s not in out:
                out.append(s)
    return out


# --------------------------------------------------------------------------------------------
# Préparation : téléchargement et vérification des stations

def preparer(cat, work, jours, coordonnees=None, snx_donnes=(), semaines_arriere=6, journal=print):
    """Télécharge les fichiers de chaque jour et vérifie chaque station. Rend la préparation
    (aussi écrite dans work/preparation.json et preparation.md)."""
    src = cat["sources"]
    donnees = os.path.join(work, "donnees")
    atx = os.path.join(donnees, "antennes.atx")
    journal("ANTEX")
    atx_source = telecharger(adresses(src["atx"], jours[0]), atx, journal)
    antennes = types_antex(atx) if atx_source else set()
    prep = {"atx": {"fichier": atx if atx_source else None, "source": atx_source}, "jours": {}}
    for jour in jours:
        dossier = os.path.join(donnees, jour)
        journal("jour %s" % jour)
        nav = os.path.join(dossier, "brdc.rnx")
        nav_source = telecharger(adresses(src["nav"], jour), nav, journal)
        # Coordonnées publiées, par ordre de priorité : le CSV donné à la main, les SINEX donnés
        # à la main, puis le SINEX du catalogue.
        publiees, sources_coord = {}, []
        for f in snx_donnes:
            publiees.update({k: dict(v, source=f) for k, v in lire_sinex(f).items()})
            sources_coord.append(f)
        # « snx » du catalogue : une liste d'adresses (un fichier), ou plusieurs listes (un fichier
        # par liste, la première ayant priorité : EPN, puis IGS pour les stations que l'EPN n'a pas).
        groupes = src["snx"] if src["snx"] and isinstance(src["snx"][0], list) else [src["snx"]]
        for n, modeles in enumerate(groupes):
            snx = os.path.join(dossier, "reference.snx" if n == 0 else "reference-%d.snx" % (n + 1))
            snx_source = telecharger(adresses(modeles, jour, semaines_arriere=semaines_arriere), snx, journal)
            if not snx_source:
                continue
            lues = lire_sinex(snx)
            if lues:
                if snx_source == "déjà présent":
                    snx_source = snx
                for k, v in lues.items():
                    publiees.setdefault(k, dict(v, source=snx_source))
                sources_coord.append(snx_source)
            else:
                # Page d'erreur ou fichier tronqué : on ne le garde pas, pour réessayer ensuite.
                journal("  SINEX illisible, écarté : %s" % snx_source)
                os.remove(snx)
        if coordonnees:
            publiees.update({k: dict(v, source=coordonnees) for k, v in lire_coordonnees_csv(coordonnees).items()})
            sources_coord.append(coordonnees)
        stations = {}
        for sta in stations_du_catalogue(cat):
            obs = os.path.join(dossier, "%s.rnx" % sta.upper())
            source = telecharger(adresses(src["obs"], jour, sta), obs, journal)
            info = {"obs": obs if source else None, "source": source, "problemes": []}
            if not source:
                info["problemes"].append("RINEX introuvable")
            else:
                h = entete_rinex(obs)
                info.update(h)
                info["epoques"] = len(epoques_rinex(obs))
                info["calibration"] = calibration(h["antenne"], antennes)
                if h["version"] is None:
                    # Page d'erreur ou fichier tronqué : on ne le garde pas, pour réessayer ensuite.
                    info["problemes"].append("fichier illisible (pas un RINEX), écarté")
                    os.remove(obs)
                    info["obs"] = None
                elif h["version"] < 3:
                    info["problemes"].append("RINEX %s : il faut la version 3" % h["version"])
                    info["obs"] = None
                if info["calibration"] != "exacte":
                    info["problemes"].append("antenne « %s » : calibration %s dans l'ANTEX"
                                             % (h["antenne"].strip(), info["calibration"]))
            pub = publiees.get(sta[:4].upper())
            if pub:
                hauteur = info["delta_hen"][0] if info.get("delta_hen") else None
                pub, bloquant, note = accorder_hauteur(pub, hauteur, cat.get("reperes", {}).get(sta))
                info["publiee"] = pub
                if pub.get("solutions", 1) > 1:
                    info["problemes"].append("plusieurs solutions dans le SINEX (la dernière est prise)")
                if bloquant:
                    info["problemes"].append(bloquant)
                    info["reference_douteuse"] = True
                if note:
                    info["problemes"].append(note)
            else:
                info["problemes"].append("absente des coordonnées publiées")
            stations[sta] = info
        paires = []
        for p in cat["paires"]:
            b, r = stations[p["base"]], stations[p["rover"]]
            e = dict(p, calculable=False, problemes=[])
            if "publiee" in b and "publiee" in r:
                e["km"] = distance_km(b["publiee"]["xyz"], r["publiee"]["xyz"])
                e["denivele_m"] = ecef_to_llh(*r["publiee"]["xyz"])[2] - ecef_to_llh(*b["publiee"]["xyz"])[2]
                attendu = p.get("km_approx")
                if attendu and abs(e["km"] - attendu) > max(2.0, 0.3 * attendu):
                    e["problemes"].append("distance publiée %.1f km, catalogue ≈ %g km" % (e["km"], attendu))
            for role, s in (("base", b), ("rover", r)):
                e["problemes"] += ["%s %s : %s" % (role, p[role][:4], x) for x in s["problemes"]]
            e["calculable"] = bool(nav_source and b["obs"] and r["obs"] and "km" in e
                                   and not b.get("reference_douteuse") and not r.get("reference_douteuse"))
            if not nav_source:
                e["problemes"].append("éphémérides radiodiffusées introuvables")
            paires.append(e)
        prep["jours"][jour] = {"nav": nav if nav_source else None, "nav_source": nav_source,
                               "coordonnees": sources_coord, "stations": stations, "paires": paires}
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(work, "preparation.json"), "w", encoding="utf-8") as f:
        json.dump(prep, f, indent=2, ensure_ascii=False)
    with open(os.path.join(work, "preparation.md"), "w", encoding="utf-8") as f:
        f.write(preparation_md(prep))
    return prep


def preparation_md(prep):
    lignes = ["## Vérification des stations et des paires", ""]
    lignes.append("ANTEX : %s" % (prep["atx"]["source"] or "**introuvable** (aucune calibration d'antenne)"))
    for jour, j in prep["jours"].items():
        lignes += ["", "### Jour %s" % jour, "",
                   "Éphémérides : %s. Coordonnées publiées : %s." % (
                       j["nav_source"] or "**introuvables**", ", ".join(j["coordonnees"]) or "**aucune**"), "",
                   "| Station | Récepteur | Antenne | Calibration | Hauteur (m) | Époques | Publiée | À voir |",
                   "|---|---|---|---|---|---|---|---|"]
        for nom, s in j["stations"].items():
            lignes.append("| %s | %s | %s | %s | %s | %s | %s | %s |" % (
                nom, s.get("recepteur") or "—", " ".join(s.get("antenne", "").split()) or "—",
                s.get("calibration", "—"),
                "%.4f" % s["delta_hen"][0] if "delta_hen" in s else "—",
                s.get("epoques", "—"),
                "oui (%s)" % ", ".join(x for x in (os.path.basename(str(s["publiee"].get("source", ""))),
                                                    s["publiee"]["epoque"]) if x)
                if "publiee" in s else "**non**",
                " ; ".join(s["problemes"]) or "rien"))
        lignes += ["", "| Paire | Classe | Distance (km) | Dénivelé (m) | Calculable | À voir |", "|---|---|---|---|---|---|"]
        for p in j["paires"]:
            lignes.append("| %s → %s | %s km | %s | %s | %s | %s |" % (
                p["base"][:4], p["rover"][:4], p.get("classe_km", "—"),
                "%.1f" % p["km"] if "km" in p else "—",
                "%+.0f" % p["denivele_m"] if "denivele_m" in p else "—",
                "oui" if p["calculable"] else "**non**", " ; ".join(p["problemes"]) or "rien"))
    return "\n".join(lignes) + "\n"


# --------------------------------------------------------------------------------------------
# Moteurs

def conf_mrtk(texte, mode, systemes, profil, atx):
    """Configuration MRTKLIB d'un cas, à partir de sa configuration RTK d'exemple
    (conf/benchmark/rtk.toml). Chaque réglage doit trouver sa ligne : si MRTKLIB change la forme
    de son fichier, on s'arrête au lieu de calculer avec une configuration à moitié appliquée."""
    iono, tropo = PROFILS[profil]
    liste, masque = SYSTEMES[systemes]

    def remplacer(motif, par, t):
        t2, n = re.subn(motif, par, t, count=1, flags=re.M)
        if n != 1:
            raise ValueError("configuration MRTKLIB inattendue : ligne « %s » introuvable" % motif)
        return t2

    t = texte
    t = remplacer(r"^mode = \"\w+\".*$", 'mode = "%s"' % MODES[mode][1], t)
    t = remplacer(r"^dynamics = \w+.*$", "dynamics = false", t)
    # Les signaux imposés par l'exemple (G1C, G2W, E1C…) excluraient un récepteur qui suit une
    # autre variante (E1X, G2L) : on laisse MRTKLIB choisir par fréquence, sur trois fréquences.
    t = remplacer(r"^signals = \[.*\]\s*$", 'frequency = "l1+2+3"', t)
    t = remplacer(r"^rover_enabled = \w+.*$", "rover_enabled = false", t)
    t = remplacer(r"^ionosphere = .*$", 'ionosphere = "%s"' % iono, t)
    t = remplacer(r"^troposphere = .*$", 'troposphere = "%s"' % tropo, t)
    t = remplacer(r"^receiver_atx = .*$", 'receiver_atx = "%s"' % (atx or ""), t)
    return appliquer_systemes(t, liste, masque)


def profil_mrtk(km, seuil_km):
    return "courte" if km < seuil_km else "longue"


def verifier_moteur(gnss_ppp):
    """Vérifie que gnss-ppp sait lire des RINEX en `ppk`. Une image Docker dont le cache de
    compilation a resservi un ancien binaire répond « option inconnue : --base-obs »."""
    try:
        r = subprocess.run([gnss_ppp, "ppk", "--base-obs", "x", "--rover-obs", "y"],
                           capture_output=True, text=True, check=False)
    except OSError as e:
        return "gnss-ppp introuvable (%s) : %s" % (gnss_ppp, e)
    if SIGNE_PPK_RINEX not in r.stderr + r.stdout:
        return ("ce gnss-ppp ne connaît pas `ppk --base-obs` : binaire trop ancien (piège du cache "
                "Docker ? voir le README). Réponse : %s" % (r.stderr.strip() or r.stdout.strip())[:200])
    return None


def version_moteurs(gnss_ppp, mrtk):
    """Ce qui a calculé : commit du dépôt (variable MOTEUR_COMMIT, sinon git), version de MRTKLIB."""
    commit = os.environ.get("MOTEUR_COMMIT", "").strip()
    modifie = None
    if not commit or commit == "inconnu":
        ici = os.path.dirname(os.path.abspath(__file__))

        def git(*args):
            return subprocess.run(("git", "-C", ici) + args, capture_output=True, text=True, check=True).stdout.strip()

        try:
            commit = git("rev-parse", "HEAD")
            # Sources du moteur modifiées sans être enregistrées : le commit seul ne dit pas tout.
            modifie = bool(git("status", "--porcelain", "--", os.path.join(git("rev-parse", "--show-toplevel"), "crates")))
        except (OSError, subprocess.CalledProcessError):
            commit = "inconnu"
    version = "inconnue"
    try:
        r = subprocess.run([mrtk], capture_output=True, text=True, check=False)
        m = re.search(r"MRTKLIB ver\.[^)\n]*", r.stdout + r.stderr)
        version = m.group(0) if m else version
    except OSError:
        pass
    return {"gnss_engine_commit": commit, "gnss_engine_sources_modifiees": modifie, "mrtklib": version,
            "date_utc": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")}


def lancer_cas(cas, gnss_ppp, mrtk):
    """Un cas, les deux moteurs. Les erreurs d'un moteur sont notées dans le cas, sans arrêter le
    banc : un moteur qui ne sort rien est un résultat."""
    out = cas["dossier"]
    os.makedirs(out, exist_ok=True)
    for f in ("gnss.csv", "gnss.json", "mrtk.pos"):
        if os.path.exists(os.path.join(out, f)):
            os.remove(os.path.join(out, f))
    debut, fin = cas["debut"], cas["fin"]
    ref = cas["base_xyz"]
    erreurs = {}
    cmd = [gnss_ppp, "ppk", "--base-obs", cas["base_obs"], "--rover-obs", cas["rover_obs"], "--nav", cas["nav"],
           "--base-pos", "%.4f,%.4f,%.4f" % tuple(ref), "--systems", cas["systemes"], "--elev", "%g" % cas["elev"],
           "--q", MODES[cas["mode"]][0], "--start", "%d" % secondes_gps(debut), "--end", "%d" % secondes_gps(fin),
           "--csv", os.path.join(out, "gnss.csv"), "--json", os.path.join(out, "gnss.json")]
    if cas.get("atx"):
        cmd += ["--atx", cas["atx"]]
    r = subprocess.run(cmd, capture_output=True, text=True, check=False)
    with open(os.path.join(out, "gnss.log"), "w", encoding="utf-8") as f:
        f.write(" ".join(cmd) + "\n" + r.stderr)
    if r.returncode != 0:
        erreurs["gnss_engine"] = (r.stderr.strip().splitlines() or ["code %d" % r.returncode])[-1]
    cmd = [mrtk, "post", "-k", cas["mrtk_conf"],
           "-ts", debut.strftime("%Y/%m/%d"), debut.strftime("%H:%M:%S"),
           "-te", fin.strftime("%Y/%m/%d"), fin.strftime("%H:%M:%S"),
           "-r", "%.4f" % ref[0], "%.4f" % ref[1], "%.4f" % ref[2], "-e", "-t",
           "-o", os.path.join(out, "mrtk.pos"), cas["rover_obs"], cas["base_obs"], cas["nav"]]
    with open(os.path.join(out, "mrtk.log"), "w", encoding="utf-8") as f:
        f.write(" ".join(cmd) + "\n")
        f.flush()
        r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=f, check=False)
    if r.returncode != 0:
        erreurs["mrtklib"] = "code %d (voir mrtk.log)" % r.returncode
    return erreurs


# --------------------------------------------------------------------------------------------
# Mesures

def centile(valeurs, p):
    """Centile p (0 à 100) par interpolation linéaire ; None si la liste est vide."""
    v = sorted(valeurs)
    if not v:
        return None
    k = (len(v) - 1) * p / 100.0
    bas = int(math.floor(k))
    haut = min(bas + 1, len(v) - 1)
    return v[bas] + (v[haut] - v[bas]) * (k - bas)


def dispersion_robuste(valeurs):
    """Écart-type robuste autour de la médiane (1,4826 × écart absolu médian) : quelques fausses
    fixations ne le faussent pas, un biais commun ne le gonfle pas."""
    if not valeurs:
        return None
    m = centile(valeurs, 50)
    return 1.4826 * centile([abs(x - m) for x in valeurs], 50)


def ecarts(rows, ref):
    """Positions (t, x, y, z, fixée) → écarts (t, est, nord, haut, fixée) à la position publiée."""
    lat, lon, _ = ecef_to_llh(*ref)
    return [(t, *enu((x - ref[0], y - ref[1], z - ref[2]), lat, lon), fx) for t, x, y, z, fx in rows]


def mesurer_session(err, debut_s, attendues, seuil_h, seuil_v):
    """Mesures d'une session pour un moteur. `err` : écarts de `ecarts` ; `attendues` : nombre
    d'époques communes aux deux fichiers dans la session (le dénominateur, le même pour les deux
    moteurs : une époque sans position compte comme non fixée)."""
    fixees = [(t, e, n, u) for t, e, n, u, fx in err if fx]

    def fausse(e, n, u):
        return math.hypot(e, n) > seuil_h or abs(u) > seuil_v

    return {
        "attendues": attendues,
        "solutions": len(err),
        "fixees": len(fixees),
        "fausses": sum(1 for _, e, n, u in fixees if fausse(e, n, u)),
        "premiere_fixation_s": (fixees[0][0] - debut_s) if fixees else None,
        "premiere_fixation_fausse": bool(fixees) and fausse(*fixees[0][1:]),
    }


def regrouper(sessions_mesurees, ecarts_fixes):
    """Regroupe les sessions d'une paire (un moteur, un mode, un jeu de constellations).
    `ecarts_fixes` : (est, nord, haut) de toutes les époques fixées, en mètres."""
    att = sum(s["attendues"] for s in sessions_mesurees)
    fix = sum(s["fixees"] for s in sessions_mesurees)
    delais = [s["premiere_fixation_s"] for s in sessions_mesurees if s["premiere_fixation_s"] is not None]
    r = {
        "sessions": len(sessions_mesurees),
        "sessions_sans_fixation": sum(1 for s in sessions_mesurees if s["premiere_fixation_s"] is None),
        "sessions_premiere_fixation_fausse": sum(1 for s in sessions_mesurees if s["premiere_fixation_fausse"]),
        "epoques_attendues": att,
        "solutions": sum(s["solutions"] for s in sessions_mesurees),
        "fixees": fix,
        "taux_fixation": (fix / att) if att else None,
        "fausses_fixations": sum(s["fausses"] for s in sessions_mesurees),
        "premiere_fixation_mediane_s": centile(delais, 50),
        "premiere_fixation_max_s": max(delais) if delais else None,
    }
    r["taux_fausses"] = (r["fausses_fixations"] / fix) if fix else None
    if ecarts_fixes:
        e, n, u = ([v[k] for v in ecarts_fixes] for k in range(3))
        me, mn, mu = centile(e, 50), centile(n, 50), centile(u, 50)
        plan = [math.hypot(a, b) for a, b in zip(e, n)]
        r.update({
            "biais_enu_m": [me, mn, mu],
            "biais_plan_m": math.hypot(me, mn),
            "biais_haut_m": mu,
            "dispersion_plan_m": math.hypot(dispersion_robuste(e), dispersion_robuste(n)),
            "dispersion_haut_m": dispersion_robuste(u),
            "p95_plan_m": centile(plan, 95),
            "p95_haut_m": centile([abs(x) for x in u], 95),
            "max_plan_m": max(plan),
            "max_haut_m": max(abs(x) for x in u),
        })
    return r


# --------------------------------------------------------------------------------------------
# Calcul et résumé

def epoques_communes(base_obs, rover_obs, _cache={}):
    """Secondes GPS des époques présentes dans les deux fichiers (à 0,1 s près), triées."""
    cle = (base_obs, rover_obs)
    if cle not in _cache:
        b = {round(t, 1) for t in epoques_rinex(base_obs)}
        _cache[cle] = sorted(t for t in epoques_rinex(rover_obs) if round(t, 1) in b)
    return _cache[cle]


def construire_cas(prep, work, modes, systemes, heures, sessions_max, elev, seuil_long_km, mrtk_src,
                   profil_force=None, ecrire_conf=True, min_epoques=20):
    """Liste des cas, d'après la préparation. Écrit les configurations MRTKLIB (sauf si
    `ecrire_conf` est faux). Une session où les deux fichiers ont moins de `min_epoques`
    époques communes (trou de données, bord de fichier) est écartée : rend (cas, écartées), où
    `écartées` compte ces sessions par « paire jour »."""
    base_conf = os.environ.get("MRTK_CONF") or os.path.join(mrtk_src, "conf", "benchmark", "rtk.toml")
    texte_conf = None
    conf_dir = os.path.join(work, "conf")
    os.makedirs(conf_dir, exist_ok=True)
    atx = prep["atx"]["fichier"]
    cas, ecartees = [], {}
    for jour, j in prep["jours"].items():
        for p in j["paires"]:
            if not p["calculable"]:
                continue
            b, r = j["stations"][p["base"]], j["stations"][p["rover"]]
            profil = profil_force or profil_mrtk(p["km"], seuil_long_km)
            communes = epoques_communes(b["obs"], r["obs"])
            tranches = []
            for k, (debut, fin) in enumerate(sessions(jour, heures, maximum=sessions_max)):
                dans = [t for t in communes if secondes_gps(debut) - 0.05 <= t <= secondes_gps(fin) + 0.05]
                if len(dans) >= min_epoques:
                    tranches.append((k, debut, fin, len(dans), dans[0]))
                else:
                    cle = "%s %s" % (p["nom"], jour)
                    ecartees[cle] = ecartees.get(cle, 0) + 1
            for mode in modes:
                for sy in systemes:
                    conf = os.path.join(conf_dir, "mrtk-%s-%s-%s.toml" % (mode, sy.replace(",", "_"), profil))
                    if ecrire_conf:
                        if texte_conf is None:
                            with open(base_conf, encoding="utf-8") as f:
                                texte_conf = f.read()
                        with open(conf, "w", encoding="utf-8", newline="\n") as f:
                            f.write(conf_mrtk(texte_conf, mode, sy, profil, atx))
                    for k, debut, fin, attendues, premiere in tranches:
                        cas.append({
                            "paire": p["nom"], "jour": jour, "mode": mode, "systemes": sy, "session": k,
                            "debut": debut, "fin": fin, "km": p["km"], "profil_mrtk": profil,
                            "attendues": attendues, "premiere_epoque": premiere,
                            "base_obs": b["obs"], "rover_obs": r["obs"], "nav": j["nav"], "atx": atx,
                            "base_xyz": b["publiee"]["xyz"], "rover_xyz": r["publiee"]["xyz"],
                            "elev": elev, "mrtk_conf": conf,
                            "dossier": os.path.join(work, "cas", p["nom"], jour, mode, sy.replace(",", "_"),
                                                    "s%02d" % k),
                        })
    return cas, ecartees


def sauver_cas(chemin, cas, ecartees, reglages):
    """Garde la liste des cas calculés, pour refaire les tableaux plus tard sans rien deviner."""
    with open(chemin, "w", encoding="utf-8") as f:
        json.dump({"reglages": reglages, "sessions_ecartees": ecartees,
                   "cas": [dict(c, debut=c["debut"].isoformat(), fin=c["fin"].isoformat()) for c in cas]},
                  f, indent=1, ensure_ascii=False)


def charger_cas(chemin):
    with open(chemin, encoding="utf-8") as f:
        d = json.load(f)
    cas = [dict(c, debut=dt.datetime.fromisoformat(c["debut"]), fin=dt.datetime.fromisoformat(c["fin"]))
           for c in d["cas"]]
    return cas, d["sessions_ecartees"], d["reglages"]


def calculer(cas, gnss_ppp, mrtk, taches, journal=print):
    """Lance tous les cas, `taches` à la fois. Rend {dossier: erreurs}."""
    erreurs = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, taches)) as pool:
        futurs = {pool.submit(lancer_cas, c, gnss_ppp, mrtk): c for c in cas}
        for n, fut in enumerate(concurrent.futures.as_completed(futurs), 1):
            c = futurs[fut]
            e = fut.result()
            if e:
                erreurs[c["dossier"]] = e
            if n % 20 == 0 or n == len(cas):
                journal("  %d / %d cas" % (n, len(cas)))
    return erreurs


def resumer(cas, prep, moteurs, work, seuil_h, seuil_v, erreurs=None, reglages=None, ecartees=None):
    """Mesure chaque cas depuis ses fichiers, regroupe par paire, mode et constellations, écrit
    work/resultat.json et work/resultat.md. Rend le résultat."""
    groupes = {}
    for c in cas:
        # Délai de première fixation : compté depuis la première époque commune de la session.
        attendues, d0 = c["attendues"], c["premiere_epoque"]
        cle = (c["paire"], c["mode"], c["systemes"])
        g = groupes.setdefault(cle, {"km": [], "jours": set(), "profil_mrtk": c["profil_mrtk"],
                                     "gnss_engine": ([], []), "mrtklib": ([], []), "signaux": set()})
        g["km"].append(c["km"])
        g["jours"].add(c["jour"])
        for moteur, fichier, lire in (("gnss_engine", "gnss.csv", read_gnss), ("mrtklib", "mrtk.pos", read_mrtk)):
            f = os.path.join(c["dossier"], fichier)
            rows = lire(f) if os.path.exists(f) else []
            err = ecarts(rows, c["rover_xyz"])
            g[moteur][0].append(mesurer_session(err, d0, attendues, seuil_h, seuil_v))
            g[moteur][1].extend((e, n, u) for _, e, n, u, fx in err if fx)
        f = os.path.join(c["dossier"], "gnss.json")
        if os.path.exists(f):
            try:
                with open(f, encoding="utf-8") as fh:
                    g["signaux"].add(json.load(fh).get("setup", {}).get("signals", ""))
            except ValueError:
                pass
    lignes = []
    for (paire, mode, sy), g in groupes.items():
        lignes.append({
            "paire": paire, "mode": mode, "systemes": sy, "km": sum(g["km"]) / len(g["km"]),
            "jours": sorted(g["jours"]), "profil_mrtk": g["profil_mrtk"],
            "signaux_gnss_engine": sorted(s for s in g["signaux"] if s),
            "gnss_engine": regrouper(*g["gnss_engine"]),
            "mrtklib": regrouper(*g["mrtklib"]),
        })
    ordre_sys = {"G": 0, "E": 1, "G,E": 2}
    lignes.sort(key=lambda l: (list(MODES).index(l["mode"]), l["km"], l["paire"], ordre_sys.get(l["systemes"], 9)))
    res = {
        "moteurs": moteurs,
        "seuils": {"fausse_fixation_plan_m": seuil_h, "fausse_fixation_haut_m": seuil_v},
        "reglages": reglages or {},
        "paires": {j: [dict((k, p[k]) for k in ("nom", "base", "rover", "classe_km", "km", "denivele_m",
                                                 "calculable", "problemes") if k in p)
                       for p in d["paires"]] for j, d in prep["jours"].items()},
        "erreurs": {os.path.relpath(k, work): v for k, v in (erreurs or {}).items()},
        "sessions_ecartees": dict(sorted((ecartees or {}).items())),
        "resultats": lignes,
    }
    with open(os.path.join(work, "resultat.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=2, ensure_ascii=False)
    with open(os.path.join(work, "resultat.md"), "w", encoding="utf-8") as f:
        f.write(resultat_md(res))
    return res


def resultat_md(res):
    m, seuils, reg = res["moteurs"], res["seuils"], res["reglages"]

    def pc(v):
        return "—" if v is None else "%.0f %%" % (100 * v)

    def mm(v):
        return "—" if v is None else ("%.0f" % (v * 1000)).replace("-", "−")

    def minutes(v):
        return "—" if v is None else "%.1f" % (v / 60)

    lignes = [
        "# Banc lignes de base réelles",
        "",
        "- gnss-engine : commit `%s`%s ; MRTKLIB : %s ; calcul du %s." % (
            m.get("gnss_engine_commit", "inconnu"),
            " (**sources modifiées**)" if m.get("gnss_engine_sources_modifiees") else "",
            m.get("mrtklib", "inconnue"), m.get("date_utc", "?")),
        "- Sessions de %s h (départ à froid à chaque session), masque d'élévation %s°, toutes les époques"
        " des fichiers." % tuple("%g" % reg[k] if k in reg else "?" for k in ("session_h", "elev")),
        "- Fausse fixation : époque fixée à plus de %g cm en plan ou %g cm en hauteur de la position publiée."
        % (seuils["fausse_fixation_plan_m"] * 100, seuils["fausse_fixation_haut_m"] * 100),
        "- Taux de fixation : époques fixées sur époques communes aux deux fichiers (une époque sans"
        " position compte comme non fixée).",
        "- Biais : médiane des écarts des époques fixées à la position publiée ; dispersion : écart-type"
        " robuste autour de cette médiane. Distances et écarts en km et en mm.",
    ]
    if res["erreurs"]:
        lignes.append("- **%d cas où un moteur s'est arrêté sur une erreur** (détail dans resultat.json)."
                      % len(res["erreurs"]))
    if res.get("sessions_ecartees"):
        lignes.append("- Sessions écartées faute d'époques communes aux deux fichiers : %s." % ", ".join(
            "%s (%d)" % (k, n) for k, n in res["sessions_ecartees"].items()))
    for mode in MODES:
        du_mode = [l for l in res["resultats"] if l["mode"] == mode]
        if not du_mode:
            continue
        lignes += ["", "## Mode %s" % mode, "",
                   "| Paire | km | Syst. | Moteur | Fixation | Fausses fix. | 1re fix. médiane / max (min) "
                   "| Sessions sans fix. / 1re fix. fausse / toutes | Biais plan | Biais haut | Disp. plan "
                   "| Disp. haut | Max plan / haut |",
                   "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
        for l in du_mode:
            for nom, cle in (("gnss-engine", "gnss_engine"), ("MRTKLIB (%s)" % l["profil_mrtk"], "mrtklib")):
                s = l[cle]
                lignes.append("| %s | %.1f | %s | %s | %s | %d (%s) | %s / %s | %d / %d / %d | %s | %s | %s | %s | %s / %s |" % (
                    l["paire"], l["km"], l["systemes"], nom, pc(s["taux_fixation"]),
                    s["fausses_fixations"], pc(s["taux_fausses"]),
                    minutes(s["premiere_fixation_mediane_s"]), minutes(s["premiere_fixation_max_s"]),
                    s["sessions_sans_fixation"], s["sessions_premiere_fixation_fausse"], s["sessions"],
                    mm(s.get("biais_plan_m")), mm(s.get("biais_haut_m")),
                    mm(s.get("dispersion_plan_m")), mm(s.get("dispersion_haut_m")),
                    mm(s.get("max_plan_m")), mm(s.get("max_haut_m"))))
    non = [(j, p) for j, ps in res["paires"].items() for p in ps if not p["calculable"]]
    if non:
        lignes += ["", "## Paires non calculées", ""]
        lignes += ["- %s, jour %s : %s" % (p["nom"], j, " ; ".join(p["problemes"]) or "?") for j, p in non]
    return "\n".join(lignes) + "\n"


# --------------------------------------------------------------------------------------------
# Carte de densité

def charger_stations(fichiers):
    """Stations d'un ou plusieurs fichiers : SINEX, ou CSV « nom,lat,lon[,h[,famille]] » (degrés,
    mètres) ou « nom,x,y,z[,famille] » (ECEF). Rend ({nom: xyz}, {nom: famille})."""
    xyz, familles = {}, {}
    for f in fichiers:
        with open(f, encoding="latin-1") as fh:
            debut = fh.read(200)
        if debut.startswith("%=SNX") or "+SOLUTION" in debut or f.lower().endswith(".snx"):
            xyz.update({k: v["xyz"] for k, v in lire_sinex(f).items()})
            continue
        with open(f, encoding="utf-8") as fh:
            for ligne in fh:
                p = [c.strip() for c in ligne.split("#", 1)[0].split(",")]
                if len(p) < 3 or not p[0]:
                    continue
                # Jusqu'à trois nombres après le nom, puis la famille éventuelle.
                v, reste = [], []
                for c in p[1:]:
                    try:
                        if reste or len(v) == 3:
                            raise ValueError
                        v.append(float(c))
                    except ValueError:
                        reste.append(c)
                if len(v) < 2:
                    continue  # ligne de titre
                if len(v) == 3 and (abs(v[0]) > 1000 or abs(v[1]) > 1000):  # ECEF
                    xyz[p[0]] = tuple(v)
                else:  # latitude, longitude, hauteur éventuelle
                    xyz[p[0]] = llh_vers_ecef(v[0], v[1], v[2] if len(v) == 3 else 0.0)
                if reste and reste[0]:
                    familles[p[0]] = reste[0]
    return xyz, familles


def distances_md(xyz, familles, centre=None, rayon_km=None, cibles=(10, 30, 60, 100), tolerance=0.35,
                 voir=10):
    """Rapport Markdown : densité de l'ensemble (et par famille de récepteurs si elle est donnée),
    puis paires proches de chaque distance cible."""
    centre_xyz = llh_vers_ecef(centre[0], centre[1], 0.0) if centre else None
    if centre_xyz and rayon_km:
        xyz = {k: v for k, v in xyz.items() if distance_km(v, centre_xyz) <= rayon_km}
    lignes = ["# Distances entre stations", ""]
    if centre:
        lignes += ["Centre : %.4f, %.4f%s." % (centre[0], centre[1],
                                              (" ; rayon %g km" % rayon_km) if rayon_km else ""), ""]
    groupes = [("toutes", xyz)]
    for fam in sorted(set(familles.values())):
        groupes.append((fam, {k: v for k, v in xyz.items() if familles.get(k) == fam}))
    lignes += ["## Densité : distance à la plus proche voisine", "",
               "| Ensemble | Stations | Minimum (km) | Médiane (km) | 90 % sous (km) | Maximum (km) |",
               "|---|---|---|---|---|---|"]
    for nom, ens in groupes:
        _, r = densite(ens)
        if r:
            lignes.append("| %s | %d | %.1f | %.1f | %.1f | %.1f |" % (
                nom, r["stations"], r["min_km"], r["mediane_km"], r["p90_km"], r["max_km"]))
        else:
            lignes.append("| %s | %d | — | — | — | — |" % (nom, len(ens)))
    proches = paires_proches(xyz, cibles, tolerance, centre_xyz)
    for c in cibles:
        lignes += ["", "## Paires proches de %g km" % c, ""]
        if not proches[c]:
            lignes.append("Aucune (tolérance %d %%)." % round(100 * tolerance))
            continue
        lignes += ["| Paire | Distance (km) | Dénivelé (m) |%s" % (" Milieu au centre (km) |" if centre_xyz else ""),
                   "|---|---|---|%s" % ("---|" if centre_xyz else "")]
        for a, b, km, loin in proches[c][:voir]:
            dh = ecef_to_llh(*xyz[b])[2] - ecef_to_llh(*xyz[a])[2]
            lignes.append("| %s – %s | %.1f | %+.0f |%s" % (a, b, km, dh, (" %.0f |" % loin) if centre_xyz else ""))
    return "\n".join(lignes) + "\n"


# --------------------------------------------------------------------------------------------
# Ligne de commande

def _liste(s):
    return [x for x in s.split() if x] if s else []


def _args_banc(ap):
    ici = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--catalogue", default=os.path.join(ici, "jeux", "lignes-de-base.json"))
    ap.add_argument("--work", default=os.environ.get("WORK") or os.path.join(os.getcwd(), "resultats", "lignes-de-base"),
                    help="dossier de l'essai (données, cas, résultats)")
    ap.add_argument("--jour", action="append", help="AAAA-JJJ, répétable (défaut : les jours du catalogue)")
    ap.add_argument("--paire", action="append",
                    help="nom de paire du catalogue, répétable (défaut : les paires principales ; "
                         "une remplaçante ne se calcule que nommée ici)")
    ap.add_argument("--systemes", default=os.environ.get("SYSTEMS_LISTE", "G E G,E"),
                    help="jeux de constellations séparés par des espaces (défaut : « G E G,E »)")
    ap.add_argument("--modes", default="statique cinematique", help="statique, cinematique ou les deux")
    ap.add_argument("--session-h", type=float, default=2.0, help="durée d'une session en heures (défaut 2)")
    ap.add_argument("--sessions-max", type=int, help="ne calculer que les N premières sessions du jour (essai rapide)")
    ap.add_argument("--min-epoques", type=int, default=20,
                    help="session écartée si les deux fichiers ont moins d'époques communes (défaut 20)")
    ap.add_argument("--elev", type=float, default=15.0, help="masque d'élévation des deux moteurs (degrés)")
    ap.add_argument("--seuil-h", type=float, default=0.05, help="fausse fixation : écart en plan (m)")
    ap.add_argument("--seuil-v", type=float, default=0.10, help="fausse fixation : écart en hauteur (m)")
    ap.add_argument("--seuil-long-km", type=float, default=20.0,
                    help="au-delà, MRTKLIB estime ionosphère et troposphère (profil « longue »)")
    ap.add_argument("--profil-mrtk", choices=sorted(PROFILS), help="impose le profil MRTKLIB à toutes les paires")
    ap.add_argument("--snx", action="append", default=[], help="SINEX de coordonnées déjà téléchargé (répétable)")
    ap.add_argument("--coordonnees", help="CSV « station,x,y,z » de coordonnées publiées (ITRF2020, époque des mesures)")
    ap.add_argument("--semaines-arriere", type=int, default=6,
                    help="SINEX hebdomadaire absent : reculer d'autant de semaines au plus")
    ap.add_argument("--taches", type=int, default=os.cpu_count() or 2, help="cas calculés en même temps")


def _commande_banc(a, etapes):
    cat = lire_catalogue(a.catalogue, a.paire)
    jours = a.jour or cat.get("jours") or []
    if not jours:
        print("aucun jour : --jour AAAA-JJJ ou « jours » dans le catalogue", file=sys.stderr)
        return 2
    for j in jours:
        jour_date(j)
    systemes, modes = _liste(a.systemes), _liste(a.modes)
    for s in systemes:
        if s not in SYSTEMES:
            print("constellations inconnues : %s (G, E ou G,E)" % s, file=sys.stderr)
            return 2
    for m in modes:
        if m not in MODES:
            print("mode inconnu : %s (statique ou cinematique)" % m, file=sys.stderr)
            return 2
    gnss_ppp = os.environ.get("GNSS_PPP", "gnss-ppp")
    mrtk = os.environ.get("MRTK", "mrtk")
    mrtk_src = os.environ.get("MRTKLIB_SRC", "/opt/mrtklib")
    if "calculer" in etapes:
        probleme = verifier_moteur(gnss_ppp)
        if probleme:
            print(probleme, file=sys.stderr)
            return 3
    if "preparer" in etapes:
        prep = preparer(cat, a.work, jours, a.coordonnees, a.snx, a.semaines_arriere)
        print(preparation_md(prep))
    else:
        prep_f = os.path.join(a.work, "preparation.json")
        if not os.path.exists(prep_f):
            print("rien n'a encore été préparé dans %s : lancer d'abord l'étape « preparer »" % a.work,
                  file=sys.stderr)
            return 1
        with open(prep_f, encoding="utf-8") as f:
            prep = json.load(f)
        prep["jours"] = {j: d for j, d in prep["jours"].items() if not a.jour or j in a.jour}
    if etapes == ["preparer"]:
        return 0
    erreurs = {}
    cas_f = os.path.join(a.work, "cas.json")
    moteurs_f = os.path.join(a.work, "moteurs.json")
    if "calculer" in etapes:
        cas, ecartees = construire_cas(prep, a.work, modes, systemes, a.session_h, a.sessions_max, a.elev,
                                       a.seuil_long_km, mrtk_src, a.profil_mrtk, True, a.min_epoques)
        if a.paire:  # préparation plus large que la demande : on ne calcule que les paires nommées
            cas = [c for c in cas if c["paire"] in a.paire]
            ecartees = {k: n for k, n in ecartees.items() if k.split(" ")[0] in a.paire}
        if not cas:
            print("aucun cas calculable : voir %s" % os.path.join(a.work, "preparation.md"), file=sys.stderr)
            return 1
        reglages = {"session_h": a.session_h, "elev": a.elev, "seuil_long_km": a.seuil_long_km,
                    "modes": modes, "systemes": systemes, "jours": jours}
        sauver_cas(cas_f, cas, ecartees, reglages)
        moteurs = version_moteurs(gnss_ppp, mrtk)
        with open(moteurs_f, "w", encoding="utf-8") as f:
            json.dump(moteurs, f, indent=2)
        print("%d cas (%d paires-jours, %s, %s), %d à la fois" % (
            len(cas), len({(c["paire"], c["jour"]) for c in cas}), ", ".join(modes), " / ".join(systemes), a.taches))
        erreurs = calculer(cas, gnss_ppp, mrtk, a.taches)
    else:
        # Résumé seul : les cas sont ceux du dernier calcul de ce dossier (sessions, masque…), que
        # les options --jour, --paire, --modes et --systemes peuvent seulement restreindre.
        if not os.path.exists(cas_f):
            print("rien n'a encore été calculé dans %s" % a.work, file=sys.stderr)
            return 1
        cas, ecartees, reglages = charger_cas(cas_f)
        cas = [c for c in cas if c["mode"] in modes and c["systemes"] in systemes
               and (not a.jour or c["jour"] in a.jour) and (not a.paire or c["paire"] in a.paire)]
        if not cas:
            print("aucun cas ne correspond aux options dans %s" % cas_f, file=sys.stderr)
            return 1
        with open(moteurs_f, encoding="utf-8") as f:
            moteurs = json.load(f)
    res = resumer(cas, prep, moteurs, a.work, a.seuil_h, a.seuil_v, erreurs, reglages, ecartees)
    print(resultat_md(res))
    print("résultats : %s" % os.path.join(a.work, "resultat.md"))
    return 1 if erreurs else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sous = ap.add_subparsers(dest="commande", required=True)
    for nom in ("tout", "preparer", "calculer", "resumer"):
        _args_banc(sous.add_parser(nom))
    d = sous.add_parser("distances")
    d.add_argument("fichiers", nargs="+", help="SINEX ou CSV de stations")
    d.add_argument("--centre", help="lat,lon en degrés : trie les paires par proximité, et filtre avec --rayon")
    d.add_argument("--rayon", type=float, help="ne garder que les stations à moins de tant de km du centre")
    d.add_argument("--cibles", default="10,30,60,100", help="distances cherchées (km)")
    d.add_argument("--tolerance", type=float, default=0.35, help="écart relatif accepté autour d'une cible")
    d.add_argument("--stations", help="ne garder que ces stations (codes séparés par des virgules)")
    d.add_argument("--voir", type=int, default=10, help="paires montrées par cible")
    a = ap.parse_args(argv)
    if a.commande == "distances":
        xyz, familles = charger_stations(a.fichiers)
        if a.stations:
            garder = {s.strip().upper() for s in a.stations.split(",")}
            xyz = {k: v for k, v in xyz.items() if k.upper() in garder}
        centre = tuple(float(v) for v in a.centre.split(",")) if a.centre else None
        print(distances_md(xyz, familles, centre, a.rayon, [float(c) for c in a.cibles.split(",")],
                           a.tolerance, a.voir), end="")
        return 0
    etapes = {"tout": ["preparer", "calculer", "resumer"], "preparer": ["preparer"],
              "calculer": ["calculer", "resumer"], "resumer": ["resumer"]}[a.commande]
    return _commande_banc(a, etapes)


if __name__ == "__main__":
    sys.exit(main())
