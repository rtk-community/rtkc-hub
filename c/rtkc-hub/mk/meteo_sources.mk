# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Sources météo (décision du propriétaire du 16/12/2026 : socle commun + module Open-Meteo, puis
# Météo-France et IGN comme modules suivants) : PROPRE AU HUB C, tout éteint par défaut.
# Socle : src/meteo_sources.c ; modules : src/meteo_openmeteo.c, src/meteo_module_essai.c (essais
# seulement, -DMH_METEO_MODULE_ESSAI) ; routes : src/routes_meteo_sources.c. Client GET :
# mk/meteo_http.mk. Pour ajouter un module : un fichier src/meteo_<nom>.c, une ligne dans
# MH_METEO_MODULES (meteo_sources.c) et son nom ajouté à METEO_MODULES_SRC ci-dessous.
METEO_MODULES_SRC = src/meteo_openmeteo.c src/meteo_france.c src/meteo_module_essai.c
METEO_PUR = src/meteo_sources.c $(METEO_MODULES_SRC) src/meteo_http.c src/buf.c
METEO_LIBS = -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lm -lpthread
HUB_SRC += src/meteo_sources.c $(METEO_MODULES_SRC) src/routes_meteo_sources.c src/meteo_bases.c src/routes_meteo_bases.c
ALL_C += tests/test_meteo_sources.c tests/test_meteo_bases.c fuzz/fuzz_meteo_openmeteo.c
FUZZ_TARGETS += fuzz_meteo_openmeteo
$(B)/mh-backoffice: $(B)/meteo_sources.o $(B)/meteo_openmeteo.o $(B)/meteo_france.o $(B)/meteo_module_essai.o $(B)/routes_meteo_sources.o $(B)/meteo_bases.o $(B)/routes_meteo_bases.o
$(B)/mh-backoffice-san: src/meteo_sources.c src/meteo_openmeteo.c src/meteo_france.c src/meteo_module_essai.c src/routes_meteo_sources.c src/meteo_sources.h src/meteo_bases.c src/routes_meteo_bases.c src/meteo_bases.h src/routes_meteo_commun.h
# Le module d'essai n'existe que dans les binaires d'essai, jamais dans celui de production.
$(B)/mh-backoffice-san: CPPFLAGS += -DMH_METEO_MODULE_ESSAI

$(B)/test-meteo-sources-san: tests/test_meteo_sources.c $(METEO_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) -DMH_METEO_MODULE_ESSAI $(WARN) $(SAN) tests/test_meteo_sources.c $(METEO_PUR) $(METEO_LIBS) -o $@
$(B)/test-meteo-sources-seul-san: tests/test_meteo_sources.c $(filter-out src/meteo_module_essai.c,$(METEO_PUR)) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) -DTEST_SANS_ESSAI $(WARN) $(SAN) tests/test_meteo_sources.c $(filter-out src/meteo_module_essai.c,$(METEO_PUR)) $(METEO_LIBS) -o $@
$(B)/test-meteo-sources-vg: tests/test_meteo_sources.c $(METEO_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) -DMH_METEO_MODULE_ESSAI $(WARN) $(VGFLAGS) tests/test_meteo_sources.c $(METEO_PUR) $(METEO_LIBS) -o $@
$(B)/fuzz_meteo_openmeteo: fuzz/fuzz_meteo_openmeteo.c $(METEO_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(filter-out src/meteo_module_essai.c,$(METEO_PUR)) $(METEO_LIBS) -o $@

.PHONY: meteo-sources-check meteo-sources-valgrind fuzz-meteo-openmeteo essai-meteo-sources
check: meteo-sources-check essai-meteo-sources
meteo-sources-check: $(B)/test-meteo-sources-san $(B)/test-meteo-sources-seul-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-meteo-sources-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-meteo-sources-seul-san
valgrind: meteo-sources-valgrind
meteo-sources-valgrind: $(B)/test-meteo-sources-vg
	$(VG) $(B)/test-meteo-sources-vg
fuzz: fuzz-meteo-openmeteo
fuzz-meteo-openmeteo: $(B)/fuzz_meteo_openmeteo
	mkdir -p fuzz/corpus/fuzz_meteo_openmeteo
	$(B)/fuzz_meteo_openmeteo -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_meteo_openmeteo fuzz/seeds/fuzz_meteo_openmeteo
# « Bases couvertes » (src/routes_meteo_bases.c) : partie pure, sans base ni réseau.
METEO_BASES_SRC = src/meteo_bases.c src/buf.c
$(B)/test-meteo-bases-san: tests/test_meteo_bases.c $(METEO_BASES_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_meteo_bases.c $(METEO_BASES_SRC) -o $@
$(B)/test-meteo-bases-vg: tests/test_meteo_bases.c $(METEO_BASES_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_meteo_bases.c $(METEO_BASES_SRC) -o $@
.PHONY: meteo-bases-check meteo-bases-valgrind
check: meteo-bases-check
meteo-bases-check: $(B)/test-meteo-bases-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-meteo-bases-san
valgrind: meteo-bases-valgrind
meteo-bases-valgrind: $(B)/test-meteo-bases-vg
	$(VG) $(B)/test-meteo-bases-vg
# De bout en bout : hub C seul sur une base jetable (127.0.0.1) et faux serveur Open-Meteo.
essai-meteo-sources: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_meteo_sources.py --c $(B)/mh-backoffice-san
	node ../../scripts/test-hub-meteo-sources-ui.cjs

# Serveur météo local (profil Docker « meteo ») : contrôle de texte, sans réseau ni programme lancé.
# Aucun modèle de Météo-France dans docker-compose.yml, .env.example, les deux guides et l'essai
# manuel ; modèle téléchargé d'origine : ecmwf_ifs025 ; les guides disent ce qui n'est pas mesuré
# (maille) ni signalé (adresse restée sur l'ancien modèle), sans note interne. Le contrôle se vérifie
# lui-même sur des copies fautives (--auto-essai).
.PHONY: meteo-serveur-local-check
check: meteo-serveur-local-check
meteo-serveur-local-check:
	$(PYTHON) -I ../../scripts/meteo-serveur-local-check.py --auto-essai ../..
