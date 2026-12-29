# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# « Programmes utilisés » (Système › Mises à jour), propre au hub C : contrôle du relevé de la machine
# (src/programmes.c), bout en bout et page. Inclus à la fin du Makefile.
PROGRAMMES_SRC = src/programmes.c src/host.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c
HUB_SRC += src/programmes.c
ALL_C += tests/test_programmes.c
$(B)/mh-backoffice: $(B)/programmes.o
$(B)/mh-backoffice-san: src/programmes.c src/programmes.h

$(B)/test-programmes-san: tests/test_programmes.c $(PROGRAMMES_SRC) src/programmes.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_programmes.c $(PROGRAMMES_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-programmes-vg: tests/test_programmes.c $(PROGRAMMES_SRC) src/programmes.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_programmes.c $(PROGRAMMES_SRC) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_programmes: fuzz/fuzz_programmes.c $(PROGRAMMES_SRC) src/programmes.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PROGRAMMES_SRC) -ljansson -lcrypto -lm -o $@

.PHONY: check-programmes valgrind-programmes fuzz-programmes essai-programmes vigie-programmes-check
check: check-programmes essai-programmes vigie-programmes-check
check-programmes: $(B)/test-programmes-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-programmes-san
	$(PYTHON) -I ../../deploy/host/test_programmes.py
valgrind: valgrind-programmes
valgrind-programmes: $(B)/test-programmes-vg
	$(VG) $(B)/test-programmes-vg
fuzz: fuzz-programmes
fuzz-programmes: $(B)/fuzz_programmes
	mkdir -p fuzz/corpus/fuzz_programmes
	$(B)/fuzz_programmes -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_programmes fuzz/seeds/fuzz_programmes
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-programmes: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_programmes.py --c $(B)/mh-backoffice-san
# La page dans Chromium contre un faux hub (127.0.0.1).
vigie-programmes-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-programmes.cjs vigie $(B)/gen/vigie
