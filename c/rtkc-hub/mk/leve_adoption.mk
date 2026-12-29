# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Adoption d'un levé absolu : acceptée, à confirmer ou refusée (docs/hub-c/adoption-leve.md),
# PROPRE AU HUB C. src/leve_adoption.c est la décision seule, sans base, HTTP ni JSON.
LEVE_AD_SRC = src/leve_adoption.c src/leve_adoption_texte.c
LEVE_AD_HDR = src/leve_adoption.h src/leve_adoption_texte.h
HUB_SRC += $(LEVE_AD_SRC)
ALL_C += tests/test_leve_adoption.c fuzz/fuzz_leve_adoption.c
FUZZ_TARGETS += fuzz_leve_adoption
fuzz: $(B)/fuzz_leve_adoption
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(LEVE_AD_SRC))
$(B)/mh-backoffice-san: $(LEVE_AD_SRC) $(LEVE_AD_HDR)

$(B)/test-leve-adoption-san: tests/test_leve_adoption.c $(LEVE_AD_SRC) $(LEVE_AD_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_leve_adoption.c $(LEVE_AD_SRC) src/buf.c -ljansson -lm -o $@
$(B)/test-leve-adoption-vg: tests/test_leve_adoption.c $(LEVE_AD_SRC) $(LEVE_AD_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_leve_adoption.c $(LEVE_AD_SRC) src/buf.c -ljansson -lm -o $@
$(B)/fuzz_leve_adoption: fuzz/fuzz_leve_adoption.c $(LEVE_AD_SRC) $(LEVE_AD_HDR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(LEVE_AD_SRC) src/buf.c -ljansson -lm -o $@

.PHONY: check-leve-adoption valgrind-leve-adoption vigie-leve-check
check: check-leve-adoption vigie-leve-check
check-leve-adoption: $(B)/test-leve-adoption-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-leve-adoption-san
valgrind: valgrind-leve-adoption
valgrind-leve-adoption: $(B)/test-leve-adoption-vg
	$(VG) $(B)/test-leve-adoption-vg
# Fiche d'une base : bouton « Adopter » d'un levé accepté, à confirmer, refusé. Réponses fabriquées.
vigie-leve-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-leve-adoption.cjs vigie $(B)/gen/vigie
