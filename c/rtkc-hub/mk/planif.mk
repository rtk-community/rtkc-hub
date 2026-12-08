# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des maquettes Vigie, chantier 21 : actions de l’agent hôte planifiées dans une fenêtre de maintenance (/api/v1/host/scheduled), propre au
# hub C. Inclus à la fin du Makefile : sources ajoutées au hub, essais à check, valgrind, fuzz.
PLANIF_SRC = src/planif.c $(FENETRES_TEST_SRC)
HUB_SRC += src/planif.c src/routes_planif.c
ALL_C += tests/test_planif.c
$(B)/mh-backoffice: $(B)/planif.o $(B)/routes_planif.o
$(B)/mh-backoffice-san: src/planif.c src/routes_planif.c src/planif.h

$(B)/test-planif-san: tests/test_planif.c $(PLANIF_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_planif.c $(PLANIF_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-planif-vg: tests/test_planif.c $(PLANIF_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_planif.c $(PLANIF_SRC) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_planif: fuzz/fuzz_planif.c $(PLANIF_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PLANIF_SRC) -ljansson -lcrypto -lm -o $@

.PHONY: check-planif valgrind-planif essai-planif fuzz-planif
check: check-planif essai-planif
check-planif: $(B)/test-planif-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-planif-san
valgrind: valgrind-planif
valgrind-planif: $(B)/test-planif-vg
	$(VG) $(B)/test-planif-vg
fuzz: fuzz-planif
fuzz-planif: $(B)/fuzz_planif
	mkdir -p fuzz/corpus/fuzz_planif
	$(B)/fuzz_planif -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_planif fuzz/seeds/fuzz_planif
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-planif: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_planif.py --c $(B)/mh-backoffice-san
