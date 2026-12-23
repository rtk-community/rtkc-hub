# SPDX-License-Identifier: AGPL-3.0-or-later
"""Analyse descriptive de rejeux GNSS appariés, sans publication des positions."""

import argparse
import csv
import json
import math
import re
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path


MODES = ("direct", "NEAR", "VBS")
DISTANCES = ("moins_de_10_km", "10_a_30_km", "plus_de_30_km")
MATERIELS = ("geodesique", "embarque", "mobile", "autre")
BANDES = ("L1", "L2", "L5", "L6", "E1", "E5a", "E5b", "E5", "E6", "B1", "B1C",
          "B1I", "B2", "B2a", "B2b", "B3", "G1", "G2", "G3")
GEOMETRIES = ("ouverte", "partiellement_masquee", "masquee", "mixte")
HEURE_MS = 3_600_000
MIN_TRACES = 6
SEUIL_FIX_M = 0.10  # Erreur d'un FIX comptée à part au-delà (strictement), en H comme en V.
DECIMALE = re.compile(r"[+-]?[0-9]+(\.[0-9]+)?")


class ErreurDonnees(ValueError):
    """Les messages ne doivent contenir aucune valeur importée."""


def exiger(condition, message):
    if not condition:
        raise ErreurDonnees(message)


def objet_unique(paires):
    objet = dict(paires)
    exiger(len(objet) == len(paires), "Champ JSON répété.")
    return objet


def schema(objet, champs):
    exiger(type(objet) is dict and objet.keys() == set(champs.split()),
           "Champs du plan absents ou inattendus.")


def identifiant(valeur):
    exiger(isinstance(valeur, str) and re.fullmatch(r"[a-z0-9_-]{1,96}", valeur),
           "Identifiant invalide.")
    return valeur


def strate(distance):
    exiger(type(distance) in (float, int) and 0 <= distance <= 50_000_000,
           "Distance invalide.")
    return DISTANCES[0 if distance < 10_000 else 1 if distance <= 30_000 else 2]


@dataclass
class Trace:
    plan: dict
    groupe: tuple
    references: list
    rejeux: dict = field(default_factory=dict)

    def indice(self, temps):
        pas = self.plan["pas_ms"]
        exiger(re.fullmatch(r"[0-9]{1,7}", temps) and int(temps) < HEURE_MS
               and int(temps) % pas == 0, "Époque hors grille.")
        return int(temps) // pas


