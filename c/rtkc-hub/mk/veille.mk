# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Veille du hub par la machine (deploy/host/veille-hub.py) : son relevé lu par le hub (src/veille.c) et montré
# dans Vigie › Alertes. Propre au hub C.
HUB_SRC += src/veille.c
ALL_C += tests/test_veille.c
$(B)/mh-backoffice: $(B)/veille.o
$(B)/mh-backoffice-san: src/veille.c src/veille.h
$(B)/test-veille-san: tests/test_veille.c src/veille.c src/veille.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_veille.c src/veille.c -ljansson -o $@
$(B)/test-veille-vg: tests/test_veille.c src/veille.c src/veille.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_veille.c src/veille.c -ljansson -o $@
$(B)/fuzz_veille: fuzz/fuzz_veille.c src/veille.c src/veille.h | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/veille.c -ljansson -o $@

.PHONY: veille-check veille-valgrind fuzz-veille vigie-veille-check
check: veille-check vigie-veille-check
veille-check: $(B)/test-veille-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
	$(PYTHON) ../../deploy/host/test_veille_hub.py
valgrind: veille-valgrind
veille-valgrind: $(B)/test-veille-vg
	$(VG) $<
fuzz: fuzz-veille
fuzz-veille: $(B)/fuzz_veille
	mkdir -p fuzz/corpus/fuzz_veille
	$(B)/fuzz_veille -max_total_time=$(FUZZ_SECONDS) -max_len=1025 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_veille fuzz/seeds/fuzz_veille
vigie-veille-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-veille.cjs vigie $(B)/gen/vigie
