#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essais du binaire `caster` : codes de sortie et messages. À lancer depuis la racine du dépôt.
# Usage : tests/binaire.sh CHEMIN_DU_BINAIRE [LANCEUR…]   (LANCEUR : valgrind et ses options)
set -u
BIN=$1
shift
D=tests/donnees
echecs=0
essais=0
sortie=$(mktemp)
trap 'rm -f "$sortie"' EXIT

# attendu CODE MOTIF commande… : vérifie le code de sortie et la présence de MOTIF (texte fixe)
attendu() {
	code=$1
	motif=$2
	shift 2
	essais=$((essais + 1))
	"$@" > "$sortie" 2>&1
	obtenu=$?
	if [ "$obtenu" -ne "$code" ] || ! grep -qF -- "$motif" "$sortie"; then
		echecs=$((echecs + 1))
		echo "ÉCHEC : $* (code $obtenu, attendu $code, motif « $motif »)"
		sed 's/^/    /' "$sortie"
	fi
}

# pas_de_secret : la dernière sortie ne contient aucune valeur lue (« SECRET… »).
pas_de_secret() {
	essais=$((essais + 1))
	if grep -q "SECRET" "$sortie"; then
		echecs=$((echecs + 1))
		echo "ÉCHEC : valeur lue recopiée dans un message"
		sed 's/^/    /' "$sortie"
	fi
}

# Configurations dont les fichiers nommés n'existent pas ici (/etc/rtkc…) : caster.yaml seul.
for f in deploy-caster banc-caster repetition-caster scripts-charge scripts-e2e sonde-proxy recharge exemple-complet; do
	attendu 0 "configuration valide (caster.yaml seul)" "$@" "$BIN" -c "$D/$f.yaml" --check --yaml-seul
done
attendu 0 "Écoutes : 3" "$@" "$BIN" -c "$D/deploy-caster.yaml" --yaml-seul
attendu 0 "jeton défini" "$@" "$BIN" -c "$D/exemple-complet.yaml" --yaml-seul
attendu 1 "/etc/rtkc/generated/sourcetable.dat: erreur : impossible d'ouvrir" "$@" "$BIN" -c "$D/deploy-caster.yaml" --check

# Jeux complets : configuration et fichiers. Jeux fabriqués pour ce dépôt (tests/donnees/fabriquees).
for f in config-complete config-proxys config-une-base config-proches config-sans-proche config-crlf config-cles-a-venir config-tabulations config-journaux config-minimale; do
	attendu 0 "configuration valide" "$@" "$BIN" -c "$D/fabriquees/$f.yaml" --check
done
attendu 1 "fabriquees/table-absente.dat: erreur : impossible d'ouvrir" "$@" "$BIN" -c "$D/fabriquees/config-fichier-absent.yaml" --check
attendu 1 "configuration vide" "$@" "$BIN" -c "$D/fabriquees/config-vide.yaml" --check
attendu 0 "Filtre du proxy 3 : 3 règle(s)" "$@" "$BIN" -c "$D/fabriquees/config-proxys.yaml" --resume
attendu 0 "Filtre du proxy 2 : 0 règle(s)" "$@" "$BIN" -c "$D/fabriquees/config-proxys.yaml" --resume
attendu 0 "jeton défini" "$@" "$BIN" -c "$D/fabriquees/config-journaux.yaml" --resume