def lire_plan(chemin):
    with chemin.open(encoding="utf-8-sig") as fichier:
        plan = json.load(fichier, object_pairs_hook=objet_unique)
    schema(plan, "traces rejeux")
    exiger(type(plan["traces"]) is list and plan["traces"]
           and type(plan["rejeux"]) is list, "Plan de traces invalide.")
    traces, temoins, observations = {}, set(), set()
    empreintes = "observations_sha256 reglages_sha256"
    for t in plan["traces"]:
        schema(t, "trace temoin reservee temoin_independant distance_m materiel bandes "
                  "geometrie duree_s pas_ms " + empreintes)
        cle = identifiant(t["trace"])
        exiger(cle not in traces, "Trace dupliquée.")
        exiger(t["reservee"] is True and t["temoin_independant"] is True,
               "Trace non réservée ou indépendance du témoin non attestée.")
        temoins.add(identifiant(t["temoin"]))
        for nom in empreintes.split():
            exiger(isinstance(t[nom], str) and re.fullmatch("[0-9a-f]{64}", t[nom]),
                   "Empreinte invalide.")
        exiger(t["observations_sha256"] not in observations, "Observations réutilisées.")
        observations.add(t["observations_sha256"])
        pas = t["pas_ms"]
        exiger(t["duree_s"] == 3600 and type(pas) is int and pas > 0
               and HEURE_MS % pas == 0, "Durée ou pas de temps invalide.")
        bandes = t["bandes"]
        exiger(t["materiel"] in MATERIELS and t["geometrie"] in GEOMETRIES
               and type(bandes) is list and bandes and all(b in BANDES for b in bandes)
               and len(set(bandes)) == len(bandes), "Descripteurs de strate invalides.")
        groupe = (strate(t["distance_m"]), t["materiel"], tuple(sorted(bandes)), t["geometrie"])
        traces[cle] = Trace(t, groupe, [None] * (HEURE_MS // pas))
    for r in plan["rejeux"]:
        schema(r, "trace mode entrees_moteur " + empreintes)
        cle, mode = identifiant(r["trace"]), r["mode"]
        exiger(cle in traces and mode in MODES, "Rejeu inconnu.")
        trace = traces[cle]
        exiger(mode not in trace.rejeux, "Rejeu dupliqué.")
        exiger(all(r[k] == trace.plan[k] for k in empreintes.split()),
               "Observations ou réglages différents de ceux du plan.")
        entrees = r["entrees_moteur"]
        exiger(type(entrees) is list and entrees, "Liste des entrées du moteur manquante.")
        sources = {identifiant(e) for e in entrees}
        exiger(len(sources) == len(entrees), "Entrée du moteur répétée.")
        exiger(temoins.isdisjoint(sources), "Témoin utilisé par le moteur.")
        trace.rejeux[mode] = [None] * len(trace.references)
    return traces


def position(cellules):
    # float() seul accepterait « 1_5 », « 1e3 », « nan » et les espaces autour du nombre.
    exiger(all(DECIMALE.fullmatch(c) for c in cellules), "Position invalide.")
    try:
        point = tuple(map(float, cellules))
    except ValueError:
        raise ErreurDonnees("Position invalide.") from None
    exiger(all(math.isfinite(x) and abs(x) <= 50_000_000 for x in point),
           "Position non finie ou hors limites.")
    return point


def lire_csv(chemin, traces, temoins):
    entete = ("trace,temoin,t_ms,e_m,n_m,u_m" if temoins
              else "trace,mode,t_ms,etat,e_m,n_m,u_m").split(",")
    with chemin.open(encoding="utf-8-sig", newline="") as fichier:
        lignes = csv.reader(fichier, strict=True)
        exiger(next(lignes, None) == entete, "En-tête CSV invalide.")
        for ligne in lignes:
            try:
                exiger(len(ligne) == len(entete), "Nombre de champs incorrect.")
                cle, source, temps = ligne[:3]
                exiger(cle in traces, "Trace inconnue.")
                trace = traces[cle]
                i = trace.indice(temps)
                if temoins:
                    exiger(source == trace.plan["temoin"], "Témoin différent du plan.")
                    serie, valeur = trace.references, position(ligne[-3:])
                else:
                    exiger(source in trace.rejeux, "Rejeu non déclaré.")
                    serie, etat = trace.rejeux[source], ligne[3]
                    exiger(etat in ("FIX", "FLOAT", "AUTRE", "AUCUNE"), "État inconnu.")
                    if etat == "FIX":
                        valeur = position(ligne[-3:])
                    else:
                        exiger(not any(ligne[-3:]), "Position inattendue hors FIX.")
                        valeur = ()
                exiger(serie[i] is None, "Époque dupliquée.")
                serie[i] = valeur
            except ErreurDonnees as erreur:
                nature = "Témoins" if temoins else "Solutions"
                raise ErreurDonnees(f"{nature}, ligne {lignes.line_num}. {erreur}") from None


def distribution(valeurs):
    """Quantiles par interpolation linéaire entre rangs voisins."""
    valeurs.sort()

    def quantile(p):
        if not valeurs:
            return None
        x = (len(valeurs) - 1) * p
        bas = int(x)
        return valeurs[bas] + (x - bas) * (valeurs[math.ceil(x)] - valeurs[bas])

    return {"n": len(valeurs), "p50": quantile(0.50), "p95": quantile(0.95),
            "max": valeurs[-1] if valeurs else None}


class Erreurs:
    """Erreurs d'une composante, avec le compte de celles qui dépassent le seuil.

    Un épisode est une suite d'époques consécutives d'une même trace, toutes retenues et
    toutes au-delà du seuil. Toute autre époque le termine, comme la fin de la trace.
    """

    def __init__(self, seuil):
        self.seuil, self.valeurs = seuil, []
        self.hors_seuil = self.episodes = 0
        self.ouvert = False

    def ajouter(self, valeur):
        self.valeurs.append(valeur)
        if valeur > self.seuil:
            self.hors_seuil += 1
            self.episodes += not self.ouvert
            self.ouvert = True
        else:
            self.ouvert = False

    def couper(self):
        self.ouvert = False

    def bilan(self):
        return {**distribution(self.valeurs), "au_dela_du_seuil": self.hors_seuil,
                "episodes_au_dela_du_seuil": self.episodes}


def statistiques(traces, mode, prevues, seuil):
    trous = fix = pertes = absents = sans_fix = fin_sans_fix = 0
    temps = []
    h, v, h_communs, v_communs = (Erreurs(seuil) for _ in range(4))
    toutes = (h, v, h_communs, v_communs)
    for trace in traces:
        serie = trace.rejeux.get(mode)
        if serie is None:
            absents += 1
            trous += len(trace.references)
            sans_fix += 1
            fin_sans_fix += 1
            continue
        premier, precedent = None, False
        for i, point in enumerate(serie):
            if not point:
                trous += point is None
                pertes += precedent
                precedent = False
                for erreurs in toutes:
                    erreurs.couper()
                continue
            precedent = True
            fix += 1
            if premier is None:
                premier = i * trace.plan["pas_ms"] / 1000
            ref = trace.references[i]
            if ref is None:
                for erreurs in toutes:
                    erreurs.couper()
                continue
            erreur_h = math.hypot(point[0] - ref[0], point[1] - ref[1])
            erreur_v = abs(point[2] - ref[2])
            h.ajouter(erreur_h)
            v.ajouter(erreur_v)
            if len(trace.rejeux) == len(MODES) and all(s[i] for s in trace.rejeux.values()):
                h_communs.ajouter(erreur_h)
                v_communs.ajouter(erreur_v)
            else:
                h_communs.couper()
                v_communs.couper()
        for erreurs in toutes:
            erreurs.couper()
        fin_sans_fix += not precedent
        if premier is None:
            sans_fix += 1
        else:
            temps.append(premier)
    return {
        "rejeux_absents": absents,
        "epoques_manquantes": trous,
        "epoques_fix": fix,
        "taux_fix": fix / prevues if prevues else None,
        "pertes_fix": pertes,
        "echecs_sans_fix": sans_fix,
        "traces_sans_fix_final": fin_sans_fix,
        "temps_premier_fix_s": distribution(temps),
        "fix_sans_temoin": fix - len(h.valeurs),
        "erreurs_fix_m": {"h": h.bilan(), "v": v.bilan()},
        "erreurs_fix_communs_m": {"h": h_communs.bilan(), "v": v_communs.bilan()},
    }


def resumer(traces, seuil):
    prevues = sum(len(t.references) for t in traces)
    triples = [t for t in traces if len(t.rejeux) == len(MODES)]
    appariees = completes = 0
    for t in triples:
        effectif = sum(None not in points for points in zip(t.references, *t.rejeux.values()))
        appariees += effectif
        completes += effectif == len(t.references)
    return {
        "traces_prevues": len(traces),
        "traces_avec_trois_rejeux": len(triples),
        "traces_completes": completes,
        "epoques_prevues_par_mode": prevues,
        "epoques_appariees_avec_temoin": appariees,
        "epoques_sans_temoin": sum(t.references.count(None) for t in traces),
        "modes": {mode: statistiques(traces, mode, prevues, seuil) for mode in MODES},
    }


def analyser(dossier, seuil=SEUIL_FIX_M):
    exiger(type(seuil) in (float, int) and math.isfinite(seuil) and 0 <= seuil <= 50_000_000,
           "Seuil invalide.")
    traces = lire_plan(dossier / "plan.json")
    lire_csv(dossier / "temoins.csv", traces, True)
    lire_csv(dossier / "solutions.csv", traces, False)
    distances, groupes = defaultdict(list), defaultdict(list)
    for trace in traces.values():
        distances[trace.groupe[0]].append(trace)
        groupes[trace.groupe].append(trace)
    strates = {}
    for distance in DISTANCES:
        bilan = resumer(distances[distance], seuil)
        bilan["traces_completes_manquantes"] = max(0, MIN_TRACES - bilan["traces_completes"])
        bilan["minimum_atteint"] = bilan["traces_completes"] >= MIN_TRACES
        strates[distance] = bilan
    return {
        "seuil_fix_m": seuil,
        "minimum_par_distance": MIN_TRACES,
        "minimum_atteint_partout": all(s["minimum_atteint"] for s in strates.values()),
        "toutes_traces_completes": all(s["traces_prevues"] == s["traces_completes"]
                                      for s in strates.values()),
        "par_distance": strates,
        "par_configuration": [
            {"distance": d, "materiel": m, "bandes": b, "geometrie": g,
             **resumer(groupes[(d, m, b, g)], seuil)}
            for d, m, b, g in sorted(groupes)
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dossier", type=Path, help="Dossier du plan et des deux CSV")
    parser.add_argument("--seuil-fix-m", type=float, default=SEUIL_FIX_M, metavar="METRES",
                        help="Erreur d'un FIX, horizontale ou verticale, comptée à part "
                             "au-delà de cette valeur (défaut : %(default)s m)")
    args = parser.parse_args()
    try:
        rapport = analyser(args.dossier, args.seuil_fix_m)
    except ErreurDonnees as erreur:
        print(f"Analyse refusée. {erreur}", file=sys.stderr)
        return 2
    except (OSError, ValueError, csv.Error, RecursionError):
        print("Analyse refusée. Vérifier les fichiers, leur encodage et leur syntaxe.",
              file=sys.stderr)
        return 2
    print(json.dumps(rapport, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
