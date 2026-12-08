# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des maquettes Vigie, chantier 17 : réglages du caster (GET, PUT /api/v1/caster/settings,
# POST /api/v1/caster/hot-reload), propres au hub C. Inclus à la fin du Makefile : sources ajoutées
# au hub, essais à check et valgrind, fuzz de l'analyse du PUT, de la valeur gardée et du bloc
# balisé de caster.yaml (entrées extérieures), et du suivi des sources muettes (sessions lues du caster).
CASTREG_SRC = src/castreg.c src/castreg_reglages.c src/castreg_muette.c
HUB_SRC += src/castreg.c src/castreg_reglages.c src/castreg_muette.c src/castreg_db.c src/routes_castreg.c
ALL_C += tests/test_castreg.c fuzz/fuzz_castreg.c
$(B)/mh-backoffice: $(B)/castreg.o $(B)/castreg_reglages.o $(B)/castreg_muette.o $(B)/castreg_db.o $(B)/routes_castreg.o
$(B)/mh-backoffice-san: src/castreg.c src/castreg_reglages.c src/castreg_muette.c src/castreg_db.c src/routes_castreg.c src/castreg.h \
  src/castreg_reglages.h src/castreg_muette.h src/castreg_db.h

$(B)/test-castreg-san: tests/test_castreg.c $(CASTREG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_castreg.c $(CASTREG_SRC) src/buf.c -ljansson -lcrypto -o $@
$(B)/test-castreg-vg: tests/test_castreg.c $(CASTREG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_castreg.c $(CASTREG_SRC) src/buf.c -ljansson -lcrypto -o $@

FUZZ_TARGETS += fuzz_castreg
fuzz: $(B)/fuzz_castreg
$(B)/fuzz_castreg: fuzz/fuzz_castreg.c $(CASTREG_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/castreg_reglages.c src/castreg_muette.c src/buf.c -ljansson -lcrypto -o $@

.PHONY: check-castreg valgrind-castreg essai-castreg fuzz-castreg
check: check-castreg essai-castreg
check-castreg: $(B)/test-castreg-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-castreg-san
valgrind: valgrind-castreg
valgrind-castreg: $(B)/test-castreg-vg
	$(VG) $(B)/test-castreg-vg
# Fuzz court de cette cible seule (FUZZ_SECONDS, 60 s par défaut), graines fuzz/seeds/fuzz_castreg.
fuzz-castreg: $(B)/fuzz_castreg
	mkdir -p fuzz/corpus/fuzz_castreg && $(B)/fuzz_castreg -max_total_time=$(FUZZ_SECONDS) -max_len=8192 \
	  -timeout=10 -rss_limit_mb=2048 -print_final_stats=1 fuzz/corpus/fuzz_castreg fuzz/seeds/fuzz_castreg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-castreg: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_castreg.py --c $(B)/mh-backoffice-san
# Coupure automatique des sources muettes, de bout en bout : hub, mh-poller et faux caster (~4 min).
.PHONY: essai-castreg-coupure
check: essai-castreg-coupure
essai-castreg-coupure: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_castreg_coupure.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san
# Audit du groupe Réseau de l'interface Vigie (essai-vigie-ui, tools/essai_vigie_ui.py) : la
# collecte et le faux caster tournent à côté du hub.
essai-vigie-ui: $(B)/mh-poller-san $(B)/faux-caster
