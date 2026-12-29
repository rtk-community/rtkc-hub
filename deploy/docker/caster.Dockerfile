# SPDX-License-Identifier: AGPL-3.0-or-later
# Caster C23 du hub (découplage), construit depuis la copie épinglée caster/ (commit
# nommé par caster/EXPORT), comme l'image du dépôt du caster (caster/Dockerfile, caster/docs/image.md) :
# Debian 13 « trixie » figée par son empreinte (la même que les autres images du hub, relevé du 22/12/2026 ; celle de
# caster/Dockerfile suit le dépôt du caster), gcc-14, options durcies du Makefile du caster.
# WAMR 2.4.6 est téléchargé à la construction depuis son dépôt d'origine, commit et empreinte
# SHA-256 vérifiés (caster/outils/wamr.sh, caster/banc/wasm/sources.sh) : la construction demande
# un accès à github.com. git, cmake, g++ et patch restent dans l'étape de construction.
# Point d'entrée du hub (deploy/caster/entrypoint.sh) : configuration effective écrite au démarrage
# depuis deploy/caster/caster.yaml, fichiers produits par le back-office dans generated/.
ARG DEBIAN=debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979

FROM ${DEBIAN} AS construction
RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-14 make libc6-dev libevent-dev libssl-dev libjansson-dev libcrypt-dev libprotobuf-c-dev \
      ca-certificates git cmake g++ patch \
    && rm -rf /var/lib/apt/lists/*
# Seulement ce qui sert à construire build/caster (comme caster/.dockerignore).
COPY caster/Makefile /epinglee/
COPY caster/LICENSE caster/THIRD_PARTY.md /licences/
COPY caster/src /epinglee/src
COPY caster/proto /epinglee/proto
COPY caster/outils/wamr.sh caster/outils/wamr-compteur.patch /epinglee/outils/
COPY caster/banc/wasm/sources.sh /epinglee/banc/wasm/sources.sh
# Fichiers nommés un par un, sans joker : avec un joker, le contexte de construction (la racine du
# dépôt) est parcouru en entier, y compris les dossiers de données que seul le hub peut lire.
COPY tools/migration-caster/preparer.sh tools/migration-caster/src.patch \
     tools/migration-caster/src-avant.sha256 tools/migration-caster/src-apres.sha256 /migration/
WORKDIR /src
RUN sh /migration/preparer.sh /epinglee /src production \
    && make -j"$(nproc)" build/caster \
    && mkdir -p /sortie/doc/tiers \
    && cp /licences/LICENSE /licences/THIRD_PARTY.md /sortie/doc/ \
    && cp build/tiers/sources/wamr-src/LICENSE /sortie/doc/tiers/LICENSE.wamr \
    && cp build/tiers/sources/wamr-src.verifie /sortie/doc/tiers/wamr.verifie

FROM ${DEBIAN}
RUN apt-get update && apt-get install -y --no-install-recommends \
      libevent-core-2.1-7t64 libevent-extra-2.1-7t64 libevent-openssl-2.1-7t64 \
      libssl3t64 libjansson4 libprotobuf-c1 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home /nonexistent --shell /usr/sbin/nologin rtkc \
    && mkdir -p /etc/rtkc/generated && chown rtkc /etc/rtkc/generated
COPY --from=construction /src/build/caster /usr/local/sbin/caster
COPY --from=construction /sortie/doc /usr/share/doc/caster
COPY deploy/caster/entrypoint.sh /usr/local/bin/caster-entrypoint
COPY deploy/caster/sonde.sh /usr/local/bin/caster-sonde
RUN chmod 0755 /usr/local/bin/caster-entrypoint /usr/local/bin/caster-sonde
USER rtkc
EXPOSE 2101
# La sonde vise l'écouteur interne 2103 (administration), présent dans les trois modes de ports de Vigie et
# dans caster.yaml. Le port public 2101 est fermé en « 443 seulement » : le viser déclarait en panne un
# caster sain. caster-sonde vérifie ensuite que chaque port de la configuration effective est à l'écoute :
# un port public resté fermé alors qu'il est réglé est vu (essais : c/rtkc-hub/tests/test_castreg.c, deploy/caster/test-conf-hub.sh).
HEALTHCHECK --interval=15s --timeout=5s --start-period=10s --retries=3 \
  CMD bash -c '</dev/tcp/127.0.0.1/2103' && /usr/local/bin/caster-sonde || exit 1
ENTRYPOINT ["/usr/local/bin/caster-entrypoint"]
CMD ["/usr/local/sbin/caster", "-c", "/etc/rtkc/generated/caster.yaml"]
