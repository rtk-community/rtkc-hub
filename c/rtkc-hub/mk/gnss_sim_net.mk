# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Commandes réseau de gnss-sim (source, rover, world, f9p, mosaic, vbsd) : port de
# crates/hub/src/bin/gnss_sim.rs (migration en C23, docs/migration-c/inventaire.md, branche
# travail/migration-c23-sim-reseau) ; caster-factice (crates/hub/src/sim_flotte/faux_caster.rs,
# branche travail/migration-c23-sim-flotte). Lu après mk/gnss_sim.mk (ordre alphabétique) : il
# complète mh-gnss-sim.
#   src/gnss_sim_net.c      les sept commandes (fils POSIX, client et source NTRIP de ntrip.c)
#   tools/horloge_pas.c     horloge à la seconde pour les comparaisons (LD_PRELOAD des deux côtés)
#   make check-gnss-sim-net    essais (profils, MSM4 factices, époque GLONASS, essais du Rust)
#   make check-profil-agricole le rover « agricole » classé agricole par le hub (src/rovers.c) quel
#                              que soit le décalage entre ses GGA et les relevés du poller
#   make compare-gnss-sim-net  le C contre le vrai gnss-sim (oracle-gnss) avec de faux casters,
#                              un faux client et une horloge à la seconde sur 127.0.0.1
#   make valgrind-gnss-sim-net essais et comparaison réduite sous valgrind
#   make fuzz-gnss-sim-net     libFuzzer (requêtes reçues par la doublure de vbsd)
#   make compare-caster-factice  le C contre le vrai gnss-sim caster-factice (faux clients)
#   make fuzz-caster-factice   libFuzzer (octets reçus d'un client par le caster factice)
GNSS_SIM_NET_SRC = src/gnss_sim_net.c src/ntrip.c src/sourcetable.c src/sim_scenarios.c
GNSS_SIM_LIB_SRC += $(GNSS_SIM_NET_SRC)
$(B)/mh-gnss-sim: $(patsubst src/%.c,$(B)/%.o,$(GNSS_SIM_NET_SRC))
$(B)/mh-gnss-sim-san $(B)/mh-gnss-sim-vg $(B)/test-gnss-sim-san $(B)/test-gnss-sim-vg $(B)/fuzz_gnss_sim: \
  $(GNSS_SIM_NET_SRC) src/gnss_sim_net.h
ALL_C += src/gnss_sim_net.c tests/test_gnss_sim_net.c tests/test_profil_agricole.c fuzz/fuzz_gnss_sim_net.c fuzz/fuzz_caster_factice.c
$(B)/horloge_pas.so: tools/horloge_pas.c | $(B)
	$(CC) -std=$(STD) -Wall -Wextra -Wpedantic -Werror -shared -fPIC $< -o $@ -ldl

$(B)/test-gnss-sim-net-san: tests/test_gnss_sim_net.c $(GNSS_SIM_LIB_SRC) src/gnss_sim_net.h $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_gnss_sim_net.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-gnss-sim-net-vg: tests/test_gnss_sim_net.c $(GNSS_SIM_LIB_SRC) src/gnss_sim_net.h $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_gnss_sim_net.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_gnss_sim_net: fuzz/fuzz_gnss_sim_net.c $(GNSS_SIM_LIB_SRC) src/gnss_sim_net.h $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

$(B)/test-profil-agricole-san: tests/test_profil_agricole.c $(GNSS_SIM_LIB_SRC) src/rovers.c src/gnss_sim_net.h src/rovers.h $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_profil_agricole.c $(GNSS_SIM_LIB_SRC) src/rovers.c $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-profil-agricole-vg: tests/test_profil_agricole.c $(GNSS_SIM_LIB_SRC) src/rovers.c src/gnss_sim_net.h src/rovers.h $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_profil_agricole.c $(GNSS_SIM_LIB_SRC) src/rovers.c $(GNSS_LIB) $(HUB_LIBS) -o $@
.PHONY: check-profil-agricole valgrind-profil-agricole
check: check-profil-agricole
check-profil-agricole: $(B)/test-profil-agricole-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-profil-agricole-san
valgrind: valgrind-profil-agricole
valgrind-profil-agricole: $(B)/test-profil-agricole-vg
	$(VG) $(B)/test-profil-agricole-vg

GNSS_SIM_NET_CAS ?= 400
.PHONY: check-gnss-sim-net valgrind-gnss-sim-net compare-gnss-sim-net fuzz-gnss-sim-net
check: check-gnss-sim-net
check-gnss-sim-net: $(B)/test-gnss-sim-net-san $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-gnss-sim-net-san
	$(PYTHON) -I tools/essai_retard_gnss.py $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
valgrind: valgrind-gnss-sim-net
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py ; préfixes de longueur fixe, voir
# compare_gnss_sim_net.py), deux gels : valgrind-gnss-sim-net et valgrind-caster-factice.
# Le simulateur comparé suit les conventions SSR du Rust (mk/ssr.mk).
valgrind-gnss-sim-net: $(B)/test-gnss-sim-net-vg conventions-rust $(B)/mh-gnss-sim-vg $(B)/horloge_pas.so
	$(VG) $(B)/test-gnss-sim-net-vg
	$(PYTHON) -I tools/compare_gnss_sim_net.py --oracle $(ORACLE_GNSS) --c $(CONV_RUST_BIN)/mh-gnss-sim-vg \
	  --horloge $(B)/horloge_pas.so --cas 75 --jobs 4 --valgrind --gel $@
	$(PYTHON) -I tools/compare_caster_factice.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-vg \
	  --horloge $(B)/horloge_pas.so --cas 24 --jobs 4 --valgrind --gel valgrind-caster-factice
compare-gnss-sim-net: $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
	$(PYTHON) -I tools/compare_gnss_sim_net.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-san \
	  --horloge $(B)/horloge_pas.so --cas $(GNSS_SIM_NET_CAS)
fuzz: fuzz-gnss-sim-net
fuzz-gnss-sim-net: $(B)/fuzz_gnss_sim_net
	mkdir -p fuzz/corpus/fuzz_gnss_sim_net
	$(B)/fuzz_gnss_sim_net -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_gnss_sim_net

CASTER_FACTICE_CAS ?= 150
.PHONY: compare-caster-factice fuzz-caster-factice
compare-caster-factice: $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
	$(PYTHON) -I tools/compare_caster_factice.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-san \
	  --horloge $(B)/horloge_pas.so --cas $(CASTER_FACTICE_CAS)
$(B)/fuzz_caster_factice: fuzz/fuzz_caster_factice.c $(GNSS_SIM_LIB_SRC) src/gnss_sim_net.h $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@
fuzz: fuzz-caster-factice
fuzz-caster-factice: $(B)/fuzz_caster_factice
	mkdir -p fuzz/corpus/fuzz_caster_factice
	$(B)/fuzz_caster_factice -max_total_time=$(FUZZ_SECONDS) -max_len=16384 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_caster_factice
