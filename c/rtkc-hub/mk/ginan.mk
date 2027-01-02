# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Ginan en mode réseau : port de crates/hub/src/ginan.rs, partie sans base de données (migration
# en C23 du service gnss-ssr, docs/migration-c/inventaire.md). Pas encore appelé par un programme
# du hub C : outil de comparaison (mh-gnss oracle), essais, valgrind et fuzz seulement.
#   make check-ginan     essais repris du module Rust (ASan + UBSan, fuites comprises)
#   make valgrind-ginan  mêmes essais, et la comparaison, sous valgrind
#   make compare-ginan   le C contre l'oracle Rust (oracle-gnss, commandes ginan_*), au bit près
#   make fuzz-ginan      libFuzzer (bases, réglages, noms d'antennes, identifiants)
#   make compare-ginan-sync  ginan::sync (partie base de données, src/ginan_db.c) contre le Rust,
#                        sur une base PostgreSQL jetable (tools/base_jetable.sh, 127.0.0.1)
GINAN_SRC = src/ginan.c src/ppp.c src/leve_outils.c src/json.c src/engine_pur.c src/chrono.c src/text.c src/buf.c src/http.c ../../c_port/src/gc_geo.c
ALL_C += src/ginan.c tests/test_ginan.c src/ginan_db.c tools/mh_service_cli.c
GINAN_SYNC_SRC = tools/mh_service_cli.c src/ginan.c src/ppp.c src/leve_outils.c src/ginan_db.c src/ppp_db.c src/rtk.c src/rtk_db.c src/hybrid.c $(filter-out src/poller_main.c,$(POLLER_SRC))
GNSS_TOOL_SRC += src/ginan.c src/ppp.c src/leve_outils.c
$(B)/mh-gnss: src/ginan.c src/ginan.h src/ppp.c src/ppp.h src/leve_outils.c src/leve_outils.h
$(B)/mh-gnss-vg: tools/mh_gnss.c $(GNSS_TOOL_SRC) src/ginan.c $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tools/mh_gnss.c $(GNSS_TOOL_SRC) $(GNSS_LIB) -levent_openssl -levent -lssl -lcrypto -ljansson -lz -lpthread -lm -o $@

$(B)/test-ginan-san: tests/test_ginan.c $(GINAN_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ginan.c $(GINAN_SRC) $(GNSS_LIB_SAN) -ljansson -lcrypto -lm -o $@
$(B)/test-ginan-vg: tests/test_ginan.c $(GINAN_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ginan.c $(GINAN_SRC) $(GNSS_LIB) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_ginan: fuzz/fuzz_ginan.c $(GINAN_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GINAN_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lm -o $@

$(B)/mh-service-san: $(GINAN_SYNC_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(GINAN_SYNC_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/mh-service-vg: $(GINAN_SYNC_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(GINAN_SYNC_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

GINAN_CAS ?= 20000
GINAN_SCENARIOS ?= 300
.PHONY: check-ginan valgrind-ginan compare-ginan fuzz-ginan compare-ginan-sync valgrind-ginan-sync
compare-ginan-sync: $(B)/mh-service-san
	tools/base_jetable.sh $(PYTHON) -I tools/compare_ginan_sync.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-san \
	  --scenarios $(GINAN_SCENARIOS)
valgrind: valgrind-ginan-sync
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py : rapport, tables, fichiers), heure
# figée des deux côtés (heure_figee.so) ; au rejeu, base du C migrée par mh-hubctl.
valgrind-ginan-sync: $(B)/mh-service-vg $(B)/heure_figee.so $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/compare_ginan_sync.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-vg \
	  --scenarios 40 --valgrind --gel $@ --heure $(B)/heure_figee.so --hubctl $(B)/mh-hubctl-san
.PHONY: essai-ginan-eteint
check: check-ginan essai-ginan-eteint
essai-ginan-eteint: $(B)/mh-service-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ginan_eteint.py --c $(B)/mh-service-san --hubctl $(B)/mh-hubctl-san
check-ginan: $(B)/test-ginan-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ginan-san
valgrind: valgrind-ginan
valgrind-ginan: $(B)/test-ginan-vg $(B)/mh-gnss-vg
	$(VG) $(B)/test-ginan-vg
	@$(if $(ORACLE_FIGE_VRAI),,$(PYTHON) -I tools/reference_rust.py exiger $@ $(REF_RUST)/oracle-gnss/$@)
	$(PYTHON) -I tools/compare_ginan.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-vg --cas 1000 --valgrind
compare-ginan: $(B)/mh-gnss
	$(PYTHON) -I tools/compare_ginan.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss --cas $(GINAN_CAS)
fuzz: fuzz-ginan
fuzz-ginan: $(B)/fuzz_ginan
	mkdir -p fuzz/corpus/fuzz_ginan
	$(B)/fuzz_ginan -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_ginan
