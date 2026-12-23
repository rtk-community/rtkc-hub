# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Durcissement, second lot (propre au hub C) : courriel du compte changé seulement avec le mot de
# passe actuel, « Se déconnecter » qui fait aussi tomber le jeton, fichiers d'état écrits d'un seul
# coup (mh_ecrire_atomique, src/prive.c).
# Inclus à la fin du Makefile (un fichier par chantier dans mk/).
ECRITURE_SRC = src/prive.c src/log.c src/buf.c
ALL_C += tests/test_ecriture_atomique.c

$(B)/test-ecriture-atomique-san: tests/test_ecriture_atomique.c $(ECRITURE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ecriture_atomique.c $(ECRITURE_SRC) -o $@
$(B)/test-ecriture-atomique-vg: tests/test_ecriture_atomique.c $(ECRITURE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ecriture_atomique.c $(ECRITURE_SRC) -o $@

.PHONY: check-ecriture-atomique valgrind-ecriture-atomique essai-durcissement2
check: check-ecriture-atomique
check-ecriture-atomique: $(B)/test-ecriture-atomique-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ecriture-atomique-san
valgrind: valgrind-ecriture-atomique
valgrind-ecriture-atomique: $(B)/test-ecriture-atomique-vg
	$(VG) $(B)/test-ecriture-atomique-vg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
check: essai-durcissement2
essai-durcissement2: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_durcissement2.py --c $(B)/mh-backoffice-san
