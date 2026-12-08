# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Altimétrie (chantier « données », choix des modèles d'altitude), PROPRE AU HUB C : lecteur de
# grilles (GeoTIFF, GTX, ASCII Grid), géoïdes (RAF20, RAC23, outre-mer, EGM2008, EGM96, grille de
# l'administrateur), relief (IGN RGE ALTI / BD ALTI, Copernicus GLO-30 / GLO-90, SRTM), réglages.
# Inclus à la fin du Makefile (un fichier par chantier dans mk/) : sources ajoutées au hub, essais
# ajoutés à check, valgrind, fuzz et normes. Documentation : docs/hub-c/altimetrie.md.
ALTI_PUR = src/raster.c src/geoide.c src/relief.c src/altimetrie.c src/srtm.c
ALTI_HUB = src/raster.c src/geoide.c src/relief.c src/altimetrie.c src/alti_hub.c src/routes_altimetrie.c
HUB_SRC += $(ALTI_HUB)
ALL_C += tests/test_altimetrie.c fuzz/fuzz_raster.c fuzz/fuzz_altimetrie.c
FUZZ_TARGETS += fuzz_raster fuzz_altimetrie
fuzz: $(B)/fuzz_raster $(B)/fuzz_altimetrie
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(ALTI_HUB))
$(B)/mh-backoffice-san: $(ALTI_HUB) src/raster.h src/geoide.h src/relief.h src/altimetrie.h src/alti_hub.h

# Grilles synthétiques fabriquées à chaque essai (rien de binaire de plus dans le dépôt).
ALTI_SYNTH = $(B)/alti-synth
$(ALTI_SYNTH)/attendus.json: tools/alti_grilles.py | $(B)
	rm -rf $(ALTI_SYNTH)
	$(PYTHON) -I tools/alti_grilles.py synthetiques $(ALTI_SYNTH)

$(B)/test-altimetrie-san: tests/test_altimetrie.c $(ALTI_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_altimetrie.c $(ALTI_PUR) -ljansson -lz -lm -o $@
$(B)/test-altimetrie-vg: tests/test_altimetrie.c $(ALTI_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_altimetrie.c $(ALTI_PUR) -ljansson -lz -lm -o $@
$(B)/fuzz_raster: fuzz/fuzz_raster.c src/raster.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/raster.c -lz -lm -o $@
$(B)/fuzz_altimetrie: fuzz/fuzz_altimetrie.c $(ALTI_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ALTI_PUR) -ljansson -lz -lm -o $@

.PHONY: alti-check alti-valgrind essai-altimetrie
check: alti-check
alti-check: $(B)/test-altimetrie-san $(ALTI_SYNTH)/attendus.json
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 \
	  $(B)/test-altimetrie-san tests/donnees/altimetrie $(ALTI_SYNTH)
valgrind: alti-valgrind
alti-valgrind: $(B)/test-altimetrie-vg $(ALTI_SYNTH)/attendus.json
	$(VG) $(B)/test-altimetrie-vg tests/donnees/altimetrie $(ALTI_SYNTH)
# De bout en bout : le hub C seul sur une base jetable, MH_ALTI_DIR sur des grilles synthétiques et
# les extraits ; réglages (droits, refus, journal), /bases-extras, hauteur des rovers par source.
check: essai-altimetrie
essai-altimetrie: $(B)/mh-backoffice-san $(ALTI_SYNTH)/attendus.json
	tools/base_jetable.sh $(PYTHON) -I tools/essai_altimetrie.py --c $(B)/mh-backoffice-san \
	  --extraits tests/donnees/altimetrie --synth $(ALTI_SYNTH)
	$(PYTHON) -I ../../deploy/altimetrie/test_installer_grilles.py
	node ../../scripts/test-hub-altimetrie-ui.cjs
