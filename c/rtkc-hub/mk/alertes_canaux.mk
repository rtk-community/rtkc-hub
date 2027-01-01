# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Alertes et journal des erreurs face à une panne (propre au hub C) :
#  - notifications canal par canal (src/notify.c) : un canal en panne ne retient ni l'autre ni les
#    alertes suivantes, et n'est pas inondé à son retour ; faux webhook et faux Telegram sur 127.0.0.1 ;
#  - journal des erreurs en base (src/journal.c) : la connexion se rouvre après un redémarrage de
#    PostgreSQL (la grappe jetable est vraiment arrêtée puis relancée), et une adresse muette ne
#    retient pas l'arrêt ;
#  - messages reçus pendant un long silence des bases et un long arrêt du caster, en temps réel, avec le hub
#    et mh-poller (environ 25 minutes : à lancer à la main, hors de make check).
ALL_C += tests/test_alertes_canaux.c tests/test_journal_reprise.c
# L'essai reprend src/poller_main.c (sa boucle des notifications) : d'où les modules de mh-poller seul.
$(B)/test-alertes-canaux-san: tests/test_alertes_canaux.c src/poller_main.c $(TEST_POLLER_SRC) $(POLLER_SEUL_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_alertes_canaux.c $(TEST_POLLER_SRC) $(POLLER_SEUL_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -ldl -o $@
$(B)/test-journal-reprise-san: tests/test_journal_reprise.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_journal_reprise.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@

.PHONY: essai-alertes-canaux essai-journal-reprise essai-alertes-silence
check: essai-alertes-canaux essai-journal-reprise essai-alertes-courriel
.PHONY: essai-alertes-courriel vigie-alertes-courriel-check
check: vigie-alertes-courriel-check
vigie-alertes-courriel-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-alertes-courriel.cjs vigie $(B)/gen/vigie
essai-alertes-courriel: $(B)/mh-backoffice-san $(B)/test-alertes-canaux-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(PYTHON) -I tools/essai_alertes_courriel.py --c $(B)/mh-backoffice-san --distribution $(B)/test-alertes-canaux-san
essai-alertes-canaux: $(B)/test-alertes-canaux-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-alertes-canaux-san
essai-journal-reprise: $(B)/test-journal-reprise-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 tools/base_jetable.sh tools/essai_journal_reprise.sh $(B)/test-journal-reprise-san
essai-alertes-silence: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_alertes_silence.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san
