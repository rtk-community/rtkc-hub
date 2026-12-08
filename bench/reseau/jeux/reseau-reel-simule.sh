#!/usr/bin/env bash
# Répétition hors ligne du passage du cœur réseau sur les données réelles du jeu 4 (chantier C-4,
# étape 3) : `gnss-sim network` fabrique les dix stations du jeu 4 à leurs positions APPROCHÉES,
# rangées comme le fait `bench/mrtklib/jeux/lignes-de-base.sh preparer` (donnees/<jour>/<STATION>.rnx,
# brdc.rnx, preparation.json), puis `coeur.py reel` y passe exactement comme sur les vrais fichiers.
# Aucun téléchargement. Il prouve la mécanique du banc (lecture du dossier, sessions, tableaux),
# pas la performance : seules les données réelles la jugent.
#
#   bench/reseau/jeux/reseau-reel-simule.sh [dossier]
#
# Réussite : les deux triangles du réseau (Toulouse ; Marseille, Aix, Calern) sont contrôlés et
# ferment, à chaque étage. Variables : GNSS_SIM (défaut gnss-sim), GNSS_NET (gnss-net).
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
GNSS_SIM="${GNSS_SIM:-gnss-sim}"
work="${1:-${WORK:-$PWD/resultats/reseau-reel-simule}}"
jour="2026-304"   # le simulateur part du 31/10/2026 à 10 h UTC
src="$work/source"
rm -rf "$work"
mkdir -p "$src" "$work/donnees/$jour"

# Positions approchées (degrés, mètres), données de mémoire : pour cet essai seulement.
"$GNSS_SIM" network "$src" 14400 30 4 lat=44.7 lon=3.0 h=200 \
  base=TLSE@43.5607,1.4809,207 base=TLSG@43.5497,1.4850,200 base=TLMF@43.5746,1.3751,158 \
  base=MARS@43.2788,5.3538,62 base=AXPV@43.4912,5.3333,230 base=GRAS@43.7547,6.9206,1319 \
  base=LROC@46.1589,-1.2193,58 base=CHIZ@46.1335,-0.4077,113 \
  base=BRMF@45.7261,4.9386,250 base=PUYV@45.0435,3.8789,710

python3 - "$src" "$work" "$jour" <<'PY'
import csv, json, pathlib, shutil, sys
src, work, jour = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), sys.argv[3]
donnees = work / "donnees" / jour
stations = {}
with open(src / "coordonnees.csv", encoding="utf-8") as f:
    for ligne in csv.DictReader(f):
        nom = ligne["station"] + "00FRA"
        shutil.copy(src / (ligne["station"] + ".obs"), donnees / (nom + ".rnx"))
        stations[nom] = {"obs": str(donnees / (nom + ".rnx")), "problemes": [],
                         "publiee": {"xyz": [float(ligne[k]) for k in "xyz"], "source": "simulateur"}}
shutil.copy(src / "brdc.nav", donnees / "brdc.rnx")
prep = {"atx": {"fichier": None, "source": None},
        "jours": {jour: {"nav": str(donnees / "brdc.rnx"), "stations": stations, "paires": []}}}
(work / "preparation.json").write_text(json.dumps(prep, indent=1), encoding="utf-8")
PY

python3 "$here/coeur.py" reel --work "$work" --jour "$jour" --session-h 2 > /dev/null
cat "$work/reseau/resultat.md"

python3 - "$work/reseau/resultat.json" <<'PY'
import json, sys
r = json.load(open(sys.argv[1], encoding="utf-8"))["resume"]
triangles = {"-".join(t["stations"]): t for t in r["triangles"]}
attendus = ["TLSE-TLSG-TLMF", "MARS-AXPV-GRAS"]
ok = True
for nom in attendus:
    t = next((t for k, t in triangles.items() if sorted(k.split("-")) == sorted(nom.split("-"))), None)
    if not t or not t["large_controles"] or not t["etroite_controles"]:
        print("triangle %s : non contrôlé" % nom); ok = False
    elif t["large_non_fermes"] or t["etroite_non_fermes"]:
        print("triangle %s : fermetures non nulles" % nom); ok = False
print("répétition simulée : %s" % ("réussie" if ok else "ÉCHEC"))
sys.exit(0 if ok else 1)
PY
