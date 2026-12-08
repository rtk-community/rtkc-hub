# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# OSNMA en lecture seule (Galileo), PROPRE AU HUB C : la Station joint à sa télémétrie l'état
# d'authentification que son récepteur calcule (clé `osnma`, acceptée seulement parce que le hub
# l'annonce dans `features`) ; le hub vérifie la forme, lève ou résout une alerte, et l'affiche
# (GET /api/v1/osnma, page Vigie « OSNMA »). Aucune commande n'est envoyée. Voir src/osnma_hub.h.
OS_PUR = src/osnma_hub.c
OS_HUB = src/osnma_hub.c src/routes_osnma.c
HUB_SRC += $(OS_HUB)
ALL_C += tests/test_osnma.c fuzz/fuzz_osnma.c
FUZZ_TARGETS += fuzz_osnma
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(OS_HUB))
$(B)/mh-backoffice-san: $(OS_HUB) src/osnma_hub.h

$(B)/test-osnma-san: tests/test_osnma.c $(OS_PUR) src/osnma_hub.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_osnma.c $(OS_PUR) -ljansson -lm -o $@
$(B)/test-osnma-vg: tests/test_osnma.c $(OS_PUR) src/osnma_hub.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_osnma.c $(OS_PUR) -ljansson -lm -o $@
$(B)/fuzz_osnma: fuzz/fuzz_osnma.c $(OS_PUR) src/osnma_hub.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(OS_PUR) -ljansson -lm -o $@

.PHONY: osnma-check osnma-valgrind fuzz-osnma
check: osnma-check
osnma-check: $(B)/test-osnma-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-osnma-san
valgrind: osnma-valgrind
osnma-valgrind: $(B)/test-osnma-vg
	$(VG) $(B)/test-osnma-vg
fuzz-osnma: $(B)/fuzz_osnma
	mkdir -p fuzz/corpus/fuzz_osnma
	$(B)/fuzz_osnma -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_osnma
