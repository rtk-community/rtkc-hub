# Unités systemd de l'hôte du hub sous leur nom rtkc (renommage rtkc, docs/renommage-rtkc.md).
# À sourcer (`. deploy/host/unites.sh`) par deploy/install.sh et deploy/update.sh.
#
#   rtkc_poser_unite NOUVEAU < texte
#
# Écrit l'unité NOUVEAU (rtkc-…). L'unité du même rôle d'avant le renommage, ANCIEN (même nom,
# préfixe RTKC_ANCIEN_PREFIXE), si elle est un fichier ordinaire (pas le lien posé par un alias),
# est d'abord désactivée, arrêtée et retirée : sinon deux minuteurs feraient le même travail (et,
# dans le dépôt, l'alias ne pourrait pas être posé).
# Le texte peut porter « Alias=ANCIEN » dans [Install] (dépôt : « systemctl status ANCIEN » et
# « journalctl -u ANCIEN » restent valables). Une ligne « Alias=NOUVEAU » (copie publiée, où la marque
# a renommé l'alias) est retirée : une unité n'est jamais son propre alias.
# Le script appelant active ensuite les nouvelles unités.
# RTKC_UNITES_DIR : dossier des unités (défaut /etc/systemd/system ; essais).
#
# Ancien préfixe : nom protégé de la marque (tools/marque/proteges.tsv), gardé tel quel dans la
# copie publiée. Sans lui, la marque rendait l'ancien nom égal au nouveau, et la copie installée
# sur une machine de l'ancien hub laissait ses unités actives (défaut vu en service le 20/12/2026).
# Les anciens noms se construisent avec cette variable, jamais écrits en entier.
RTKC_ANCIEN_PREFIXE=millipede

# Le chemin réveille seulement la partie sauvegarde, sans lancer apt ni git.
rtkc_unites_sauvegarde() {
  local ext
  for ext in service path; do
    sed "s|/opt/rtkc-hub|$1|g" "deploy/host/rtkc-hub-sauvegarde.$ext" \
      | rtkc_poser_unite "rtkc-hub-sauvegarde.$ext"
  done
}

# Ancien nom d'une unité rtkc-… (rtkc-hub-host.timer → <ancien préfixe>-hub-host.timer).
rtkc_ancien_nom() {
  printf '%s-%s\n' "$RTKC_ANCIEN_PREFIXE" "${1#rtkc-}"
}

rtkc_poser_unite() {
  local nouveau=$1 ancien d=${RTKC_UNITES_DIR:-/etc/systemd/system}
  ancien=$(rtkc_ancien_nom "$nouveau")
  if [ "$ancien" != "$nouveau" ] && [ -f "$d/$ancien" ] && [ ! -L "$d/$ancien" ]; then
    systemctl disable --now "$ancien" >/dev/null 2>&1 || true
    rm -f "$d/$ancien"
  fi
  awk -v soi="Alias=$nouveau" '$0 != soi' > "$d/$nouveau"
}
