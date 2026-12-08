# Banc de comparaison gnss-engine / MRTKLIB : les deux moteurs et les scripts dans une image.
# À construire depuis la racine du dépôt :
#   docker build -f bench/mrtklib/Dockerfile -t rtkc-banc-mrtklib .
#   docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib jeux/geonet-3034.sh /resultats/geonet-3034
#   docker run --rm -v "$PWD/resultats:/resultats" -e WORK=/resultats/igs rtkc-banc-mrtklib jeux/igs.sh ZIM200CHE 2026 021
#   docker run --rm -v "$PWD/resultats:/resultats" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib jeux/lignes-de-base.sh
# MRTKLIB est épinglé au même commit que le service vbsd (v0.7.19, deploy/docker/vbsd.Dockerfile ;
# inventaire dans THIRD_PARTY.md).

FROM rust:1-slim-trixie AS gnss
WORKDIR /src
COPY Cargo.toml Cargo.lock ./
COPY crates crates
COPY docs/manuel docs/manuel
# Les sources du dépôt sont re-datées avant la compilation : sans cela, Cargo peut juger à jour
# un binaire du cache /src/target plus récent que des sources venues d'un autre dossier
# (constaté sur le banc le 10/11/2026 : image « après » avec l'ancien gnss-ppp).
RUN --mount=type=cache,target=/usr/local/cargo/registry \
    --mount=type=cache,target=/src/target \
    find crates -name '*.rs' -exec touch {} + \
 && cargo build --release --locked --bin gnss-ppp && cp target/release/gnss-ppp /gnss-ppp

# gnss-sim : paire simulée de l'essai hors ligne du jeu 4 (jeux/lignes-de-base-simule.sh).
RUN --mount=type=cache,target=/usr/local/cargo/registry \
    --mount=type=cache,target=/src/target \
    cargo build --release --locked --bin gnss-sim && cp target/release/gnss-sim /gnss-sim

# gnss-net : cœur réseau hors ligne (chantier C-4, étape 3 ; banc bench/reseau).
RUN --mount=type=cache,target=/usr/local/cargo/registry \
    --mount=type=cache,target=/src/target \
    cargo build --release --locked --bin gnss-net && cp target/release/gnss-net /gnss-net

FROM debian:trixie-slim AS mrtk
ARG MRTKLIB_REPO=https://github.com/h-shiono/MRTKLIB.git
ARG MRTKLIB_COMMIT=84fca367d749946c5cf83b8fc8eda0e65e4e5827
# MRTKLIB v0.7.19 (30/11/2026), le même commit que deploy/docker/vbsd.Dockerfile.
# Règle : toujours la dernière version publiée.
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake git ca-certificates liblapack-dev libblas-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /opt
RUN git init -q mrtklib && cd mrtklib \
 && git fetch -q --depth 1 "$MRTKLIB_REPO" "$MRTKLIB_COMMIT" && git checkout -q FETCH_HEAD \
 && cmake -B build -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build build -j"$(nproc)" --target mrtk \
 && cp build/mrtk /usr/local/bin/mrtk && rm -rf build .git

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl gzip python3 python3-pip liblapack3 libblas3 \
    && pip install --no-cache-dir --break-system-packages hatanaka \
    && rm -rf /var/lib/apt/lists/*
# Configurations et données de test de MRTKLIB (jeu GEONET 3034) : MRTKLIB_SRC=/opt/mrtklib.
COPY --from=mrtk /opt/mrtklib /opt/mrtklib
COPY --from=mrtk /usr/local/bin/mrtk /usr/local/bin/mrtk
COPY --from=gnss /gnss-ppp /usr/local/bin/gnss-ppp
COPY --from=gnss /gnss-sim /usr/local/bin/gnss-sim
COPY --from=gnss /gnss-net /usr/local/bin/gnss-net
COPY bench/mrtklib /banc
# Banc du cœur réseau (bench/reseau/README.md) : /banc-reseau/coeur.py et ses jeux.
COPY bench/reseau /banc-reseau
WORKDIR /banc
ENV MRTKLIB_SRC=/opt/mrtklib
# Commit du dépôt dont vient gnss-ppp, écrit dans les résultats du jeu 4 :
#   docker build --build-arg MOTEUR_COMMIT="$(git rev-parse HEAD)" …
ARG MOTEUR_COMMIT=inconnu
ENV MOTEUR_COMMIT=$MOTEUR_COMMIT
ENTRYPOINT ["bash"]
