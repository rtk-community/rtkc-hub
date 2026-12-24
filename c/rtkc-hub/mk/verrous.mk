# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_verrous.c
.PHONY: check-verrous
check: check-verrous
check-verrous: $(B)/verrous-ppp $(B)/verrous-ssr
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 timeout 15 $(B)/verrous-ppp
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 timeout 15 $(B)/verrous-ssr
$(B)/verrous-ssr: CPPFLAGS += -DESSAI_SSR
$(B)/verrous-ppp $(B)/verrous-ssr: tests/test_verrous.c src/ppp_live.c src/ssr_service.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< \
	  $(HUB_LIBS) -Wl,--gc-sections -o $@
