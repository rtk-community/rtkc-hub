# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Levé absolu et post-traitement PPP : port de crates/hub/src/survey.rs et des commandes `post` et
# `survey` de crates/hub/src/bin/gnss_ppp.rs (migration en C23 du service gnss-ppp,
# docs/migration-c/inventaire.md, étape 6 ; `post` vient avec, le levé le lance).
#   src/ppp_cli.c     lectures de fichiers et de nombres avec les messages du Rust
#   src/ppp_post.c    `post` (RINEX ou RTCM, produits précis, SSR ou radiodiffusé)
#   src/leve_calcul.c jours, familles de produits, gzip, calcul, résultat (commun au hub et à la Station)
#   src/leve_outils.c fonctions pures communes au levé et au PPP en direct
#   src/survey.c      produits (dépôt manuel, téléchargement) et lancement de `post`
#   src/ppp_main.c    programme mh-ppp (remplacera gnss-ppp)
#   make check-survey    essais repris des modules Rust (ASan + UBSan, fuites comprises)
#   make compare-survey  le C contre le Rust au bit près (oracle-gnss) : `post` et `survey` sur des
#                        jeux simulés (vrai gnss-sim, commande files), calculs du levé (survey_*),
#                        téléchargements contre un faux serveur sur 127.0.0.1:18573
#   make valgrind-survey essais et comparaison réduite sous valgrind
#   make fuzz-survey     libFuzzer (gzip reçu, résumé de `post` relu, instants et modèles d'URL)
PPP_LIB_SRC = src/ppp_cli.c src/ppp_post.c src/ppp_outils.c src/ppk.c src/ppk_date.c src/archive.c src/survey.c src/leve_calcul.c src/leve_controle.c src/leve_adoption.c src/leve_adoption_texte.c src/ppp.c src/leve_outils.c src/ppp_db.c src/antex.c src/ntrip.c \
              src/storage_lease.c
PPP_MAIN_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) src/ppp_main.c $(PPP_LIB_SRC)
ALL_C += src/ppp_cli.c src/ppp_post.c src/survey.c src/leve_calcul.c src/leve_controle.c src/leve_outils.c src/ppp_main.c \
         tests/test_survey.c tools/mh_survey_cli.c fuzz/fuzz_survey.c

all: $(B)/mh-ppp
$(B)/mh-ppp: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(PPP_MAIN_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $(filter %.o,$^) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/mh-ppp-san: $(PPP_MAIN_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(PPP_MAIN_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/mh-ppp-vg: $(PPP_MAIN_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(PPP_MAIN_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

SURVEY_CLI_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) tools/mh_survey_cli.c $(PPP_LIB_SRC)
$(B)/mh-survey-san: $(SURVEY_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(SURVEY_CLI_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/mh-survey-vg: $(SURVEY_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(SURVEY_CLI_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

SURVEY_TEST_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) $(PPP_LIB_SRC)
$(B)/test-survey-san: tests/test_survey.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_survey.c $(SURVEY_TEST_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-survey-vg: tests/test_survey.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_survey.c $(SURVEY_TEST_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_survey: fuzz/fuzz_survey.c $(SURVEY_TEST_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SURVEY_TEST_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

SURVEY_JEUX ?= 12
SURVEY_CAS ?= 3000
SURVEY_TELECHARGEMENTS ?= 1000
.PHONY: check-survey valgrind-survey compare-survey fuzz-survey
check: check-survey
check-survey: $(B)/test-survey-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-survey-san
valgrind: valgrind-survey
# Sortie du Rust (étape 6) : jeux faits par mh-gnss-sim (C), côté Rust figé (tools/rust_fige.py),
# réponses de l'oracle à lignes et fichiers qu'il a téléchargés compris.
valgrind-survey: $(B)/test-survey-vg $(B)/mh-ppp-vg $(B)/mh-survey-vg $(B)/mh-gnss-sim-san
	$(VG) $(B)/test-survey-vg
	$(PYTHON) -I tools/compare_survey.py --oracle $(ORACLE_GNSS) --c $(B)/mh-ppp-vg --cli $(B)/mh-survey-vg \
	  --jeux 1 --cas 200 --telechargements 100 --valgrind --gnss-sim $(B)/mh-gnss-sim-san --gel $@
compare-survey: $(B)/mh-ppp-san $(B)/mh-survey-san
	$(PYTHON) -I tools/compare_survey.py --oracle $(ORACLE_GNSS) --c $(B)/mh-ppp-san --cli $(B)/mh-survey-san \
	  --jeux $(SURVEY_JEUX) --cas $(SURVEY_CAS) --telechargements $(SURVEY_TELECHARGEMENTS)
fuzz: fuzz-survey
fuzz-survey: $(B)/fuzz_survey
	mkdir -p fuzz/corpus/fuzz_survey
	$(B)/fuzz_survey -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_survey

.PHONY: check-survey-reprise
check: check-survey-reprise
check-survey-reprise: $(B)/mh-service-san $(B)/mh-ppp-san $(B)/mh-gnss-sim-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tests/test_survey_reprise.py $(B)/mh-service-san $(B)/mh-ppp-san \
		$(B)/mh-gnss-sim-san $(B)/mh-hubctl-san
