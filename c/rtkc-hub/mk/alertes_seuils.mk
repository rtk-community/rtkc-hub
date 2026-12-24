# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Page Vigie « Alertes › Seuils et escalade », PROPRE AU HUB C (docs/hub-c/alertes-escalade.md). Inclus
# à la fin du Makefile.
#   src/alertes_seuils.c            seuils d'alerte réglés par l'environnement (pur, lecture seule)
#   src/alertes_escalade.c          escalade : réglage, règle « due », texte (pur ; éteinte d'origine)
#   src/alertes_escalade_db.c       escalade : base et envoi (mh-poller ; réglage lu par le hub)
#   src/routes_alertes_seuils.c     routes c_seul:: /api/v1/alert-thresholds et /api/v1/alert-escalation
#   make alertes-seuils-check       essai unitaire sous ASan/UBSan (fuites comprises), puis la table des
#                                   seuils comparée aux sources (service_probe.c, config.c)
#   make alertes-seuils-valgrind    le même essai unitaire sous valgrind
#   make vigie-alertes-seuils-check la page dans Chromium contre un faux hub (127.0.0.1)
#   make essai-alertes-escalade     de bout en bout : hub C et mh-poller, base jetable, 127.0.0.1
AS_PUR = src/alertes_seuils.c src/alertes_escalade.c $(MAIL_TEST_SRC)
AS_LIBS = -ljansson -levent_openssl -levent -lssl -lcrypto -lm
AS_HUB = src/alertes_seuils.c src/alertes_escalade.c src/alertes_escalade_db.c src/routes_alertes_seuils.c
AS_POLLER = src/alertes_escalade.c src/alertes_escalade_db.c
AS_HDR = src/alertes_seuils.h src/alertes_escalade.h src/alertes_escalade_db.h
HUB_SRC += $(AS_HUB)
POLLER_SEUL_SRC += $(AS_POLLER)
ALL_C += tests/test_alertes_seuils.c
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(AS_HUB))
$(B)/mh-backoffice-san: $(AS_HUB) $(AS_HDR)
$(B)/mh-poller: $(patsubst src/%.c,$(B)/%.o,$(AS_POLLER))
$(B)/mh-poller-san: $(AS_POLLER) $(AS_HDR)

$(B)/test-alertes-seuils-san: tests/test_alertes_seuils.c $(AS_PUR) $(AS_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_alertes_seuils.c $(AS_PUR) $(AS_LIBS) -o $@
$(B)/test-alertes-seuils-vg: tests/test_alertes_seuils.c $(AS_PUR) $(AS_HDR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_alertes_seuils.c $(AS_PUR) $(AS_LIBS) -o $@

.PHONY: alertes-seuils-check alertes-seuils-valgrind vigie-alertes-seuils-check essai-alertes-escalade
check: alertes-seuils-check vigie-alertes-seuils-check essai-alertes-escalade
alertes-seuils-check: $(B)/test-alertes-seuils-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-alertes-seuils-san
	$(PYTHON) -I tools/essai_alertes_seuils_table.py --essai $(B)/test-alertes-seuils-san
valgrind: alertes-seuils-valgrind
alertes-seuils-valgrind: $(B)/test-alertes-seuils-vg
	$(VG) $(B)/test-alertes-seuils-vg
vigie-alertes-seuils-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-alertes-seuils.cjs vigie $(B)/gen/vigie
essai-alertes-escalade: $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_alertes_escalade.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san
