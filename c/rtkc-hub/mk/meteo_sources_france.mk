# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Module Météo-France des sources météo (socle : mk/meteo_sources.mk), PROPRE AU HUB C, tout éteint par
# défaut. Le fichier du module (src/meteo_france.c) est dans METEO_MODULES_SRC de mk/meteo_sources.mk ;
# ce fichier-ci ne porte que ses essais : analyseur sur réponses synthétiques (ASan/UBSan, valgrind),
# fuzz, et pilote contre un faux serveur sur 127.0.0.1 (aucun appel réel).
MF_PUR = src/meteo_france.c src/meteo_sources.c src/meteo_http.c src/buf.c
MF_LIBS = -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lm -lpthread
ALL_C += tests/test_meteo_france.c tests/pilote_meteo_france.c fuzz/fuzz_meteo_france.c
FUZZ_TARGETS += fuzz_meteo_france

$(B)/test-meteo-france-san: tests/test_meteo_france.c $(MF_PUR) $(HUB_HDR) src/meteo_france.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_meteo_france.c $(MF_PUR) $(MF_LIBS) -o $@
$(B)/test-meteo-france-vg: tests/test_meteo_france.c $(MF_PUR) $(HUB_HDR) src/meteo_france.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_meteo_france.c $(MF_PUR) $(MF_LIBS) -o $@
$(B)/pilote-meteo-france: tests/pilote_meteo_france.c $(MF_PUR) $(HUB_HDR) src/meteo_france.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/pilote_meteo_france.c $(MF_PUR) $(MF_LIBS) -o $@
$(B)/fuzz_meteo_france: fuzz/fuzz_meteo_france.c $(MF_PUR) $(HUB_HDR) src/meteo_france.h | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(MF_PUR) $(MF_LIBS) -o $@

.PHONY: meteo-france-check meteo-france-valgrind fuzz-meteo-france essai-meteo-france
check: meteo-france-check essai-meteo-france
meteo-france-check: $(B)/test-meteo-france-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-meteo-france-san
valgrind: meteo-france-valgrind
meteo-france-valgrind: $(B)/test-meteo-france-vg
	$(VG) $(B)/test-meteo-france-vg
fuzz: fuzz-meteo-france
fuzz-meteo-france: $(B)/fuzz_meteo_france
	mkdir -p fuzz/corpus/fuzz_meteo_france
	$(B)/fuzz_meteo_france -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_meteo_france fuzz/seeds/fuzz_meteo_france
# Pilote + faux serveur Météo-France sur 127.0.0.1 : pas de base de données.
essai-meteo-france: $(B)/pilote-meteo-france
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 \
	  $(PYTHON) -I tools/essai_meteo_france.py --pilote $(B)/pilote-meteo-france
