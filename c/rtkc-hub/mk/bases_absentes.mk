# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Bases « proxy » absentes de la table des sources du caster local, PROPRES AU HUB C (migration
# 0185 ; docs/hub-c/bases-absentes.md). Lecture pure du réglage (src/bases_absentes.c) et routes du
# back-office (src/routes_bases_absentes.c). mh-poller (poller.c), la surveillance (watch_db.c) et la
# disponibilité (collecte_base.c, donnees_dispo.c) n'emploient que l'en-tête (SQL littéral, décalage
# d'horloge en ligne) : ces programmes ne changent pas de sources. Essais unitaires (check,
# valgrind), fuzz du réglage lu dans la base, essai de bout en bout sur une base jetable (127.0.0.1).
BA_PUR = src/bases_absentes.c
BA_HUB = src/bases_absentes.c src/routes_bases_absentes.c
HUB_SRC += $(BA_HUB)
ALL_C += tests/test_bases_absentes.c fuzz/fuzz_bases_absentes.c
FUZZ_TARGETS += fuzz_bases_absentes
fuzz: $(B)/fuzz_bases_absentes
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(BA_HUB))
$(B)/mh-backoffice-san: $(BA_HUB) src/bases_absentes.h

$(B)/test-bases-absentes-san: tests/test_bases_absentes.c $(BA_PUR) src/bases_absentes.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_absentes.c $(BA_PUR) -ljansson -o $@
$(B)/test-bases-absentes-vg: tests/test_bases_absentes.c $(BA_PUR) src/bases_absentes.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_absentes.c $(BA_PUR) -ljansson -o $@
$(B)/fuzz_bases_absentes: fuzz/fuzz_bases_absentes.c $(BA_PUR) src/bases_absentes.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(BA_PUR) -ljansson -o $@

.PHONY: check-bases-absentes valgrind-bases-absentes fuzz-bases-absentes essai-bases-absentes
check: check-bases-absentes essai-bases-absentes
check-bases-absentes: $(B)/test-bases-absentes-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-bases-absentes-san
valgrind: valgrind-bases-absentes
valgrind-bases-absentes: $(B)/test-bases-absentes-vg
	$(VG) $(B)/test-bases-absentes-vg
fuzz-bases-absentes: $(B)/fuzz_bases_absentes
	mkdir -p fuzz/corpus/fuzz_bases_absentes
	$(B)/fuzz_bases_absentes -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 fuzz/corpus/fuzz_bases_absentes
# De bout en bout : hub C (assainisseurs) et mh-poller sur une base jetable, faux caster (127.0.0.1).
essai-bases-absentes: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bases_absentes.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san
