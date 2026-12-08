# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Météo GNSS : correction d'altitude des valeurs météo (src/meteo_alt.c), PROPRE AU HUB C. Bibliothèque
# pure (aucun réseau) qui s'appuie sur geoide.c et relief.c (mk/altimetrie.mk). Inclus par le Makefile.
# Guide : docs/guides/meteo-altitude-ign.md. Essai du tableau chiffré du guide : l'essai le relit.
MALT_PUR = src/meteo_alt.c $(ALTI_PUR)
HUB_SRC += src/meteo_alt.c
ALL_C += tests/test_meteo_alt.c fuzz/fuzz_meteo_alt.c
FUZZ_TARGETS += fuzz_meteo_alt
$(B)/mh-backoffice: $(B)/meteo_alt.o
$(B)/mh-backoffice-san: src/meteo_alt.c src/meteo_alt.h

$(B)/test-meteo-alt-san: tests/test_meteo_alt.c $(MALT_PUR) src/meteo_alt.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_meteo_alt.c $(MALT_PUR) -ljansson -lz -lm -o $@
$(B)/test-meteo-alt-vg: tests/test_meteo_alt.c $(MALT_PUR) src/meteo_alt.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_meteo_alt.c $(MALT_PUR) -ljansson -lz -lm -o $@
$(B)/fuzz_meteo_alt: fuzz/fuzz_meteo_alt.c src/meteo_alt.c src/meteo_alt.h $(ALTI_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/meteo_alt.c $(ALTI_PUR) -ljansson -lz -lm -o $@

.PHONY: meteo-alt-check meteo-alt-valgrind fuzz-meteo-alt
check: meteo-alt-check
meteo-alt-check: $(B)/test-meteo-alt-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 \
	  $(B)/test-meteo-alt-san ../../docs/guides/meteo-altitude-ign.md
valgrind: meteo-alt-valgrind
meteo-alt-valgrind: $(B)/test-meteo-alt-vg
	$(VG) $(B)/test-meteo-alt-vg ../../docs/guides/meteo-altitude-ign.md
fuzz: fuzz-meteo-alt
fuzz-meteo-alt: $(B)/fuzz_meteo_alt
	mkdir -p fuzz/corpus/fuzz_meteo_alt
	$(B)/fuzz_meteo_alt -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_meteo_alt fuzz/seeds/fuzz_meteo_alt
