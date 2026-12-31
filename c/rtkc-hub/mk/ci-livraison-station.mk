# SPDX-License-Identifier: AGPL-3.0-or-later
# Version de la Station possédant le binaire d'essai de publication.
# STATION_DEPOT accepte un dépôt local, STATION_LIVRAISON un binaire déjà construit.
LIVRAISON_REV := 89f7ed923c8e14f7d8b3302367c60a9ae545e83d
LIVRAISON_DIR := $(abspath ../../target/station-livraison)
LIVRAISON_C := $(LIVRAISON_DIR)/$(LIVRAISON_REV)/c_port
LIVRAISON_BIN := $(LIVRAISON_C)/build/e2e-asan/rtkc-station-publication
# Pas $(MAKE) écrit dans la recette : « make -n » (sans-rust-check) la lancerait vraiment, avant que
# les sources de la Station soient là.
LIVRAISON_MAKE = $(MAKE)
STATION_LIVRAISON ?= $(LIVRAISON_BIN)

.PHONY: essai-livraison-station
check: essai-livraison-station
$(LIVRAISON_BIN):
	STATION_REV=$(LIVRAISON_REV) STATION_C23_DOSSIER="$(LIVRAISON_DIR)" sh ../../scripts/station-c23.sh >/dev/null
	MAKEFLAGS= $(LIVRAISON_MAKE) -j2 -C "$(LIVRAISON_C)" BUILD=build/e2e-asan CC=gcc-14 LDFLAGS=-fsanitize=address,undefined \
	  OPT='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all' \
	  build/e2e-asan/rtkc-station-publication

essai-livraison-station: $(B)/mh-backoffice-san $(STATION_LIVRAISON)
	tools/base_jetable.sh $(PYTHON) -I tools/essai_livraison_station.py $< "$(STATION_LIVRAISON)"
