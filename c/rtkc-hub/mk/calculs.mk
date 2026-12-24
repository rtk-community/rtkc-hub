# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_calculs.c
.PHONY: check-calculs
check: check-calculs
check-calculs: $(B)/test-calculs-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-calculs-san: tests/test_calculs.c src/fond.c src/attentes.h src/buf.c src/log.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< src/fond.c \
	  src/buf.c src/log.c $(HUB_LIBS) -Wl,--gc-sections -o $@
