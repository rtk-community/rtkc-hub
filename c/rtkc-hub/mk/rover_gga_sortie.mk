# SPDX-License-Identifier: AGPL-3.0-or-later
GGA_SORTIE_SRC = $(addprefix $(CPORT_DIR)/rover/src/,rv_rt.c rv_fix.c rv_nmea.c rv_json.c) \
                 $(addprefix $(CPORT_DIR)/src/,gc_nmea.c gc_rs.c gc_time.c) $(CPORT_DIR)/engine/src/ge_text.c
GGA_SORTIE_HDR = $(GNSS_HDR) $(wildcard $(CPORT_DIR)/include/rover/*.h)

.PHONY: check-rover-gga-sortie
check: check-rover-gga-sortie
check-rover-gga-sortie: $(B)/test-rover-gga-sortie-san
	$<

$(B)/test-rover-gga-sortie-san: tests/test_rover_gga_sortie.c $(GGA_SORTIE_SRC) $(GGA_SORTIE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< $(GGA_SORTIE_SRC) -Wl,--gc-sections -lm -o $@

ALL_C += tests/test_rover_gga_sortie.c
