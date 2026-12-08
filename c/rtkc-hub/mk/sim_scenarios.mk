# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Scénarios de métier des rovers simulés : port de crates/hub/src/sim_scenarios.rs (migration en
# C23, docs/migration-c/inventaire.md, étape 9).
#   src/sim_scenarios.c         générateur SplitMix64, paramètres, trajectoires pas à pas
#   make check-sim-scenarios    essais repris du Rust (ASan + UBSan)
#   make compare-sim-scenarios  le C contre le Rust au bit près (oracle-gnss, commandes sim_*)
#   make valgrind-sim-scenarios essais et comparaison réduite sous valgrind
#   make fuzz-sim-scenarios     libFuzzer (nom, graine, sol, cadence GGA, découpage du temps)
SIM_SC_SRC = src/sim_scenarios.c src/text.c src/buf.c
ALL_C += src/sim_scenarios.c tests/test_sim_scenarios.c tools/mh_sim_cli.c fuzz/fuzz_sim_scenarios.c

$(B)/test-sim-scenarios-san: tests/test_sim_scenarios.c $(SIM_SC_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_sim_scenarios.c $(SIM_SC_SRC) -lm -o $@
$(B)/test-sim-scenarios-vg: tests/test_sim_scenarios.c $(SIM_SC_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_sim_scenarios.c $(SIM_SC_SRC) -lm -o $@
MH_SIM_CLI_SRC = tools/mh_sim_cli.c $(SIM_SC_SRC) src/json.c src/log.c src/http.c
$(B)/mh-sim-cli-san: $(MH_SIM_CLI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(MH_SIM_CLI_SRC) $(HUB_LIBS) -o $@
$(B)/mh-sim-cli-vg: $(MH_SIM_CLI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(MH_SIM_CLI_SRC) $(HUB_LIBS) -o $@
$(B)/fuzz_sim_scenarios: fuzz/fuzz_sim_scenarios.c $(SIM_SC_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SIM_SC_SRC) -lm -o $@

SIM_SC_CAS ?= 3000
.PHONY: check-sim-scenarios valgrind-sim-scenarios compare-sim-scenarios fuzz-sim-scenarios
check: check-sim-scenarios
check-sim-scenarios: $(B)/test-sim-scenarios-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-sim-scenarios-san
valgrind: valgrind-sim-scenarios
valgrind-sim-scenarios: $(B)/test-sim-scenarios-vg $(B)/mh-sim-cli-vg
	$(VG) $(B)/test-sim-scenarios-vg
	$(PYTHON) -I tools/compare_sim_scenarios.py --oracle $(ORACLE_GNSS) --c $(B)/mh-sim-cli-vg --cas 150 --valgrind
compare-sim-scenarios: $(B)/mh-sim-cli-san
	$(PYTHON) -I tools/compare_sim_scenarios.py --oracle $(ORACLE_GNSS) --c $(B)/mh-sim-cli-san --cas $(SIM_SC_CAS)
fuzz: fuzz-sim-scenarios
fuzz-sim-scenarios: $(B)/fuzz_sim_scenarios
	mkdir -p fuzz/corpus/fuzz_sim_scenarios
	$(B)/fuzz_sim_scenarios -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_sim_scenarios
