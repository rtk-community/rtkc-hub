# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des bases pour les maquettes Vigie (chantier « données B », décision du propriétaire du
# 13/12/2026), PROPRES AU HUB C. Inclus par le Makefile juste après la définition de B : sources du
# serveur, essais unitaires (make check, make valgrind), cibles de fuzz (make fuzz), essai de bout
# en bout sur une base jetable (make essai-bases-vigie, lancé par make check).

# Les règles ci-dessous précèdent « all » dans le Makefile : la cible par défaut reste « all ».
.DEFAULT_GOAL := all

# Sources ajoutées au serveur (mh-backoffice).
VIGIE_SRC = src/bases_live.c src/routes_bases_live.c src/bases_reglages.c src/bases_journal.c src/routes_bases_journal.c \
            src/bases_situation.c src/routes_bases_extras.c src/bases_hauteur.c \
            src/bases_avis.c src/routes_bases_avis.c src/bases_region.c
HUB_SRC += $(VIGIE_SRC)

# Essais unitaires et fuzz du cœur pur de chaque donnée (sans base ni réseau).
VIGIE_TESTS = test-bases-live test-bases-reglages test-bases-situation test-bases-hauteur test-bases-avis test-bases-region
VIGIE_FUZZ = fuzz_bases_live fuzz_bases_reglages fuzz_bases_situation fuzz_bases_hauteur fuzz_bases_avis fuzz_bases_region
# Fichiers vérifiés par make normes (gcc-14 et clang-18).
VIGIE_C = $(VIGIE_SRC) $(addprefix tests/,$(subst -,_,$(addsuffix .c,$(VIGIE_TESTS)))) \
          $(addprefix fuzz/,$(addsuffix .c,$(VIGIE_FUZZ)))

$(B)/test-bases-live-san: tests/test_bases_live.c src/bases_live.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_live.c src/bases_live.c -ljansson -o $@
$(B)/test-bases-live-vg: tests/test_bases_live.c src/bases_live.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_live.c src/bases_live.c -ljansson -o $@
$(B)/fuzz_bases_live: fuzz/fuzz_bases_live.c src/bases_live.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_live.c -ljansson -o $@

$(B)/test-bases-reglages-san: tests/test_bases_reglages.c src/bases_reglages.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_reglages.c src/bases_reglages.c -ljansson -o $@
$(B)/test-bases-reglages-vg: tests/test_bases_reglages.c src/bases_reglages.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_reglages.c src/bases_reglages.c -ljansson -o $@
$(B)/fuzz_bases_reglages: fuzz/fuzz_bases_reglages.c src/bases_reglages.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_reglages.c -ljansson -o $@

$(B)/test-bases-situation-san: tests/test_bases_situation.c src/bases_situation.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_situation.c src/bases_situation.c -o $@
$(B)/test-bases-situation-vg: tests/test_bases_situation.c src/bases_situation.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_situation.c src/bases_situation.c -o $@
$(B)/fuzz_bases_situation: fuzz/fuzz_bases_situation.c src/bases_situation.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_situation.c -o $@

$(B)/test-bases-hauteur-san: tests/test_bases_hauteur.c src/bases_hauteur.c ../../c_port/src/gc_geo.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_hauteur.c src/bases_hauteur.c ../../c_port/src/gc_geo.c -lm -o $@
$(B)/test-bases-hauteur-vg: tests/test_bases_hauteur.c src/bases_hauteur.c ../../c_port/src/gc_geo.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_hauteur.c src/bases_hauteur.c ../../c_port/src/gc_geo.c -lm -o $@
$(B)/fuzz_bases_hauteur: fuzz/fuzz_bases_hauteur.c src/bases_hauteur.c ../../c_port/src/gc_geo.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_hauteur.c ../../c_port/src/gc_geo.c -lm -o $@

$(B)/test-bases-avis-san: tests/test_bases_avis.c src/bases_avis.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_avis.c src/bases_avis.c src/buf.c -o $@
$(B)/test-bases-avis-vg: tests/test_bases_avis.c src/bases_avis.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_avis.c src/bases_avis.c src/buf.c -o $@
$(B)/fuzz_bases_avis: fuzz/fuzz_bases_avis.c src/bases_avis.c src/buf.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_avis.c src/buf.c -o $@

$(B)/test-bases-region-san: tests/test_bases_region.c src/bases_region.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_region.c src/bases_region.c -ljansson -lm -o $@
$(B)/test-bases-region-vg: tests/test_bases_region.c src/bases_region.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_region.c src/bases_region.c -ljansson -lm -o $@
$(B)/fuzz_bases_region: fuzz/fuzz_bases_region.c src/bases_region.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_region.c -ljansson -lm -o $@

# Fonds de carte livrés avec le hub (essai des régions sur des lieux connus).
VIGIE_GEO = ../../crates/hub/static/geo
# Migration dont les essais vérifient la liste fermée (codes de situation).
VIGIE_MIGR = ../../crates/hub/migrations/0121_base_situation.sql

.PHONY: vigie-check vigie-valgrind essai-bases-vigie
vigie-check: $(addprefix $(B)/,$(addsuffix -san,$(VIGIE_TESTS)))
	@for t in $(VIGIE_TESTS); do \
	  ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/$$t-san $(VIGIE_MIGR) $(VIGIE_GEO) || exit 1; \
	done
vigie-valgrind: $(addprefix $(B)/,$(addsuffix -vg,$(VIGIE_TESTS)))
	@for t in $(VIGIE_TESTS); do $(VG) $(B)/$$t-vg $(VIGIE_MIGR) $(VIGIE_GEO) || exit 1; done

# De bout en bout : le hub C (assainisseurs) sur une base jetable, un faux caster local.
essai-bases-vigie: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bases_vigie.py --c $(B)/mh-backoffice-san
