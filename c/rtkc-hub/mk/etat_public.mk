# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Page d'état publique des points de montage (audit des casters, U4 ; décision du propriétaire du
# 15/12/2026), PROPRE AU HUB C, éteinte par défaut. Inclus à la fin du Makefile (un fichier par
# chantier dans mk/) : sources ajoutées au hub, essais ajoutés à check, valgrind, fuzz et normes.
# src/publiques.c : arrondi des positions (mh_pub_arrondir), le même que celui des futures pages
# publiques. Ce cœur n'était construit que par publiques.mk : son branchement complet devra garder
# une seule inscription de src/publiques.c dans HUB_SRC.
ETAT_PUR = src/etat_public.c src/publiques.c src/publiques_vigie.c src/publiques_rover.c src/buf.c src/http.c src/text.c
ETAT_HUB = src/etat_public.c src/routes_etat_public.c src/publiques.c
HUB_SRC += $(ETAT_HUB)
ALL_C += tests/test_etat_public.c fuzz/fuzz_etat_public.c
FUZZ_TARGETS += fuzz_etat_public
fuzz: $(B)/fuzz_etat_public
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(ETAT_HUB))
$(B)/mh-backoffice-san: $(ETAT_HUB) src/etat_public.h src/publiques.h

$(B)/test-etat-public-san: tests/test_etat_public.c $(ETAT_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_etat_public.c $(ETAT_PUR) -ljansson -lcrypto -lm -o $@
$(B)/test-etat-public-vg: tests/test_etat_public.c $(ETAT_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_etat_public.c $(ETAT_PUR) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_etat_public: fuzz/fuzz_etat_public.c $(ETAT_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ETAT_PUR) -ljansson -lcrypto -lm -o $@

.PHONY: etat-public-check etat-public-valgrind essai-etat-public
check: etat-public-check
etat-public-check: $(B)/test-etat-public-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-etat-public-san
valgrind: etat-public-valgrind
etat-public-valgrind: $(B)/test-etat-public-vg
	$(VG) $(B)/test-etat-public-vg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1) : éteinte par défaut (404),
# droits du réglage, page allumée (contenu, aucune donnée personnelle, CSP bloquante, cache,
# limite de débit), langues fr, en, es, de, it et /i18n/{es,de,it}.json, éteinte de nouveau ; puis
# l'écran du back-office et le choix de la langue de l'interface (node).
check: essai-etat-public
essai-etat-public: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_etat_public.py --c $(B)/mh-backoffice-san
	node ../../scripts/test-hub-etat-public-ui.cjs
	node ../../scripts/test-hub-langues.cjs
