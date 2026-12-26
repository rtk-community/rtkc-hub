# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_index_sessions.c
.PHONY: check-index_sessions
check: check-index_sessions
check-index_sessions: $(B)/test-index_sessions-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
INDEX_SESSIONS_SRC = src/castreg_muette.c src/mapi.c src/buf.c src/http.c src/json.c src/text.c src/resp.c
$(B)/test-index_sessions-san: tests/test_index_sessions.c src/poller.c $(INDEX_SESSIONS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -DMH_ESSAI_TRI -ffunction-sections -fdata-sections $< \
	  $(INDEX_SESSIONS_SRC) $(HUB_LIBS) -Wl,--gc-sections -o $@
