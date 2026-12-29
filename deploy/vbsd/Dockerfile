# SPDX-License-Identifier: AGPL-3.0-or-later
# Moteur du VBS (station virtuelle) : le service externe vbsd (millipede-vbs-service) lié à la
# bibliothèque MRTKLIB — Debian 13 « trixie ». Service facultatif de docker-compose.yml, profil
# « vbs-moteur », construit et lancé à part par installer.sh (guide : docs/guides/installer-vbs.md).
#
# Ce fichier et le reste de ce dossier (deploy/vbsd/) sont à nous. Le code de vbsd et de MRTKLIB n'est pas
# dans ce dépôt : la construction le récupère par git, en HTTPS, à un commit épinglé écrit en
# entier, et refuse tout autre commit. Aucun correctif n'est appliqué. Leurs deux fichiers de licence et
# celui de tomlc99, rangé dans MRTKLIB, sont gardés dans l'image (/usr/share/doc/vbsd). Inventaire : THIRD_PARTY.md (« Composants tiers
# compilés »). Suivi des versions : scripts/veille-outils.toml. MRTKLIB_COMMIT est aussi le commit
# de tiers/versions/mrtklib.ORIGINE (« tiers/tiers.sh verifier » refuse un écart).
#
# debian:trixie-slim, empreinte de l'index (amd64 et arm64) relevée le 22/12/2026
# (docs/images-epinglees.md).
# Versions épinglées, communes aux deux étages. MRTKLIB v0.7.21 (étiquette du dépôt d'origine).
ARG MRTKLIB_COMMIT=e71ec9f3f24af38b9817aa965d4efd93d9138c6a
ARG VBS_COMMIT=081071364d6a9316c9919f8f0cae96cf8ee5a2e7
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS build
ARG MRTKLIB_REPO=https://github.com/h-shiono/MRTKLIB.git
ARG MRTKLIB_COMMIT
ARG VBS_REPO=https://github.com/philippebourcier/millipede-vbs-service.git
ARG VBS_COMMIT
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake git ca-certificates liblapack-dev libblas-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
RUN git init -q MRTKLIB && cd MRTKLIB \
 && git fetch -q --depth 1 "$MRTKLIB_REPO" "$MRTKLIB_COMMIT" && git checkout -q FETCH_HEAD \
 && test "$(git rev-parse HEAD)" = "$MRTKLIB_COMMIT" \
 && cmake -B build -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build build -j"$(nproc)" --target mrtklib
# Depuis la v0.7.21, MRTKLIB lit les fichiers .gz avec zlib. Le Makefile de vbsd ne la lie pas : -lz est
# donné ici, à côté de la bibliothèque, sans toucher au code de l'auteur.
RUN git init -q millipede-vbs-service && cd millipede-vbs-service \
 && git fetch -q --depth 1 "$VBS_REPO" "$VBS_COMMIT" && git checkout -q FETCH_HEAD \
 && test "$(git rev-parse HEAD)" = "$VBS_COMMIT" \
 && cd vbs-engine && make MRTKLIB_DIR=/src/MRTKLIB \
      MRTKLIB_LIB="/src/MRTKLIB/build/libmrtklib.a -lz" -j"$(nproc)" tools/vbsd

FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
RUN apt-get update && apt-get install -y --no-install-recommends \
      liblapack3 libblas3 zlib1g ca-certificates tzdata \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10002 --home /nonexistent --shell /usr/sbin/nologin vbs \
    && mkdir -p /etc/vbs /var/lib/vbs/bin /var/log/vbsd /usr/local/lib/vbsd \
    && chown vbs /var/lib/vbs/bin /var/log/vbsd
COPY --from=build /src/millipede-vbs-service/vbs-engine/tools/vbsd /usr/local/bin/vbsd
COPY --from=build /src/millipede-vbs-service/LICENSE /usr/share/doc/vbsd/LICENSE
COPY --from=build /src/MRTKLIB/LICENSE /usr/share/doc/vbsd/LICENSE.mrtklib
# tomlc99 : composant d'un autre projet rangé dans MRTKLIB avec son propre fichier de licence
# (tiers/versions/mrtklib.MANIFESTE.sha256). La construction échoue s'il manque.
COPY --from=build /src/MRTKLIB/src/core/tomlc99/LICENSE /usr/share/doc/vbsd/LICENSE.tomlc99
COPY deploy/vbsd/entrypoint.sh /usr/local/bin/vbsd-entrypoint
COPY deploy/vbsd/journal.sh deploy/vbsd/supervision.sh deploy/reserve-disque.sh c/rtkc-hub/src/disque_reserve.h /usr/local/lib/vbsd/
RUN chmod 0755 /usr/local/bin/vbsd-entrypoint \
    && chmod 0644 /usr/local/lib/vbsd/journal.sh /usr/local/lib/vbsd/supervision.sh
# Versions dites au hub par le lanceur (moteur-etat.json). VBS_RECETTE : empreinte de ce dossier,
# donnée par installer.sh, qui ne reconstruit l'image que si elle change.
ARG MRTKLIB_COMMIT
ARG VBS_COMMIT
ENV VBSD_COMMIT=$VBS_COMMIT MRTKLIB_COMMIT=$MRTKLIB_COMMIT
ARG VBS_RECETTE=
LABEL rtkc.vbs.recette=$VBS_RECETTE
USER vbs
EXPOSE 2102
ENTRYPOINT ["/usr/local/bin/vbsd-entrypoint"]
