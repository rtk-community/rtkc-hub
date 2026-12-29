# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-suivi-stations
check: check-suivi-stations
check-suivi-stations: $(B)/test-suivi-stations-san
	tools/base_jetable.sh $<

$(B)/test-suivi-stations-san: tests/test_suivi_stations.c src/db.c src/log.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/db.c src/log.c src/buf.c $(HUB_LIBS) -o $@

.PHONY: check-suivi-telemetrie
check: check-suivi-telemetrie
check-suivi-telemetrie: $(B)/test-suivi-telemetrie-san
	$<

$(B)/test-suivi-telemetrie-san: tests/test_suivi_telemetrie.c src/routes_decipede_fw.c src/chrono.c src/text.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< src/chrono.c src/text.c src/buf.c -Wl,--gc-sections $(HUB_LIBS) -o $@

.PHONY: check-suivi-rapport
check: check-suivi-rapport
check-suivi-rapport: $(B)/test-suivi-rapport-san
	$<

$(B)/test-suivi-rapport-san: tests/test_suivi_rapport.c src/routes_updates_st.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< -Wl,--gc-sections $(HUB_LIBS) -o $@

ALL_C += tests/test_suivi_rapport.c tests/test_suivi_stations.c tests/test_suivi_telemetrie.c

.PHONY: check-suivi-stations-http
check: check-suivi-stations-http
check-suivi-stations-http: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_suivi_stations_http.py $<

# Position donnée à une base Decipede : contrôlée et ramenée à l'antenne, sinon relevé.
.PHONY: essai-decipede-position
check: essai-decipede-position
essai-decipede-position: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_decipede_position.py --c $(B)/mh-backoffice-san \
		--poller $(B)/mh-poller-san --faux-caster $(B)/faux-caster
