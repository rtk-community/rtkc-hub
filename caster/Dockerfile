# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Image du caster C23 (docs/image.md), construite depuis ce dépôt seul, sur Debian 13 « trixie »
# (image de départ figée par son empreinte). Compilateur gcc-14, options durcies du Makefile.
# WAMR 2.4.6 et nats.c 3.15.0 sont téléchargés à la construction depuis leurs dépôts d'origine,
# à version figée, commit et empreinte SHA-256 vérifiés (outils/wamr.sh, banc/wasm/sources.sh,
# outils/nats.sh) : la construction demande un accès à github.com. git, cmake, g++ (CMake de
# WAMR et de nats.c) et patch (correctif du compteur de WAMR) servent à cela seulement : ils
# restent dans l'étape de construction, pas dans l'image finale.
#
#   docker build -t caster .        (essai complet de l'image : make image)
#
# Construction derrière un mandataire HTTPS qui a sa propre autorité de certification : secret
# de construction « autorite » (--secret id=autorite,src=FICHIER), jamais écrit dans l'image ;
# apt passe alors par HTTPS (dépôts Debian) et git reconnaît cette autorité. Sans lui : rien
# ne change.

ARG DEBIAN=debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0

FROM ${DEBIAN} AS construction
RUN --mount=type=secret,id=autorite,required=false,mode=0444 \
    if [ -s /run/secrets/autorite ]; then \
      sed -i 's|http://|https://|' /etc/apt/sources.list.d/debian.sources; \
      set -- -o Acquire::https::CAInfo=/run/secrets/autorite; \
    fi; \
    apt-get "$@" update && apt-get "$@" install -y --no-install-recommends \
      gcc-14 make libc6-dev libevent-dev libssl-dev libjansson-dev libcrypt-dev libprotobuf-c-dev \
      ca-certificates git cmake g++ patch \
    && rm -rf /var/lib/apt/lists/*
COPY . /src
WORKDIR /src
# Rien de construit ailleurs n'entre dans l'image (.dockerignore) : tout est refait ici.
RUN --mount=type=secret,id=autorite,required=false,mode=0444 \
    if [ -e build ]; then echo "build/ dans le contexte : refusé (.dockerignore)" >&2; exit 1; fi; \
    if [ -s /run/secrets/autorite ]; then export GIT_SSL_CAINFO=/run/secrets/autorite; fi; \
    make -j"$(nproc)" all
# Licences et témoins de vérification des bibliothèques téléchargées.
RUN mkdir -p /sortie/doc/tiers \
    && cp LICENSE THIRD_PARTY.md /sortie/doc/ \
    && cp build/tiers/sources/wamr-src/LICENSE /sortie/doc/tiers/LICENSE.wamr \
    && cp build/tiers/sources/wamr-src.verifie /sortie/doc/tiers/wamr.verifie \
    && cp build/tiers/nats.c-*/LICENSE /sortie/doc/tiers/LICENSE.nats.c \
    && cp build/tiers/nats/version /sortie/doc/tiers/nats.version

FROM ${DEBIAN}
RUN --mount=type=secret,id=autorite,required=false,mode=0444 \
    if [ -s /run/secrets/autorite ]; then \
      sed -i 's|http://|https://|' /etc/apt/sources.list.d/debian.sources; \
      set -- -o Acquire::https::CAInfo=/run/secrets/autorite; \
    fi; \
    apt-get "$@" update && apt-get "$@" install -y --no-install-recommends \
      libevent-core-2.1-7t64 libevent-extra-2.1-7t64 libevent-openssl-2.1-7t64 \
      libssl3t64 libjansson4 libprotobuf-c1 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && sed -i 's|https://|http://|' /etc/apt/sources.list.d/debian.sources \
    && useradd --system --uid 10001 --home-dir /nonexistent --shell /usr/sbin/nologin caster
COPY --from=construction /src/build/caster /src/build/caster-nats /src/build/caster-reprise /usr/local/sbin/
COPY --from=construction /sortie/doc /usr/share/doc/caster
USER caster
EXPOSE 2101
ENTRYPOINT ["/usr/local/sbin/caster"]
CMD ["-c", "/etc/caster/caster.yaml"]
