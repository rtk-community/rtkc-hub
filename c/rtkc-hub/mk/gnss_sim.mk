# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Simulateur gnss-sim, commandes `files` et `network` : port de files_config, sim_obs_header,
# files, net_number, net_numbers, net_receiver, network_config, network et sim_signals de
# crates/hub/src/bin/gnss_sim.rs (migration en C23, docs/migration-c/inventaire.md, étape 10).
# Les autres commandes de gnss-sim (réseau en direct, doublures de récepteurs, flotte) restent au
# Rust : mh-gnss-sim les refuse avec un message (code 2).
#   src/gnss_sim.c        files et network (monde simulé du moteur C : ge_sim, ge_simnet)
#   src/gnss_sim_main.c   programme mh-gnss-sim (remplacera gnss-sim pour ces deux commandes)
#   make check-gnss-sim    essais repris du Rust (ASan + UBSan, fuites comprises)
#   make compare-gnss-sim  le C contre le vrai gnss-sim (oracle-gnss lancé sous le nom gnss-sim) :
#                          fichiers écrits, messages et codes de sortie, octet pour octet
#   make valgrind-gnss-sim essais et comparaison réduite sous valgrind
#   make fuzz-gnss-sim     libFuzzer (options de files et de network, lues sans simuler)
GNSS_SIM_LIB_SRC = src/gnss_sim.c src/ppp_cli.c src/query.c src/json.c src/buf.c src/storage_lease.c src/log.c \
                   src/text.c src/http.c src/resp.c src/auth.c src/b64.c $(CPORT_SRC)
GNSS_SIM_SRC = src/gnss_sim_main.c $(GNSS_SIM_LIB_SRC)
ALL_C += src/gnss_sim.c src/gnss_sim_main.c tests/test_gnss_sim.c fuzz/fuzz_gnss_sim.c

all: $(B)/mh-gnss-sim
$(B)/mh-gnss-sim: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(GNSS_SIM_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $(filter %.o,$^) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/mh-gnss-sim-san: $(GNSS_SIM_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(GNSS_SIM_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/mh-gnss-sim-vg: $(GNSS_SIM_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(GNSS_SIM_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/test-gnss-sim-san: tests/test_gnss_sim.c $(GNSS_SIM_LIB_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_gnss_sim.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-gnss-sim-vg: tests/test_gnss_sim.c $(GNSS_SIM_LIB_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_gnss_sim.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_gnss_sim: fuzz/fuzz_gnss_sim.c $(GNSS_SIM_LIB_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

GNSS_SIM_CAS ?= 400
.PHONY: check-gnss-sim valgrind-gnss-sim compare-gnss-sim fuzz-gnss-sim
check: check-gnss-sim
check-gnss-sim: $(B)/test-gnss-sim-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-gnss-sim-san
valgrind: valgrind-gnss-sim
valgrind-gnss-sim: $(B)/test-gnss-sim-vg $(B)/mh-gnss-sim-vg
	$(VG) $(B)/test-gnss-sim-vg
	$(PYTHON) -I tools/compare_gnss_sim.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-vg --cas 100 --valgrind \
	  --gel $@
compare-gnss-sim: $(B)/mh-gnss-sim-san
	$(PYTHON) -I tools/compare_gnss_sim.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-san --cas $(GNSS_SIM_CAS)
fuzz: fuzz-gnss-sim
fuzz-gnss-sim: $(B)/fuzz_gnss_sim
	mkdir -p fuzz/corpus/fuzz_gnss_sim
	$(B)/fuzz_gnss_sim -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_gnss_sim
