# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Partage des places de l'appairage entre les demandeurs. Inclus à la fin du Makefile : source ajoutée au hub, essai du
# calcul à check et à valgrind, essai de bout en bout sur une base jetable (127.0.0.1).
HUB_SRC += src/appairage_places.c
ALL_C += tests/test_appairage_places.c
$(B)/mh-backoffice: $(B)/appairage_places.o
$(B)/mh-backoffice-san: src/appairage_places.c src/appairage_places.h

PLACES_ESSAI = tests/test_appairage_places.c src/appairage_places.c src/garde.c src/http.c src/buf.c src/text.c
$(B)/test-appairage-places-san: $(PLACES_ESSAI) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(PLACES_ESSAI) -lpq -ljansson -lcrypto -o $@
$(B)/test-appairage-places-vg: $(PLACES_ESSAI) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(PLACES_ESSAI) -lpq -ljansson -lcrypto -o $@

.PHONY: check-appairage-places valgrind-appairage-places essai-appairage-places
check: check-appairage-places essai-appairage-places
check-appairage-places: $(B)/test-appairage-places-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-appairage-places-san
valgrind: valgrind-appairage-places
valgrind-appairage-places: $(B)/test-appairage-places-vg
	$(VG) $(B)/test-appairage-places-vg
essai-appairage-places: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_appairage_places.py $<
