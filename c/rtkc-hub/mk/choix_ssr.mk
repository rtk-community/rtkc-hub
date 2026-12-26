# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-choix-ssr
check: check-choix-ssr
check-choix-ssr: $(B)/test-choix-ssr-san $(B)/test-delai-envoi-san
	$(B)/test-choix-ssr-san
	timeout 15 $(B)/test-delai-envoi-san
$(B)/test-choix-ssr-san: tests/test_choix_ssr.c src/choix_ssr.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(HUB_LIBS) -o $@
$(B)/test-delai-envoi-san: tests/test_delai_envoi.c src/ntrip.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< -Wl,--gc-sections $(HUB_LIBS) -o $@

check-choix-ssr: check-suivi-sources
.PHONY: check-suivi-sources
check-suivi-sources: $(B)/test-suivi-sources-san
	$<
$(B)/test-suivi-sources-san: tests/test_suivi_sources.c src/suivi_sources.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -o $@

ALL_C += tests/test_choix_ssr.c tests/test_delai_envoi.c tests/test_suivi_sources.c

ALL_C += tests/test_alertes_sources.c
ALERTES_SSR_SRC = tests/test_alertes_sources.c $(filter-out src/ssr_main.c src/ssr_service.c,$(SSR_MAIN_SRC))
.PHONY: essai-alertes-sources
check: essai-alertes-sources
essai-alertes-sources: $(B)/test-alertes-sources-san
	bash tools/base_jetable.sh $<
$(B)/test-alertes-sources-san: $(ALERTES_SSR_SRC) src/ssr_service.c $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $(ALERTES_SSR_SRC) $(GNSS_LIB_SAN) -Wl,--gc-sections $(HUB_LIBS) -o $@
