# SPDX-License-Identifier: AGPL-3.0-or-later
QC_ATTENTE_SRC = src/qc.c src/sky.c src/iono.c src/iono_flux.c src/poller.c src/db.c src/archive.c \
                 src/archive_w.c src/archive_log.c src/gz.c src/chrono.c src/buf.c src/text.c src/http.c \
                 src/json.c src/log.c $(CPORT_SRC)
ALL_C += tests/test_qc_attente.c
.PHONY: check-qc-attente
check: check-qc-attente
check-qc-attente: $(B)/test-qc-attente-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-qc-attente-san: tests/test_qc_attente.c src/qc_main.c src/ntrip.c $(QC_ATTENTE_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< \
	  $(QC_ATTENTE_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -Wl,--gc-sections -o $@
