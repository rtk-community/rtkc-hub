#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Vérifie une version publiée du hub AVANT de l'installer. Ne modifie rien, ne demande pas sudo.
#
#   bash verifier-version.sh rtkc-hub-<version>.tar.gz
#   bash verifier-version.sh --cle        # écrit la clé de publication que porte ce script
#   bash verifier-version.sh --help
#
# Dans le même dossier que l'archive, il faut les deux fichiers de la même version :
# SHA256SUMS (l'empreinte de l'archive) et SHA256SUMS.sig (la signature de SHA256SUMS par la clé
# de publication du projet). Le script vérifie la signature, PUIS l'empreinte de l'archive.
#
# Réponse attendue, code 0 :
#   signature de publication vérifiée (clé ed25519:…), empreinte de rtkc-hub-….tar.gz vérifiée
# Toute autre réponse (code 1) veut dire : n'installez pas ce fichier.
#
# Prenez ce script dans le dépôt, pas à côté de l'archive : la clé publique est écrite ici, et ne
# doit pas venir du même endroit que les fichiers qu'elle sert à vérifier.
# Il faut bash, OpenSSL 3 et les outils de base (base64, sha256sum, awk). Marche à suivre complète,
# et vérification à la main sans ce script : docs/publication.md, paragraphe 5.
set -euo pipefail

# --- signature de publication : début ---
# Clé publique de publication (Ed25519) : la ligne de deploy/cle-publication.pub du dépôt.
# Elle est écrite ICI, dans le script, et n'est jamais téléchargée avec l'archive : une archive,
# son SHA256SUMS et sa signature viennent du même endroit, la clé non. Vide : aucune archive
# publiée n'est acceptée. « tools/signature_publication.py depot » contrôle ce bloc,
# deploy/test-signature-publication.py l'essaie.
CLE_PUBLICATION="ed25519:TLGx94ZQeCJB8BQjmCJmFZVITLA/xBTSfpEp6g6Sc8U="
# Version minimale acceptée (plancher) : une archive publiée d'une version antérieure est refusée,
# même bien signée. Une signature dit qu'une archive vient du projet, pas qu'elle est encore
# bonne : sans plancher, celui qui tient la page des versions sans la clé privée pourrait proposer
# une ancienne version signée dont un défaut est connu. Vide : pas de plancher. À relever à chaque
# version qui corrige un défaut de sécurité (docs/publication.md § 8).
VERSION_MINIMALE=""

# version_rang <version> : écrit « X Y Z F N » pour « X.Y.Z » (F=1, N=0) ou « X.Y.Z-rc.N » (F=0),
# les seules formes d'une version publiée (docs/publication.md § 3). Sinon code 1.
version_rang() {
  [[ "$1" =~ ^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})(-rc\.([1-9][0-9]{0,8}))?$ ]] || return 1
  if [ -n "${BASH_REMATCH[4]}" ]; then
    echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} ${BASH_REMATCH[3]} 0 ${BASH_REMATCH[5]}"
  else
    echo "${BASH_REMATCH[1]} ${BASH_REMATCH[2]} ${BASH_REMATCH[3]} 1 0"
  fi
}

# version_anterieure <a> <b> : 0 si a vient avant b (1.0.0-rc.9 < 1.0.0-rc.10 < 1.0.0 < 1.0.1),
# 1 si a est égale ou postérieure, 2 si l'une des deux n'a pas la forme d'une version publiée.
version_anterieure() {
  local ra rb i
  local -a a b
  ra="$(version_rang "$1")" || return 2
  rb="$(version_rang "$2")" || return 2
  read -r -a a <<< "$ra"
  read -r -a b <<< "$rb"
  for i in 0 1 2 3 4; do
    if [ "${a[i]}" -lt "${b[i]}" ]; then return 0; fi
    if [ "${a[i]}" -gt "${b[i]}" ]; then return 1; fi
  done
  return 1
}

# version_de_l_archive <archive> : la version dans le nom « rtkc-hub-<version>.tar.gz » (vide si
# le nom n'a pas cette forme). Le nom est celui que SHA256SUMS, signé, porte.
version_de_l_archive() {
  local v="$1"
  case "$v" in
    rtkc-hub-*.tar.gz) v="${v#rtkc-hub-}"; v="${v%.tar.gz}" ;;
    *) v="" ;;
  esac
  version_rang "$v" >/dev/null || v=""
  printf '%s' "$v"
}

