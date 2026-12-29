# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_agent_minute.c
.PHONY: essai-agent-minute
check: essai-agent-minute
$(B)/test-agent-minute-san: tests/test_agent_minute.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -Wl,--wrap=mh_caster_sync,--wrap=mh_caster_refuses -o $@
essai-agent-minute: $(B)/mh-backoffice-san $(B)/test-agent-minute-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(PYTHON) -I tools/essai_agent_minute.py $^
