#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai de l'image Docker du caster (Dockerfile, docs/image.md). À lancer depuis la racine du
# dépôt : make image. Construit l'image depuis ce dépôt seul, puis vérifie :
#  - la construction réussit (WAMR et nats.c téléchargés, commit et empreinte vérifiés) ;
#  - les empreintes de WAMR et de nats.c écrites dans l'image sont celles figées dans
#    banc/wasm/sources.sh et outils/nats.sh ;
#  - l'image ne contient que nos trois programmes, liés à des bibliothèques toutes présentes,
#    lancés par un compte qui n'est pas root, avec les licences ;
#  - les binaires sont durcis (PIE, RELRO complet, protection de pile, FORTIFY, pile non
#    exécutable), comme AGENTS.md § 2 l'exige ;
#  - le caster sert sa table des sources sur 127.0.0.1, dans un conteneur sans réseau.
#
# Variables :
#   IMAGE          nom de l'image construite (défaut caster:essai)
#   IMAGE_DEBIAN   image Debian 13 de départ (défaut : celle du Dockerfile, empreinte figée).
#                  Un miroir est admis s'il porte la même empreinte : elle est vérifiée ici.
#   IMAGE_RESEAU   réseau de la construction (ex. host, derrière un mandataire local)
#   IMAGE_AUTORITE fichier d'autorité de certification supplémentaire (mandataire HTTPS),
#                  passé comme secret de construction : jamais écrit dans l'image
set -u

IMAGE=${IMAGE:-caster:essai}
echecs=0
essais=0
D=$(mktemp -d)
conteneur=""
# shellcheck disable=SC2329 # appelée par « trap nettoyer EXIT », que shellcheck ne suit pas
nettoyer() {
	[ -z "$conteneur" ] || docker rm -f "$conteneur" > /dev/null 2>&1
	rm -rf "$D"
}
trap nettoyer EXIT

echec() {
	echecs=$((echecs + 1))
	echo "ÉCHEC : $*"
}
# verifie MESSAGE commande… : un essai, réussi si la commande rend 0.
verifie() {
	message=$1
	shift
	essais=$((essais + 1))
	if ! "$@" > "$D/sortie" 2>&1; then
		echec "$message"
		sed 's/^/    /' "$D/sortie"
	fi
}
fin() {
	if [ "$echecs" -ne 0 ]; then
		echo "image : $echecs échec(s) sur $essais essai(s)"
		exit 1
	fi
	echo "image : $essais essais, 0 échec"
	exit 0
}

# Empreinte figée de l'image Debian de départ (ligne ARG du Dockerfile) : deux essais.
essais=2
debian_fige=$(sed -n 's/^ARG DEBIAN=//p' Dockerfile)
empreinte_debian=${debian_fige##*@}
case $empreinte_debian in
sha256:????????????????????????????????????????????????????????????????) ;;
*)
	echec "Dockerfile : image Debian sans empreinte sha256 figée ($debian_fige)"
	fin
	;;
esac
debian=${IMAGE_DEBIAN:-$debian_fige}
case $debian in
*"@$empreinte_debian") ;;
*)
	echec "IMAGE_DEBIAN ($debian) ne porte pas l'empreinte figée $empreinte_debian"
	fin
	;;
esac

# 1. Construction.
set -- --build-arg "DEBIAN=$debian" -t "$IMAGE"
[ -z "${IMAGE_RESEAU:-}" ] || set -- "$@" --network "$IMAGE_RESEAU"
[ -z "${IMAGE_AUTORITE:-}" ] || set -- "$@" --secret "id=autorite,src=$IMAGE_AUTORITE"
for v in HTTPS_PROXY https_proxy HTTP_PROXY http_proxy NO_PROXY no_proxy; do
	eval "val=\${$v:-}"
	# shellcheck disable=SC2154 # val est écrit par eval
	[ -z "$val" ] || set -- "$@" --build-arg "$v=$val"
done
essais=$((essais + 1))
if ! docker build --progress=plain "$@" . > "$D/construction.txt" 2>&1; then
	echec "construction de l'image (fin du journal) :"
	tail -40 "$D/construction.txt" | sed 's/^/    /'
	fin
fi

# lance commande… : dans l'image, sans réseau, avec le compte de l'image.
lance() {
	programme=$1
	shift
	docker run --rm --network none --entrypoint "$programme" "$IMAGE" "$@"
}
# lance_sh SCRIPT : script sh dans l'image.
lance_sh() {
	docker run --rm --network none --entrypoint /bin/sh "$IMAGE" -c "$1"
}

