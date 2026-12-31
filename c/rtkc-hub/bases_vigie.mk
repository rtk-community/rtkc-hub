# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des bases pour les pages Vigie, PROPRES AU HUB C. Inclus par le Makefile juste après la définition de B : sources du
# serveur, essais unitaires (make check, make valgrind), cibles de fuzz (make fuzz), essai de bout
# en bout sur une base jetable (make essai-bases-vigie, lancé par make check).

# Les règles ci-dessous précèdent « all » dans le Makefile : la cible par défaut reste « all ».
.DEFAULT_GOAL := all

# Sources ajoutées au serveur (mh-backoffice).
VIGIE_SRC = src/bases_live.c src/routes_bases_live.c src/bases_reglages.c src/bases_journal.c src/routes_bases_journal.c \
            src/bases_situation.c src/routes_bases_extras.c src/bases_hauteur.c \
            src/bases_avis.c src/routes_bases_avis.c src/bases_region.c src/bases_lieux.c \
            src/nom_hub.c src/routes_nom_hub.c src/bases_offres.c src/routes_bases_offres.c
HUB_SRC += $(VIGIE_SRC)

# Essais unitaires et fuzz du cœur pur de chaque donnée (sans base ni réseau).
VIGIE_TESTS = test-bases-live test-bases-reglages test-bases-situation test-bases-hauteur test-bases-avis test-bases-region test-nom-hub test-bases-offres
VIGIE_FUZZ = fuzz_bases_live fuzz_bases_reglages fuzz_bases_situation fuzz_bases_hauteur fuzz_bases_avis fuzz_bases_region fuzz_nom_hub fuzz_bases_offres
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

# Nom du hub affiché en tête des pages Vigie (décision du propriétaire du 15/12/2026).
$(B)/test-nom-hub-san: tests/test_nom_hub.c src/nom_hub.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_nom_hub.c src/nom_hub.c -o $@
$(B)/test-nom-hub-vg: tests/test_nom_hub.c src/nom_hub.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_nom_hub.c src/nom_hub.c -o $@
$(B)/fuzz_nom_hub: fuzz/fuzz_nom_hub.c src/nom_hub.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/nom_hub.c -o $@

# « Proposer au propriétaire » une mise à jour de la Station (décision D7 du 16/12/2026).
$(B)/test-bases-offres-san: tests/test_bases_offres.c src/bases_offres.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_offres.c src/bases_offres.c src/buf.c -o $@
$(B)/test-bases-offres-vg: tests/test_bases_offres.c src/bases_offres.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_offres.c src/bases_offres.c src/buf.c -o $@
$(B)/fuzz_bases_offres: fuzz/fuzz_bases_offres.c src/bases_offres.c src/buf.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/bases_offres.c src/buf.c -o $@

# Fonds de carte livrés avec le hub (essai des régions sur des lieux connus).
VIGIE_GEO = $(HUB_STATIC)/geo
# Migration dont les essais vérifient la liste fermée (codes de situation).
VIGIE_MIGR = $(HUB_MIGRATIONS)/0121_base_situation.sql

.PHONY: vigie-check vigie-valgrind essai-bases-vigie
vigie-check: $(addprefix $(B)/,$(addsuffix -san,$(VIGIE_TESTS)))
	@for t in $(VIGIE_TESTS); do \
	  ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/$$t-san $(VIGIE_MIGR) $(VIGIE_GEO) || exit 1; \
	done
vigie-valgrind: $(addprefix $(B)/,$(addsuffix -vg,$(VIGIE_TESTS)))
	@for t in $(VIGIE_TESTS); do $(VG) $(B)/$$t-vg $(VIGIE_MIGR) $(VIGIE_GEO) || exit 1; done

# Le choix des destinataires se vérifie sans ouvrir de connexion.
.PHONY: publication-check
publication-check: $(B)/test-publication-san
	$<

$(B)/test-publication-san: tests/test_publication.c src/publication.c src/comptes.c src/updates.c src/garde.c \
		src/routes_updates.c src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $(filter %.c,$^) \
	  -Wl,--gc-sections $(HUB_LIBS) -o $@

check: publication-check

# De bout en bout : le hub C (assainisseurs) sur une base jetable, un faux caster local.
essai-bases-vigie: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_publication.py $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bases_vigie.py --c $(B)/mh-backoffice-san

# Pays et régions gardés en mémoire (bases_lieux.c) : même résultat que l'ancienne recherche,
# mémoire bornée (réduite à 50 positions pour l'essai), plusieurs fils, fonds rechargés.
LIEUX_SRC = src/bases_lieux.c src/bases_region.c src/statics_carte.c src/buf.c src/b64.c src/log.c
$(B)/test-bases-lieux-san: tests/test_bases_lieux.c $(LIEUX_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -DMH_LIEUX_MAX=50 tests/test_bases_lieux.c $(LIEUX_SRC) -ljansson -lcrypto -lm -lpthread -o $@
$(B)/test-bases-lieux-vg: tests/test_bases_lieux.c $(LIEUX_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) -DMH_LIEUX_MAX=50 tests/test_bases_lieux.c $(LIEUX_SRC) -ljansson -lcrypto -lm -lpthread -o $@
.PHONY: bases-lieux-check bases-lieux-valgrind
bases-lieux-check: $(B)/test-bases-lieux-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-bases-lieux-san $(HUB_STATIC)
bases-lieux-valgrind: $(B)/test-bases-lieux-vg
	$(VG) $(B)/test-bases-lieux-vg $(HUB_STATIC)
check: bases-lieux-check
valgrind: bases-lieux-valgrind
VIGIE_C += tests/test_bases_lieux.c
