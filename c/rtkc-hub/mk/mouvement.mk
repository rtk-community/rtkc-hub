# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Mouvement des bases (décision D7 du propriétaire du 16/12/2026), PROPRE AU HUB C : vitesse de
# chaque base tirée de base_ppp, comparée à ses voisines, ou à la plaque ITRF2014-PMM faute de
# voisines. Protocole gelé : docs/hub-c/mouvement-bases-protocole.md.
MV_PUR = src/mouvement.c ../../c_port/src/gc_geo.c
MV_HUB = src/mouvement.c src/routes_bases_mouvement.c
HUB_SRC += $(MV_HUB)
ALL_C += tests/test_mouvement.c fuzz/fuzz_mouvement.c
FUZZ_TARGETS += fuzz_mouvement
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(MV_HUB))
$(B)/mh-backoffice-san: $(MV_HUB) src/mouvement.h

$(B)/test-mouvement-san: tests/test_mouvement.c $(MV_PUR) src/mouvement.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_mouvement.c $(MV_PUR) -lm -o $@
$(B)/test-mouvement-vg: tests/test_mouvement.c $(MV_PUR) src/mouvement.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_mouvement.c $(MV_PUR) -lm -o $@
$(B)/fuzz_mouvement: fuzz/fuzz_mouvement.c $(MV_PUR) src/mouvement.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(MV_PUR) -lm -o $@

# Positions journalières des bases (base_position_daily ; décision du propriétaire du 16/12/2026) :
# hub C seul sur une base jetable ; 200 jours semés, résumés par mh-hubctl purge avant la purge du
# détail à 30 jours ; mouvement identique et toujours mesuré ; réglage de 120 à 3 650 jours, droits,
# journal, purge à la durée réglée.
.PHONY: essai-positions-bases
essai-positions-bases: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_positions_bases.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

.PHONY: mouvement-check mouvement-valgrind fuzz-mouvement
check: mouvement-check
mouvement-check: $(B)/test-mouvement-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-mouvement-san
valgrind: mouvement-valgrind
mouvement-valgrind: $(B)/test-mouvement-vg
	$(VG) $(B)/test-mouvement-vg
fuzz-mouvement: $(B)/fuzz_mouvement
	mkdir -p fuzz/corpus/fuzz_mouvement
	$(B)/fuzz_mouvement -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_mouvement
