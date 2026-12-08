# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Comptes des rovers gérés depuis le back-office (décision du propriétaire du 15/12/2026), PROPRES
# AU HUB C. Inclus par le Makefile après bases_vigie.mk : essais unitaires (make check, make
# valgrind), cible de fuzz (make fuzz), essai de bout en bout hub C + caster C23 + PostgreSQL
# (make essai-comptes-rovers). Les sources du serveur sont dans HUB_SRC, CLI_SRC et POLLER_SRC
# (le fichier rover.auth est écrit par castercfg.c, partout où il est lié).

RC_PUR = src/rovers_comptes.c src/rovers_comptes_db.c
RC_MIGR = $(HUB_MIGRATIONS)/0150_comptes_rovers.sql
# Fichiers vérifiés par make normes (ajoutés à ALL_C dans le Makefile).
RC_C = tests/test_rovers_comptes.c fuzz/fuzz_rovers_comptes.c
RC_FUZZ = fuzz_rovers_comptes

$(B)/test-rovers-comptes-san: tests/test_rovers_comptes.c $(CLI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rovers_comptes.c $(CLI_SRC) $(SRC) $(LIBS) $(HUB_LIBS) -lcrypt -o $@
$(B)/test-rovers-comptes-vg: tests/test_rovers_comptes.c $(CLI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rovers_comptes.c $(CLI_SRC) $(SRC) $(LIBS) $(HUB_LIBS) -lcrypt -o $@
$(B)/fuzz_rovers_comptes: fuzz/fuzz_rovers_comptes.c $(CLI_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(CLI_SRC) $(SRC) $(LIBS) $(HUB_LIBS) -o $@

.PHONY: rovers-comptes-check rovers-comptes-valgrind
rovers-comptes-check: $(B)/test-rovers-comptes-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rovers-comptes-san $(RC_MIGR)
rovers-comptes-valgrind: $(B)/test-rovers-comptes-vg
	$(VG) $(B)/test-rovers-comptes-vg $(RC_MIGR)

# De bout en bout : base PostgreSQL jetable, VRAI caster C23 (CASTER, comme verif-hub-complet) avec
# rover_auth_file, hub C (mh-backoffice et mh-poller sous assainisseurs), sources et rovers NTRIP.
.PHONY: essai-comptes-rovers
essai-comptes-rovers: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_comptes_rovers.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --caster $(CASTER)
