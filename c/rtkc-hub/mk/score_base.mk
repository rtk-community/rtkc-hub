# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Score de qualité d'une base muette (correctif, docs/hub-c/score-base-muette.md), propre au hub C.
# Inclus à la fin du Makefile : sources ajoutées au hub, essai unitaire à check et valgrind, essai
# de bout en bout (API puis pages Vigie dans Chromium, français et anglais) sur une base jetable.
SCORE_BASE_SRC = src/score_base.c
HUB_SRC += src/score_base.c src/score_base_releve.c
ALL_C += tests/test_score_base.c
$(B)/mh-backoffice: $(B)/score_base.o $(B)/score_base_releve.o
$(B)/mh-backoffice-san: src/score_base.c src/score_base_releve.c src/score_base.h

$(B)/test-score-base-san: tests/test_score_base.c $(SCORE_BASE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_score_base.c $(SCORE_BASE_SRC) -ljansson -o $@
$(B)/test-score-base-vg: tests/test_score_base.c $(SCORE_BASE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_score_base.c $(SCORE_BASE_SRC) -ljansson -o $@

.PHONY: check-score-base valgrind-score-base essai-score-base
check: check-score-base essai-score-base
check-score-base: $(B)/test-score-base-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-score-base-san
valgrind: valgrind-score-base
valgrind-score-base: $(B)/test-score-base-vg
	$(VG) $(B)/test-score-base-vg
# De bout en bout : le hub C (assainisseurs) sur une base jetable (127.0.0.1), une base qui se tait
# puis revient ; puis les pages Accueil, Signal des bases, fiche d'une base, Modération et Carte
# dans Chromium (scripts/test-hub-vigie-score-muette.cjs), en français et en anglais.
essai-score-base: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_score_base.py --c $(B)/mh-backoffice-san
