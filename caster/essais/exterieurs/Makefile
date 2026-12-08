# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essais extérieurs du caster (boîte noire, 127.0.0.1 seulement). Rien ici n'est joué à chaque PR :
# à la main, ou une fois par semaine (.github/workflows/essais-exterieurs.yml).
#
#   make -C essais/exterieurs tout            # tout rejouer, sauf l'endurance de 24 h (environ 1 h)
#   make -C essais/exterieurs compatibilite   # vrais logiciels de rovers et de bases (12 min)
#   make -C essais/exterieurs charge          # paliers de 100 à 10 000 rovers (25 min)
#   make -C essais/exterieurs charge-pi4      # les mêmes, caster bridé par cgroup (root, cgroup v1)
#   make -C essais/exterieurs endurance       # lance 24 h à 1 000 rovers et rend la main
#   make -C essais/exterieurs resistance      # abus par le réseau et fuzz (15 min)
#   make -C essais/exterieurs rapports        # récrit charge.md et resistance.md depuis resultats/

PYTHON ?= python3
CC_C23 ?= gcc-14
RACINE := ../..

.PHONY: tout caster outils chargeur compatibilite charge charge-pi4 endurance resistance rapports

tout: compatibilite charge resistance

# Le caster est construit depuis les sources du dépôt, par son propre Makefile, sans y toucher.
caster:
	$(MAKE) -C $(RACINE) build/caster

outils:
	sh outils.sh

compatibilite: caster outils
	$(PYTHON) compatibilite.py

# Générateur de charge : mêmes exigences que le caster (C23, aucun avertissement).
chargeur: .outils/chargeur
.outils/chargeur: chargeur.c
	mkdir -p .outils
	$(CC_C23) -std=c23 -Wall -Wextra -Wpedantic -Werror -O2 chargeur.c -lm -o $@

charge: caster chargeur
	$(PYTHON) charge.py paliers

charge-pi4: caster chargeur
	$(PYTHON) charge.py paliers --pi4

endurance: caster chargeur
	$(PYTHON) charge.py endurance --heures 24

resistance: caster
	$(PYTHON) resistance.py

rapports:
	$(PYTHON) charge.py rapport
	$(PYTHON) resistance.py --rapport
