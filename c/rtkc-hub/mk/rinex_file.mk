# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: essai-rinex-file
check: essai-rinex-file
essai-rinex-file: $(B)/mh-backoffice-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rinex_file.py --c $(B)/mh-backoffice-san --gnss $(B)/mh-gnss

ALL_C += tests/test_rinex_file.c
.PHONY: check-rinex-file
check: check-rinex-file
check-rinex-file: $(B)/test-rinex-file-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-rinex-file-san: tests/test_rinex_file.c src/routes_rover_rinex.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< -Wl,--gc-sections $(HUB_LIBS) -o $@

ALL_C += tests/rinex_sans_lancement.c
.PHONY: essai-rinex-lancement
check: essai-rinex-lancement
essai-rinex-lancement: $(B)/mh-rinex-sans-lancement-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rinex_file.py --refus --c $< --gnss $(B)/mh-gnss

$(B)/mh-rinex-sans-lancement-san: tests/rinex_sans_lancement.c $(HUB_SRC) $(VIGIE_UI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(filter-out src/routes_rover_rinex.c,$(HUB_SRC)) $< $(VIGIE_UI_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@

# Mémoire rendue après chaque RINEX : programme normal (les assainisseurs gardent la mémoire libérée),
# archive de quatre heures à 1 s et une cinquantaine de satellites, simulée par un outil optimisé.
.PHONY: essai-rinex-memoire
check: essai-rinex-memoire
essai-rinex-memoire: $(B)/mh-backoffice $(B)/mh-gnss-rapide
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rinex_file.py --memoire --c $(B)/mh-backoffice --gnss $(B)/mh-gnss-rapide
$(B)/mh-gnss-rapide: tools/mh_gnss.c $(GNSS_TOOL_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) tools/mh_gnss.c $(GNSS_TOOL_SRC) $(GNSS_LIB) -levent_openssl -levent -lssl -lcrypto -ljansson -lz -lpthread -lm -o $@

# Le rapport de conformité du portail sur un fichier local, sans serveur ni base.
.PHONY: essai-rinex-pgm
check: essai-rinex-pgm
essai-rinex-pgm: $(B)/mh-gnss
	$(PYTHON) -I tools/essai_rinex_pgm.py $<
