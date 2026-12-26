# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_index_sessions.c
.PHONY: check-index_sessions
check: check-index_sessions
check-index_sessions: $(B)/test-index_sessions-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-index_sessions-san: tests/test_index_sessions.c src/poller.c src/castreg_muette.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< \
	  src/castreg_muette.c $(HUB_LIBS) -Wl,--gc-sections -o $@
