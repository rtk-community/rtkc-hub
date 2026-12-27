# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Pages publiques Vigie (demande du propriétaire du 16/12/2026 : « et les pages publiques aussi »),
# PROPRES AU HUB C, éteintes par défaut. Inclus à la fin du Makefile. src/publiques.c est déjà dans
# HUB_SRC (mk/etat_public.mk) : il n'y est pas inscrit une deuxième fois. Le gabarit Vigie
# (publiques_vigie.c) est pur ; les routes et la lecture de la base sont liées au seul serveur.
PUB_VIGIE_HUB = src/publiques_vigie.c src/routes_publiques.c src/publiques_donnees.c src/publiques_recepteurs.c \
                src/publiques_bilan.c src/publiques_rover.c
HUB_SRC += $(PUB_VIGIE_HUB)
# Le relevé cumule trafic et sondes du bilan avant leur purge (watch_db.c), page /bilan allumée ou non.
POLLER_SRC += src/publiques_bilan.c
$(B)/mh-poller: $(B)/publiques_bilan.o
$(B)/mh-poller-san: src/publiques_bilan.c src/publiques_bilan.h
$(B)/mh-hubctl: $(B)/publiques_bilan.o
$(B)/mh-hubctl-san: src/publiques_bilan.c src/publiques_bilan.h
# mh-transform et mh-qc reprennent les modules de mh-poller (watch_db.c compris).
$(B)/mh-transform $(B)/mh-qc: $(B)/publiques_bilan.o
$(B)/mh-transform-san $(B)/mh-qc-san: src/publiques_bilan.c src/publiques_bilan.h
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(PUB_VIGIE_HUB))
$(B)/mh-backoffice-san: $(PUB_VIGIE_HUB) src/publiques_vigie.h src/routes_publiques.h src/publiques.h src/publiques_recepteurs.h \
                        src/publiques_bilan.h src/publiques_rover.h
# /rover-vigie-sw.js : service worker de /rover, lu dans la table des fichiers Vigie (vigie.h), donc
# lié au seul serveur, comme cette table (vigie.mk).
VIGIE_UI_SRC += src/routes_rover_vigie.c
$(B)/mh-backoffice: $(B)/routes_rover_vigie.o
$(B)/mh-backoffice-san: src/routes_rover_vigie.c
$(B)/routes_rover_vigie.o: $(B)/gen/vigie_fichiers.c

# Essais du cœur (les mêmes que publiques.mk, gardé pour le workflow pages-publiques.yml) : unitaires
# sous ASan + UBSan et sous valgrind, bilan contre une base jetable, fuzz, normes (ALL_C).
PUB_PUR = src/publiques.c src/publiques_vigie.c src/publiques_rover.c src/buf.c
PUB_BILAN = src/publiques_bilan.c $(PUB_PUR) src/db.c src/log.c
ALL_C += src/publiques_vigie.c src/publiques_rover.c src/routes_rover_vigie.c src/routes_publiques.c src/publiques_donnees.c src/publiques_bilan.c \
         tests/test_publiques.c tests/test_publiques_bilan.c fuzz/fuzz_publiques.c fuzz/fuzz_publiques_bilan.c \
         tools/mesure_publiques.c src/publiques_recepteurs.c tests/test_publiques_recepteurs.c \
         fuzz/fuzz_publiques_recepteurs.c
FUZZ_TARGETS += fuzz_publiques fuzz_publiques_bilan fuzz_publiques_recepteurs
fuzz: $(B)/fuzz_publiques $(B)/fuzz_publiques_bilan $(B)/fuzz_publiques_recepteurs
PUB_RECEP = src/publiques_recepteurs.c
$(B)/test-publiques-recepteurs-san: tests/test_publiques_recepteurs.c $(PUB_RECEP) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_publiques_recepteurs.c $(PUB_RECEP) -ljansson -o $@
$(B)/test-publiques-recepteurs-vg: tests/test_publiques_recepteurs.c $(PUB_RECEP) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_publiques_recepteurs.c $(PUB_RECEP) -ljansson -o $@
$(B)/fuzz_publiques_recepteurs: fuzz/fuzz_publiques_recepteurs.c $(PUB_RECEP) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PUB_RECEP) -ljansson -o $@

