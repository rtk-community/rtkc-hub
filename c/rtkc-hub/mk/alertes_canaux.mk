# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Alertes face à un canal en panne (propre au hub C) :
#  - notifications canal par canal (src/notify.c) : un canal en panne ne retient ni l'autre ni les
#    alertes suivantes ; faux webhook et faux Telegram sur 127.0.0.1.
ALL_C += tests/test_alertes_canaux.c
$(B)/test-alertes-canaux-san: tests/test_alertes_canaux.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_alertes_canaux.c $(TEST_POLLER_SRC) $(HUB_LIBS) -ldl -o $@

.PHONY: essai-alertes-canaux
check: essai-alertes-canaux
essai-alertes-canaux: $(B)/test-alertes-canaux-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-alertes-canaux-san
