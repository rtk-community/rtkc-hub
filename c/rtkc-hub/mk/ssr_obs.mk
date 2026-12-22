# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Observation des corrections SSR, PROPRE AU HUB C (docs/hub-c/ssr-observe.md ; critères gelés :
# docs/hub-c/ssr-observe-criteres.md). Inclus à la fin du Makefile.
#   src/ssr_ages.c        âges des corrections par constellation (pur ; mh-backoffice, mh-ssr)
#   src/routes_ssr_obs.c  routes c_seul:: de /api/v1/ssr/ages (réglage éteint par défaut)
#   make ssr-ages-unitaire   critère D1, sous ASan/UBSan (fuites comprises)
#   make ssr-ages-valgrind   le même sous valgrind
#   make essai-ssr-ages      de bout en bout (D2 à D4) : mh-ssr, hub C, faux caster NTRIP, 127.0.0.1
ALL_C += src/ssr_ages.c src/routes_ssr_obs.c tests/test_ssr_ages.c tools/ssr_fabrique.c

$(B)/test-ssr-ages-san: tests/test_ssr_ages.c src/ssr_ages.c src/ssr_ages.h $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ssr_ages.c src/ssr_ages.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -ljansson -lm -o $@
$(B)/test-ssr-ages-vg: tests/test_ssr_ages.c src/ssr_ages.c src/ssr_ages.h $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ssr_ages.c src/ssr_ages.c ../../c_port/src/gc_geo.c $(GNSS_LIB) -ljansson -lm -o $@
# Fabrique de trames SSR pour les essais (jamais livrée) : satellites et âges demandés, encodés par
# le codec du dépôt (RTCM 1057/1058, 1240/1241…).
$(B)/ssr-fabrique: tools/ssr_fabrique.c $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/ssr_fabrique.c ../../c_port/src/gc_geo.c $(GNSS_LIB_SAN) -lm -o $@

.PHONY: ssr-ages-unitaire ssr-ages-valgrind essai-ssr-ages
ssr-ages-unitaire: $(B)/test-ssr-ages-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ssr-ages-san
ssr-ages-valgrind: $(B)/test-ssr-ages-vg
	$(VG) $(B)/test-ssr-ages-vg
check: ssr-ages-unitaire essai-ssr-ages
valgrind: ssr-ages-valgrind
essai-ssr-ages: $(B)/mh-backoffice-san $(B)/mh-ssr-san $(B)/ssr-fabrique
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ssr_ages.py --c $(B)/mh-backoffice-san --ssr $(B)/mh-ssr-san \
	  --fabrique $(B)/ssr-fabrique
