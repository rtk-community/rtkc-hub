# SPDX-License-Identifier: AGPL-3.0-or-later
ROVER_OSNMA_CPORT = ../../c_port
ROVER_OSNMA_SRCS = $(addprefix $(ROVER_OSNMA_CPORT)/rover/src/,rv_config.c rv_demux.c rv_link.c rv_rt.c rv_fix.c rv_json.c rv_mavlink.c rv_net.c rv_nmea.c rv_services.c) \
	$(addprefix $(ROVER_OSNMA_CPORT)/src/,gc_frame.c gc_bits.c gc_sat.c gc_rs.c gc_time.c) \
	$(addprefix $(ROVER_OSNMA_CPORT)/engine/src/,ge_text.c ge_json.c)
ROVER_OSNMA_HDRS = $(wildcard $(ROVER_OSNMA_CPORT)/include/*/*.h)

.PHONY: rover-osnma-check
check: rover-osnma-check
rover-osnma-check: $(B)/test-rover-osnma-san
	$<

$(B)/test-rover-osnma-san: tests/test_rover_osnma.c $(ROVER_OSNMA_SRCS) $(ROVER_OSNMA_HDRS) | $(B)
	$(CC) -I$(ROVER_OSNMA_CPORT)/include -std=c23 -Wall -Wextra -Wpedantic -Werror \
		$(SAN) -ffunction-sections -fdata-sections $< $(ROVER_OSNMA_SRCS) \
		-Wl,--gc-sections -levent_extra -levent_core -lm -o $@

ALL_C += tests/test_rover_osnma.c
