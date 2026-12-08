#!/bin/sh
# Construit l'image de la Station de RTK Community pour arm64 (Raspberry Pi 5, Teltonika RUTC) et
# l'enregistre en archive à copier sur un hôte sans accès au dépôt :
#   sh deploy/station/conteneur/build-image.sh            → rtkc-station-arm64.tar.gz
#   PLATFORM=linux/amd64 sh …/build-image.sh               → pour un PC
#   TARGET=master sh …/build-image.sh                      → édition Master
# Sur l'hôte : gunzip -c rtkc-station-arm64.tar.gz | docker load
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
PLATFORM=${PLATFORM:-linux/arm64}
TARGET=${TARGET:-station}
arch=${PLATFORM#linux/}
tag="rtkc-$TARGET:latest"
out="$root/rtkc-$TARGET-$arch.tar.gz"

native=$(uname -m)
case "$native:$arch" in
    aarch64:arm64 | arm64:arm64 | x86_64:amd64)
        # Même architecture : construction directe (sur le Pi 5 : 10 à 20 min la première fois).
        docker build -f "$root/deploy/docker/station.Dockerfile" --target "$TARGET" \
            -t "$tag" "$root"
        ;;
    *)
        # Autre architecture : buildx et émulation QEMU (docker run --privileged --rm
        # tonistiigi/binfmt --install arm64, une fois), nettement plus lent.
        docker buildx build --platform "$PLATFORM" -f "$root/deploy/docker/station.Dockerfile" \
            --target "$TARGET" -t "$tag" --load "$root"
        ;;
esac
docker save "$tag" | gzip > "$out"
printf 'image %s (%s) : %s\n' "$tag" "$PLATFORM" "$out"
