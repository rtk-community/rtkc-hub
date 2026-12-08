# Station de RTK Community (édition conviviale) et Station de RTK Community Master (édition professionnelle).
# Deux images, un seul cœur :
#   docker build -f deploy/docker/station.Dockerfile --target station -t rtkc-station .
#   docker build -f deploy/docker/station.Dockerfile --target master  -t rtkc-station-master .
# arm64 (Raspberry Pi) et amd64 : docker buildx build --platform linux/arm64,linux/amd64 …
FROM rust:1-slim-trixie AS build
WORKDIR /src
COPY Cargo.toml Cargo.lock ./
COPY crates crates
# Les sources du dépôt sont re-datées avant la compilation : sans cela, Cargo peut juger à jour
# un binaire du cache /src/target plus récent que des sources venues d'un autre dossier
# (constaté sur le banc le 10/11/2026 : image « après » avec l'ancien gnss-ppp).
RUN --mount=type=cache,target=/usr/local/cargo/registry \
    --mount=type=cache,target=/src/target \
    find crates -name '*.rs' -exec touch {} + \
 && cargo build --release --locked -p rtkc-station \
      --bin rtkc-station --bin rtkc-station-master \
 && mkdir -p /out \
 && cp target/release/rtkc-station target/release/rtkc-station-master /out/

FROM debian:trixie-slim AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates tzdata \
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
