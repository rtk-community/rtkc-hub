# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Règles automatiques des bases (décision D7 du propriétaire du 16/12/2026 ; page Vigie Bases ›
# Modération), PROPRES AU HUB C : cœur pur (src/bases_regles.c) et routes du back-office
# (src/routes_bases_regles.c ; migration 0164). Le respect par mh-poller (règle « muette »,
# poller.c), la surveillance (« position déplacée », watch_db.c), le VBS et Ginan (« base mobile »,
# vbs.c, ginan_db.c) ne lit que la base de données, en SQL littéral : ces binaires ne changent pas
# de sources. Essais unitaires (check, valgrind), fuzz du code reçu dans le chemin, essai de bout en
# bout sur une base jetable (127.0.0.1).
BR_PUR = src/bases_regles.c
BR_HUB = src/bases_regles.c src/routes_bases_regles.c
HUB_SRC += $(BR_HUB)
ALL_C += tests/test_bases_regles.c fuzz/fuzz_bases_regles.c
FUZZ_TARGETS += fuzz_bases_regles
fuzz: $(B)/fuzz_bases_regles
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(BR_HUB))
$(B)/mh-backoffice-san: $(BR_HUB) src/bases_regles.h src/routes_bases_regles.h

$(B)/test-bases-regles-san: tests/test_bases_regles.c $(BR_PUR) src/bases_regles.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_regles.c $(BR_PUR) -lm -o $@
$(B)/test-bases-regles-vg: tests/test_bases_regles.c $(BR_PUR) src/bases_regles.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_regles.c $(BR_PUR) -lm -o $@
$(B)/fuzz_bases_regles: fuzz/fuzz_bases_regles.c $(BR_PUR) src/bases_regles.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(BR_PUR) -lm -o $@

.PHONY: check-bases-regles valgrind-bases-regles fuzz-bases-regles essai-bases-regles
check: check-bases-regles essai-bases-regles
check-bases-regles: $(B)/test-bases-regles-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-bases-regles-san
valgrind: valgrind-bases-regles
valgrind-bases-regles: $(B)/test-bases-regles-vg
	$(VG) $(B)/test-bases-regles-vg
fuzz-bases-regles: $(B)/fuzz_bases_regles
	mkdir -p fuzz/corpus/fuzz_bases_regles
	$(B)/fuzz_bases_regles -max_total_time=$(FUZZ_SECONDS) -max_len=64 -timeout=10 fuzz/corpus/fuzz_bases_regles
# De bout en bout : hub C (assainisseurs) et mh-poller sur une base jetable, faux caster (127.0.0.1).
essai-bases-regles: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bases_regles.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san

.PHONY: vigie-moderation-page-check
check: vigie-moderation-page-check
vigie-moderation-page-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-moderation-page.cjs vigie $(B)/gen/vigie

.PHONY: vigie-moderation-actions-check
check: vigie-moderation-actions-check
vigie-moderation-actions-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-moderation-actions.cjs vigie $(B)/gen/vigie
