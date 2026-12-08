# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Décodeur GRIB2 (décision du propriétaire du 16/12/2026), PROPRE AU HUB C, écrit de zéro : lecture
# par point des champs des fichiers publics du DWD (ICON) et d'ECMWF open data, pour les futurs
# modules météo. Bibliothèque AUTONOME (ni réseau, ni base, ni autre source du hub) : construite
# avec le hub, mais RIEN NE L'APPELLE encore (aucun réglage, aucune route). Inclus à la fin du
# Makefile : sources ajoutées au hub, essais ajoutés à check, valgrind, fuzz et normes.
# Documentation : docs/hub-c/grib2.md.
GRIB2_SRC = src/grib2.c src/grib2_donnees.c src/grib2_aec.c src/grib2_bz2.c
GRIB2_HDR = src/grib2.h src/grib2_interne.h
# Encodeur D'ESSAI (messages synthétiques) : lié aux essais et aux cibles de fuzzing, jamais au hub.
GRIB2_ESSAI = tests/grib2_encodeur.c
GRIB2_ESSAI_HDR = tests/grib2_encodeur.h tests/grib2_vecteurs.h
HUB_SRC += $(GRIB2_SRC)
ALL_C += tests/test_grib2.c $(GRIB2_ESSAI) fuzz/fuzz_grib2.c fuzz/fuzz_grib2_flux.c
FUZZ_TARGETS += fuzz_grib2 fuzz_grib2_flux
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(GRIB2_SRC))
$(B)/mh-backoffice-san: $(GRIB2_SRC) $(GRIB2_HDR)

$(B)/test-grib2-san: tests/test_grib2.c $(GRIB2_SRC) $(GRIB2_ESSAI) $(GRIB2_HDR) $(GRIB2_ESSAI_HDR) | $(B)
	$(CC) $(CPPFLAGS) -Itests $(WARN) $(SAN) tests/test_grib2.c $(GRIB2_SRC) $(GRIB2_ESSAI) -lm -o $@
$(B)/test-grib2-vg: tests/test_grib2.c $(GRIB2_SRC) $(GRIB2_ESSAI) $(GRIB2_HDR) $(GRIB2_ESSAI_HDR) | $(B)
	$(CC) $(CPPFLAGS) -Itests $(WARN) $(VGFLAGS) tests/test_grib2.c $(GRIB2_SRC) $(GRIB2_ESSAI) -lm -o $@
$(B)/fuzz_grib2: fuzz/fuzz_grib2.c $(GRIB2_SRC) $(GRIB2_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GRIB2_SRC) -lm -o $@
$(B)/fuzz_grib2_flux: fuzz/fuzz_grib2_flux.c $(GRIB2_SRC) $(GRIB2_ESSAI) $(GRIB2_HDR) $(GRIB2_ESSAI_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GRIB2_SRC) $(GRIB2_ESSAI) -lm -o $@

# Fichiers d'essai fabriqués à chaque fois (rien de binaire de plus dans le dépôt, aucun réseau) :
# messages GRIB2 synthétiques de l'encodeur d'essai, puis fichiers compressés par la libbz2 de
# Python (référence indépendante de notre décompression).
GRIB2_DOSSIER = $(B)/grib2-essai
.PHONY: grib2-check grib2-valgrind
check: grib2-check
grib2-check: $(B)/test-grib2-san tools/grib2_bz2_vecteurs.py
	rm -rf $(GRIB2_DOSSIER) && mkdir -p $(GRIB2_DOSSIER)
	$(B)/test-grib2-san --graines $(GRIB2_DOSSIER)
	$(PYTHON) -I tools/grib2_bz2_vecteurs.py $(GRIB2_DOSSIER)
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 \
	  $(B)/test-grib2-san --bz2 $(GRIB2_DOSSIER)
valgrind: grib2-valgrind
grib2-valgrind: $(B)/test-grib2-vg tools/grib2_bz2_vecteurs.py
	rm -rf $(GRIB2_DOSSIER)-vg && mkdir -p $(GRIB2_DOSSIER)-vg
	$(B)/test-grib2-vg --graines $(GRIB2_DOSSIER)-vg
	$(PYTHON) -I tools/grib2_bz2_vecteurs.py $(GRIB2_DOSSIER)-vg
	$(VG) $(B)/test-grib2-vg --bz2 $(GRIB2_DOSSIER)-vg
