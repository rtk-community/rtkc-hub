# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Météo GNSS, fonction 2 (décision du propriétaire du 14/12/2026) : contrôle croisé des délais
# troposphériques d'une base avec une station EPN, PROPRE AU HUB C, éteint par défaut, sans verdict.
# Dépend de mk/meteo_tro.mk (lecture SINEX-TRO) et de mk/meteo_http.mk (client GET borné).
EPN_PUR = src/tro_epn.c src/tro.c
EPN_HUB = src/tro_epn.c src/routes_epn.c
HUB_SRC += $(EPN_HUB)
ALL_C += tests/test_tro_epn.c fuzz/fuzz_tro_epn.c
FUZZ_TARGETS += fuzz_tro_epn
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(EPN_HUB))
$(B)/mh-backoffice-san: $(EPN_HUB) src/tro_epn.h src/routes_tro.h

$(B)/test-tro-epn-san: tests/test_tro_epn.c $(EPN_PUR) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_tro_epn.c $(EPN_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -lz -lm -o $@
$(B)/test-tro-epn-vg: tests/test_tro_epn.c $(EPN_PUR) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_tro_epn.c $(EPN_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB) -lz -lm -o $@
$(B)/fuzz_tro_epn: fuzz/fuzz_tro_epn.c $(EPN_PUR) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(EPN_PUR) src/buf.c ../../c_port/src/gc_geo.c $(GNSS_LIB_FUZZ) -lz -lm -o $@

.PHONY: tro-epn-check tro-epn-valgrind fuzz-tro-epn essai-meteo-epn
check: tro-epn-check essai-meteo-epn
tro-epn-check: $(B)/test-tro-epn-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-tro-epn-san
valgrind: tro-epn-valgrind
tro-epn-valgrind: $(B)/test-tro-epn-vg
	$(VG) $(B)/test-tro-epn-vg
fuzz: fuzz-tro-epn
fuzz-tro-epn: $(B)/fuzz_tro_epn
	mkdir -p fuzz/corpus/fuzz_tro_epn
	$(B)/fuzz_tro_epn -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_tro_epn fuzz/seeds/fuzz_tro_epn
# De bout en bout : le hub C seul sur une base jetable, produits servis par un faux serveur sur 127.0.0.1.
essai-meteo-epn: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_meteo_epn.py --c $(B)/mh-backoffice-san
	node ../../scripts/test-hub-meteo-epn-ui.cjs
