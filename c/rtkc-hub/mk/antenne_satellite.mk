# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Variation du centre de phase des antennes de satellite dans le calcul PPP (propre au C).
#   make check-antenne-satellite     valeurs, signes et position retrouvée sur données simulées
#   make essai-antenne-satellite     mh-ppp post et survey, tables qui ne diffèrent que par la variation
#   make valgrind-antenne-satellite  mêmes essais sous valgrind
ALL_C += tests/test_antenne_satellite.c
$(B)/test-antenne-satellite-san: tests/test_antenne_satellite.c $(GNSS_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(GNSS_LIB_SAN) ../../c_port/src/gc_geo.c -lm -o $@
$(B)/test-antenne-satellite-vg: tests/test_antenne_satellite.c $(GNSS_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(GNSS_LIB) ../../c_port/src/gc_geo.c -lm -o $@
.PHONY: check-antenne-satellite valgrind-antenne-satellite
check: check-antenne-satellite
check-antenne-satellite: $(B)/test-antenne-satellite-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
.PHONY: essai-antenne-satellite
check: essai-antenne-satellite
essai-antenne-satellite: $(B)/mh-ppp-san $(B)/mh-gnss-sim-san
	$(PYTHON) -I tools/essai_antenne_satellite.py $(B)/mh-ppp-san $(B)/mh-gnss-sim-san
valgrind: valgrind-antenne-satellite
valgrind-antenne-satellite: $(B)/test-antenne-satellite-vg
	$(VG) $<
