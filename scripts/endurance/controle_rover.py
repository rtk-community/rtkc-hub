# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérification d'une capture du profil de recette GPS, distincte du générateur."""
import argparse
from collections import Counter
from io import BytesIO
import json
import math
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "temoin_rtcm"))
from temoin import comparer, lire, MAX_OCTETS

SEMAINE = 604800000
CADENCES = (1, 2, 5, 10, 20)


def champ(c, i, n):
    if i + n > len(c) * 8:
        raise ValueError("charge RTCM trop courte")
    return (int.from_bytes(c, "big") >> (len(c) * 8 - i - n)) & ((1 << n) - 1)


def position(c):
    def axe(i):
        x = champ(c, i, 38)
        return (x - (1 << 38) if x & (1 << 37) else x) / 10000

    return tuple(axe(i) for i in (34, 74, 114))


def signaux(c):
    """Seules les cellules actives comptent, même si le masque de signaux est inchangé."""
    ns = champ(c, 73, 64).bit_count()
    ids = [i + 1 for i in range(32) if champ(c, 137 + i, 1)]
    n = ns * len(ids)
    if not 1 <= n <= 64:
        raise ValueError("masque MSM invalide")
    cellules = [i for i in range(n) if champ(c, 169 + i, 1)]
    sat, obs = (36, 80) if champ(c, 0, 12) == 1077 else (18, 48)
    if not cellules or (169 + n + sat * ns + obs * len(cellules) + 7) // 8 != len(c):
        raise ValueError("MSM incomplet")
    return {ids[i % len(ids)] for i in cellules}


