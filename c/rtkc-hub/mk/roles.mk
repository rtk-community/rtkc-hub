# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Données des maquettes Vigie, chantier 24 : tableau des droits (GET /roles) et rappel de la double
# vérification (POST /users/{id}/remind), propres au hub C. Inclus à la fin du Makefile (un fichier
# par chantier dans mk/) : sources ajoutées au hub, essais ajoutés à check, valgrind et normes.
ROLES_SRC = src/roles.c src/buf.c
HUB_SRC += src/roles.c src/routes_roles.c
ALL_C += tests/test_roles.c
$(B)/mh-backoffice: $(B)/roles.o $(B)/routes_roles.o
$(B)/mh-backoffice-san: src/roles.c src/routes_roles.c src/roles.h

$(B)/test-roles-san: tests/test_roles.c $(ROLES_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_roles.c $(ROLES_SRC) -ljansson -o $@
$(B)/test-roles-vg: tests/test_roles.c $(ROLES_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_roles.c $(ROLES_SRC) -ljansson -o $@

.PHONY: check-roles valgrind-roles essai-roles
check: check-roles
check-roles: $(B)/test-roles-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-roles-san
valgrind: valgrind-roles
valgrind-roles: $(B)/test-roles-vg
	$(VG) $(B)/test-roles-vg
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1), un compte de chaque rôle,
# un faux serveur de courriel local.
check: essai-roles
essai-roles: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_roles.py --c $(B)/mh-backoffice-san
