# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Sauvegardes seulement sur ce serveur (propre au hub C, src/host.c mh_host_hors_machine) : règle de
# l'alerte « host:backup:offsite » (tests/test_sauvegarde_hors_machine.c), puis de bout en bout
# (tools/essai_sauvegarde_hors_machine.py) : relevés de l'agent, alerte levée et fermée, état écrit
# par deploy/host/rtkc-hub-backup.sh sans rien envoyer ailleurs (dépôt rclone factice, local).
# sauvegarde-copie-check : contenu de l'archive, montage de BACKUP_DIR et copies de l'exercice.
.PHONY: sauvegarde-copie-check sauvegarde-hors-machine-check sauvegarde-hors-machine-valgrind essai-sauvegarde-hors-machine
check: sauvegarde-copie-check sauvegarde-hors-machine-check essai-sauvegarde-hors-machine
valgrind: sauvegarde-hors-machine-valgrind
sauvegarde-copie-check:
	$(PYTHON) ../../deploy/host/test_backup_copie.py
	$(PYTHON) -I ../../scripts/test_exercice_restauration.py
$(B)/test-sauvegarde-hors-machine-san: tests/test_sauvegarde_hors_machine.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_sauvegarde_hors_machine.c $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
$(B)/test-sauvegarde-hors-machine-vg: tests/test_sauvegarde_hors_machine.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_sauvegarde_hors_machine.c $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
sauvegarde-hors-machine-check: $(B)/test-sauvegarde-hors-machine-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-sauvegarde-hors-machine-san
sauvegarde-hors-machine-valgrind: $(B)/test-sauvegarde-hors-machine-vg
	$(VG) $(B)/test-sauvegarde-hors-machine-vg
essai-sauvegarde-hors-machine: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sauvegarde_hors_machine.py --c $(B)/mh-backoffice-san
