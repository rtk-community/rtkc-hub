# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-rover-liaison
check: check-rover-liaison
check-rover-liaison: $(B)/test-rover-transitions-san
	$<
	node tests/rover_liaison.cjs

$(B)/test-rover-transitions-san: tests/test_rover_transitions.c src/rover_transitions.h src/buf.c src/json.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< src/buf.c src/json.c -Wl,--gc-sections $(HUB_LIBS) -o $@

CLIENT_ALERTES_SRC = ../../c_port/rover/src/rv_services.c ../../c_port/rover/src/rv_json.c
.PHONY: check-rover-alertes
check-rover-liaison: check-rover-alertes
check-rover-alertes: $(B)/test-rover-alertes-san
	$<
$(B)/test-rover-alertes-san: tests/test_rover_alertes.c $(CLIENT_ALERTES_SRC) ../../c_port/include/rover/rv_services.h $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< $(CLIENT_ALERTES_SRC) $(GNSS_LIB_SAN) -Wl,--gc-sections $(HUB_LIBS) -o $@

ALL_C += tests/test_rover_transitions.c tests/test_rover_alertes.c
