# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_sources.c
.PHONY: check-sources
check: check-sources
check-sources: $(B)/test-sources-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-sources-san: tests/test_sources.c src/sourcetable.c src/castercfg.c src/near.c src/buf.c src/text.c src/http.c src/log.c src/json.c src/garde.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< \
	  src/sourcetable.c src/near.c src/buf.c src/text.c src/http.c src/log.c src/json.c src/garde.c $(HUB_LIBS) -lcrypt -Wl,--gc-sections -o $@
