# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_attentes.c
.PHONY: check-attentes
check: check-attentes
check-attentes: $(B)/test-attentes-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-attentes-san: tests/test_attentes.c src/db.c src/attentes.h src/buf.c src/log.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< \
	  src/buf.c src/log.c $(HUB_LIBS) -Wl,--gc-sections -o $@
