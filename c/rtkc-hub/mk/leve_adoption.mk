# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Adoption d'un levé absolu : acceptée, à confirmer ou refusée (docs/hub-c/adoption-leve.md),
# PROPRE AU HUB C ET À LA STATION. Décision : src/leve_controle.c ; raisons : src/leve_controle_raisons.def.
LEVE_AD_SRC = src/leve_adoption.c src/leve_adoption_texte.c src/leve_controle.c
LEVE_AD_HDR = src/leve_adoption.h src/leve_adoption_texte.h src/leve_controle.h src/leve_controle_raisons.def
HUB_SRC += $(LEVE_AD_SRC)
HUB_HDR += src/leve_controle_raisons.def
# Ce que demandent la décision et ses textes : port du codec et du moteur, Jansson.
LEVE_AD_TEST_SRC = $(LEVE_AD_SRC) src/leve_outils.c src/text.c src/chrono.c src/buf.c $(CPORT_SRC)
ALL_C += tests/test_leve_adoption.c tests/test_leve_mesures.c fuzz/fuzz_leve_adoption.c fuzz/fuzz_leve_controle.c
FUZZ_TARGETS += fuzz_leve_adoption fuzz_leve_controle
fuzz: $(B)/fuzz_leve_adoption $(B)/fuzz_leve_controle
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(LEVE_AD_SRC))
$(B)/mh-backoffice-san: $(LEVE_AD_SRC) $(LEVE_AD_HDR)

$(B)/test-leve-adoption-san: tests/test_leve_adoption.c $(LEVE_AD_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_leve_adoption.c $(LEVE_AD_TEST_SRC) $(GNSS_LIB_SAN) -ljansson -lm -o $@
$(B)/test-leve-adoption-vg: tests/test_leve_adoption.c $(LEVE_AD_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_leve_adoption.c $(LEVE_AD_TEST_SRC) $(GNSS_LIB) -ljansson -lm -o $@
$(B)/fuzz_leve_adoption $(B)/fuzz_leve_controle: $(B)/%: fuzz/%.c $(LEVE_AD_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(LEVE_AD_TEST_SRC) $(GNSS_LIB_FUZZ) -ljansson -lm -o $@

$(B)/test-leve-mesures-san: tests/test_leve_mesures.c $(LEVE_AD_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_leve_mesures.c $(LEVE_AD_TEST_SRC) $(GNSS_LIB_SAN) -Wl,--wrap=malloc -ljansson -lm -o $@
$(B)/test-leve-mesures-vg: tests/test_leve_mesures.c $(LEVE_AD_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_leve_mesures.c $(LEVE_AD_TEST_SRC) $(GNSS_LIB) -Wl,--wrap=malloc -ljansson -lm -o $@

# Première règle (« H » du protocole de l'épreuve), telle qu'au commit b565f496 : elle ne décide plus rien au hub, et
# sert seulement au script qui la compare à la règle N.
$(B)/test-leve-regle-h-san: tests/test_leve_regle_h.c tools/regle-h/leve_adoption.c tools/regle-h/leve_adoption.h | $(B)
	$(CC) -Itools/regle-h $(CPPFLAGS) $(WARN) $(SAN) tests/test_leve_regle_h.c tools/regle-h/leve_adoption.c -lm -o $@

.PHONY: check-leve-adoption valgrind-leve-adoption vigie-leve-check
check: check-leve-adoption vigie-leve-check
check-leve-adoption: $(B)/test-leve-adoption-san $(B)/test-leve-mesures-san $(B)/test-leve-regle-h-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-leve-adoption-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-leve-mesures-san
	$(B)/test-leve-regle-h-san
valgrind: valgrind-leve-adoption
valgrind-leve-adoption: $(B)/test-leve-adoption-vg $(B)/test-leve-mesures-vg
	$(VG) $(B)/test-leve-adoption-vg
	$(VG) $(B)/test-leve-mesures-vg
# Fiche d'une base : bouton « Adopter » d'un levé accepté, à confirmer, refusé. Réponses fabriquées.
vigie-leve-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-leve-adoption.cjs vigie $(B)/gen/vigie
