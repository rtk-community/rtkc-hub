# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Service temps réel `gnss-ppp live` : port de la fin de crates/hub/src/bin/gnss_ppp.rs (live,
# follow, run, ssr_reader, StreamHub, stream_reader, rtk_supervisor, rtk_follow) et de la boucle
# des levés de crates/hub/src/survey.rs (run, record, process) (migration en C23 du service
# gnss-ppp, docs/migration-c/inventaire.md, étape 8). Fichier lu après mk/survey.mk et mk/ssr.mk
# (ordre alphabétique) : il complète mh-ppp et mh-service.
#   src/ppp_live.c       les trois boucles, un fil par tâche tokio
#   src/ppp_main.c       commande `live` de mh-ppp (fils des trois boucles, 15 s, 15 s, 30 s)
#   tools/mh_live_cli.c  commandes live_* de mh-service-cli (banc)
#   make check-ppp-live    essais repris de gnss_ppp.rs (ASan + UBSan, fuites comprises)
#   make compare-ppp-live  le C contre l'oracle Rust (oracle-gnss, commandes live_*) : vraies
#                          fonctions de gnss_ppp.rs et survey.rs, tour par tour, faux caster NTRIP
#                          sur 127.0.0.1, base PostgreSQL jetable, heure figée ; puis le vrai
#                          `gnss-ppp live` des deux côtés
#   make essai-ppp-relance réglages d'une base changés en cours de route, alerte sans solution neuve,
#                          époque en avance, antennes de satellite : le service face à un faux caster (127.0.0.1)
#   make valgrind-ppp-live essais et comparaison réduite sous valgrind
#   make fuzz-ppp-live     libFuzzer (flux de corrections SSR reçu)
LIVE_SRC = src/ppp_live.c
# Pièces de mh-ppp (mk/survey.mk) absentes de mh-service : calcul des levés, notes d'antenne.
LIVE_EXTRA = src/ppp_cli.c src/ppp_post.c src/ppp_outils.c src/ppk.c src/ppk_date.c src/archive.c src/survey.c src/leve_calcul.c src/leve_controle.c src/leve_adoption.c src/leve_adoption_texte.c src/storage_lease.c
GINAN_SYNC_SRC += tools/mh_live_cli.c $(LIVE_SRC) $(LIVE_EXTRA)
$(B)/mh-service-san $(B)/mh-service-vg: $(LIVE_SRC) tools/mh_live_cli.c tools/mh_live_cli.h
# mh-ppp : liaisons RTK et couplage (rtk.c, rtk_db.c, hybrid.c) en plus.
LIVE_PPP_SRC = $(LIVE_SRC) src/rtk.c src/rtk_db.c src/hybrid.c
PPP_MAIN_SRC += $(LIVE_PPP_SRC)
$(B)/mh-ppp: $(patsubst src/%.c,$(B)/%.o,$(LIVE_PPP_SRC))
$(B)/mh-ppp-san $(B)/mh-ppp-vg: $(LIVE_PPP_SRC)
ALL_C += src/ppp_live.c tools/mh_live_cli.c tests/test_ppp_live.c fuzz/fuzz_ppp_live.c

LIVE_TEST_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) $(PPP_LIB_SRC) $(LIVE_PPP_SRC)
$(B)/test-ppp-live-san: tests/test_ppp_live.c $(LIVE_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ppp_live.c $(LIVE_TEST_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-ppp-live-vg: tests/test_ppp_live.c $(LIVE_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ppp_live.c $(LIVE_TEST_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_ppp_live: fuzz/fuzz_ppp_live.c $(LIVE_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(LIVE_TEST_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

LIVE_SCENARIOS ?= 12
.PHONY: check-ppp-live valgrind-ppp-live compare-ppp-live fuzz-ppp-live essai-ppp-relance
check: check-ppp-live essai-ppp-relance
check-ppp-live: $(B)/test-ppp-live-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ppp-live-san
essai-ppp-relance: $(B)/mh-service-san $(B)/mh-hubctl-san $(B)/mh-gnss-sim-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ppp_relance.py --c $(B)/mh-service-san \
	  --hubctl $(B)/mh-hubctl-san --sim $(B)/mh-gnss-sim-san
valgrind: valgrind-ppp-live
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py : réponses, tables de sa base,
# requêtes reçues par son faux caster, vrai main) ; au rejeu, bases simulées par mh-gnss-sim (sommes
# des fichiers du gnss-sim Rust dans le gel) et base du C migrée par mh-hubctl.
# Service, calcul et simulateur aux conventions SSR du Rust (mk/ssr.mk).
valgrind-ppp-live: $(B)/test-ppp-live-vg conventions-rust $(B)/heure_figee.so $(B)/mh-hubctl-san
	$(VG) $(B)/test-ppp-live-vg
	tools/base_jetable.sh $(PYTHON) -I tools/compare_gnss_ppp_live.py --oracle $(ORACLE_GNSS) --c $(CONV_RUST_BIN)/mh-service-vg \
	  --ppp $(CONV_RUST_BIN)/mh-ppp-vg --heure $(B)/heure_figee.so --scenarios 2 --valgrind \
	  --gel $@ --hubctl $(B)/mh-hubctl-san --sim $(CONV_RUST_BIN)/mh-gnss-sim-san
compare-ppp-live: $(B)/mh-service-san $(B)/mh-ppp-san $(B)/heure_figee.so
	tools/base_jetable.sh $(PYTHON) -I tools/compare_gnss_ppp_live.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-san \
	  --ppp $(B)/mh-ppp-san --heure $(B)/heure_figee.so --scenarios $(LIVE_SCENARIOS)
fuzz: fuzz-ppp-live
fuzz-ppp-live: $(B)/fuzz_ppp_live
	mkdir -p fuzz/corpus/fuzz_ppp_live
	$(B)/fuzz_ppp_live -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_ppp_live
