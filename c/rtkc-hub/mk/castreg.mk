# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des maquettes Vigie, chantier 17 : réglages du caster vus du hub (GET
# /api/v1/caster/settings), propre au hub C. Inclus à la fin du Makefile : sources ajoutées au hub,
# essais à check et valgrind. Pas de fuzz : la route ne lit aucune entrée extérieure (ni corps ni
# paramètre ; seulement stat de trois noms fixes).
CASTREG_SRC = src/castreg.c
HUB_SRC += src/castreg.c src/routes_castreg.c
ALL_C += tests/test_castreg.c
$(B)/mh-backoffice: $(B)/castreg.o $(B)/routes_castreg.o
$(B)/mh-backoffice-san: src/castreg.c src/routes_castreg.c src/castreg.h

$(B)/test-castreg-san: tests/test_castreg.c $(CASTREG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_castreg.c $(CASTREG_SRC) -ljansson -o $@
$(B)/test-castreg-vg: tests/test_castreg.c $(CASTREG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_castreg.c $(CASTREG_SRC) -ljansson -o $@

.PHONY: check-castreg valgrind-castreg essai-castreg
check: check-castreg essai-castreg
check-castreg: $(B)/test-castreg-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-castreg-san
valgrind: valgrind-castreg
valgrind-castreg: $(B)/test-castreg-vg
	$(VG) $(B)/test-castreg-vg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-castreg: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_castreg.py --c $(B)/mh-backoffice-san
