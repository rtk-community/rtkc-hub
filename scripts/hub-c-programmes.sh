# shellcheck shell=bash
# Programmes du hub C sous les noms des programmes Rust (comme dans l'image livrée), pour les
# scripts d'essai locaux (sortie du Rust du hub, étape 6 : docs/hub-c/sortie-du-rust.md).
#
#   . scripts/hub-c-programmes.sh
#   hub_c_programmes <dossier> <journal de construction>
#
# Construit le hub C (`make -C c/rtkc-hub all`, sauf HUB_C_SANS_CONSTRUCTION=1), pose dans
# <dossier> un lien par programme (backoffice → mh-backoffice, gnss-sim → mh-gnss-sim…) et exporte
# les chemins des données lues à l'exécution (migrations, interface, charte, manuel, mh-poller).
# Rend 1 si la construction échoue (fin du journal sur la sortie d'erreur).
HUB_C_RACINE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HUB_C_NOMS="backoffice:mh-backoffice gnss-qc:mh-qc gnss-transform:mh-transform gnss-ppp:mh-ppp
gnss-ssr:mh-ssr gnss-sim:mh-gnss-sim hubctl:mh-hubctl hub-host:mh-host rtkc-mcp:mh-mcp"

hub_c_programmes() {
  local d=$1 j=$2 p donnees c="$HUB_C_RACINE/c/rtkc-hub"
  if [ "${HUB_C_SANS_CONSTRUCTION:-0}" != 1 ]; then
    make -s -C "$c" -j"$(nproc)" all > "$j" 2>&1 || { tail -n 5 "$j" >&2; return 1; }
  fi
  mkdir -p "$d"
  for p in $HUB_C_NOMS; do
    [ -x "$c/build/${p#*:}" ] || { echo "$c/build/${p#*:} absent" >&2; return 1; }
    ln -sfn "$c/build/${p#*:}" "$d/${p%%:*}"
  done
  donnees="$c"; [ -d "$donnees/migrations" ] || donnees="$HUB_C_RACINE/crates/hub"
  export MH_MIGRATIONS_DIR="$donnees/migrations" MH_STATIC_DIR="$donnees/static" \
    MH_CHARTE_CSS="$HUB_C_RACINE/crates/charte/charte.css" MH_MANUEL_DIR="$HUB_C_RACINE/docs/manuel" \
    MH_POLLER="$c/build/mh-poller" MH_LOG="${MH_LOG:-${RUST_LOG:-info}}"
}
