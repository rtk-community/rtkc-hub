# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# `gnss-sim flotte` et le rover de métier seul (`gnss-sim rover … <scénario>`) : port de
# crates/hub/src/sim_flotte (mod.rs, client.rs, garde.rs, rapport.rs ; migration en C23,
# docs/migration-c/inventaire.md, étape 11, branche travail/migration-c23-sim-flotte). Lu après
# mk/gnss_sim.mk et mk/gnss_sim_net.mk : il complète mh-gnss-sim.
#   src/toml_de.c            lecture TOML comme toml 1.2.3 (arbre, première erreur, rendu)
#   src/serde_toml.c         serde sur l'arbre TOML (messages et portées de toml)
#   src/sim_flotte_cfg.c     fichier de flotte (TOML, JSON), contrôle, options, plan
#   src/sim_flotte_client.c  client NTRIP allégé (en-tête, chunked, en-têtes RTCM)
#   src/sim_flotte_rapport.c mesures, rapport JSON et Markdown, garde de sécurité
#   src/sim_flotte.c         exécution (boucle epoll, un automate par rover), commande, rover seul
#   make check-sim-flotte    essais (repris du Rust : client, rapport, garde, fichier, plan)
#   make compare-sim-flotte  le C contre le vrai gnss-sim : fichiers de flotte (TOML, JSON) valides
#                            et abîmés (messages et codes de sortie), puis flottes contre de faux
#                            casters sous l'horloge à la seconde (rapports JSON et Markdown, détail)
#   make valgrind-sim-flotte essais et comparaison réduite sous valgrind
#   make fuzz-sim-flotte     libFuzzer (fichiers de flotte TOML et JSON)
SIM_FLOTTE_SRC = src/toml_de.c src/serde_toml.c src/sim_flotte_cfg.c src/sim_flotte_client.c \
                 src/sim_flotte_rapport.c src/sim_flotte.c src/serde.c src/chrono.c src/reports.c
GNSS_SIM_LIB_SRC += $(SIM_FLOTTE_SRC)
$(B)/mh-gnss-sim: $(patsubst src/%.c,$(B)/%.o,$(SIM_FLOTTE_SRC))
SIM_FLOTTE_HDR = src/toml_de.h src/serde_toml.h src/sim_flotte.h src/sim_flotte_int.h src/serde.h
$(B)/mh-gnss-sim-san $(B)/mh-gnss-sim-vg $(B)/test-gnss-sim-san $(B)/test-gnss-sim-vg $(B)/fuzz_gnss_sim: \
  $(SIM_FLOTTE_SRC) $(SIM_FLOTTE_HDR)
ALL_C += $(SIM_FLOTTE_SRC) tests/test_sim_flotte.c fuzz/fuzz_sim_flotte.c

# Exécutable distinct pour que VmHWM ne compte que les rovers et leur caster factice.
# Uniquement sur demande, en dehors de check, des assainisseurs et de Valgrind.
ALL_C += tests/test_flotte_empreinte.c
$(B)/test-flotte-empreinte: tests/test_flotte_empreinte.c $(GNSS_SIM_LIB_SRC) $(SIM_FLOTTE_HDR) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O2 -g $< $(GNSS_SIM_LIB_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

.PHONY: essai-flotte-empreinte
essai-flotte-empreinte: $(B)/test-flotte-empreinte
	unshare -rn $(PYTHON) -I tools/essai_flotte_empreinte.py $(abspath $<)

$(B)/test-sim-flotte-san: tests/test_sim_flotte.c $(GNSS_SIM_LIB_SRC) $(SIM_FLOTTE_HDR) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_sim_flotte.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-sim-flotte-vg: tests/test_sim_flotte.c $(GNSS_SIM_LIB_SRC) $(SIM_FLOTTE_HDR) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_sim_flotte.c $(GNSS_SIM_LIB_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_sim_flotte: fuzz/fuzz_sim_flotte.c $(GNSS_SIM_LIB_SRC) $(SIM_FLOTTE_HDR) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(GNSS_SIM_LIB_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

SIM_FLOTTE_CAS ?= 3000
SIM_FLOTTE_FLOTTES ?= 60
.PHONY: check-sim-flotte valgrind-sim-flotte compare-sim-flotte fuzz-sim-flotte
check: check-sim-flotte
check-sim-flotte: $(B)/test-sim-flotte-san $(B)/mh-gnss-sim-san
	$(PYTHON) -I tests/test_coupures_locales.py $(B)/mh-gnss-sim-san
	$(PYTHON) -I tests/test_detail_flotte.py
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-sim-flotte-san
valgrind: valgrind-sim-flotte
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py : ce que la comparaison regarde de
# chaque cas, voir compare_sim_flotte.py).
valgrind-sim-flotte: $(B)/test-sim-flotte-vg $(B)/mh-gnss-sim-vg $(B)/horloge_pas.so
	$(VG) $(B)/test-sim-flotte-vg
	$(PYTHON) -I tools/compare_sim_flotte.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-vg \
	  --horloge $(B)/horloge_pas.so --cas 150 --flottes 8 --valgrind --gel $@
compare-sim-flotte: $(B)/mh-gnss-sim-san $(B)/horloge_pas.so
	$(PYTHON) -I tools/compare_sim_flotte.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss-sim-san \
	  --horloge $(B)/horloge_pas.so --cas $(SIM_FLOTTE_CAS) --flottes $(SIM_FLOTTE_FLOTTES)
fuzz: fuzz-sim-flotte
fuzz-sim-flotte: $(B)/fuzz_sim_flotte
	mkdir -p fuzz/corpus/fuzz_sim_flotte
	$(B)/fuzz_sim_flotte -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_sim_flotte
