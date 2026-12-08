# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Validation des bases (défaut de l'audit Vigie du 16/12/2026), propre au hub C : règles pures
# (src/bases_validation.c) liées au hub et à mh-poller (surveillance), essais unitaires (check,
# valgrind), essai de bout en bout sur une base jetable. Pas de fuzz : les règles ne lisent que des
# états déjà en base (aucune entrée extérieure brute).
VALIDATION_SRC = src/bases_validation.c
HUB_SRC += $(VALIDATION_SRC)
POLLER_SRC += $(VALIDATION_SRC)
ALL_C += tests/test_bases_validation.c
$(B)/mh-backoffice: $(B)/bases_validation.o
$(B)/mh-backoffice-san: $(VALIDATION_SRC) src/bases_validation.h
$(B)/mh-poller: $(B)/bases_validation.o
$(B)/mh-poller-san: $(VALIDATION_SRC) src/bases_validation.h
# mh-hubctl lit les règles par watch_db.c (purge, surveillance) ; ses dépendances sont lues avant ce fichier.
$(B)/mh-hubctl: $(B)/bases_validation.o
# mh-transform, mh-qc, mh-ppp et mh-ssr embarquent aussi watch_db.c (modules de mh-poller) : même raison, la liste de leurs
# objets est figée avant que ce fichier n'ajoute les règles à POLLER_SRC.
$(B)/mh-transform: $(B)/bases_validation.o
$(B)/mh-qc: $(B)/bases_validation.o
$(B)/mh-ppp: $(B)/bases_validation.o
$(B)/mh-ssr: $(B)/bases_validation.o

$(B)/test-bases-validation-san: tests/test_bases_validation.c $(VALIDATION_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bases_validation.c $(VALIDATION_SRC) -o $@
$(B)/test-bases-validation-vg: tests/test_bases_validation.c $(VALIDATION_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bases_validation.c $(VALIDATION_SRC) -o $@

.PHONY: check-validation-bases valgrind-validation-bases essai-validation-bases
check: check-validation-bases essai-validation-bases
check-validation-bases: $(B)/test-bases-validation-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-bases-validation-san
valgrind: valgrind-validation-bases
valgrind-validation-bases: $(B)/test-bases-validation-vg
	$(VG) $(B)/test-bases-validation-vg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-validation-bases: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_validation_bases.py --c $(B)/mh-backoffice-san
