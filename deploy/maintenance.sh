# Maintenance déclarée du hub, lue par le banc d'endurance (deploy/endurance/collect.py).
# À sourcer (`. deploy/maintenance.sh`) par les scripts qui arrêtent ou remplacent les services :
# deploy/update.sh, deploy/postgres/monter-postgresql.sh.
#
#   maintenance_debut "motif"   écrit en-cours.json (début, motif, numéro du processus)
#   maintenance_fin CODE        ajoute la ligne fermée à journal.jsonl, retire en-cours.json
#
# Dossier : RTKC_MAINTENANCE_DIR (défaut /var/lib/rtkc/maintenance). Le motif est un
# texte fixe du script appelant, jamais une saisie. Une déclaration impossible (dossier non
# inscriptible, lancement sans root) ne fait jamais échouer le script appelant : elle est signalée
# et la maintenance comptera comme un défaut logiciel. Si le script est tué sans passer par sa
# sortie, le relevé du banc voit le processus disparu et referme la maintenance lui-même.

MAINTENANCE_DIR="${RTKC_MAINTENANCE_DIR:-/var/lib/rtkc/maintenance}"
MAINTENANCE_DEBUT=""
MAINTENANCE_MOTIF=""

maintenance_heure() { date -u +%Y-%m-%dT%H:%M:%SZ; }

maintenance_debut() {
  local motif=$1 debut
  debut=$(maintenance_heure)
  if ! { mkdir -p -m 0755 "$MAINTENANCE_DIR" 2>/dev/null \
      && printf '{"debut_utc": "%s", "motif": "%s", "pid": %d}\n' "$debut" "$motif" "$$" \
         > "$MAINTENANCE_DIR/en-cours.json.tmp" 2>/dev/null \
      && mv -f "$MAINTENANCE_DIR/en-cours.json.tmp" "$MAINTENANCE_DIR/en-cours.json" 2>/dev/null; }; then
    echo "!! maintenance non déclarée ($MAINTENANCE_DIR) : le banc d'endurance la comptera comme un défaut" >&2
    return 0
  fi
  MAINTENANCE_DEBUT=$debut
  MAINTENANCE_MOTIF=$motif
}

maintenance_fin() {
  local code=${1:-0}
  [ -n "$MAINTENANCE_DEBUT" ] || return 0
  printf '{"debut_utc": "%s", "fin_utc": "%s", "motif": "%s", "code": %d}\n' \
    "$MAINTENANCE_DEBUT" "$(maintenance_heure)" "$MAINTENANCE_MOTIF" "$code" \
    >> "$MAINTENANCE_DIR/journal.jsonl" 2>/dev/null \
    || echo "!! fin de maintenance non notée ($MAINTENANCE_DIR)" >&2
  rm -f "$MAINTENANCE_DIR/en-cours.json" 2>/dev/null || true
  MAINTENANCE_DEBUT=""
  return 0
}
