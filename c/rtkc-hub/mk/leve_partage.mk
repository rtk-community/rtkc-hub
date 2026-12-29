# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Sources du levé absolu communes au hub et à la Station, qui les copie octet pour octet
# (docs/hub-c/leve-partage.md). Elles ne demandent que le port du codec et du moteur (c_port), Jansson, zlib et
# la bibliothèque mathématique : ni PostgreSQL, ni libevent, ni OpenSSL, ni extension de la glibc.
#   make check-leve-partage   la liste se compile et se lie seule (gcc et clang), puis rend le même levé que mh-ppp
LEVE_PARTAGE = buf text json chrono ppp_cli ppp_post leve_outils leve_calcul
LEVE_PARTAGE_FICHIERS = $(foreach f,$(LEVE_PARTAGE),src/$(f).c src/$(f).h) src/compat.h src/mh_common.h
LEVE_PARTAGE_CC = gcc-14 clang-18
ALL_C += tests/leve_seul.c
# Copiées à part : un en-tête du hub absent de la liste n'y est pas trouvé.
.PHONY: check-leve-partage
check: check-leve-partage
check-leve-partage: $(GNSS_LIB) $(B)/mh-ppp $(B)/mh-gnss-sim
	@rm -f $(B)/leve-partage/src/*; mkdir -p $(B)/leve-partage/src; cp $(LEVE_PARTAGE_FICHIERS) $(B)/leve-partage/src/
	@set -e; d=$(B)/leve-partage; for cc in $(LEVE_PARTAGE_CC); do \
	  $$cc -I$$d/src -I$(CPORT_DIR)/include $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) tests/leve_seul.c \
	    $(patsubst %,$(B)/leve-partage/src/%.c,$(LEVE_PARTAGE)) $(CPORT_SRC) $(GNSS_LIB) -ljansson -lz -lm \
	    -o $$d/leve-seul-$$cc; \
	  echo "check-leve-partage : $$cc : $(words $(LEVE_PARTAGE)) sources, liées sans libpq, libevent ni OpenSSL"; \
	done
	$(PYTHON) -I tools/essai_leve_partage.py --sim $(B)/mh-gnss-sim --ppp $(B)/mh-ppp \
	  $(patsubst %,--seul $(B)/leve-partage/leve-seul-%,$(LEVE_PARTAGE_CC))
