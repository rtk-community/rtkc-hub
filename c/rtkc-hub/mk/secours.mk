# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des maquettes Vigie, chantier 22 : assistant de la machine de secours (/api/v1/bascule/assistant), propre au
# hub C. Inclus à la fin du Makefile : sources ajoutées au hub, essais à check, valgrind, fuzz.
SECOURS_SRC = src/secours.c
HUB_SRC += src/secours.c src/routes_secours.c
ALL_C += tests/test_secours.c
$(B)/mh-backoffice: $(B)/secours.o $(B)/routes_secours.o
$(B)/mh-backoffice-san: src/secours.c src/routes_secours.c src/secours.h

$(B)/test-secours-san: tests/test_secours.c $(SECOURS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_secours.c $(SECOURS_SRC) -ljansson -o $@
$(B)/test-secours-vg: tests/test_secours.c $(SECOURS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_secours.c $(SECOURS_SRC) -ljansson -o $@
$(B)/fuzz_secours: fuzz/fuzz_secours.c $(SECOURS_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SECOURS_SRC) -ljansson -o $@

.PHONY: check-secours valgrind-secours essai-secours fuzz-secours
check: check-secours essai-secours
check-secours: $(B)/test-secours-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-secours-san
valgrind: valgrind-secours
valgrind-secours: $(B)/test-secours-vg
	$(VG) $(B)/test-secours-vg
fuzz: fuzz-secours
fuzz-secours: $(B)/fuzz_secours
	mkdir -p fuzz/corpus/fuzz_secours
	$(B)/fuzz_secours -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_secours fuzz/seeds/fuzz_secours
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-secours: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_secours.py --c $(B)/mh-backoffice-san