# 2. WAMR et nats.c : empreintes écrites dans l'image = empreintes figées du dépôt.
wamr_sha=$(awk '/^wamr\)/ { w = 1 } w && /SHA256=/ { sub(/.*SHA256=/, ""); print; exit }' banc/wasm/sources.sh)
nats_version=$(sed -n 's/^VERSION=//p' outils/nats.sh)
nats_sha=$(sed -n 's/^SHA256=//p' outils/nats.sh)
verifie "WAMR : empreinte figée de banc/wasm/sources.sh lue" test -n "$wamr_sha"
verifie "nats.c : version et empreinte figées de outils/nats.sh lues" test -n "$nats_version" -a -n "$nats_sha"
lance /bin/cat /usr/share/doc/caster/tiers/wamr.verifie > "$D/wamr" 2>&1
verifie "WAMR 2.4.6 vérifié dans l'image ($(cat "$D/wamr"))" grep -q "^WAMR-2.4.6 $wamr_sha " "$D/wamr"
lance /bin/cat /usr/share/doc/caster/tiers/nats.version > "$D/nats" 2>&1
verifie "nats.c vérifié dans l'image ($(cat "$D/nats"))" grep -qx "$nats_version $nats_sha" "$D/nats"

# 3. Contenu : nos trois programmes seulement, bibliothèques présentes, licences, compte.
lance_sh 'ls /usr/local/bin /usr/local/sbin' > "$D/programmes" 2>&1
printf '/usr/local/bin:\n\n/usr/local/sbin:\ncaster\ncaster-nats\ncaster-reprise\n' > "$D/programmes-attendus"
verifie "programmes de l'image : caster, caster-nats et caster-reprise seulement" \
	diff "$D/programmes-attendus" "$D/programmes"
for p in caster caster-nats caster-reprise; do
	verifie "$p --version" lance "/usr/local/sbin/$p" --version
	lance /usr/bin/ldd "/usr/local/sbin/$p" > "$D/ldd" 2>&1
	verifie "$p : bibliothèques toutes présentes" sh -c "! grep -q 'not found' '$D/ldd' && grep -q libc.so '$D/ldd'"
done
for f in LICENSE THIRD_PARTY.md tiers/LICENSE.wamr tiers/LICENSE.nats.c; do
	verifie "licence dans l'image : $f" lance /usr/bin/test -s "/usr/share/doc/caster/$f"
done
compte=$(lance /usr/bin/id -u 2> /dev/null)
verifie "compte de l'image autre que root (uid $compte)" test -n "$compte" -a "$compte" != 0
# Bibliothèques que ce caster n'emploie pas (AGENTS.md § 1) : absentes de l'image.
verifie "ni libcyaml ni json-c dans l'image" lance_sh '! dpkg -l | grep -E "^ii +lib(cyaml|json-c)"'

# 4. Durcissement des binaires (AGENTS.md § 2), lu par readelf hors de l'image.
docker create --name "caster-image-essai-$$" "$IMAGE" > /dev/null
conteneur=caster-image-essai-$$
for p in caster caster-nats caster-reprise; do
	docker cp -q "$conteneur:/usr/local/sbin/$p" "$D/$p"
	readelf -h -l -d -W "$D/$p" > "$D/elf" 2>&1
	readelf --dyn-syms -W "$D/$p" > "$D/sym" 2>&1
	verifie "$p : PIE" grep -qE 'Type:[[:space:]]+DYN' "$D/elf"
	verifie "$p : RELRO" grep -q 'GNU_RELRO' "$D/elf"
	verifie "$p : liaison immédiate (-z now)" grep -qE 'FLAGS.*BIND_NOW|FLAGS_1.*NOW' "$D/elf"
	verifie "$p : pile non exécutable" sh -c "grep -E 'GNU_STACK' '$D/elf' | grep -qv RWE"
	verifie "$p : protection de pile" grep -q '__stack_chk_fail' "$D/sym"
	verifie "$p : FORTIFY_SOURCE" grep -qE '__[a-z0-9_]+_chk' "$D/sym"
done
docker rm -f "$conteneur" > /dev/null 2>&1
conteneur=""

# 5. Le caster sert sa table des sources, sur 127.0.0.1, dans un conteneur sans réseau.
mkdir "$D/conf"
cp tests/donnees/fabriquees/table-une-base.dat "$D/conf/"
printf 'listen:\n  - ip: 127.0.0.1\n    port: 2101\nsourcetable_file: table-une-base.dat\n' > "$D/conf/caster.yaml"
chmod -R a+rX "$D/conf"
conteneur=$(docker run -d --network none -v "$D/conf:/etc/caster:ro" "$IMAGE")
interroge='for i in 1 2 3 4 5 6 7 8 9 10; do
	if exec 3<> /dev/tcp/127.0.0.1/2101; then
		printf "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP essai-image\r\nConnection: close\r\n\r\n" >&3
		timeout 5 cat <&3
		exit 0
	fi 2> /dev/null
	sleep 0.5
done
exit 1'
docker exec "$conteneur" /bin/bash -c "$interroge" > "$D/table" 2>&1
verifie "table des sources servie par l'image (200)" grep -q '^HTTP/1.1 200' "$D/table"
verifie "table des sources servie par l'image (contenu)" grep -q 'ENDSOURCETABLE' "$D/table"
[ "$echecs" -eq 0 ] || { sed 's/^/    /' "$D/table"; docker logs "$conteneur" 2>&1 | tail -20 | sed 's/^/    /'; }

fin
