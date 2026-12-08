#!/usr/bin/env python3
"""Bilan de la veille à seuils adaptatifs rejouée hors ligne sur des séries (« vp_banc jouer --deplacements »).

  python3 reel/adapt-bilan.py [--banc BINAIRE] [--reseau | --hauteur] [--reglage nom=valeur]… [--calme DOSSIER]… [--pannes DOSSIER LISTE]…

--calme DOSSIER : séries sans panne (*.csv) : fausses alertes, ramenées à un taux par base et par jour.
--pannes DOSSIER LISTE : séries avec panne (NUMÉRO-GENRE.csv, journal à côté) et la liste de reel/pannes-tirees.py :
  par genre, la part des pannes vues, le délai et le déplacement cumulé au signalement (médiane, 90 %), et les
  signalements d'une autre base ou d'avant la panne (fausses alertes).
--reseau : le détecteur lit le déplacement du réseau à troposphère commune (ambiguïtés fixées) au lieu de celui de
  la veille des liaisons ; --hauteur : sa hauteur seule.
"""
import glob, math, os, re, subprocess, sys

VITESSE = {"derive-plan": 0.02, "derive-haut": 0.02, "derive-haut-lente": 0.01}


def rejouer(banc, serie, hauteur, reglages):
    cmd = [banc, "adapt", serie] + (["--hauteur"] if hauteur == "hauteur" else (["--reseau"] if hauteur == "reseau" else []))
    for r in reglages:
        cmd += ["--reglage-adapt", r]
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines()
    ev, bilan = [], None
    for l in out:
        c = l.split(",")
        if c[0] == "signalee":
            ev.append((float(c[1]), int(c[2]), c[3]))
        elif c[0] == "bilan":
            bilan = (float(c[2]), int(c[3]))
    return ev, bilan


def rang_de(journal, nom):
    """Rang d'une base dans la scène, d'après l'en-tête du journal."""
    k = 0
    for l in open(journal, encoding="utf-8", errors="replace"):
        m = re.match(r"\s+base\s+(\S+) :", l)
        if m:
            if m.group(1) == nom:
                return k
            k += 1
        elif k > 0:
            break
    return None


def centile(x, p):
    if not x:
        return float("nan")
    x = sorted(x)
    return x[min(len(x) - 1, int(math.ceil(p * len(x))) - 1)]


def main():
    a = sys.argv[1:]
    banc, hauteur, reglages, calmes, pannes = "build/gcc-14/vp_banc", False, [], [], []
    i = 0
    while i < len(a):
        if a[i] == "--banc":
            banc = a[i + 1]
            i += 2
        elif a[i] in ("--hauteur", "--reseau"):
            hauteur = a[i][2:]
            i += 1
        elif a[i] == "--reglage":
            reglages.append(a[i + 1])
            i += 2
        elif a[i] == "--calme":
            calmes.append(a[i + 1])
            i += 2
        elif a[i] == "--pannes":
            pannes.append((a[i + 1], a[i + 2]))
            i += 3
        else:
            print(__doc__)
            return 2
    for d in calmes:
        heures, alertes, n = 0.0, 0, 0
        par_cause = {}
        for f in sorted(glob.glob(os.path.join(d, "*.csv"))):
            ev, bilan = rejouer(banc, f, hauteur, reglages)
            if not bilan:
                continue
            n += 1
            heures += bilan[0]
            alertes += bilan[1]
            for _, _, cause in ev:
                par_cause[cause] = par_cause.get(cause, 0) + 1
        jours = heures / 24.0
        # Borne haute à 95 % d'un taux de Poisson : 3,0 / durée si aucune alerte, sinon approximation de Wilson-Hilferty.
        haut = 3.0 if alertes == 0 else (alertes + 1) * (1 - 1 / (9 * (alertes + 1)) + 1.645 / (3 * math.sqrt(alertes + 1))) ** 3
        print("calme %s : %d séries, %.1f jours-base jugés, %d fausses alertes %s ; %.3f par base et par jour (borne haute à 95 %% : %.3f)" % (
            d, n, jours, alertes, par_cause if par_cause else "", alertes / jours if jours else float("nan"), haut / jours if jours else float("nan")))
    for d, liste in pannes:
        par_genre = {}
        for l in open(liste, encoding="utf-8"):
            c = l.split()
            if len(c) < 10:
                continue
            num, genre, base, instant = c[0], c[1], c[7], float(c[8])
            f = os.path.join(d, "%s-%s" % (num, genre))
            if not os.path.exists(f + ".csv"):
                continue
            rang = rang_de(f + ".journal", base)
            ev, _ = rejouer(banc, f + ".csv", hauteur, reglages)
            g = par_genre.setdefault(genre, {"n": 0, "vues": [], "fausses": 0})
            g["n"] += 1
            vue = None
            for t, b, _ in ev:
                if b == rang and t >= instant:
                    if vue is None:
                        vue = t - instant
                else:
                    g["fausses"] += 1
            if vue is not None:
                g["vues"].append(vue)
        for genre, g in sorted(par_genre.items()):
            v = g["vues"]
            ligne = "pannes %s, %s : %d jouées, %d vues (%.0f %%)" % (d, genre, g["n"], len(v), 100.0 * len(v) / g["n"] if g["n"] else 0.0)
            if v:
                ligne += " ; délai médian %.0f s, 90 %% en %.0f s, 95 %% en %.0f s" % (centile(v, 0.5), centile(v, 0.9), centile(v, 0.95))
                if genre in VITESSE:
                    k = VITESSE[genre] / 3600.0
                    ligne += " ; cumul au signalement : médiane %.1f cm, 90 %% sous %.1f cm" % (100 * k * centile(v, 0.5), 100 * k * centile(v, 0.9))
                    # Critères : avant 4 cm (plan) ou 5 cm (hauteur) cumulés, sur toutes les pannes jouées (une panne non vue compte).
                    for borne in (0.04, 0.05):
                        ok = sum(1 for x in v if k * x <= borne)
                        ligne += " ; avant %.0f cm : %.0f %%" % (100 * borne, 100.0 * ok / g["n"])
                else:
                    ok = sum(1 for x in v if x <= 60.0)
                    ligne += " ; en moins de 60 s : %.0f %%" % (100.0 * ok / g["n"])
            ligne += " ; autres signalements : %d" % g["fausses"]
            print(ligne)
    return 0


if __name__ == "__main__":
    sys.exit(main())
