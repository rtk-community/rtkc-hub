# SPDX-License-Identifier: AGPL-3.0-or-later
HUB_SRC += src/positions.c src/routes_positions.c
ALL_C += tests/test_positions.c
$(B)/mh-backoffice: $(B)/positions.o $(B)/routes_positions.o
$(B)/mh-backoffice-san: src/positions.c src/routes_positions.c

POS_TEST = tests/test_positions.c src/positions.c
$(B)/test-positions-san: $(POS_TEST) src/positions.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(POS_TEST) -ljansson -o $@
$(B)/test-positions-vg: $(POS_TEST) src/positions.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(POS_TEST) -ljansson -o $@

.PHONY: positions-check positions-valgrind essai-positions
check: positions-check essai-positions
positions-check: $(B)/test-positions-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $<
valgrind: positions-valgrind
positions-valgrind: $(B)/test-positions-vg
	$(VG) $<
essai-positions: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_positions.py --c $<

.PHONY: vigie-positions-check
check: vigie-positions-check
vigie-positions-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-positions.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-positions-adoption.cjs vigie $(B)/gen/vigie

.PHONY: vigie-sources-ssr-check
check: vigie-sources-ssr-check
vigie-sources-ssr-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-sources-ssr.cjs vigie $(B)/gen/vigie

.PHONY: vigie-ginan-check
check: vigie-ginan-check
vigie-ginan-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ginan.cjs vigie $(B)/gen/vigie

.PHONY: vigie-pages-publiques-check
check: vigie-pages-publiques-check
vigie-pages-publiques-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-pages-publiques.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-caster-public.cjs vigie $(B)/gen/vigie

.PHONY: vigie-secours-etat-check
check: vigie-secours-etat-check
vigie-secours-etat-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-secours-etat.cjs vigie $(B)/gen/vigie

.PHONY: vigie-pages-actions-check
check: vigie-pages-actions-check
vigie-pages-actions-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-pages-actions.cjs vigie $(B)/gen/vigie

.PHONY: vigie-serveur-check vigie-serveur-mesures-check
vigie-serveur-check: vigie-serveur-mesures-check maj-verite-check
check: vigie-serveur-mesures-check
vigie-serveur-mesures-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-serveur-mesures.cjs vigie $(B)/gen/vigie

ALL_C += tests/test_hote_muette.c
.PHONY: hote-muette-check hote-muette-valgrind
check: hote-muette-check
valgrind: hote-muette-valgrind
$(B)/hote-muette-san: tests/test_hote_muette.c src/hote_muette.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -o $@
$(B)/hote-muette-vg: tests/test_hote_muette.c src/hote_muette.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< -o $@
hote-muette-check: $(B)/hote-muette-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $<
hote-muette-valgrind: $(B)/hote-muette-vg
	valgrind --error-exitcode=1 --leak-check=full $<

.PHONY: vigie-budget-transfert-check
check: vigie-budget-transfert-check
vigie-budget-transfert-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-budget-transfert.cjs vigie $(B)/gen/vigie