# signature_publiee <SHA256SUMS> <SHA256SUMS.sig> : 0 seulement si la signature (une ligne
# « ed25519:<base64 des 64 octets> », Ed25519 pur sur les octets du fichier) est celle de ce
# fichier par CLE_PUBLICATION. Sinon 1, la raison sur la sortie d'erreur.
signature_publiee() {
  local sums="$1" sig="$2" texte="" taille outil d rc=1
  if [ -z "$CLE_PUBLICATION" ]; then
    echo "ce script ne porte pas de clé de publication : aucune archive publiée ne peut être vérifiée" >&2
    return 1
  fi
  if ! [[ "$CLE_PUBLICATION" =~ ^ed25519:[A-Za-z0-9+/]{43}=$ ]]; then
    echo "clé de publication du script mal formée" >&2
    return 1
  fi
  if ! command -v openssl >/dev/null; then
    echo "commande openssl absente : elle sert à vérifier la signature (sudo apt install openssl)" >&2
    return 1
  fi
  case "$(openssl version 2>/dev/null)" in
    "OpenSSL "[3-9].*|"OpenSSL "[1-9][0-9].*) ;;
    *) echo "OpenSSL 3 ou plus récent requis pour vérifier la signature (ici : $(openssl version 2>/dev/null || echo inconnu))" >&2
       return 1 ;;
  esac
  for outil in base64 mktemp wc sha256sum awk cut; do
    command -v "$outil" >/dev/null || { echo "commande $outil absente" >&2; return 1; }
  done
  if [ ! -f "$sums" ] || [ ! -s "$sums" ]; then
    echo "SHA256SUMS absent ou vide (il doit être dans le même dossier que l'archive)" >&2
    return 1
  fi
  if [ ! -f "$sig" ]; then
    echo "signature absente (SHA256SUMS.sig) : archive non signée" >&2
    return 1
  fi
  # Exactement une ligne de 96 caractères, avec ou sans fin de ligne.
  taille="$(wc -c < "$sig")"
  IFS= read -r texte < "$sig" || true
  if { [ "$taille" != 96 ] && [ "$taille" != 97 ]; } || ! [[ "$texte" =~ ^ed25519:[A-Za-z0-9+/]{86}==$ ]]; then
    echo "signature mal formée (SHA256SUMS.sig : une ligne « ed25519: » suivie de 64 octets en base64)" >&2
    return 1
  fi
  d="$(mktemp -d)" || return 1
  # Clé remise au format DER qu'attend openssl : en-tête fixe de 12 octets, puis les 32 octets.
  if printf '\060\052\060\005\006\003\053\145\160\003\041\000' > "$d/cle.der" \
     && printf '%s' "${CLE_PUBLICATION#ed25519:}" | base64 -d >> "$d/cle.der" 2>/dev/null \
     && [ "$(wc -c < "$d/cle.der")" = 44 ] \
     && printf '%s' "${texte#ed25519:}" | base64 -d > "$d/signature.bin" 2>/dev/null \
     && [ "$(wc -c < "$d/signature.bin")" = 64 ] \
     && [ "$(base64 -w 0 < "$d/signature.bin")" = "${texte#ed25519:}" ]; then
    if openssl pkeyutl -verify -pubin -inkey "$d/cle.der" -keyform DER -rawin -in "$sums" \
         -sigfile "$d/signature.bin" >/dev/null 2>&1; then
      rc=0
    else
      echo "signature fausse : SHA256SUMS n'a pas été signé par la clé de publication, ou il a été modifié" >&2
    fi
  else
    echo "clé de publication ou signature illisible" >&2
  fi
  rm -rf -- "$d"
  return "$rc"
}

# archive_publiee <dossier> <archive> : vérifie la signature de <dossier>/SHA256SUMS, PUIS
# l'empreinte de <dossier>/<archive> écrite dans SHA256SUMS (une ligne et une seule pour ce nom),
# PUIS que la version de l'archive n'est pas antérieure à VERSION_MINIMALE.
# Rien n'est lu dans SHA256SUMS avant que sa signature soit vérifiée.
archive_publiee() {
  local dossier="$1" archive="$2" attendue obtenue version rc
  version="$(version_de_l_archive "$archive")"
  if [ -z "$version" ]; then
    echo "$archive : nom inattendu (« rtkc-hub-X.Y.Z.tar.gz » ou « rtkc-hub-X.Y.Z-rc.N.tar.gz ») ; l'archive « Source code » que GitHub fabrique n'est pas signée" >&2
    return 1
  fi
  signature_publiee "$dossier/SHA256SUMS" "$dossier/SHA256SUMS.sig" || return 1
  if [ ! -f "$dossier/$archive" ]; then
    echo "archive absente : $dossier/$archive" >&2
    return 1
  fi
  attendue="$(awk -v p="$archive" '$2 == p || $2 == "*" p { print $1; n++ } END { if (n != 1) exit 1 }' "$dossier/SHA256SUMS")" || attendue=""
  if ! [[ "$attendue" =~ ^[0-9a-f]{64}$ ]]; then
    echo "$archive : absente de SHA256SUMS, ou inscrite plusieurs fois" >&2
    return 1
  fi
  obtenue="$(sha256sum < "$dossier/$archive" | cut -d' ' -f1)"
  if [ "$obtenue" != "$attendue" ]; then
    echo "empreinte SHA-256 fausse : $archive n'est pas le fichier de cette version" >&2
    return 1
  fi
  if [ -n "$VERSION_MINIMALE" ]; then
    if ! version_rang "$VERSION_MINIMALE" >/dev/null; then
      echo "version minimale du script mal formée" >&2
      return 1
    fi
    rc=0
    version_anterieure "$version" "$VERSION_MINIMALE" || rc=$?
    if [ "$rc" = 0 ]; then
      echo "version $version antérieure à la version minimale acceptée par ce script ($VERSION_MINIMALE) : archive authentique mais périmée, refusée" >&2
      return 1
    fi
    if [ "$rc" != 1 ]; then
      echo "$archive : version illisible, alors que ce script n'accepte rien avant $VERSION_MINIMALE" >&2
      return 1
    fi
  fi
  echo "signature de publication vérifiée (clé $CLE_PUBLICATION), empreinte de $archive vérifiée"
}
# --- signature de publication : fin ---

aide() { sed -n '3,/^set -euo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; }

case "${1:-}" in
  -h|--help) aide; exit 0 ;;
  --cle) [ $# -eq 1 ] || { aide >&2; exit 2; }
         printf '%s\n' "$CLE_PUBLICATION"; exit 0 ;;
  ""|-*) aide >&2; exit 2 ;;
esac
[ $# -eq 1 ] || { aide >&2; exit 2; }
[ -f "$1" ] || { echo "REFUS : fichier absent : $1" >&2; exit 1; }
DOSSIER="$(cd "$(dirname -- "$1")" && pwd)"
if ! archive_publiee "$DOSSIER" "$(basename -- "$1")"; then
  echo "REFUS : n'installez pas ce fichier." >&2
  exit 1
fi
