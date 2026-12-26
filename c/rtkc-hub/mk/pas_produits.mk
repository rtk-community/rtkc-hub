# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-pas-produits
check: check-pas-produits
check-pas-produits: $(B)/test-ppp_pas-san $(B)/test-rinex_nom-san
	$(B)/test-ppp_pas-san
	$(B)/test-rinex_nom-san

$(B)/test-ppp_pas-san $(B)/test-rinex_nom-san: $(B)/test-%-san: tests/test_%.c src/ppp_post.c src/routes_rinex_portal.c src/chrono.c ../../c_port/src/gc_geo.c $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< src/chrono.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -Wl,--gc-sections $(HUB_LIBS) -lm -o $@

.PHONY: check-reference-produits
check: check-reference-produits
check-reference-produits: $(B)/test-reference-produits-san
	tools/base_jetable.sh $<

$(B)/test-reference-produits-san: tests/test_reference_produits.c src/chrono.c src/buf.c src/text.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/chrono.c src/buf.c src/text.c $(HUB_LIBS) -o $@

ALL_C += tests/test_ppp_pas.c tests/test_reference_produits.c tests/test_rinex_nom.c
