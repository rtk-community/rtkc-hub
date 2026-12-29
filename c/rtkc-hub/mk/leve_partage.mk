# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Sources du levé absolu communes au hub et à la Station, qui les copie octet pour octet
# (docs/hub-c/leve-partage.md). Elles ne demandent que le port du codec et du moteur (c_port), Jansson, zlib et
# la bibliothèque mathématique : ni PostgreSQL, ni libevent, ni OpenSSL, ni extension de la glibc.
#   make check-leve-partage   la liste se compile et se lie seule (gcc et clang), puis rend le même levé que mh-ppp ;
#                             règle N de bout en bout sur des mesures simulées
LEVE_PARTAGE = buf text json chrono ppp_cli ppp_post leve_outils leve_calcul leve_controle leve_adoption \
               leve_adoption_texte
LEVE_PARTAGE_FICHIERS = $(foreach f,$(LEVE_PARTAGE),src/$(f).c src/$(f).h) src/compat.h src/mh_common.h \
                       src/leve_controle_raisons.def
LEVE_PARTAGE_CC = gcc-14 clang-18
ALL_C += tests/leve_seul.c tests/leve_ciel.c tools/mh_leve_regles.c
LEVE_PARTAGE_SRC = $(patsubst %,src/%.c,$(LEVE_PARTAGE))
# Règle N en ligne de commande, pour les scripts de l'épreuve (scripts/leve-absolu/regles.py).
all: $(B)/mh-leve-regles
$(B)/mh-leve-regles: tools/mh_leve_regles.c $(LEVE_PARTAGE_SRC) src/leve_controle_raisons.def $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) $< $(LEVE_PARTAGE_SRC) $(CPORT_SRC) $(GNSS_LIB) -ljansson -lz -lm -o $@
$(B)/mh-leve-regles-san: tools/mh_leve_regles.c $(LEVE_PARTAGE_SRC) src/leve_controle_raisons.def $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(LEVE_PARTAGE_SRC) $(CPORT_SRC) $(GNSS_LIB_SAN) -ljansson -lz -lm -o $@
# Ciel fabriqué d'une journée entière : heure de départ et déplacement de l'antenne choisis.
$(B)/leve-ciel: tests/leve_ciel.c $(GNSS_SIM_LIB_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) -Wl,--wrap=ge_sim_world_new $< $(GNSS_SIM_LIB_SRC) \
	  $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/leve-seul: tests/leve_seul.c $(LEVE_PARTAGE_SRC) src/leve_controle_raisons.def $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) $< $(LEVE_PARTAGE_SRC) $(CPORT_SRC) $(GNSS_LIB) -ljansson -lz -lm -o $@
# Copiées à part : un en-tête du hub absent de la liste n'y est pas trouvé.
.PHONY: check-leve-partage essai-leve-journee
check: check-leve-partage
check-leve-partage: $(GNSS_LIB) $(B)/mh-ppp $(B)/mh-gnss-sim $(B)/mh-leve-regles
	@rm -f $(B)/leve-partage/src/*; mkdir -p $(B)/leve-partage/src; cp $(LEVE_PARTAGE_FICHIERS) $(B)/leve-partage/src/
	@set -e; d=$(B)/leve-partage; for cc in $(LEVE_PARTAGE_CC); do \
	  $$cc -I$$d/src -I$(CPORT_DIR)/include $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) tests/leve_seul.c \
	    $(patsubst %,$(B)/leve-partage/src/%.c,$(LEVE_PARTAGE)) $(CPORT_SRC) $(GNSS_LIB) -ljansson -lz -lm \
	    -o $$d/leve-seul-$$cc; \
	  echo "check-leve-partage : $$cc : $(words $(LEVE_PARTAGE)) sources, liées sans libpq, libevent ni OpenSSL"; \
	done
	$(PYTHON) -I tools/essai_leve_partage.py --sim $(B)/mh-gnss-sim --ppp $(B)/mh-ppp \
	  $(patsubst %,--seul $(B)/leve-partage/leve-seul-%,$(LEVE_PARTAGE_CC))
	$(PYTHON) -I tools/essai_leve_regles.py --sim $(B)/mh-gnss-sim --seul $(B)/leve-partage/leve-seul-gcc-14 \
	  --regles $(B)/mh-leve-regles
# Journées entières fabriquées (environ deux minutes) : ce que la règle N doit accepter, et ce qu'elle doit voir.
check-leve-partage: essai-leve-journee
essai-leve-journee: $(B)/leve-ciel $(B)/leve-seul
	$(PYTHON) -I tools/essai_leve_journee.py --ciel $(B)/leve-ciel --seul $(B)/leve-seul
