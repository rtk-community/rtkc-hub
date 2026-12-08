#!/bin/bash
# Banc d'équivalence : oracle Rust (fabrique --etat) contre mnet-etat.
# Réseau simulé de petite taille (triangle de 10 km, rover au centre),
# pas de 30 s, durée 1 h (les deux nombres du brief, et les défauts de
# « gnss-sim network »). Départ simulé : 2026-10-31 10:00 UTC.
# Une durée de 30 s ne laisse aucune ligne d'état (arcs trop courts).
# Tant que le C n'écrit pas l'état, ce script échoue : c'est normal à l'étape 8-A.
set -eu

racine="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$racine"

export CARGO_BUILD_JOBS="${CARGO_BUILD_JOBS:-4}"

make -C c/rtkc-net -j4
mnet="$racine/c/rtkc-net/mnet-etat"

travail="$(mktemp -d "${TMPDIR:-/tmp}/mnet-compare.XXXXXX")"
trap 'rm -rf "$travail"' EXIT

echec=0

comparer() {
    python3 - "$1" "$2" <<'PY'
import sys

oracle, candidat = sys.argv[1], sys.argv[2]
tol = 0.001  # 1 mm, critère du brief pour les réels

def lignes(chemin):
    with open(chemin, encoding="utf-8") as f:
        return [l.rstrip("\n") for l in f if l.strip()]

def champs(ligne):
    temps, reste = ligne.split(",", 1)
    base, sat, iono, nondisp, si, sn, ferme, wl, n1 = reste.split(",")
    return {
        "temps": temps,
        "base": base,
        "sat": sat,
        "iono": float(iono),
        "nondisp": float(nondisp),
        "si": float(si),
        "sn": float(sn),
        "ferme": int(ferme),
        "wl": int(wl),
        "n1": int(n1),
    }

gauche = { (c["temps"], c["base"], c["sat"]): c for c in map(champs, lignes(oracle)) }
droite = { (c["temps"], c["base"], c["sat"]): c for c in map(champs, lignes(candidat)) }
bases_c = {k[1] for k in droite}
# Étape 8-B : une seule liaison. On compare les bases que le C a écrites.
og = {k: v for k, v in gauche.items() if k[1] in bases_c}
manque = [k for k in og if k not in droite]
trop = [k for k in droite if k not in og]
communs = [k for k in og if k in droite]
wl_ok = n1_ok = 0
diono = dnondisp = dsi = dsn = 0.0
ferme_diff = 0
exemples = 0
for k in communs:
    a, b = og[k], droite[k]
    if a["wl"] == b["wl"]:
        wl_ok += 1
    elif exemples < 5:
        print(f"wl {k} oracle {a['wl']} C {b['wl']}", file=sys.stderr)
        exemples += 1
    if a["n1"] == b["n1"]:
        n1_ok += 1
    elif exemples < 5:
        print(f"n1 {k} oracle {a['n1']} C {b['n1']}", file=sys.stderr)
        exemples += 1
    diono = max(diono, abs(a["iono"] - b["iono"]))
    dnondisp = max(dnondisp, abs(a["nondisp"] - b["nondisp"]))
    dsi = max(dsi, abs(a["si"] - b["si"]))
    dsn = max(dsn, abs(a["sn"] - b["sn"]))
    if a["ferme"] != b["ferme"]:
        ferme_diff += 1
print(
    f"liaison {sorted(bases_c)} : communs {len(communs)}, "
    f"wl égaux {wl_ok}, n1 égaux {n1_ok}, "
    f"écart max iono {diono:.4f} m, nondisp {dnondisp:.4f} m, "
    f"sigma {dsi:.4f}/{dsn:.4f} m, "
    f"lignes seulement oracle {len(manque)}, seulement C {len(trop)}, "
    f"ferme différent {ferme_diff}"
)
ok = (
    len(communs) > 0
    and not manque
    and not trop
    and wl_ok == len(communs)
    and n1_ok == len(communs)
    and diono <= tol
    and dnondisp <= tol
    and dsi <= tol
    and dsn <= tol
)
sys.exit(0 if ok else 1)
PY
}

un_cas() {
    local nom="$1"
    local duree="$2"
    local pas="$3"
    local dossier="$travail/$nom"
    local oracle="$dossier/oracle.csv"
    local candidat="$dossier/c.csv"

    echo "== cas $nom : ${duree} s, pas ${pas} s, triangle 10 km =="
    # Le paquet du binaire gnss-sim est rtkc-hub (pas un paquet gnss-sim).
    cargo run --locked -p rtkc-hub --bin gnss-sim -- network \
        "$dossier" "$duree" "$pas" 1 \
        net=triangle:10 rover=ROV1:0,0
    cargo run --locked -p gnss-vrs --bin gnss-vrs -- repetition fabrique \
        --simule "$dossier" \
        --cible ROV1 \
        --etat "$oracle" \
        --maitre B001 \
        --bases B001,B002,B003 \
        --debut-h 10 \
        --heures 1
    if [ ! -s "$oracle" ]; then
        echo "oracle vide pour $nom : le réseau ou la fenêtre ne convient pas." >&2
        exit 2
    fi
    set +e
    "$mnet" \
        --simule "$dossier" \
        --etat "$candidat" \
        --maitre B001 \
        --bases B001,B002,B003 \
        --debut-h 10 \
        --heures 1
    code=$?
    set -e
    if [ "$code" -eq 0 ]; then
        if ! comparer "$oracle" "$candidat"; then
            echo "écart sur le cas $nom." >&2
            echec=1
        fi
    else
        echo "mnet-etat n'a pas écrit l'état (cas $nom, code $code). Échec du banc, normal tant que le cœur n'est pas porté." >&2
        echec=1
    fi
}

un_cas "1h" 3600 30

if [ "$echec" -ne 0 ]; then
    echo "compare.sh : les CSV ne sont pas équivalents." >&2
    exit 1
fi
echo "compare.sh : le CSV C est équivalent à l'oracle."
