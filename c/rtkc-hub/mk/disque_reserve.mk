# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Réserve du disque (src/disque_reserve.h), PROPRE AU HUB C : sous elle, plus aucun gros fichier.
ALL_C += tests/test_disque_reserve.c
.PHONY: disque-reserve-check disque-reserve-valgrind essai-disque-reserve essai-disque-scripts
check: disque-reserve-check essai-disque-scripts essai-disque-reserve
$(B)/test-disque-reserve-san: tests/test_disque_reserve.c src/disque_reserve.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -o $@
$(B)/test-disque-reserve-vg: tests/test_disque_reserve.c src/disque_reserve.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< -o $@
# La règle des programmes du paquet, sans la réserve réduite des essais.
$(B)/test-disque-reserve: tests/test_disque_reserve.c src/disque_reserve.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $< -o $@
disque-reserve-check: $(B)/test-disque-reserve-san $(B)/test-disque-reserve
	$(B)/test-disque-reserve
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
valgrind: disque-reserve-valgrind
disque-reserve-valgrind: $(B)/test-disque-reserve-vg
	$(VG) $<
# De bout en bout sur deux petits disques en mémoire, montés dans un espace de montage privé et vraiment
# remplis. Sans droit de monter (unshare, ou sudo sans mot de passe), l'essai échoue en le disant.
essai-disque-reserve: $(B)/mh-backoffice-san $(B)/mh-qc-san $(B)/mh-ppp-san $(B)/mh-poller-san $(B)/mh-gnss $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_disque_reserve.py --c $(B)/mh-backoffice-san --qc $(B)/mh-qc-san \
	  --ppp $(B)/mh-ppp-san --poller $(B)/mh-poller-san --gnss $(B)/mh-gnss --hubctl $(B)/mh-hubctl-san
# Les scripts de deploy/ gardent la même réserve, lue dans src/disque_reserve.h.
essai-disque-scripts:
	$(PYTHON) -I ../../deploy/test_reserve_disque.py

# Publication du hub pendant que le caster démarre (entrypoint.sh écarte puis repose les fichiers).
$(B)/deplace-fichier.so: tests/deplace_fichier.c | $(B)
	$(CC) $(WARN) -std=c23 -O1 -g -fPIC -shared $< -ldl -o $@
.PHONY: essai-publication-demarrage
check: essai-publication-demarrage
essai-publication-demarrage: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster $(B)/deplace-fichier.so
	tools/base_jetable.sh $(PYTHON) -I tools/essai_publication_demarrage.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san \
	  --deplace $(B)/deplace-fichier.so
