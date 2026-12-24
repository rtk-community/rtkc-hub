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
    (cd "$dossier" && git "$@") 9>&-
    return
  fi
  compte=$(getent passwd "$uid" || true)
  if [ -n "$compte" ]; then
    gid=$(cut -d: -f4 <<< "$compte") maison=$(cut -d: -f6 <<< "$compte") groupes=--init-groups
  else
    gid=$(stat -c %g "$dossier/.git") maison=/nonexistent groupes=--clear-groups
  fi
  (cd "$dossier" && HOME="$maison" setpriv --reuid="$uid" --regid="$gid" "$groupes" git "$@") 9>&-
}

# depot_branche DOSSIER : branche suivie ; dépôt détaché : branche par défaut du dépôt distant (main sinon).
depot_branche() {
  local b
  b=$(git_depot "$1" rev-parse --abbrev-ref HEAD) || return
  if [ "$b" = HEAD ]; then
    b=$(git_depot "$1" symbolic-ref -q --short refs/remotes/origin/HEAD) || b=origin/main
    b=${b#origin/}
  fi
  printf '%s\n' "$b"
}

# depot_recuperer DOSSIER : interroge le dépôt distant une seule fois. En plus de ce que le clone suit
# déjà : la branche main (clone d'une seule branche compris), où se lit la liste des versions
# publiées, et le miroir exact des étiquettes « v… » dans refs/rtkc/etiquettes/ : une étiquette
# supprimée du dépôt distant en disparaît, une étiquette posée sur cette machine n'y entre pas.
# « main* » et pas « main » : un dépôt distant sans branche main n'est pas une erreur.
depot_recuperer() {
  git_depot "$1" -c 'remote.origin.fetch=+refs/heads/main*:refs/remotes/origin/main*' \
    -c 'remote.origin.fetch=+refs/tags/v*:refs/rtkc/etiquettes/v*' fetch -q --prune origin
}
