# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_temoin_qc.c
.PHONY: test-temoin-qc test-temoin-qc-valgrind
check: test-temoin-qc
test-temoin-qc: $(B)/test-temoin-qc-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $<
$(B)/test-temoin-qc-san: tests/test_temoin_qc.c src/temoin_qc.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -o $@

valgrind: test-temoin-qc-valgrind
test-temoin-qc-valgrind: $(B)/test-temoin-qc-vg
	$(VG) $<
$(B)/test-temoin-qc-vg: tests/test_temoin_qc.c src/temoin_qc.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -g -O2 $< -o $@
