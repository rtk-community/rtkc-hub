# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Alertes et journal des erreurs face à une panne (propre au hub C) :
#  - notifications canal par canal (src/notify.c) : un canal en panne ne retient ni l'autre ni les
#    alertes suivantes ; faux webhook et faux Telegram sur 127.0.0.1 ;
#  - journal des erreurs en base (src/journal.c) : la connexion se rouvre après un redémarrage de
#    PostgreSQL (la grappe jetable est vraiment arrêtée puis relancée).
ALL_C += tests/test_alertes_canaux.c tests/test_journal_reprise.c
$(B)/test-alertes-canaux-san: tests/test_alertes_canaux.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_alertes_canaux.c $(TEST_POLLER_SRC) $(HUB_LIBS) -ldl -o $@
$(B)/test-journal-reprise-san: tests/test_journal_reprise.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_journal_reprise.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@

.PHONY: essai-alertes-canaux essai-journal-reprise
check: essai-alertes-canaux essai-journal-reprise
essai-alertes-canaux: $(B)/test-alertes-canaux-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-alertes-canaux-san
essai-journal-reprise: $(B)/test-journal-reprise-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 tools/base_jetable.sh tools/essai_journal_reprise.sh $(B)/test-journal-reprise-san
