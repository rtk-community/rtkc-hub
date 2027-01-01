# SPDX-License-Identifier: AGPL-3.0-or-later
ROVER_GGA_DIR := $(CPORT_DIR)/rover/src
ROVER_GGA_SRC := $(addprefix $(ROVER_GGA_DIR)/,rv_rt.c rv_fix.c rv_nmea.c rv_json.c rv_services.c rv_net.c)

.PHONY: check-rover-gga
check: check-rover-gga
check-rover-gga: $(B)/test-rover-gga-timer-san
	$<

$(B)/test-rover-gga-timer-san: tests/test_rover_gga_timer.c $(ROVER_GGA_DIR)/rv_ntrip.c $(ROVER_GGA_SRC) $(wildcard $(CPORT_DIR)/include/rover/*.h) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< $(ROVER_GGA_SRC) $(GNSS_LIB_SAN) -Wl,--gc-sections -levent_openssl -levent -lssl -lcrypto -lm -o $@

ALL_C += tests/test_rover_gga_timer.c
