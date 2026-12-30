#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Exécute la section Docker avec des commandes factices, sans installation ni réseau.
set -euo pipefail
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
sed -n '/^# --- 2\. Docker /,/^docker compose version /p' install.sh |
  sed 's@/etc/apt/@./etc/apt/@g' > "$t/bloc"
grep -q '^docker compose version ' "$t/bloc"
cd "$t"
mkdir -p etc/apt/{sources.list.d,keyrings}
cas() (
  set -euo pipefail
  ID=$1 VERSION_CODENAME=$2 ARCH=amd64 mode=$3 paquet=$4
  echo "Docker sur $ID $VERSION_CODENAME, $mode"
  : > appels
  say() { :; }
  die() { echo "$*" >&2; exit 1; }
  warn() { :; }
  install() { :; }
  systemctl() { :; }
  docker() { grep -q 'docker-compose' appels; }
  curl() { echo "$*" >> appels; }
  dpkg-query() { if [[ $mode == reprise ]]; then echo 'install ok installed'; else return 1; fi; }
  apt-get() {
    echo "$*" >> appels
    if [[ $1 == update && -f etc/apt/sources.list.d/docker.list ]]; then
      cat etc/apt/sources.list.d/docker.list >> appels
      [[ $mode != repli ]]
    fi
  }
  source ./bloc
  if [[ $mode == reprise ]]; then
    ! grep -Fq 'download.docker.com' appels || exit 1
  else
    grep -Fq "https://download.docker.com/linux/$ID/gpg" appels
    grep -Fq "https://download.docker.com/linux/$ID $VERSION_CODENAME stable" appels
  fi
  if [[ $mode == neuf ]]; then
    grep -Fq 'docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin' appels
  else
    test ! -f etc/apt/sources.list.d/docker.list
    grep -Fq "docker.io $paquet docker-buildx" appels
  fi
)
cas ubuntu noble neuf docker-compose-v2
cas ubuntu noble repli docker-compose-v2
cas ubuntu noble reprise docker-compose-v2
cas debian trixie neuf docker-compose
cas debian trixie repli docker-compose
cas debian trixie reprise docker-compose
echo 'Installation de Docker, six cas réussis'
