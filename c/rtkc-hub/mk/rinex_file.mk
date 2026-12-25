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
