# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Position calculée par la Station (contrat docs/contrat-api/24-position-calculee.md), PROPRE AU
# HUB C : la Station envoie, le hub compare aux bases voisines. Migration 0206.
PC_PUR = src/position_calculee.c
PC_TOUR = src/position_calculee.c src/position_calculee_db.c
PC_HUB = $(PC_TOUR) src/routes_position_calculee.c
HUB_SRC += $(PC_HUB)
# La tâche de la minute est dans mh-poller seul (poller_main.c), sans les routes. ppp.c et
# leve_outils.c, dont elle se sert, y sont déjà (POLLER_SEUL_SRC).
POLLER_SEUL_SRC += $(PC_TOUR)
$(B)/mh-poller: $(patsubst src/%.c,$(B)/%.o,$(PC_TOUR))
$(B)/mh-poller-san: $(PC_TOUR) src/position_calculee.h src/position_calculee_db.h
ALL_C += tests/test_position_calculee.c fuzz/fuzz_position_calculee.c
FUZZ_TARGETS += fuzz_position_calculee
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(PC_HUB))
$(B)/mh-backoffice-san: $(PC_HUB) src/position_calculee.h src/position_calculee_db.h

$(B)/test-position-calculee-san: tests/test_position_calculee.c $(PC_PUR) src/position_calculee.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_position_calculee.c $(PC_PUR) -ljansson -lm -o $@
$(B)/test-position-calculee-vg: tests/test_position_calculee.c $(PC_PUR) src/position_calculee.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_position_calculee.c $(PC_PUR) -ljansson -lm -o $@
$(B)/fuzz_position_calculee: fuzz/fuzz_position_calculee.c $(PC_PUR) src/position_calculee.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PC_PUR) -ljansson -lm -o $@

# De bout en bout, hub C seul sur une base jetable (127.0.0.1) : cas d'essai du contrat 24.
.PHONY: essai-position-calculee
essai-position-calculee: $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_position_calculee.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san

.PHONY: position-calculee-check position-calculee-valgrind fuzz-position-calculee
check: position-calculee-check essai-position-calculee
position-calculee-check: $(B)/test-position-calculee-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-position-calculee-san
valgrind: position-calculee-valgrind
position-calculee-valgrind: $(B)/test-position-calculee-vg
	$(VG) $(B)/test-position-calculee-vg
fuzz-position-calculee: $(B)/fuzz_position_calculee
	mkdir -p fuzz/corpus/fuzz_position_calculee
	$(B)/fuzz_position_calculee -max_total_time=$(FUZZ_SECONDS) -max_len=20000 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_position_calculee
