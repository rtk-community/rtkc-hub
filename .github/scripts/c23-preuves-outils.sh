#!/usr/bin/env bash
# Outils des preuves du port C23 (workflow c23-preuves.yml) sur une machine Ubuntu 24.04 de GitHub :
# compilateurs de la base obligatoire (gcc-14, clang-18), bibliothèques du hub C, valgrind, et
# PostgreSQL 19 depuis apt.postgresql.org (clé vérifiée par son empreinte).
set -euo pipefail

# --no-upgrade : un paquet déjà présent sur la machine (gcc-14, clang-18, cmake…) est gardé tel quel. Sans
# lui, apt retéléchargeait 146 Mo, 15 min sur un miroir lent le 31/12/2026, et la tâche dépassait sa limite.
# Nouveaux essais et délai par connexion : un téléchargement bloqué est relancé au lieu d'attendre.
paquets() { sudo apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=30 -o Acquire::https::Timeout=30 "$@"; }
paquets update -q
paquets install -y -q --no-upgrade gcc-14 clang-18 valgrind curl gnupg python3-cryptography \
  libevent-dev libjansson-dev libargon2-dev libssl-dev libpq-dev zlib1g-dev libcyaml-dev libjson-c-dev libcrypt-dev \
  libprotobuf-c-dev cmake libfaketime age

empreinte=B97B0AFCAA1A47F044F244A07FCC7D46ACCC4CF8
curl -fsSL https://www.postgresql.org/media/keys/ACCC4CF8.asc -o pgdg.asc
lue=$(gpg --show-keys --with-colons pgdg.asc | awk -F: '/^fpr:/ {print $10; exit}')
[ "$lue" = "$empreinte" ] || { echo "Empreinte inattendue pour la clé de PostgreSQL : $lue"; exit 1; }
sudo install -d -m 0755 /etc/apt/keyrings
gpg --dearmor < pgdg.asc | sudo tee /etc/apt/keyrings/pgdg.gpg > /dev/null
rm -f pgdg.asc
. /etc/os-release
echo "deb [signed-by=/etc/apt/keyrings/pgdg.gpg] https://apt.postgresql.org/pub/repos/apt $VERSION_CODENAME-pgdg main" \
  | sudo tee /etc/apt/sources.list.d/pgdg.list
paquets update -q
paquets install -y -q postgresql-19
# Le banc lance son propre serveur, dans son espace réseau : celui du système ne sert pas.
sudo systemctl stop postgresql || true
/usr/lib/postgresql/19/bin/postgres --version

# Les pilotes s'isolent dans un espace de noms privé (unshare -r -n : réseau jetable, rien ne sort).
# Ubuntu 24.04 le réserve par défaut aux programmes déclarés à AppArmor : permis ici à tous.
sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0
unshare -r -n true
