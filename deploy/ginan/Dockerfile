# Ginan (PEA) construit depuis les sources, pour x86_64 **et arm64** (Raspberry Pi 5, Orange Pi 5),
# **avec MongoDB** : la publication SSR de Ginan passe par MongoDB (le filtre y écrit les
# précurseurs des corrections, l'émetteur NTRIP les relit) ; un pea construit sans MongoDB publie
# un flux vide. Recette de Geoscience Australia (docker/ginan-env.Dockerfile, docker/Dockerfile de
# Ginan 4.1.4) : Ubuntu 24.04, pilote mongo-cxx r3.10.1 construit, libmongoc du système.
#
#   docker build -t rtkc/ginan:4.1.4 deploy/ginan
#
# Sur un serveur x86 (VPS), l'image officielle gnssanalysis/ginan:v4.1.4 convient telle quelle
# (même recette) ; celle-ci sert pour arm64 et pour garder la main sur la construction.
# Sur un Pi 5 (4 cœurs, 8 Go) : 1 à 2 h, -j2 (≈ 2 Go de RAM par processus de compilation).
# Non essayée dans la session d’un agent (pas de Docker) : la construction se vérifie elle-même
# (bibliothèques résolues par ldd, « pea -Y 1 » qui charge l'exécutable).
# Image de base épinglée par empreinte (index multi-architecture), relevée le 22/12/2026 ;
# version lisible : ubuntu:24.04 (Ubuntu 24.04 LTS « noble »).
# Mise à jour : tools/images_epinglees.py (docs/images-epinglees.md).
ARG BASE=ubuntu:24.04@sha256:541f4bc68ba6724c7bbf055e3f8e9fd1be134f690a5521a22e7904249ed82f09
FROM ${BASE} AS build
# Sources épinglées au commit : la construction s'arrête si l'étiquette ne mène plus à ce commit.
# Changer de version : donner l'étiquette et le commit ensemble, ici et dans THIRD_PARTY.md.
ARG GINAN_REPO=https://github.com/GeoscienceAustralia/ginan.git
ARG GINAN_REF=v4.1.4
ARG GINAN_COMMIT=5033996b279a4b128b70df9ecc6544cf0600248c
ARG MONGOCXX_REPO=https://github.com/mongodb/mongo-cxx-driver.git
ARG MONGOCXX_REF=r3.10.1
ARG MONGOCXX_COMMIT=feb0ae8a4f8d8ccab0ca7a80a5e95d39590911df
ARG BUILD_THREADS=2
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates git gcc g++ cmake make \
    libboost1.83-all-dev libeigen3-dev libopenblas-dev liblapack-dev liblapacke-dev \
    libssl-dev libnetcdf-dev libnetcdf-c++4-dev libncurses-dev libzstd-dev libgomp1 \
    libyaml-cpp-dev libmongoc-dev libbson-dev \
    && rm -rf /var/lib/apt/lists/*
# Pilote C++ de MongoDB (absent des dépôts Ubuntu), contre la libmongoc du système.
RUN git clone --depth 1 --branch ${MONGOCXX_REF} ${MONGOCXX_REPO} /tmp/mongocxx \
    && { [ "$(git -C /tmp/mongocxx rev-parse HEAD)" = "${MONGOCXX_COMMIT}" ] \
         || { echo "pilote MongoDB : ${MONGOCXX_REF} n'est pas le commit ${MONGOCXX_COMMIT}" >&2; exit 1; }; } \
    && cmake -S /tmp/mongocxx -B /tmp/mongocxx/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local \
    && cmake --build /tmp/mongocxx/build -j${BUILD_THREADS} \
    && cmake --install /tmp/mongocxx/build \
    && rm -rf /tmp/mongocxx
WORKDIR /ginan
RUN git clone --depth 1 --branch ${GINAN_REF} ${GINAN_REPO} . \
    && { [ "$(git rev-parse HEAD)" = "${GINAN_COMMIT}" ] \
         || { echo "Ginan : ${GINAN_REF} n'est pas le commit ${GINAN_COMMIT}" >&2; exit 1; }; } \
    && mkdir -p src/build && cd src/build \
    && cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_MONGODB=ON \
             -DENABLE_ARCHITECTURE_OPTIMISATION=OFF -DENABLE_OPTIMISATION=ON \
             -DENABLE_PARALLELISATION=ON -DBUILD_DOC=OFF .. 2>&1 | tee /tmp/cmake.log \
    && grep -q "MongoDB support enabled" /tmp/cmake.log \
    && make -j${BUILD_THREADS} pea
RUN mkdir -p /opt/mongocxx/lib \
    && cp -a /usr/local/lib/libmongocxx*.so* /usr/local/lib/libbsoncxx*.so* /opt/mongocxx/lib/

FROM ${BASE}
ARG DEBIAN_FRONTEND=noninteractive
# Boost et yaml-cpp sont liés statiquement (USE_STATIC_LIBS, défaut de Ginan) ; curl, wget et gzip pour
# produits.sh et les données d’exemple ; tini (init: true de compose) fourni par Docker.
RUN apt-get update && apt-get install -y --no-install-recommends \
    libopenblas0 liblapacke libyaml-cpp0.8 libncurses6 libgomp1 libmongoc-1.0-0 libbson-1.0-0 \
    libzstd1 libnetcdf-c++4-1 ca-certificates curl wget gzip \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /opt/mongocxx/lib/ /usr/local/lib/
COPY --from=build /ginan/bin/pea /usr/local/bin/pea
COPY --from=build /ginan/exampleConfigs /ginan/exampleConfigs
COPY --from=build /ginan/inputData /ginan/inputData
COPY --from=build /ginan/scripts/demoData /ginan/scripts/demoData
RUN ldconfig \
    && ! ldd /usr/local/bin/pea | grep -q "not found" \
    && pea -Y 1 > /ginan/pea-defaults.yaml
WORKDIR /ginan
ENV OPENBLAS_NUM_THREADS=2 OMP_NUM_THREADS=2
ENTRYPOINT ["pea"]
