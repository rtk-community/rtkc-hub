# SPDX-License-Identifier: AGPL-3.0-or-later
# Hub (back-office, tâches de fond, QC, transformations, PPP, SSR, simulateur, hubctl, hub-host,
# serveur MCP) : programmes C23 de c/rtkc-hub — Debian 13 « trixie ».
#
# Sortie du Rust du hub, étape 2 (docs/hub-c/sortie-du-rust.md) : l'image ne contient plus que le
# hub C. Les programmes gardent les noms des anciens programmes Rust (/usr/local/bin/backoffice,
# gnss-qc…) : docker-compose.yml, deploy/ et les scripts de l'hôte ne changent pas de commande.
# Le serveur MCP est installé une seule fois dans /usr/local/bin/rtkc-mcp.
# Le hub lit les migrations, l'ancienne interface, la charte, les polices et le manuel
# dans /usr/share/rtkc-hub par défaut (src/config.c). L'essai
# « make -C c/rtkc-hub essai-image » relit les COPY ci-dessous et démarre le hub avec eux.
#
#   docker build -f deploy/docker/hub.Dockerfile -t rtkc-hub/hub:local .
# Récupérer séparément les symboles de cette construction avec la cible diagnostic.
# Voir docs/exploitation/symboles-hub.md. Aucun changement de CFLAGS.
# Image de base épinglée par empreinte (index multi-architecture), relevée le 22/12/2026 ;
# version lisible : debian:trixie-slim (Debian 13 « trixie »).
# Mise à jour : tools/images_epinglees.py (docs/images-epinglees.md).
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS construction
RUN apt-get update && apt-get install -y --no-install-recommends gcc-14 libc6-dev make \
      libevent-dev libssl-dev libpq-dev libjansson-dev libargon2-dev zlib1g-dev curl ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
# Leaflet, ECharts et MapLibre : pas dans le dépôt. Téléchargés ici, chaque empreinte vérifiée ; au
# moindre écart ou sans réseau, la construction s'arrête et le hub en service reste en place. Le cache
# de BuildKit les garde d'une construction à l'autre (pas avec « --no-cache », qui les retélécharge).
COPY tiers/bibliotheques.sh tiers/
COPY tiers/leaflet tiers/leaflet
COPY tiers/echarts tiers/echarts
COPY tiers/maplibre tiers/maplibre
RUN --mount=type=cache,id=rtkc-tiers,target=/cache \
    TIERS_CACHE=/cache TIERS_STATIC=/src/crates/hub/static tiers/bibliotheques.sh leaflet echarts maplibre
COPY c_port/include c_port/include
COPY c_port/src c_port/src
COPY c_port/engine/src c_port/engine/src
COPY c_port/vigie c_port/vigie
# c/rtkc-hub/VERSION : numéro du hub, donné aux programmes livrés par MH_VERSION_NUM (sans lui,
# le Makefile donne le numéro des références figées du Rust, celui des preuves).
COPY c/rtkc-hub c/rtkc-hub
# Construction propre : un build/ venu du dossier de travail (pas de .dockerignore) est effacé.
RUN rm -rf c/rtkc-hub/build \
 && make -C c/rtkc-hub -j"$(nproc)" CC=gcc-14 MH_VERSION_NUM="$(cat c/rtkc-hub/VERSION)" all \
 && mkdir -p /out \
 && cd c/rtkc-hub/build \
 && cp mh-backoffice /out/backoffice && cp mh-poller /out/mh-poller \
 && cp mh-qc /out/gnss-qc && cp mh-transform /out/gnss-transform \
 && cp mh-ppp /out/gnss-ppp && cp mh-ssr /out/gnss-ssr && cp mh-gnss-sim /out/gnss-sim \
 && cp mh-hubctl /out/hubctl && cp mh-sauvegarde mh-sauvegarde-sql /out/ \
 && cp mh-host /out/hub-host \
 && cp mh-mcp /out/rtkc-mcp

COPY deploy/docker/symboles-hub.sh /src/symboles-hub.sh
RUN sh /src/symboles-hub.sh /out /diagnostic "$(cat /src/c/rtkc-hub/VERSION)"
# Empreintes relues par deploy/update.sh : après la séparation des symboles, qui change les programmes.
RUN cd /out && sha256sum * > .programmes.sha256

FROM scratch AS diagnostic
COPY --from=construction /diagnostic/ /

# debian:trixie-slim (Debian 13), même empreinte que la construction.
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
# liblapack3/libblas3 : pour lancer « vbsd --decide » (binaire déposé par le conteneur vbsd).
# /var/lib/hub/fond-carte : cache du fond de carte OpenFreeMap de Vigie (MH_FOND_CARTE_DIR ; réglage allumé d'origine).
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates tzdata liblapack3 libblas3 \
      libevent-2.1-7t64 libevent-core-2.1-7t64 libevent-openssl-2.1-7t64 libevent-pthreads-2.1-7t64 \
      libssl3t64 libpq5 \
      libjansson4 libargon2-1 zlib1g \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home /nonexistent --shell /usr/sbin/nologin rtkc \
    && mkdir -p /etc/rtkc/generated /etc/vbs /var/lib/hub/ginan /var/lib/hub/fond-carte \
    && chown rtkc /etc/rtkc/generated /etc/vbs /var/lib/hub/ginan /var/lib/hub/fond-carte \
    && chmod 700 /var/lib/hub/fond-carte
COPY --from=construction /out/ /usr/local/bin/
# Données du hub (tant que le hub Rust existe, migrations et ancienne interface restent dans
# crates/hub ; elles passent dans c/rtkc-hub à l'étape 4 de la sortie du Rust).
COPY crates/hub/migrations /usr/share/rtkc-hub/migrations
COPY crates/hub/static /usr/share/rtkc-hub/static
# Les bibliothèques vérifiées à la construction, et elles seules.
RUN rm -rf /usr/share/rtkc-hub/static/vendor
COPY --from=construction /src/crates/hub/static/vendor /usr/share/rtkc-hub/static/vendor
COPY crates/charte/charte.css /usr/share/rtkc-hub/charte.css
# Police des titres et sa licence : lues à côté de la charte ; sans elles le hub C refuse de démarrer.
COPY crates/charte/polices /usr/share/rtkc-hub/polices
COPY docs/manuel /usr/share/rtkc-hub/manuel
# Fiches d'incident (/manuel/incidents/…), à côté du manuel comme dans docs/ ; sans elles le hub démarre quand même.
COPY docs/exploitation/incidents /usr/share/rtkc-hub/exploitation/incidents
# Licence du hub et inventaire des composants extérieurs, avec leurs mentions de licence.
COPY LICENSE THIRD_PARTY.md /usr/share/doc/rtkc-hub/
# COPY garde les droits des sources : avec un umask strict, le compte rtkc ne pourrait pas les lire.
RUN chmod -R a+rX /usr/share/rtkc-hub /usr/share/doc/rtkc-hub
USER rtkc
# Tâches de fond (collecte des sessions, sourcetables) : programme à part lancé par le back-office.
ENV MH_POLLER=/usr/local/bin/mh-poller
ENV MH_LOG=info
EXPOSE 8080
CMD ["/usr/local/bin/backoffice"]
