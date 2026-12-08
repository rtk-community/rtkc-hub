#!/usr/bin/env bash
# Essai hors ligne du jeu 4 : la même chaîne que jeux/lignes-de-base.sh, sur une paire SIMULÉE
# (gnss-sim : deux stations à ≈ 8,7 km, mêmes satellites, antennes à 1,5 m et 0,8 m) et les deux
# vrais moteurs. Aucun téléchargement. Il prouve la mécanique du banc (hauteurs d'antenne, position
# de la base, fenêtres de temps, tableaux), pas la performance du moteur : le simulateur partage
# ses conventions.
#
#   bench/mrtklib/jeux/lignes-de-base-simule.sh [dossier] [files|network]
#
# Second argument (ou PAIRE_SIM) : d'où vient la paire. « files » (défaut) : deux appels de
# `gnss-sim files`, chaque station sous sa propre atmosphère. « network » : un appel de
# `gnss-sim network` (chantier C-4, étape 2), les deux mêmes stations sous une atmosphère commune
# qui varie avec le lieu (ionosphère en pente, humidité selon la hauteur) ; voir bench/reseau.
#
# Réussite : les deux moteurs retrouvent le repère du rover (biais < 3 cm en plan, < 5 cm en
# hauteur ; MRTKLIB jugé en GPS + Galileo seulement) ; gnss-engine fixe plus de la moitié des
# époques sans aucune fausse fixation, en GPS seul, Galileo seul et les deux, statique et
# cinématique, et sa première fixation en GPS + Galileo vient dans les 2,5 premières minutes.
# Le simulateur est reproductible : les mêmes fichiers, donc le même verdict, à chaque lancement.
# Variables : GNSS_SIM (défaut gnss-sim), GNSS_PPP, MRTK, MRTKLIB_SRC.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
GNSS_SIM="${GNSS_SIM:-gnss-sim}"
work="${1:-${WORK:-$PWD/resultats/lignes-de-base-simule}}"
paire="${2:-${PAIRE_SIM:-files}}"
src="$work/source"
rm -rf "$work"
mkdir -p "$src"

# Même graine (1) : mêmes satellites ; récepteurs différents. 2 h à 30 s, le 31/10/2026.
case "$paire" in
  files)
    "$GNSS_SIM" files "$src/SIMA" 7200 30 1 lat=43.5607 lon=1.4809 h=207 rcv_seed=1 marker=SIMA arp_h=1.5
    "$GNSS_SIM" files "$src/SIMB" 7200 30 1 lat=43.5746 lon=1.3751 h=158 rcv_seed=2 marker=SIMB arp_h=0.8
    obs='{station}/sim.obs'; nav='SIMA/sim.nav' ;;
  network)
    # Le réseau écrit lui-même coordonnees.csv (repères vrais) à côté des RINEX.
    "$GNSS_SIM" network "$src" 7200 30 1 lat=43.5677 lon=1.4280 h=180 \
      base=SIMA@43.5607,1.4809,207:arp_h=1.5 base=SIMB@43.5746,1.3751,158:arp_h=0.8
    obs='{station}.obs'; nav='brdc.nav' ;;
  *)
    echo "usage : $0 [dossier] [files|network]" >&2; exit 2 ;;
esac

# Catalogue d'une paire, adresses locales ; les « coordonnées publiées » sont la vérité du simulateur.
python3 - "$src" "$obs" "$nav" <<'PY'
import json, pathlib, sys
src = pathlib.Path(sys.argv[1]).resolve()
url = src.as_uri()
if not (src / "coordonnees.csv").exists():
    with open(src / "coordonnees.csv", "w", encoding="utf-8") as f:
        f.write("station,x,y,z\n")
        for sta in ("SIMA", "SIMB"):
            f.write("%s,%.4f,%.4f,%.4f\n" % ((sta,) + tuple(json.load(open(src / sta / "truth.json"))["ecef"])))
catalogue = {
    "jours": ["2026-304"],
    "paires": [{"base": "SIMA", "rover": "SIMB", "classe_km": 10, "km_approx": 8.7}],
    "sources": {"obs": [url + "/" + sys.argv[2]], "nav": [url + "/" + sys.argv[3]],
                "atx": [url + "/absent.atx"], "snx": [url + "/absent.snx"]},
}
json.dump(catalogue, open(src / "catalogue.json", "w", encoding="utf-8"), indent=2)
PY

python3 "$here/lignes_de_base.py" tout --catalogue "$src/catalogue.json" --work "$work" \
  --coordonnees "$src/coordonnees.csv" --session-h 1 --systemes "G E G,E" > "$work/journal.txt" 2>&1 \
  || { tail -20 "$work/journal.txt" >&2; echo "le banc s'est arrêté sur une erreur" >&2; exit 1; }
cat "$work/resultat.md"

python3 - "$work/resultat.json" <<'PY'
import json, sys
res = json.load(open(sys.argv[1], encoding="utf-8"))
defauts = []
if not res["resultats"]:
    defauts.append("aucun résultat")
for l in res["resultats"]:
    if abs(l["km"] - 8.686) > 0.01:
        defauts.append("distance %.3f km au lieu de 8,686" % l["km"])
    cas = "%s, %s" % (l["mode"], l["systemes"])
    # MRTKLIB perd des sessions en une seule constellation sur la constellation maigre du
    # simulateur : il n'est jugé qu'en GPS + Galileo.
    for moteur in ("gnss_engine", "mrtklib") if l["systemes"] == "G,E" else ("gnss_engine",):
        s = l[moteur]
        ou = "%s, %s" % (moteur, cas)
        if not s["fixees"]:
            defauts.append("%s : aucune époque fixée" % ou)
        elif s["biais_plan_m"] > 0.03 or abs(s["biais_haut_m"]) > 0.05:
            defauts.append("%s : biais %.3f m en plan, %.3f m en hauteur" % (ou, s["biais_plan_m"], s["biais_haut_m"]))
    g = l["gnss_engine"]
    if (g["taux_fixation"] or 0) < 0.5 or g["fausses_fixations"]:
        defauts.append("gnss_engine, %s : fixation %.0f %%, %d fausses" % (
            cas, 100 * (g["taux_fixation"] or 0), g["fausses_fixations"]))
    if l["systemes"] == "G,E" and (g["premiere_fixation_mediane_s"] is None or g["premiere_fixation_mediane_s"] > 150):
        defauts.append("gnss_engine, %s : première fixation médiane à %s s (plus de 150 s)" % (
            cas, g["premiere_fixation_mediane_s"]))
for d in defauts:
    print("ÉCHEC : " + d, file=sys.stderr)
print("essai simulé : %s" % ("échec" if defauts else "réussi"))
sys.exit(1 if defauts else 0)
PY
