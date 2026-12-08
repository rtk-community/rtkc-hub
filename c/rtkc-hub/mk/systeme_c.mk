# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Groupe Système de la Vigie : données que le hub Rust n'a pas (décision du propriétaire du 16/12),
# PROPRES AU HUB C : invitations de comptes, dernière venue, coupure mesurée des mises à jour du
# hub (src/routes_systeme_c.c). Inclus à la fin du Makefile : sources ajoutées au hub, essais
# ajoutés à check, valgrind, fuzz et normes. L'état NTP et le disque USB sont dans l'agent de la
# machine (HOST_AGENT_LIB, essais de tests/test_host.c).
SYSC_PUR = src/invitations.c src/coupure.c
HUB_SRC += $(SYSC_PUR) src/routes_systeme_c.c
ALL_C += tests/test_systeme_c.c fuzz/fuzz_invitations.c
FUZZ_TARGETS += fuzz_invitations
$(B)/mh-backoffice: $(B)/invitations.o $(B)/coupure.o $(B)/routes_systeme_c.o
$(B)/mh-backoffice-san: $(SYSC_PUR) src/routes_systeme_c.c src/invitations.h src/coupure.h

$(B)/test-systeme-c-san: tests/test_systeme_c.c $(SYSC_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_systeme_c.c $(SYSC_PUR) -ljansson -lm -o $@
$(B)/test-systeme-c-vg: tests/test_systeme_c.c $(SYSC_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_systeme_c.c $(SYSC_PUR) -ljansson -lm -o $@
$(B)/fuzz_invitations: fuzz/fuzz_invitations.c $(SYSC_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SYSC_PUR) -ljansson -lm -o $@

.PHONY: check-systeme-c valgrind-systeme-c fuzz-invitations essai-systeme-c
check: check-systeme-c essai-systeme-c
check-systeme-c: $(B)/test-systeme-c-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-systeme-c-san
valgrind: valgrind-systeme-c
valgrind-systeme-c: $(B)/test-systeme-c-vg
	$(VG) $(B)/test-systeme-c-vg
fuzz: fuzz-invitations
fuzz-invitations: $(B)/fuzz_invitations
	mkdir -p fuzz/corpus/fuzz_invitations
	$(B)/fuzz_invitations -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_invitations fuzz/seeds/fuzz_invitations
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-systeme-c: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_systeme_c.py --c $(B)/mh-backoffice-san
