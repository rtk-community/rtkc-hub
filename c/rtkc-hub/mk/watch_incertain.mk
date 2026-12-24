# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Surveillance des bases, « ne peut pas juger », PROPRE AU HUB C (docs/hub-c/surveillance-incertaine.md ;
# réglage « surveillance:incertitude » de `settings`, éteint par défaut). Inclus à la fin du Makefile.
#   src/watch.c                    mh_diagnose_c (pur ; déjà dans mh-poller, mh-auth-cli, fuzz_fleet)
#   src/routes_watch_incertain.c   routes c_seul:: de /api/v1/watch/uncertainty
#   make watch-incertain-check     essai unitaire sous ASan/UBSan (fuites comprises)
#   make watch-incertain-valgrind  le même sous valgrind
#   make essai-watch-incertain     de bout en bout : hub C et mh-poller, base jetable, 127.0.0.1
WI_PUR = src/watch.c src/json.c src/http.c src/buf.c src/text.c
HUB_SRC += src/routes_watch_incertain.c
ALL_C += tests/test_watch_incertain.c
$(B)/mh-backoffice: $(B)/routes_watch_incertain.o
$(B)/mh-backoffice-san: src/routes_watch_incertain.c

$(B)/test-watch-incertain-san: tests/test_watch_incertain.c $(WI_PUR) src/watch.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_watch_incertain.c $(WI_PUR) -ljansson -lm -o $@
$(B)/test-watch-incertain-vg: tests/test_watch_incertain.c $(WI_PUR) src/watch.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_watch_incertain.c $(WI_PUR) -ljansson -lm -o $@

.PHONY: watch-incertain-check watch-incertain-valgrind essai-watch-incertain
check: watch-incertain-check essai-watch-incertain
watch-incertain-check: $(B)/test-watch-incertain-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-watch-incertain-san
valgrind: watch-incertain-valgrind
watch-incertain-valgrind: $(B)/test-watch-incertain-vg
	$(VG) $(B)/test-watch-incertain-vg
essai-watch-incertain: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_watch_incertain.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san
