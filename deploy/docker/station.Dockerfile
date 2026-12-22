# Station de RTK Community : un seul programme (la Station C23, c_port/station*), deux cibles d'image
# gardées pour la compatibilité (« master » lance le même programme sous son ancien nom) :
#   docker build -f deploy/docker/station.Dockerfile --target station -t rtkc-station .
#   docker build -f deploy/docker/station.Dockerfile --target master  -t rtkc-station-master .
# arm64 (Raspberry Pi) et amd64 : docker buildx build --platform linux/arm64,linux/amd64 …
# Depuis la sortie du Rust (étape 2, c_port/docs/station-sortie-du-rust.md), l'image ne contient plus
# la Station Rust. Programme lié à la glibc de Debian (« -gnu », comme l'ancien programme de
# l'image : les versions que le hub installe dans le volume restent du même genre).
# Image de base épinglée par empreinte (index multi-architecture), relevée le 22/12/2026 ;
# version lisible : debian:trixie-slim (Debian 13 « trixie »).
# Mise à jour : tools/images_epinglees.py (docs/images-epinglees.md).
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS build
RUN apt-get update && apt-get install -y --no-install-recommends gcc-14 make python3 pkg-config \
      libevent-dev libssl-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
# Ce que lit la construction de la Station C : c_port (sources, Makefile et ses fichiers inclus),
# la charte commune et l'ancienne interface (crates/, données seulement : rien n'y est compilé).
COPY crates crates
COPY c_port/Makefile c_port/Makefile
COPY c_port/rover/rover.mk c_port/rover/rover.mk
COPY c_port/include c_port/include
COPY c_port/src c_port/src
COPY c_port/engine c_port/engine
COPY c_port/tests c_port/tests
COPY c_port/station c_port/station
COPY c_port/station-antennes c_port/station-antennes
COPY c_port/station-appairage c_port/station-appairage
COPY c_port/station-chaines c_port/station-chaines
COPY c_port/station-cli c_port/station-cli
COPY c_port/station-diag c_port/station-diag
COPY c_port/station-majour c_port/station-majour
COPY c_port/station-miseenroute c_port/station-miseenroute
COPY c_port/station-reseau c_port/station-reseau
COPY c_port/station-rinex c_port/station-rinex
# gcc 14, -std=c23 -Wall -Wextra -Wpedantic -Werror (base obligatoire du port, AGENTS.md § 4 bis).
RUN make -s -C c_port -j"$(nproc)" CC=gcc-14 BUILD=/build /build/rtkc-station \
 && mkdir -p /out \
 && cp /build/rtkc-station /out/rtkc-station \
 && cp /build/rtkc-station /out/rtkc-station-master \
 && cmp /out/rtkc-station /out/rtkc-station-master

# debian:trixie-slim (Debian 13), même empreinte que la construction.
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS runtime
# Bibliothèques que lie la Station C (c_port/station-reseau/bibliotheques-c.tsv).
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates tzdata \
      libevent-2.1-7t64 libevent-extra-2.1-7t64 libevent-openssl-2.1-7t64 libssl3t64 zlib1g \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10002 --home /nonexistent --shell /usr/sbin/nologin \
         --groups dialout station \
    && mkdir -p /etc/rtkc-station /var/lib/rtkc-station \
    && chown station /var/lib/rtkc-station
# Lanceur des mises à jour par le hub (contrat 17) : lance bin/current du volume si le hub y a
# installé une version, sinon le binaire de l'image ; retour arrière si la nouvelle version ne
# confirme pas ; l'image l'emporte quand elle change. Le code 75 (« relance-moi ») est repris par
# « restart: unless-stopped ». Les versions du hub sont des binaires -gnu (comme celui de l'image).
COPY --chmod=0755 deploy/station/station-launcher.sh /usr/local/libexec/rtkc/station-launcher.sh
USER station
ENV RUST_LOG=info STATION_CONFIG=/etc/rtkc-station/station.toml \
    STATION_BASE_DIR=/var/lib/rtkc-station
EXPOSE 8080
ENTRYPOINT ["/usr/local/libexec/rtkc/station-launcher.sh"]

FROM runtime AS station
COPY --from=build /out/rtkc-station /usr/local/bin/
CMD ["/usr/local/bin/rtkc-station"]

FROM runtime AS master
COPY --from=build /out/rtkc-station /out/rtkc-station-master /usr/local/bin/
CMD ["/usr/local/bin/rtkc-station-master"]
