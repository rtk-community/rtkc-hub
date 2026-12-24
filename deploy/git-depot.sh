# Commandes git dans le dossier du hub, sous l'identité de son propriétaire.
# À sourcer par deploy/update.sh et deploy/host/rtkc-hub-host.sh.
#
#   git_depot DOSSIER ARGUMENTS...   « git ARGUMENTS » lancé dans DOSSIER
#
# Le dépôt est le plus souvent cloné par un compte ordinaire, et ces scripts tournent en root. Git
# refuse à un compte (root compris) un dépôt qui appartient à un autre : c'est une protection, elle
# n'est pas levée (aucun « safe.directory »). La commande prend l'identité du propriétaire du
# dépôt, qui a aussi la clé d'accès au dépôt distant ; elle ne peut donc rien de plus que lui.
git_depot() {
  local dossier=$1 uid gid compte maison groupes
  shift
  # Pas de dépôt (installation depuis une archive) : git le dit lui-même.
  uid=$(stat -c %u "$dossier/.git" 2>/dev/null) || uid=0
  if [ "$(id -u)" != 0 ] || [ "$uid" = 0 ]; then
    (cd "$dossier" && git "$@")
    return
  fi
  compte=$(getent passwd "$uid" || true)
  if [ -n "$compte" ]; then
    gid=$(cut -d: -f4 <<< "$compte") maison=$(cut -d: -f6 <<< "$compte") groupes=--init-groups
  else
    gid=$(stat -c %g "$dossier/.git") maison=/nonexistent groupes=--clear-groups
  fi
  (cd "$dossier" && HOME="$maison" setpriv --reuid="$uid" --regid="$gid" "$groupes" git "$@")
}
