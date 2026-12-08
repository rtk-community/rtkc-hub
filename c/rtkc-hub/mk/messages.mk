# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Codes stables des messages du hub (alertes, causes), PROPRE AU HUB C : src/messages_hub.c
# reconnaît le texte français du hub et rend un code et ses paramètres (?codes=1 sur
# /api/v1/alerts et /api/v1/watch/bases), vigie/messages.js les traduit (français, anglais).
# Inclus à la fin du Makefile : source ajoutée au hub, essai ajouté à check, valgrind, fuzz et normes.
MSG_SRC = src/messages_hub.c
HUB_SRC += $(MSG_SRC)
ALL_C += tests/test_messages_hub.c fuzz/fuzz_messages_hub.c
FUZZ_TARGETS += fuzz_messages_hub
fuzz: $(B)/fuzz_messages_hub
$(B)/mh-backoffice: $(B)/messages_hub.o
$(B)/mh-backoffice-san: $(MSG_SRC) src/messages_hub.h

$(B)/test-messages-hub-san: tests/test_messages_hub.c $(MSG_SRC) vigie/messages.js $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_messages_hub.c $(MSG_SRC) -ljansson -o $@
$(B)/test-messages-hub-vg: tests/test_messages_hub.c $(MSG_SRC) vigie/messages.js $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_messages_hub.c $(MSG_SRC) -ljansson -o $@
$(B)/fuzz_messages_hub: fuzz/fuzz_messages_hub.c $(MSG_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(MSG_SRC) -ljansson -o $@

.PHONY: messages-check messages-valgrind
check: messages-check
messages-check: $(B)/test-messages-hub-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-messages-hub-san
valgrind: messages-valgrind
messages-valgrind: $(B)/test-messages-hub-vg
	$(VG) $(B)/test-messages-hub-vg