$(B)/test-publiques-san: tests/test_publiques.c $(PUB_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_publiques.c $(PUB_PUR) -ljansson -lcrypto -lm -o $@
$(B)/test-publiques-vg: tests/test_publiques.c $(PUB_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_publiques.c $(PUB_PUR) -ljansson -lcrypto -lm -o $@
$(B)/test-publiques-bilan-san: tests/test_publiques_bilan.c $(PUB_BILAN) src/migrate.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_publiques_bilan.c $(PUB_BILAN) src/migrate.c -lpq -ljansson -lcrypto -lm -lpthread -o $@
$(B)/test-publiques-bilan-vg: tests/test_publiques_bilan.c $(PUB_BILAN) src/migrate.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_publiques_bilan.c $(PUB_BILAN) src/migrate.c -lpq -ljansson -lcrypto -lm -lpthread -o $@
$(B)/fuzz_publiques: fuzz/fuzz_publiques.c $(PUB_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PUB_PUR) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_publiques_bilan: fuzz/fuzz_publiques_bilan.c $(PUB_BILAN) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PUB_BILAN) -lpq -ljansson -lcrypto -lm -lpthread -o $@
# Binaire de mesure : options du binaire de production (-O2, durci).
$(B)/mesure-publiques: tools/mesure_publiques.c $(PUB_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) -O2 -g $(LDHARDEN) tools/mesure_publiques.c $(PUB_PUR) -lcrypto -lm -o $@

.PHONY: publiques-check publiques-valgrind publiques-mesure
check: publiques-check
publiques-check: $(B)/test-publiques-san $(B)/test-publiques-bilan-san $(B)/test-publiques-recepteurs-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-publiques-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-publiques-recepteurs-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-publiques-bilan-san
valgrind: publiques-valgrind
publiques-valgrind: $(B)/test-publiques-vg $(B)/test-publiques-bilan-vg $(B)/test-publiques-recepteurs-vg
	$(VG) $(B)/test-publiques-vg
	$(VG) $(B)/test-publiques-recepteurs-vg
	tools/base_jetable.sh $(VG) $(B)/test-publiques-bilan-vg
publiques-mesure: $(B)/mesure-publiques
	$(B)/mesure-publiques

# Banc de comparaison (protocole Vigie, huitième amendement) : la page écrite par le même code que le
# hub, à partir des données d'un jeu tests/vigie/publiques-<page>.json ; outil d'essai, hors du serveur.
PUB_BANC = tools/pub_banc.c tools/publiques_banc.c $(PUB_PUR)
ALL_C += tools/pub_banc.c tools/publiques_banc.c
$(B)/pub-banc: $(PUB_BANC) tools/publiques_banc.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) -Itools $(WARN) $(SAN) $(PUB_BANC) -ljansson -lcrypto -lm -o $@
essai-vigie-ui essai-vigie-maquettes essai-vigie-maquettes-v2 essai-vigie-maquettes-v1: $(B)/pub-banc

# Manuel des opérateurs (/manuel, propre au C) : chaque lien d'aide du back-office (index.html servi,
# scripts Vigie, lien « Français » de /help) répond 200 et son ancre existe, et l'outil « help » du
# serveur MCP rend la page /manuel, page publique Aide éteinte comme allumée.
.PHONY: essai-manuel
check: essai-manuel
essai-manuel: $(B)/mh-backoffice-san $(B)/mh-mcp-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_manuel.py --c $(B)/mh-backoffice-san --mcp $(B)/mh-mcp-san

# Déploiements d'avant : HUB_OPERATOR_NAME et HUB_OPERATOR_CONTACT, valeurs par défaut des pages
# publiques tant que l'administrateur n'a rien écrit (exploitant, responsable, contact). HUB_SOURCE_URL :
# licence et code source de la version servie, sans compte (GET /source, connexion, pages publiques).
.PHONY: essai-exploitant-env
check: essai-exploitant-env
essai-exploitant-env: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_exploitant_env.py --c $(B)/mh-backoffice-san

# Bilan annuel : cumul du trafic et des sondes avant leur purge (mh-hubctl purge, même code que
# mh-poller), page /bilan allumée ou non ; relevé, publication et retrait par l'API.
.PHONY: essai-bilan-cumul
essai-bilan-cumul: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bilan_cumul.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san
