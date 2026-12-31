# SPDX-License-Identifier: AGPL-3.0-or-later
# Image d'essai du hub RUST pour la mesure de capacité (scripts/capacite/palier.sh, HUB=rust).
#
# L'image livrée (deploy/docker/hub.Dockerfile) contient le hub C depuis la sortie du Rust
# (étape 2, docs/hub-c/sortie-du-rust.md). Celle-ci garde l'ancienne image Rust, telle quelle, pour
# comparer les deux hubs tant que crates/hub existe ; elle part avec lui (étape 4).
# Image d'essai seulement : elle n'est pas un mode de livraison.
#
#   docker build -f scripts/capacite/hub-rust.Dockerfile -t rtkc-hub/hub-rust:local .
# Image de base épinglée par empreinte (index multi-architecture), relevée le 22/12/2026 ;
# version lisible : rust:1-slim-trixie (Rust 1.x sur Debian 13).
# Mise à jour : tools/images_epinglees.py (docs/images-epinglees.md).
FROM rust:1-slim-trixie@sha256:bdf548b9314415469f081d13981d641e7720fb716ca288af2006993cdf8fd819 AS build
WORKDIR /src
RUN apt-get update && apt-get install -y --no-install-recommends curl ca-certificates && rm -rf /var/lib/apt/lists/*
# Bibliothèques des pages, que crates/hub/build.rs prépare avant la compilation.
COPY tiers tiers
COPY Cargo.toml Cargo.lock ./
COPY crates crates
# Manuel servi par le back-office (page Aide), inclus à la compilation.
COPY docs/manuel docs/manuel
# Caches BuildKit : registre et cible conservés entre deux constructions (utile sur Raspberry Pi).
# Les sources du dépôt sont re-datées avant la compilation : sans cela, Cargo peut juger à jour
# un binaire du cache /src/target plus récent que des sources venues d'un autre dossier
# (constaté sur le banc le 10/11/2026 : image « après » avec l'ancien gnss-ppp).
RUN --mount=type=cache,target=/usr/local/cargo/registry \
    --mount=type=cache,target=/src/target \
    find crates -name '*.rs' -exec touch {} + \
 && cargo build --release --locked \
      --bin backoffice --bin gnss-qc --bin gnss-transform --bin gnss-ppp --bin gnss-ssr --bin gnss-sim --bin hubctl --bin hub-host --bin rtkc-mcp \
 && mkdir -p /out \
 && cp target/release/backoffice target/release/gnss-qc target/release/gnss-transform target/release/gnss-ppp target/release/gnss-ssr target/release/gnss-sim target/release/hubctl target/release/hub-host target/release/rtkc-mcp /out/

# debian:trixie-slim (Debian 13), relevée le 22/12/2026.
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
# liblapack3/libblas3 : pour lancer « vbsd --decide » (binaire déposé par le conteneur vbsd).
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates tzdata liblapack3 libblas3 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home /nonexistent --shell /usr/sbin/nologin rtkc \
    && mkdir -p /etc/rtkc/generated /etc/vbs /var/lib/hub/ginan \
    && chown rtkc /etc/rtkc/generated /etc/vbs /var/lib/hub/ginan
COPY --from=build /out/ /usr/local/bin/
USER rtkc
ENV RUST_LOG=info
EXPOSE 8080
CMD ["/usr/local/bin/backoffice"]
