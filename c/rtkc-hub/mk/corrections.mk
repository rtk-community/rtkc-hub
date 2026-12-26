# SPDX-License-Identifier: AGPL-3.0-or-later
HUB_SRC += src/corrections.c src/routes_corrections.c
ALL_C += tests/test_corrections.c tests/fuzz_corrections.c
$(B)/mh-backoffice: $(B)/corrections.o $(B)/routes_corrections.o
$(B)/mh-backoffice-san: src/corrections.c src/routes_corrections.c

CORR_TEST = tests/test_corrections.c src/corrections.c
$(B)/test-corrections-san: $(CORR_TEST) src/corrections.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(CORR_TEST) -ljansson -o $@
$(B)/test-corrections-vg: $(CORR_TEST) src/corrections.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(CORR_TEST) -ljansson -o $@

.PHONY: corrections-check corrections-valgrind essai-corrections fuzz-corrections
check: corrections-check essai-corrections
corrections-check: $(B)/test-corrections-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $<
valgrind: corrections-valgrind
corrections-valgrind: $(B)/test-corrections-vg
	$(VG) $<
essai-corrections: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_corrections.py --c $<
fuzz-corrections: | $(B)
	clang-18 $(CPPFLAGS) $(WARN) -fsanitize=fuzzer,address,undefined tests/fuzz_corrections.c src/corrections.c -ljansson -o $(B)/fuzz-corrections
	$(B)/fuzz-corrections -max_total_time=$(or $(FUZZ_SECONDS),60)

.PHONY: vigie-corrections-check
check: vigie-corrections-check
vigie-corrections-check: $(B)/gen/vigie/pages.js $(B)/test-corrections-san
	node ../../scripts/test-hub-vigie-corrections.cjs vigie $(B)/gen/vigie $(B)/test-corrections-san

.PHONY: essai-sorties
check: essai-sorties
essai-sorties:
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sorties.py
