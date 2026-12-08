#!/usr/bin/env bash
# Banc des commandes de gnss-vrs (lot 3b) : chaque cas est lancé avec l'exécutable Rust du crate
# (gnss-vrs-ref, même source que crates/gnss-vrs/src/bin/gnss-vrs.rs) et avec l'exécutable C
# (build/gnss-vrs), sur les jeux simulés de gv-jeux. Sont comparés octet pour octet : la sortie
# standard, la sortie d'erreur, le code de sortie et chaque fichier écrit.
#
#   comparer.sh REF C JEUX CAS [PREFIXE_C…]
#
# CAS : une ligne par cas, « nom | fichiers écrits (virgules) | arguments » ; @J est remplacé
# par le dossier des jeux. Chaque exécutable tourne dans son propre dossier de sortie (les
# chemins relatifs des fichiers écrits sont donc les mêmes). PREFIXE_C (par exemple valgrind) :
# commande devant l'exécutable C.
set -u
# Seules différences tolérées (mesures du temps et de la machine, pas des résultats) : durées de
# calcul (« calcul 0.77 ms par époque », « cœur 1.234 ms par époque »), mémoire maximale du
# processus, et date d'écriture d'un RINEX (ligne « PGM / RUN BY / DATE »). Les deux côtés passent
# par le même filtre ; tout le reste est comparé octet pour octet.
normaliser() {
  LC_ALL=C sed -E -e 's/[0-9]+\.[0-9]+ ms par époque/… ms par époque/g' \
    -e 's/mémoire maximale [0-9.]+ Mo/mémoire maximale … Mo/' \
    -e 's/^(.{40}).{20}(PGM \/ RUN BY \/ DATE *)$/\1(date)              \2/' "$1"
}
REF=$(readlink -f "$1"); CBIN=$(readlink -f "$2"); JEUX=$(readlink -f "$3"); CAS=$4; shift 4
PREFIXE=("$@")
TRAVAIL=$(dirname "$CBIN")/banc-commandes
rm -rf "$TRAVAIL"; mkdir -p "$TRAVAIL"
n=0; ecarts=0
while IFS= read -r ligne || [ -n "$ligne" ]; do
  case "$ligne" in ''|'#'*) continue;; esac
  nom=$(echo "${ligne%%|*}" | xargs)
  reste=${ligne#*|}
  fichiers=$(echo "${reste%%|*}" | xargs)
  args=${reste#*|}
  args=${args//@J/$JEUX}
  read -r -a tab <<< "$args"
  for cote in ref c; do
    d="$TRAVAIL/$nom/$cote"; mkdir -p "$d"
    if [ $cote = ref ]; then
      (cd "$d" && "$REF" "${tab[@]}" > stdout 2> stderr; echo $? > code)
    else
      (cd "$d" && "${PREFIXE[@]}" "$CBIN" "${tab[@]}" > stdout 2> stderr; echo $? > code)
    fi
  done
  bon=1
  for f in stdout stderr code ${fichiers//,/ }; do
    a="$TRAVAIL/$nom/ref/$f"; b="$TRAVAIL/$nom/c/$f"
    if [ -e "$a" ] || [ -e "$b" ]; then
      if ! cmp -s "$a" "$b" && ! cmp -s <(normaliser "$a") <(normaliser "$b"); then
        bon=0; echo "ÉCART $nom : $f"; diff <(head -c 4000 "$a") <(head -c 4000 "$b") | head -20
      fi
    fi
  done
  n=$((n+1)); [ $bon = 1 ] || ecarts=$((ecarts+1))
done < "$CAS"
echo "banc des commandes : $n cas comparés, $ecarts écarts"
[ $ecarts = 0 ] && [ $n -gt 0 ]
