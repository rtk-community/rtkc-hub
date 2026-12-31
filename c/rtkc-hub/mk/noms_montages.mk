# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-noms-montages vigie-noms-appairage-check
check: check-noms-montages vigie-noms-appairage-check
check-noms-montages: $(B)/test-noms-montages-san
	tools/base_jetable.sh $<
$(B)/test-noms-montages-san: tests/test_noms_montages.c src/db.c src/log.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/db.c src/log.c src/buf.c $(HUB_LIBS) -o $@
vigie-noms-appairage-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-noms-appairage.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-delier.cjs vigie $(B)/gen/vigie

ALL_C += tests/test_noms_montages.c

.PHONY: check-noms-montages-http
check: check-noms-montages-http
check-noms-montages-http: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_noms_montages_http.py $<

.PHONY: check-identite-stations
check: check-identite-stations
check-identite-stations: $(B)/mh-backoffice-san $(B)/test-acces-stations-san
	$(B)/test-acces-stations-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_identite.py $<

$(B)/test-acces-stations-san: tests/test_acces_stations.c src/comptes.c src/garde.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $(filter %.c,$^) -Wl,--gc-sections $(HUB_LIBS) -o $@

ALL_C += tests/test_acces_stations.c

.PHONY: check-liaison
check: check-liaison
check-liaison: $(B)/mh-backoffice-san $(B)/faux-caster $(B)/mh-hubctl-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_liaison.py $<

.PHONY: check-attente-liste
check: check-attente-liste
check-attente-liste: $(B)/test-attente-liste-san
	HUB_MIGRATIONS="$(HUB_MIGRATIONS)" tools/base_jetable.sh $<
$(B)/test-attente-liste-san: tests/test_attente_liste.c src/routes_bases_w.c src/routes_bases_regles.c \
		src/bases_regles.c src/near_db.c src/db.c src/log.c src/buf.c src/migrate.c $(CPORT_DIR)/src/gc_geo.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $(filter %.c,$^) -Wl,--gc-sections $(HUB_LIBS) -o $@

ALL_C += tests/test_attente_liste.c
.PHONY: check-inscription
check: check-inscription
check-inscription: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_inscription.py $<

.PHONY: check-mdp-session
check: check-mdp-session
check-mdp-session: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_mdp_session.py $<

.PHONY: check-pied-frontal
check: check-pied-frontal
check-pied-frontal: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_pied_frontal.py $<
