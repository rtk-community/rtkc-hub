# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Observation des corrections SSR, PROPRE AU HUB C (docs/hub-c/ssr-observe.md ; critères gelés :
# docs/hub-c/ssr-observe-criteres.md). Inclus à la fin du Makefile.
#   src/ssr_ages.c        âges des corrections par constellation (pur ; mh-backoffice, mh-ssr)
#   src/routes_ssr_obs.c  routes c_seul:: de /api/v1/ssr/ages (réglage éteint par défaut)
#   make ssr-ages-unitaire   critère D1, sous ASan/UBSan (fuites comprises)
#   make ssr-ages-valgrind   le même sous valgrind
#   make essai-ssr-ages      de bout en bout (D2, D3) : mh-ssr, hub C, faux caster NTRIP, 127.0.0.1
#   src/ginan_observe.c   Ginan observé : lecture de son flux par mh-poller (réglage éteint par défaut)
#   src/ginan_observe_pur.c  sa partie pure (état, divergence)
#   make ginan-observe-unitaire / ginan-observe-valgrind   partie pure (C2 à C6 pour la logique)
#   make essai-ginan-observe de bout en bout (C1 à C7, C9) : mh-poller, hub C, faux caster, 127.0.0.1
#   make essai-sans-sortie   la garde tools/sans_sortie.py (E3) ; make check-sans-sortie : make check
#                            entier sous la garde (E2 ; root ou sudo sans mot de passe)
ALL_C += src/ssr_ages.c src/routes_ssr_obs.c tests/test_ssr_ages.c tools/ssr_fabrique.c \
         src/ginan_observe.c src/ginan_observe_pur.c tests/test_ginan_observe.c

$(B)/test-ssr-ages-san: tests/test_ssr_ages.c src/ssr_ages.c src/ssr_ages.h $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ssr_ages.c src/ssr_ages.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -ljansson -lm -o $@
$(B)/test-ssr-ages-vg: tests/test_ssr_ages.c src/ssr_ages.c src/ssr_ages.h $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ssr_ages.c src/ssr_ages.c ../../c_port/src/gc_geo.c $(GNSS_LIB) -ljansson -lm -o $@
# Fabrique de trames SSR pour les essais (jamais livrée) : satellites et âges demandés, encodés par
# le codec du dépôt (RTCM 1057/1058, 1240/1241…).
$(B)/ssr-fabrique: tools/ssr_fabrique.c $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/ssr_fabrique.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -lm -o $@

$(B)/test-ginan-observe-san: tests/test_ginan_observe.c src/ginan_observe_pur.c src/ginan_observe.h $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ginan_observe.c src/ginan_observe_pur.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -lm -o $@
$(B)/test-ginan-observe-vg: tests/test_ginan_observe.c src/ginan_observe_pur.c src/ginan_observe.h $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ginan_observe.c src/ginan_observe_pur.c ../../c_port/src/gc_geo.c $(GNSS_LIB) -lm -o $@

.PHONY: ssr-ages-unitaire ssr-ages-valgrind essai-ssr-ages ginan-observe-unitaire ginan-observe-valgrind \
	essai-ginan-observe essai-sans-sortie check-sans-sortie
ssr-ages-unitaire: $(B)/test-ssr-ages-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ssr-ages-san
ssr-ages-valgrind: $(B)/test-ssr-ages-vg
	$(VG) $(B)/test-ssr-ages-vg
ginan-observe-unitaire: $(B)/test-ginan-observe-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ginan-observe-san
ginan-observe-valgrind: $(B)/test-ginan-observe-vg
	$(VG) $(B)/test-ginan-observe-vg
check: ssr-ages-unitaire essai-ssr-ages ginan-observe-unitaire essai-ginan-observe essai-sans-sortie
valgrind: ssr-ages-valgrind ginan-observe-valgrind
essai-ssr-ages: $(B)/mh-backoffice-san $(B)/mh-ssr-san $(B)/ssr-fabrique
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ssr_ages.py --c $(B)/mh-backoffice-san --ssr $(B)/mh-ssr-san \
	  --fabrique $(B)/ssr-fabrique --sortie $(B)/resultats-ssr-ages.json
essai-ginan-observe: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/ssr-fabrique
	$(PYTHON) -I tools/essai_duree_ginan.py
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ginan_observe.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --fabrique $(B)/ssr-fabrique --sortie $(B)/resultats-ginan-observe.json
# La garde elle-même (E3). Sans unshare, nft ou droits (ni root ni sudo sans mot de passe), l'essai
# le dit et échoue : rien n'est sauté en silence.
essai-sans-sortie:
	$(PYTHON) -I tools/essai_sans_sortie.py
# make check entier sous la garde (E2) : échoue si un essai tente de sortir de la machine.
check-sans-sortie:
	$(PYTHON) -I tools/sans_sortie.py --journal $(B)/sans-sortie.json -- $(MAKE) check
