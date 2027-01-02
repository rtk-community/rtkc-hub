# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# PPP temps réel sur les bases : port de crates/hub/src/ppp.rs (migration en C23 du service
# gnss-ppp, docs/migration-c/inventaire.md). Calculs dans src/ppp.c, accès à la base dans
# src/ppp_db.c. Les deux essais C sont indépendants de la comparaison avec le relevé historique.
#   make check-ppp       calculs et accès PostgreSQL jetable (ASan + UBSan, fuites comprises)
#   make valgrind-ppp    mêmes essais C sous Valgrind, sans relevé de référence
#   make compare-ppp     le C contre l'oracle Rust (oracle-gnss, commandes ppp_*), au bit près :
#                        calculs purs, puis opérations sur une base PostgreSQL jetable
#                        (tools/base_jetable.sh, 127.0.0.1)
#   make fuzz-ppp        libFuzzer (antenne annoncée, convention de point, ANTEX, textes du flux)
PPP_SRC = src/ppp.c src/leve_outils.c src/json.c src/engine_pur.c src/chrono.c src/text.c src/buf.c src/http.c ../../c_port/src/gc_geo.c
ALL_C += src/ppp.c src/ppp_db.c tests/test_ppp.c tests/test_ppp_db.c

PPP_DB_TEST_SRC = tests/test_ppp_db.c src/ppp_db.c src/db.c src/migrate.c src/log.c src/comptes.c $(PPP_SRC)
$(B)/test-ppp-db-san: $(PPP_DB_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $(PPP_DB_TEST_SRC) $(GNSS_LIB_SAN) -Wl,--gc-sections $(HUB_LIBS) -o $@
$(B)/test-ppp-db-vg: $(PPP_DB_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) -ffunction-sections -fdata-sections $(PPP_DB_TEST_SRC) $(GNSS_LIB) -Wl,--gc-sections $(HUB_LIBS) -o $@

$(B)/test-ppp-san: tests/test_ppp.c $(PPP_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ppp.c $(PPP_SRC) $(GNSS_LIB_SAN) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_ppp: fuzz/fuzz_ppp.c $(PPP_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PPP_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lm -o $@
$(B)/test-ppp-vg: tests/test_ppp.c $(PPP_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ppp.c $(PPP_SRC) $(GNSS_LIB) -ljansson -lcrypto -lm -o $@

# Point de la position de référence : ramenée à l'ARP, refus, moyenne PPP au même point (propre au hub C,
# src/point_reference.h, docs/hub-c/point-reference.md).
ALL_C += src/point_reference.c tests/test_point_reference.c
POINT_REF_SRC = src/point_reference.c src/ppp.c src/leve_outils.c $(TRANSFORM_CLI_SRC)
$(B)/test-point-reference-san: tests/test_point_reference.c $(POINT_REF_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_point_reference.c $(POINT_REF_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
$(B)/test-point-reference-vg: tests/test_point_reference.c $(POINT_REF_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_point_reference.c $(POINT_REF_SRC) $(GNSS_LIB) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
.PHONY: check-point-reference valgrind-point-reference
check: check-point-reference
check-point-reference: $(B)/test-point-reference-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-point-reference-san
valgrind: valgrind-point-reference
valgrind-point-reference: $(B)/test-point-reference-vg
	$(VG) $(B)/test-point-reference-vg

PPP_CAS ?= 20000
PPP_SCENARIOS ?= 300
.PHONY: check-ppp valgrind-ppp compare-ppp fuzz-ppp
check: check-ppp
check-ppp: $(B)/test-ppp-san $(B)/test-ppp-db-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ppp-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ppp-db-san
valgrind: valgrind-ppp
valgrind-ppp: $(B)/test-ppp-vg $(B)/test-ppp-db-vg
	$(VG) $(B)/test-ppp-vg
	tools/base_jetable.sh $(VG) $(B)/test-ppp-db-vg
compare-ppp: $(B)/mh-service-san
	tools/base_jetable.sh $(PYTHON) -I tools/compare_ppp.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-san \
	  --cas $(PPP_CAS) --scenarios $(PPP_SCENARIOS)
fuzz: fuzz-ppp
fuzz-ppp: $(B)/fuzz_ppp
	mkdir -p fuzz/corpus/fuzz_ppp
	$(B)/fuzz_ppp -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_ppp
