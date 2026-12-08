# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Météo GNSS, fonction 1 (décision du propriétaire du 14/12/2026) : export SINEX-TRO des délais
# troposphériques des bases, PROPRE AU HUB C, éteint par défaut. Inclus à la fin du Makefile :
# sources ajoutées au hub, essais ajoutés à check, valgrind, fuzz et normes.
TRO_PUR = src/tro.c
TRO_HUB = src/tro.c src/routes_tro.c
HUB_SRC += $(TRO_HUB)
ALL_C += tests/test_tro.c fuzz/fuzz_tro.c
FUZZ_TARGETS += fuzz_tro
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(TRO_HUB))
$(B)/mh-backoffice-san: $(TRO_HUB) src/tro.h

$(B)/test-tro-san: tests/test_tro.c $(TRO_PUR) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_tro.c $(TRO_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -lm -o $@
$(B)/test-tro-vg: tests/test_tro.c $(TRO_PUR) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_tro.c $(TRO_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB) -lm -o $@
$(B)/fuzz_tro: fuzz/fuzz_tro.c $(TRO_PUR) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(TRO_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB_FUZZ) -lm -o $@

.PHONY: tro-check tro-valgrind fuzz-tro essai-meteo-tro
check: tro-check essai-meteo-tro
tro-check: $(B)/test-tro-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-tro-san
valgrind: tro-valgrind
tro-valgrind: $(B)/test-tro-vg
	$(VG) $(B)/test-tro-vg
fuzz: fuzz-tro
fuzz-tro: $(B)/fuzz_tro
	mkdir -p fuzz/corpus/fuzz_tro
	$(B)/fuzz_tro -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_tro fuzz/seeds/fuzz_tro
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1), solutions PPP écrites par l'essai.
essai-meteo-tro: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_meteo_tro.py --c $(B)/mh-backoffice-san
	node ../../scripts/test-hub-meteo-tro-ui.cjs
	node ../../scripts/test-hub-page-tabs.cjs
