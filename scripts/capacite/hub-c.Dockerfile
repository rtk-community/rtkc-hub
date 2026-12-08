# SPDX-License-Identifier: AGPL-3.0-or-later
# Image d'essai du hub C pour la mesure de capacité (scripts/capacite/palier.sh, HUB=c).
#
# L'image livrée (deploy/docker/hub.Dockerfile) contient le hub Rust. Celle-ci part de l'image
# livrée et y remplace le back-office et le contrôle qualité par les programmes C de
# c/rtkc-hub, sous les mêmes noms : la pile Docker du dépôt s'en sert sans changement.
# Image d'essai seulement : elle n'est pas un mode de livraison.
#
#   docker build -f scripts/capacite/hub-c.Dockerfile -t rtkc-hub/hub-c:local .
FROM debian:trixie-slim AS construction
RUN apt-get update && apt-get install -y --no-install-recommends gcc-14 libc6-dev make python3 \
      libevent-dev libssl-dev libpq-dev libjansson-dev libargon2-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Cargo.toml ./
COPY c_port/include c_port/include
COPY c_port/src c_port/src
COPY c_port/engine/src c_port/engine/src
COPY c/rtkc-hub c/rtkc-hub
RUN make -C c/rtkc-hub -j"$(nproc)" build/mh-backoffice build/mh-poller build/mh-qc

FROM rtkc-hub/hub:local
USER root
RUN apt-get update && apt-get install -y --no-install-recommends \
      libevent-2.1-7t64 libevent-openssl-2.1-7t64 libevent-pthreads-2.1-7t64 libssl3t64 libpq5 \
      libjansson4 libargon2-1 zlib1g \
    && rm -rf /var/lib/apt/lists/*
COPY --from=construction /src/c/rtkc-hub/build/mh-backoffice /usr/local/bin/backoffice
COPY --from=construction /src/c/rtkc-hub/build/mh-qc /usr/local/bin/gnss-qc
COPY --from=construction /src/c/rtkc-hub/build/mh-poller /usr/local/bin/mh-poller
COPY crates/hub/migrations /usr/share/rtkc-hub/migrations
COPY crates/hub/static /usr/share/rtkc-hub/static
COPY crates/charte/charte.css /usr/share/rtkc-hub/charte.css
# Police des titres et sa licence : lues à côté de la charte ; sans elles le hub C refuse de démarrer.
COPY crates/charte/polices /usr/share/rtkc-hub/polices
COPY docs/manuel /usr/share/rtkc-hub/manuel
ENV MH_POLLER=/usr/local/bin/mh-poller
USER rtkc
