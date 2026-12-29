# SPDX-License-Identifier: AGPL-3.0-or-later
# Le test inclut qc_main.c pour exercer les mêmes fonctions statiques.
ALL_C += tests/test_qc_suivi.c
.PHONY: check-qc-suivi mesure-qc-suivi
check: check-qc-suivi
check-qc-suivi: $(B)/test-qc-suivi-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
$(B)/test-qc-suivi-san: tests/test_qc_suivi.c src/qc_main.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -lpq -lpthread -lcrypto -lm -o $@
mesure-qc-suivi: $(B)/mesure-qc-suivi
	$< --mesure
$(B)/mesure-qc-suivi: tests/test_qc_suivi.c src/qc_main.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O2 -ffunction-sections -fdata-sections $< -Wl,--gc-sections -lpq -lpthread -lcrypto -lm -o $@
# De bout en bout : référence et banc changés pendant le suivi, faux caster sur 127.0.0.1, archive comprise.
.PHONY: essai-qc-reference
check: essai-qc-reference
essai-qc-reference: $(B)/mh-qc-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_qc_reference.py --qc $(B)/mh-qc-san --mh-gnss $(B)/mh-gnss