# Banc (banc/config/rtkc), ports substitués comme banc.py, dans un dossier temporaire.
banc=$(mktemp -d)
trap 'rm -f "$sortie"; rm -rf "$banc"' EXIT
for f in banc/config/rtkc/*; do
	sed -e 's/@PORT@/24100/; s/@ADMPORT@/24101/; s/@PROXYPORT@/24102/; s/@AUX1@/24103/' "$f" > "$banc/$(basename "$f")"
done
attendu 0 "configuration valide" "$@" "$BIN" -c "$banc/caster.yaml" --check
attendu 0 "Sourcetable : 6 ligne(s) STR dont 1 virtuelle(s) et 1 « no-near », 2 ligne(s) d'en-tête" "$@" "$BIN" -c "$banc/caster.yaml" --resume
attendu 0 "source.auth : 6 entrée(s) dont 1 en empreinte" "$@" "$BIN" -c "$banc/caster.yaml" --resume
# Un fichier nommé fautif : son chemin et sa ligne, jamais son contenu.
printf 'BASE1:base1:motdepasse\nBASE9:base9:SECRET-SENTINELLE:x\n' > "$banc/source.auth"
attendu 1 "$banc/source.auth:2: erreur : 4 champ(s)" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
attendu 0 "configuration valide (caster.yaml seul)" "$@" "$BIN" -c "$banc/caster.yaml" --check --yaml-seul
cp banc/config/rtkc/source.auth "$banc/source.auth"
printf 'STR;X;SECRET-SENTINELLE;RTCM\n' > "$banc/sourcetable.dat"
attendu 1 "$banc/sourcetable.dat:1: erreur : ligne STR de 4 champs" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
cp banc/config/rtkc/sourcetable.dat "$banc/sourcetable.dat"
printf '127.0.0.9 0\nSECRET-SENTINELLE 0\n' > "$banc/blocklist"
attendu 1 "$banc/blocklist:2: erreur : adresse illisible : règle refusée" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
# Extension : comptes des rovers (rover_auth_file), lus et vérifiés comme les autres fichiers.
printf 'rover_auth_file: rover.auth\nban_failures: 3\nmax_clients: 500\n' >> "$banc/caster.yaml"
cp banc/config/rtkc/blocklist "$banc/blocklist"
cp "$D/rover.auth" "$banc/rover.auth"
attendu 0 "configuration valide" "$@" "$BIN" -c "$banc/caster.yaml" --check
attendu 0 "Comptes des rovers : 4 compte(s), 1 groupe(s)" "$@" "$BIN" -c "$banc/caster.yaml" --resume
attendu 0 "bannissement : après 3 échec(s) en 60 s, 60 s puis doublé jusqu'à 3600 s" "$@" "$BIN" -c "$banc/caster.yaml" --resume
attendu 0 "max_clients : 500" "$@" "$BIN" -c "$banc/caster.yaml" --resume
printf 'group:g:BASE1\nuser:alice:SECRET-SENTINELLE:1:@g\n' > "$banc/rover.auth"
attendu 1 "$banc/rover.auth:2: erreur : mot de passe en clair refusé" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
printf 'user:alice:$y$j9T$SECRET-SENTINELLE$x:1:*\n' > "$banc/rover.auth"
attendu 1 "$banc/rover.auth:1: erreur : empreinte \$y\$ refusée" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
printf 'user:alice:$1$abcdefgh$SECRET-SENTINELLE:1:*\n' > "$banc/rover.auth"
attendu 1 "$banc/rover.auth:1: erreur : empreinte d'un type non pris en charge (seuls \$5\$, \$6\$, \$2b\$ et \$y\$ le sont)" "$@" "$BIN" -c "$banc/caster.yaml" --check
pas_de_secret
rm "$banc/rover.auth"
attendu 1 "rover.auth: erreur : impossible d'ouvrir" "$@" "$BIN" -c "$banc/caster.yaml" --check
attendu 1 "$D/banc-caster-invalide.yaml:4: erreur : « listen.port »" "$@" "$BIN" --check -c "$D/banc-caster-invalide.yaml"
attendu 1 "impossible d'ouvrir" "$@" "$BIN" -c "$D/absent.yaml"
attendu 2 "fichier de configuration manquant" "$@" "$BIN"
attendu 2 "demande un nom de fichier" "$@" "$BIN" -c
attendu 2 "option inconnue" "$@" "$BIN" -x
attendu 2 "deux fois" "$@" "$BIN" -c a -c b
attendu 0 "Utilisation" "$@" "$BIN" --help
attendu 0 "rtk-community-caster 0.1.0" "$@" "$BIN" --version
# Schéma des réglages (docs/contrats/caster-yaml.md § Schéma des réglages) : sans -c, et
# identique, octet pour octet, à la copie versionnée (sinon : make schema).
attendu 0 '"x-version-format": 1' "$@" "$BIN" --schema
attendu 2 "« --schema » s'emploie seul" "$@" "$BIN" --schema --check
attendu 2 "« --schema » s'emploie seul" "$@" "$BIN" -c "$D/deploy-caster.yaml" --schema
attendu 2 "« --schema » s'emploie seul" "$@" "$BIN" --schema en-trop
essais=$((essais + 1))
if ! "$@" "$BIN" --schema 2>/dev/null | cmp -s - docs/contrats/caster-yaml.schema.json; then
	echecs=$((echecs + 1))
	echo "ÉCHEC : caster --schema diffère de docs/contrats/caster-yaml.schema.json (make schema)"
fi

# Aucune valeur lue n'apparaît sur la sortie d'erreur (ni sur la sortie) quand la configuration
# est refusée : un secret mal placé ne doit pas finir dans un journal.
secret=$(mktemp)
trap 'rm -f "$sortie" "$secret"; rm -rf "$banc"' EXIT
# sans_fuite CONTENU [LANCEUR…] : le binaire refuse le fichier (code 1) sans en recopier rien.
# CONTENU est un format printf.
sans_fuite() {
	printf "$1" > "$secret"
	shift
	essais=$((essais + 1))
	"$@" "$BIN" -c "$secret" > "$sortie" 2>&1
	obtenu=$?
	if [ "$obtenu" -ne 1 ] || grep -q "SECRET" "$sortie"; then
		echecs=$((echecs + 1))
		echo "ÉCHEC : fuite ou code $obtenu pour « $(head -c 60 "$secret") »"
		sed 's/^/    /' "$sortie"
	fi
}
E='listen:\n  - ip: 127.0.0.1\n'
for cas in \
	"${E}graylog:\n  - host: g\n    port: 1\n    authorization: \"Bearer x\" SECRET-SENTINELLE\n" \
	"${E}graylog:\n  - host: g\n    port: 1\n    authorization: 'SECRET-SENTINELLE\n" \
	"${E}graylog:\n  - host: g\n    port: 1\n    authorization: \"SECRET\\\\q\"\n" \
	"${E}log_level: SECRET-SENTINELLE\n" \
	"listen:\n  - ip: 127.0.0.1\n    port: SECRET-SENTINELLE\n" \
	"listen:\n  - ip: SECRET-SENTINELLE\n" \
	"${E}admin_user: SECRET-SENTINELLE: x\n" \
	"${E}trusted_http_proxy: [SECRET-SENTINELLE]\n"; do
	sans_fuite "$cas" "$@"
done

# Lancé la sortie d'erreur fermée (« 2>&- ») : les descripteurs 0 à 2 sont rouverts sur
# /dev/null avant tout. Sinon le journal général prenait le numéro 2 : jamais fermé à la rotation
# (fichier daté gardé ouvert), et, une fois ailleurs, une réponse d'erreur écrite sur la sortie
# d'erreur pouvait partir dans une connexion qui aurait repris ce numéro (relecture du 04/12/2026).
servi=$(mktemp -d)
trap 'rm -f "$sortie" "$secret"; rm -rf "$banc" "$servi"' EXIT
printf 'listen:\n  - port: 27510\n    ip: 127.0.0.1\nsourcetable_file: sourcetable.dat\nlog: caster.log\n' > "$servi/caster.yaml"
cp banc/config/rtkc/sourcetable.dat "$servi/sourcetable.dat"
essais=$((essais + 1))
# Lanceur (valgrind) : son propre journal sur le descripteur 3, il refuse de partir sans 2.
if [ $# -gt 0 ]; then
	set -- "$@" --log-fd=3
fi
"$@" "$BIN" -c "$servi/caster.yaml" < /dev/null > /dev/null 3>&2 2>&- &
pid=$!
n=0
while [ $n -lt 300 ] && ! grep -q "Opening listener" "$servi/caster.log" 2>/dev/null; do
	sleep 0.1
	n=$((n + 1))
done
fd2=$(readlink "/proc/$pid/fd/2" 2>/dev/null || echo absent)
kill -TERM "$pid" 2>/dev/null
wait "$pid"
code=$?
if [ "$fd2" != /dev/null ] || [ "$code" -ne 0 ]; then
	echecs=$((echecs + 1))
	echo "ÉCHEC : sortie d'erreur fermée au lancement : descripteur 2 sur « $fd2 », code $code"
fi

echo "binaire : $essais essai(s), $echecs échec(s)"
[ "$echecs" -eq 0 ]
