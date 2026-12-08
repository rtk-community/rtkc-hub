# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Demande de nouvelle moyenne par la Station (décision du propriétaire du 17/12/2026, contrat
# docs/contrat-api/23-demande-moyenne.md), PROPRE AU HUB C : la Station demande, l'opérateur
# accepte (lance le levé de 24 h) ou refuse. Table base_survey_requests (migration 0162).
DM_PUR = src/demande_moyenne.c
DM_HUB = src/demande_moyenne.c src/routes_demande_moyenne.c
HUB_SRC += $(DM_HUB)
ALL_C += tests/test_demande_moyenne.c fuzz/fuzz_demande_moyenne.c
FUZZ_TARGETS += fuzz_demande_moyenne
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(DM_HUB))
$(B)/mh-backoffice-san: $(DM_HUB) src/demande_moyenne.h

$(B)/test-demande-moyenne-san: tests/test_demande_moyenne.c $(DM_PUR) src/demande_moyenne.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_demande_moyenne.c $(DM_PUR) -ljansson -o $@
$(B)/test-demande-moyenne-vg: tests/test_demande_moyenne.c $(DM_PUR) src/demande_moyenne.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_demande_moyenne.c $(DM_PUR) -ljansson -o $@
$(B)/fuzz_demande_moyenne: fuzz/fuzz_demande_moyenne.c $(DM_PUR) src/demande_moyenne.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(DM_PUR) -ljansson -o $@

# De bout en bout, hub C seul sur une base jetable (127.0.0.1) : demande d'une Station (jeton
# émis par le hub), contre-épreuves (portée, autre base, champ inconnu, motif, commentaire, débit),
# remplacement, affichage à l'équipe (alerte, fiche), refus, acceptation qui lance le levé, droits.
.PHONY: essai-demande-moyenne
essai-demande-moyenne: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_demande_moyenne.py --c $(B)/mh-backoffice-san

.PHONY: demande-moyenne-check demande-moyenne-valgrind fuzz-demande-moyenne
check: demande-moyenne-check essai-demande-moyenne
demande-moyenne-check: $(B)/test-demande-moyenne-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-demande-moyenne-san
valgrind: demande-moyenne-valgrind
demande-moyenne-valgrind: $(B)/test-demande-moyenne-vg
	$(VG) $(B)/test-demande-moyenne-vg
fuzz-demande-moyenne: $(B)/fuzz_demande_moyenne
	mkdir -p fuzz/corpus/fuzz_demande_moyenne
	$(B)/fuzz_demande_moyenne -max_total_time=$(FUZZ_SECONDS) -max_len=20000 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_demande_moyenne
