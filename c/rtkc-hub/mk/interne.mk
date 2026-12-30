# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# IA interne du hub. Protocole : docs/hub-c/ia-interne-protocole.md. Ni base, ni réseau, ni horloge.
# Étape 1 : cas de réglage fabriqués, avant toute ligne du moteur.
.PHONY: essai-interne-cas
check: essai-interne-cas
essai-interne-cas:
	$(PYTHON) -I tools/essai_interne_cas.py

# Étape 9 : protocole et cas des actions, avant toute action (docs/hub-c/ia-interne-actions-protocole.md).
.PHONY: essai-interne-actions-cas
check: essai-interne-actions-cas
essai-interne-actions-cas:
	$(PYTHON) -I tools/essai_interne_actions_cas.py

# Étape 2 : le moteur, qui range les alertes en dossiers (fonctions pures), et la page « Alertes › À faire »
# qui l'appelle (src/routes_interne.c).
INTERNE_SRC = src/interne_regles.c src/interne_dossiers.c src/interne_faits.c src/interne_causes.c
INTERNE_HDR = src/interne_regles.h src/interne_dossiers.h src/interne_faits.h src/interne_causes.h src/fleet.h
INTERNE_HUB = $(INTERNE_SRC) src/interne_texte.c src/interne_lecture.c src/routes_interne.c
INTERNE_TIRAGES ?= 100000
HUB_SRC += $(INTERNE_HUB)
INTERNE_TEXTE = src/interne_texte.c src/text.c src/buf.c
ALL_C += tests/test_interne_causes.c fuzz/fuzz_interne_causes.c tests/test_interne_dossiers.c fuzz/fuzz_interne_dossiers.c tools/mh_interne_essai.c \
	 tests/test_interne_texte.c fuzz/fuzz_interne_texte.c
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(INTERNE_HUB))
$(B)/mh-backoffice-san: $(INTERNE_HUB) $(INTERNE_HDR) src/interne_texte.h src/interne_lecture.h

$(B)/test-interne-san: tests/test_interne_dossiers.c tests/interne_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(INTERNE_SRC) -Wl,--wrap=calloc -ljansson -lm -o $@
$(B)/test-interne-vg: tests/test_interne_dossiers.c tests/interne_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(INTERNE_SRC) -Wl,--wrap=calloc -ljansson -lm -o $@
$(B)/test-interne-causes-san: tests/test_interne_causes.c tests/interne_causes_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(INTERNE_SRC) -Wl,--wrap=calloc -ljansson -lm -o $@
$(B)/test-interne-causes-vg: tests/test_interne_causes.c tests/interne_causes_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(INTERNE_SRC) -Wl,--wrap=calloc -ljansson -lm -o $@
$(B)/test-interne-texte-san: tests/test_interne_texte.c tests/interne_citation.h $(INTERNE_TEXTE) src/interne_texte.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(INTERNE_TEXTE) -lm -o $@
$(B)/test-interne-texte-vg: tests/test_interne_texte.c tests/interne_citation.h $(INTERNE_TEXTE) src/interne_texte.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(INTERNE_TEXTE) -lm -o $@
$(B)/mh-interne-essai-san: tools/mh_interne_essai.c $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(INTERNE_SRC) -ljansson -lm -o $@
$(B)/fuzz_interne_dossiers: fuzz/fuzz_interne_dossiers.c tests/interne_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(INTERNE_SRC) -ljansson -lm -o $@
$(B)/fuzz_interne_causes: fuzz/fuzz_interne_causes.c tests/interne_causes_invariants.h $(INTERNE_SRC) $(INTERNE_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(INTERNE_SRC) -ljansson -lm -o $@
$(B)/fuzz_interne_texte: fuzz/fuzz_interne_texte.c tests/interne_citation.h $(INTERNE_TEXTE) src/interne_texte.h | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(INTERNE_TEXTE) -lm -o $@

.PHONY: check-interne valgrind-interne essai-interne-cles essai-interne-moteur fuzz-interne essai-interne-page \
	essai-interne-a-faire vigie-a-faire-check
check: check-interne essai-interne-cles essai-interne-moteur essai-interne-page essai-interne-a-faire vigie-a-faire-check
check-interne: $(B)/test-interne-san $(B)/test-interne-causes-san $(B)/test-interne-texte-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-interne-san $(INTERNE_TIRAGES)
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-interne-causes-san $(INTERNE_TIRAGES)
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-interne-texte-san
# Chaque alerte ouverte par src/ est rangée dans une famille.
essai-interne-cles: $(B)/mh-interne-essai-san
	$(PYTHON) -I tools/essai_interne_cles.py $(B)/mh-interne-essai-san
# Les cas de réglage, cause comprise : un réglage, pas une preuve.
essai-interne-moteur: $(B)/mh-interne-essai-san
	$(PYTHON) -I tools/essai_interne_moteur.py $(B)/mh-interne-essai-san
# La page : chaque sorte d'alerte a son titre et ses liens, en français et en anglais, et chaque lien mène
# quelque part ; aucune phrase n'annonce que le réseau va bien. Ni base, ni réseau.
essai-interne-page: $(B)/mh-interne-essai-san
	$(PYTHON) -I tools/essai_interne_page.py $(B)/mh-interne-essai-san
# La route sur un vrai hub et une base jetable : droits, 10 000 alertes de sécurité, « J'ai vu », rien
# d'écrit, liens ouverts, durée.
essai-interne-a-faire: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-interne-essai-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_interne_a_faire.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san \
	  --moteur $(B)/mh-interne-essai-san
# La page dans Chromium, sans hub : ordinateur, téléphone, clavier, français, anglais, texte hostile.
vigie-a-faire-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-a-faire.cjs vigie $(B)/gen/vigie
valgrind: valgrind-interne
valgrind-interne: $(B)/test-interne-vg $(B)/test-interne-causes-vg $(B)/test-interne-texte-vg
	$(VG) $(B)/test-interne-vg 1000
	$(VG) $(B)/test-interne-causes-vg 1000
	$(VG) $(B)/test-interne-texte-vg
fuzz: fuzz-interne
fuzz-interne: $(B)/fuzz_interne_dossiers $(B)/fuzz_interne_causes $(B)/fuzz_interne_texte
	mkdir -p fuzz/corpus/fuzz_interne_causes
	$(B)/fuzz_interne_causes -max_total_time=$(FUZZ_SECONDS) -max_len=2048 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_interne_causes
	mkdir -p fuzz/corpus/fuzz_interne_texte
	$(B)/fuzz_interne_texte -max_total_time=$(FUZZ_SECONDS) -max_len=1024 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_interne_texte
	mkdir -p fuzz/corpus/fuzz_interne_dossiers
	$(B)/fuzz_interne_dossiers -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_interne_dossiers fuzz/seeds/fuzz_interne_dossiers
