# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Le back-office reste joignable (propre au hub C) : part de connexions par adresse et délai de chaque
# requête (src/places.c, src/server.c ; HUB_MAX_CONNECTIONS, HUB_MAX_CONNECTIONS_PER_IP, HUB_REQUEST_TIMEOUT_S).
HUB_SRC += src/places.c
ALL_C += tests/test_places.c
$(B)/mh-backoffice: $(B)/places.o
$(B)/mh-backoffice-san: src/places.c src/places.h

PLACES_TEST = tests/test_places.c src/places.c src/garde.c src/http.c src/buf.c src/text.c
$(B)/test-places-san: $(PLACES_TEST) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(PLACES_TEST) -o $@
$(B)/test-places-vg: $(PLACES_TEST) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(PLACES_TEST) -o $@

.PHONY: places-check places-valgrind essai-places
check: places-check essai-places
places-check: $(B)/test-places-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
valgrind: places-valgrind
places-valgrind: $(B)/test-places-vg
	$(VG) $<
# De bout en bout, hub C seul sur une base jetable (127.0.0.1).
essai-places: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_places.py --c $(B)/mh-backoffice-san

.PHONY: essai-places-reglage
check: essai-places-reglage
essai-places-reglage: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_places_reglage.py --c $(B)/mh-backoffice-san