def cadence(attendues, hz, anomalies):
    """Intervalles GPS de la référence seule, indépendants du transport vers le rover."""
    if hz is not None and (type(hz) is not int or hz not in CADENCES):
        raise ValueError("cadence inconnue")
    if len(attendues) < 2:
        return None, None
    pas = 1000 // hz if hz else None
    manquantes = maximum = 0
    incertaine = False
    for (station, a), (autre, b) in zip(attendues, attendues[1:]):
        dt = (b - a) % SEMAINE
        if station != autre or max(a, b) >= SEMAINE or not 0 < dt < SEMAINE // 2:
            anomalies.add("reference_non_progressive")
            return None, None
        maximum = max(maximum, dt)
        if pas:
            multiples = (dt + pas // 2) // pas
            if multiples < 1 or abs(dt - multiples * pas) > pas / 4:
                incertaine = True
            elif multiples > 1:
                manquantes += multiples - 1
    if incertaine:
        anomalies.add("cadence_incertaine")
    if manquantes:
        anomalies.add("lacune_amont")
    return maximum, manquantes if pas and not incertaine else None


def intervalles(dates, limite_ms, anomalies):
    ecarts = sorted(1000 * (b - a) for a, b in zip(dates, dates[1:]))
    pauses = exces = None
    if limite_ms is not None:
        if not ecarts:
            anomalies.add("intervalle_inconnu")
        else:
            depassements = [v - limite_ms for v in ecarts if v > limite_ms + 1e-6]
            pauses, exces = len(depassements), round(sum(depassements), 3)
            if pauses:
                anomalies.add("pause_reception")
    return dict(trou_max_ms=round(ecarts[-1], 3) if ecarts else None,
                intervalle_p99_ms=round(ecarts[math.ceil(.99 * len(ecarts)) - 1], 3) if ecarts else None,
                pauses=pauses, depassement_ms=exces)


def analyser(octets, reference, instants=None, *, hz=None, limite_ms=None):
    """Une 1074 ou 1077 GPS terminale par époque. Le contrôle porte sur une seule base."""
    qualite, trames = lire(BytesIO(octets))
    mesure = comparer(reference, trames)
    if instants is not None:
        if len(instants) != len(octets) or any(
                not math.isfinite(t) or (i and t < instants[i - 1]) for i, t in enumerate(instants)):
            raise ValueError("horodatage incomplet ou non monotone")
    if limite_ms is not None and (instants is None or not math.isfinite(limite_ms) or limite_ms <= 0):
        raise ValueError("seuil positif et horodatages requis")
    origine = station = dernier = None
    derive = 0
    absents = {2: 0, 8: 0}
    anomalies = set()
    dates = []
    fin = epoques = fins_absentes = 0
    attendues = [(champ(t[3:-3], 12, 12), champ(t[3:-3], 24, 30))
                 for t in reference if champ(t[3:-3], 0, 12) in (1074, 1077)]
    maximum, manque = cadence(attendues, hz, anomalies)
    reelles = Counter()
    for trame in trames:
        fin += len(trame)
        c = trame[3:-3]
        numero = champ(c, 0, 12)
        identifiant = champ(c, 12, 12)
        if station is None:
            station = identifiant
        if identifiant != station:
            anomalies.add("changement_station")
        if numero in (1005, 1006):
            point = position(c)
            if origine is None:
                origine = point
            derive = derive + 1 if math.dist(origine, point) > 0.05 else 0
            if derive >= 3:
                anomalies.add("position_annoncee")
        elif numero in (1074, 1077):
            tow = champ(c, 24, 30)
            if champ(c, 54, 1):
                fins_absentes += 1
                anomalies.add("fin_absente")
            # Une époque livrée en retard reste présente dans la capture, même
            # si elle ne fait plus progresser le temps GPS du rover.
            if tow < SEMAINE:
                reelles[identifiant, tow] += 1
            if tow >= SEMAINE or (dernier is not None and not 0 < (tow - dernier) % SEMAINE < SEMAINE // 2):
                anomalies.add("epoque_non_progressive")
                continue
            dernier = tow
            epoques += 1
            if instants is not None and not qualite["octets_hors_trames"]:
                dates.append(instants[fin - 1])
            presents = signaux(c)
            for ident, bande in ((2, "GPS_L1"), (8, "GPS_L2")):
                absents[ident] = 0 if ident in presents else absents[ident] + 1
                if absents[ident] >= 3:
                    anomalies.add(bande)
        else:
            anomalies.add("hors_profil")
    if qualite["octets_hors_trames"] or any(qualite["references_longueur_incorrecte"].values()):
        anomalies.add("trame_invalide")
    if not epoques:
        anomalies.add("sans_correction")
    if trames != reference:
        anomalies.add("sequence")
    temps = intervalles(dates, limite_ms, anomalies)
    return dict(conforme=not anomalies, alertes=sorted(anomalies), corrections=epoques,
                reference_presente=origine is not None, crc=qualite["candidats_crc_incorrect"],
                perdues=len(set(attendues).difference(reelles)), fins_absentes=fins_absentes,
                distinctes=len(reelles), trou_reference_ms=maximum, manquantes_amont_estimees=manque,
                trames_non_retrouvees=mesure["manquantes_au_rover"],
                doublons=mesure["doublons_excedentaires_au_rover"],
                ajouts=mesure["ajouts_inedits"], inversions=mesure["hors_ordre_fifo"],
                **temps)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("attendu", type=Path)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--hz", type=int, choices=CADENCES, help="cadence attendue dans la référence")
    args = parser.parse_args()
    if (not args.attendu.is_file() or not args.capture.is_file()
            or args.attendu.samefile(args.capture)):
        parser.error("deux fichiers locaux ordinaires distincts sont requis")
    with args.attendu.open("rb") as f:
        qualite, trames = lire(f)
    if not trames or qualite["octets_hors_trames"]:
        parser.error("référence inexploitable")
    with args.capture.open("rb") as f:
        rapport = analyser(f.read(MAX_OCTETS + 1), trames, hz=args.hz)
    print(json.dumps(rapport, ensure_ascii=False))
    return int(not rapport["conforme"])


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError):
        sys.exit("capture illisible ou hors du profil")
