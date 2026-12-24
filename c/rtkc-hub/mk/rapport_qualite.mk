# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Rapport de qualité journalier par base, PROPRE AU HUB C, éteint d'origine
# (docs/hub-c/rapport-qualite-jour.md). Inclus à la fin du Makefile.
#   src/rapport_qualite.c            règles, verdict, écriture JSON, réglage (pur)
#   src/rapport_qualite_db.c         lecture des mesures, rapport figé, purge (mh-poller, mh-hubctl)
#   src/routes_rapport_qualite.c     routes c_seul:: /api/v1/quality-reports
#   make rapport-qualite-check       essai unitaire sous ASan/UBSan (fuites comprises)
#   make rapport-qualite-valgrind    le même sous valgrind
#   make vigie-rapport-qualite-check la page dans Chromium contre un faux hub (127.0.0.1)
#   make essai-rapport-qualite       de bout en bout : hub C, mh-hubctl et mh-poller, base jetable, 127.0.0.1
RQ_PUR = src/rapport_qualite.c
RQ_DB = src/rapport_qualite.c src/rapport_qualite_db.c
RQ_HUB = $(RQ_DB) src/routes_rapport_qualite.c
RQ_HDR = src/rapport_qualite.h src/rapport_qualite_db.h
HUB_SRC += $(RQ_HUB)
POLLER_SEUL_SRC += $(RQ_DB)
HUBCTL_SRC += $(RQ_DB)
ALL_C += tests/test_rapport_qualite.c
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(RQ_HUB))
$(B)/mh-backoffice-san: $(RQ_HUB) $(RQ_HDR)
$(B)/mh-poller $(B)/mh-hubctl: $(patsubst src/%.c,$(B)/%.o,$(RQ_DB))
$(B)/mh-poller-san $(B)/mh-hubctl-san: $(RQ_DB) $(RQ_HDR)

$(B)/test-rapport-qualite-san: tests/test_rapport_qualite.c $(RQ_PUR) $(RQ_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rapport_qualite.c $(RQ_PUR) -ljansson -lm -o $@
$(B)/test-rapport-qualite-vg: tests/test_rapport_qualite.c $(RQ_PUR) $(RQ_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rapport_qualite.c $(RQ_PUR) -ljansson -lm -o $@

.PHONY: rapport-qualite-check rapport-qualite-valgrind vigie-rapport-qualite-check essai-rapport-qualite
check: rapport-qualite-check vigie-rapport-qualite-check essai-rapport-qualite
rapport-qualite-check: $(B)/test-rapport-qualite-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rapport-qualite-san
valgrind: rapport-qualite-valgrind
rapport-qualite-valgrind: $(B)/test-rapport-qualite-vg
	$(VG) $(B)/test-rapport-qualite-vg
vigie-rapport-qualite-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-rapport-qualite.cjs vigie $(B)/gen/vigie
essai-rapport-qualite: $(B)/mh-backoffice-san $(B)/mh-hubctl-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rapport_qualite.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san \
	  --poller $(B)/mh-poller-san
