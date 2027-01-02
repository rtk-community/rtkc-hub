# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Lignes de base RTK et couplage RTK + PPP des bases : port de crates/hub/src/rtk.rs et
# crates/hub/src/hybrid.rs (migration en C23 du service gnss-ppp, docs/migration-c/inventaire.md).
# Pas encore appelé par un programme du hub C : essais, comparaison et valgrind.
#   make check-rtk       essais repris des modules Rust (ASan + UBSan, fuites comprises)
#   make valgrind-rtk    mêmes essais, et la comparaison, sous valgrind
#   make compare-rtk     le C contre l'oracle Rust (oracle-gnss, commandes rtk_* et hybrid), au bit
#                        près, sur une base PostgreSQL jetable (tools/base_jetable.sh, 127.0.0.1) ;
#                        l'heure du Rust est fixée par tools/heure_figee.c (LD_PRELOAD)
# hybrid.c écrit en base : les essais se lient avec tout le service (sans son main).
RTK_SRC = $(filter-out tools/mh_service_cli.c,$(GINAN_SYNC_SRC))
ALL_C += src/rtk.c src/rtk_db.c src/hybrid.c tests/test_rtk.c tools/heure_figee.c

$(B)/heure_figee.so: tools/heure_figee.c | $(B)
	$(CC) -std=$(STD) -Wall -Wextra -Wpedantic -Werror -shared -fPIC $< -o $@ -ldl

$(B)/test-rtk-san: tests/test_rtk.c $(RTK_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rtk.c $(RTK_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-rtk-vg: tests/test_rtk.c $(RTK_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rtk.c $(RTK_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

RTK_CAS ?= 4000
RTK_SCENARIOS ?= 300
.PHONY: check-rtk valgrind-rtk compare-rtk essai-voisines-rtk
check: check-rtk essai-voisines-rtk
essai-voisines-rtk: $(B)/mh-service-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_voisines_rtk.py --c $< --hubctl $(B)/mh-hubctl-san
check-rtk: $(B)/test-rtk-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rtk-san
valgrind: valgrind-rtk
# Sortie du Rust (étape 7) : côté Rust figé (tools/rust_fige.py : réponses, tables de sa base).
valgrind-rtk: $(B)/test-rtk-vg $(B)/mh-service-vg $(B)/heure_figee.so $(B)/mh-hubctl-san
	$(VG) $(B)/test-rtk-vg
	tools/base_jetable.sh $(PYTHON) -I tools/compare_rtk.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-vg \
	  --heure $(B)/heure_figee.so --cas 300 --scenarios 30 --valgrind --gel $@ --hubctl $(B)/mh-hubctl-san
compare-rtk: $(B)/mh-service-san $(B)/heure_figee.so
	tools/base_jetable.sh $(PYTHON) -I tools/compare_rtk.py --oracle $(ORACLE_GNSS) --c $(B)/mh-service-san \
	  --heure $(B)/heure_figee.so --cas $(RTK_CAS) --scenarios $(RTK_SCENARIOS)
