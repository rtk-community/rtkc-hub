# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Fond de carte OpenFreeMap des cartes de Vigie, PROPRE AU HUB C, éteint par défaut (réglage de
# l'administrateur dans Système › Données). Le hub va chercher le style, les tuiles, les polices et
# les pictogrammes chez tiles.openfreemap.org (seul hôte, chemins en liste blanche) et les garde en
# cache sur disque : le navigateur ne contacte que le hub. Inclus à la fin du Makefile.
FOND_PUR = src/fond_carte.c src/meteo_http.c src/buf.c src/log.c
FOND_HUB = src/fond_carte.c src/routes_fond_carte.c
HUB_SRC += $(FOND_HUB)
ALL_C += tests/test_fond_carte.c
$(B)/mh-backoffice: $(patsubst src/%.c,$(B)/%.o,$(FOND_HUB))
$(B)/mh-backoffice-san: $(FOND_HUB) src/fond_carte.h

FOND_LIBS = -levent_openssl -levent -lssl -lcrypto -ljansson -lpthread
$(B)/test-fond-carte-san: tests/test_fond_carte.c $(FOND_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_fond_carte.c $(FOND_PUR) $(FOND_LIBS) -o $@
$(B)/test-fond-carte-vg: tests/test_fond_carte.c $(FOND_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_fond_carte.c $(FOND_PUR) $(FOND_LIBS) -o $@

.PHONY: fond-carte-check fond-carte-valgrind essai-fond-carte
check: fond-carte-check
fond-carte-check: $(B)/test-fond-carte-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-fond-carte-san
valgrind: fond-carte-valgrind
fond-carte-valgrind: $(B)/test-fond-carte-vg
	$(VG) $(B)/test-fond-carte-vg
# De bout en bout : le hub C (assainisseurs) seul sur une base jetable, sur 127.0.0.1, avec un faux
# amont local (MH_FOND_CARTE_AMONT_ESSAI) qui compte ses requêtes : éteint par défaut (404 sans
# aucune requête sortante), droits, chemins refusés, cache, plafond de taille ; puis Chromium.
check: essai-fond-carte
essai-fond-carte: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_fond_carte.py --c $(B)/mh-backoffice-san
