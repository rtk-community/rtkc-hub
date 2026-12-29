# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Commandes outils de gnss-ppp : `convert`, `record` et `ppk` de crates/hub/src/bin/gnss_ppp.rs,
# avec le chemin RINEX de crates/hub/src/ppk.rs (migration en C23 du service gnss-ppp,
# docs/migration-c/inventaire.md, étape 7). Programme mh-ppp et sources : mk/survey.mk (lu avant).
#   src/ppp_outils.c       convert, record, ppk (RTCM ou RINEX)
#   make check-gnss-ppp    essais repris du Rust (ASan + UBSan, fuites comprises)
#   make compare-gnss-ppp  le C contre le Rust au bit près (oracle-gnss) : paires base / rover du vrai
#                          gnss-sim, faux caster NTRIP sur 127.0.0.1:18574 pour `record`
#   make valgrind-gnss-ppp essais et comparaison réduite sous valgrind
#   make fuzz-gnss-ppp     libFuzzer (enregistrement RTCM et RINEX quelconques)
ALL_C += src/ppp_outils.c tests/test_gnss_ppp.c fuzz/fuzz_gnss_ppp.c

$(B)/test-gnss-ppp-san: tests/test_gnss_ppp.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_gnss_ppp.c $(SURVEY_TEST_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-gnss-ppp-vg: tests/test_gnss_ppp.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_gnss_ppp.c $(SURVEY_TEST_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_gnss_ppp: fuzz/fuzz_gnss_ppp.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SURVEY_TEST_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

GNSS_PPP_JEUX ?= 8
GNSS_PPP_RECORDS ?= 60
.PHONY: check-gnss-ppp valgrind-gnss-ppp compare-gnss-ppp fuzz-gnss-ppp
check: check-gnss-ppp
check-gnss-ppp: $(B)/test-gnss-ppp-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-gnss-ppp-san
valgrind: valgrind-gnss-ppp
# Sortie du Rust (étape 6) : jeux faits par mh-gnss-sim (C), côté Rust figé (tools/rust_fige.py).
valgrind-gnss-ppp: $(B)/test-gnss-ppp-vg $(B)/mh-ppp-vg $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
	$(VG) $(B)/test-gnss-ppp-vg
	$(PYTHON) -I tools/compare_gnss_ppp.py --oracle $(ORACLE_GNSS) --c $(B)/mh-ppp-vg --jeux 1 --records 10 --valgrind \
	  --gnss-sim $(B)/mh-gnss-sim-san --horloge $(B)/horloge_pas.so --gel $@
compare-gnss-ppp: $(B)/mh-ppp-san
	$(PYTHON) -I tools/compare_gnss_ppp.py --oracle $(ORACLE_GNSS) --c $(B)/mh-ppp-san \
	  --jeux $(GNSS_PPP_JEUX) --records $(GNSS_PPP_RECORDS)
fuzz: fuzz-gnss-ppp
fuzz-gnss-ppp: $(B)/fuzz_gnss_ppp
	mkdir -p fuzz/corpus/fuzz_gnss_ppp
	$(B)/fuzz_gnss_ppp -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=30 -rss_limit_mb=2048 \
	  -close_fd_mask=2 -print_final_stats=1 fuzz/corpus/fuzz_gnss_ppp
