# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Connexions sortantes à un nom qui donne plusieurs adresses, essayées dans l'ordre comme le Rust
# (TcpStream::connect, try_connect de lettre) : client NTRIP (ntrip.c) et courriel (mail.c).
# Échec « Bout en bout » de la PR #410 : « localhost » = ::1 puis 127.0.0.1 sur les runners
# GitHub, relais TLS d'essai en IPv4 seul. Faux résolveur lié dans l'essai (tests/faux_resolveur.c).
CONNEXION_ADR_SRC = tests/faux_resolveur.c src/ntrip.c src/mail.c src/b64.c src/buf.c src/text.c src/log.c src/http.c
CONNEXION_ADR_LIBS = -levent_openssl -levent -lssl -lcrypto -ldl -lpthread
ALL_C += tests/test_connexion_adresses.c tests/faux_resolveur.c
$(B)/test-connexion-adresses-san: tests/test_connexion_adresses.c $(CONNEXION_ADR_SRC) tests/faux_resolveur.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_connexion_adresses.c $(CONNEXION_ADR_SRC) $(CONNEXION_ADR_LIBS) -o $@
$(B)/test-connexion-adresses-vg: tests/test_connexion_adresses.c $(CONNEXION_ADR_SRC) tests/faux_resolveur.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_connexion_adresses.c $(CONNEXION_ADR_SRC) $(CONNEXION_ADR_LIBS) -o $@

.PHONY: check-connexion-adresses valgrind-connexion-adresses
check: check-connexion-adresses
check-connexion-adresses: $(B)/test-connexion-adresses-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-connexion-adresses-san
valgrind: valgrind-connexion-adresses
valgrind-connexion-adresses: $(B)/test-connexion-adresses-vg
	$(VG) $(B)/test-connexion-adresses-vg
