# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Météo GNSS, fonction 3 (décision du propriétaire du 14/12/2026) : surveillance de l'ionosphère,
# PROPRE AU HUB C, éteinte par défaut : ROTI des bases calculé par mh-qc (iono.c, iono_flux.c),
# lu par le back-office avec l'indice Kp de la NOAA (routes_iono.c). Client GET : mk/meteo_http.mk.
IONO_PUR = src/iono.c src/iono_flux.c src/sky.c src/json.c src/http.c src/buf.c src/text.c ../../c_port/src/gc_geo.c
HUB_SRC += src/iono.c src/routes_iono.c
QC_MAIN_SRC += src/iono.c src/iono_flux.c
ALL_C += tests/test_iono.c fuzz/fuzz_iono.c
FUZZ_TARGETS += fuzz_iono
$(B)/mh-backoffice: $(B)/iono.o $(B)/routes_iono.o
$(B)/mh-backoffice-san: src/iono.c src/routes_iono.c src/iono.h
$(B)/mh-qc: $(B)/iono.o $(B)/iono_flux.o
$(B)/mh-qc-san: src/iono.c src/iono_flux.c src/iono.h src/iono_flux.h

$(B)/test-iono-san: tests/test_iono.c $(IONO_PUR) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_iono.c $(IONO_PUR) $(GNSS_LIB_SAN) -ljansson -lm -lpthread -o $@
$(B)/test-iono-vg: tests/test_iono.c $(IONO_PUR) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_iono.c $(IONO_PUR) $(GNSS_LIB) -ljansson -lm -lpthread -o $@
$(B)/fuzz_iono: fuzz/fuzz_iono.c $(IONO_PUR) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(IONO_PUR) $(GNSS_LIB_FUZZ) -ljansson -lm -lpthread -o $@

.PHONY: iono-check iono-valgrind fuzz-iono essai-meteo-iono
check: iono-check essai-meteo-iono
iono-check: $(B)/test-iono-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-iono-san
valgrind: iono-valgrind
iono-valgrind: $(B)/test-iono-vg
	$(VG) $(B)/test-iono-vg
fuzz: fuzz-iono
fuzz-iono: $(B)/fuzz_iono
	mkdir -p fuzz/corpus/fuzz_iono
	$(B)/fuzz_iono -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_iono fuzz/seeds/fuzz_iono
# De bout en bout : hub C et mh-qc sur une base jetable, faux caster (flux simulé) et faux serveur
# du Kp sur 127.0.0.1.
essai-meteo-iono: $(B)/mh-backoffice-san $(B)/mh-qc-san $(B)/test-iono-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_meteo_iono.py --c $(B)/mh-backoffice-san --qc $(B)/mh-qc-san \
	  --sim $(B)/test-iono-san
	node ../../scripts/test-hub-meteo-iono-ui.cjs
	node ../../scripts/test-hub-page-tabs.cjs
