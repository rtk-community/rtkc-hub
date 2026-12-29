# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Service des corrections SSR : port de crates/hub/src/ssr.rs et de crates/hub/src/bin/gnss_ssr.rs
# (migration en C23 du service gnss-ssr, docs/migration-c/inventaire.md, étape 5).
#   src/ssr.c          réglages, identifiants, écarts tolérés (parties sans base)
#   src/ssr_db.c       lectures et écritures en base de ssr.rs (mêmes requêtes que le Rust)
#   src/ssr_service.c  lecteurs des sources, statistiques, combinaison, publication, Ginan
#   src/ssr_main.c     boucle principale de mh-ssr (programme qui remplace gnss-ssr)
#   make check-ssr       essais repris des modules Rust (ASan + UBSan, fuites comprises)
#   make valgrind-ssr    mêmes essais, et la comparaison, sous valgrind
#   make compare-ssr     le C contre l'oracle Rust (oracle-gnss, commandes ssr_*), au bit près :
#                        calculs purs, accès à la base, puis le service lui-même par phases
#                        (vraies fonctions de gnss_ssr.rs) avec de faux casters sur 127.0.0.1 et une
#                        base PostgreSQL jetable (tools/base_jetable.sh) ; heure figée
#                        (tools/heure_figee.c)
#   make fuzz-ssr        libFuzzer (flux reçu d'une source, cartes de délais obliques en base)
SSR_LIB_SRC = src/ssr.c src/ssr_db.c src/ssr_service.c src/antex.c src/ntrip.c src/ssr_ages.c
GINAN_SYNC_SRC += tools/mh_ssr_cli.c
GINAN_SYNC_SRC += $(SSR_LIB_SRC)
SSR_MAIN_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) src/ssr_main.c $(SSR_LIB_SRC) src/ginan.c src/ginan_db.c \
               src/ppp.c src/leve_outils.c src/ppp_db.c src/storage_lease.c
# Prérequis ajoutés aux règles de mk/ginan.mk (lues avant ce fichier).
$(B)/mh-service-san $(B)/mh-service-vg: $(SSR_LIB_SRC) tools/mh_ssr_cli.c tools/mh_ssr_cli.h
ALL_C += src/ssr.c src/ssr_db.c src/ssr_service.c src/ssr_main.c tests/test_ssr.c tools/mh_ssr_cli.c

all: $(B)/mh-ssr
$(B)/mh-ssr: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(SSR_MAIN_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
$(B)/mh-ssr-san: $(SSR_MAIN_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(SSR_MAIN_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@

SSR_TEST_SRC = $(filter-out tools/mh_service_cli.c tools/mh_ssr_cli.c,$(GINAN_SYNC_SRC))
$(B)/test-ssr-san: tests/test_ssr.c $(SSR_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ssr.c $(SSR_TEST_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-ssr-vg: tests/test_ssr.c $(SSR_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ssr.c $(SSR_TEST_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_ssr: fuzz/fuzz_ssr.c $(SSR_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SSR_TEST_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

SSR_CAS ?= 3000
SSR_SCENARIOS ?= 12
.PHONY: check-ssr valgrind-ssr compare-ssr fuzz-ssr
check: check-ssr
check-ssr: $(B)/test-ssr-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ssr-san
valgrind: valgrind-ssr
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py : réponses, flux simulés, tables de
# sa base, requêtes et octets reçus par son faux caster).
valgrind-ssr: $(B)/test-ssr-vg $(B)/mh-service-vg $(B)/heure_figee.so $(B)/mh-hubctl-san
	$(VG) $(B)/test-ssr-vg
	tools/base_jetable.sh $(PYTHON) -I tools/compare_ssr.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-vg \
	  --heure $(B)/heure_figee.so --cas 200 --scenarios 3 --valgrind --gel $@ --hubctl $(B)/mh-hubctl-san
compare-ssr: $(B)/mh-service-san $(B)/heure_figee.so
	tools/base_jetable.sh $(PYTHON) -I tools/compare_ssr.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-san \
	  --heure $(B)/heure_figee.so --cas $(SSR_CAS) --scenarios $(SSR_SCENARIOS)
fuzz: fuzz-ssr
fuzz-ssr: $(B)/fuzz_ssr
	mkdir -p fuzz/corpus/fuzz_ssr
	$(B)/fuzz_ssr -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_ssr
