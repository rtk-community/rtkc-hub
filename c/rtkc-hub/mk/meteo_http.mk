# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Météo GNSS (décision du propriétaire du 14/12/2026) : client HTTP GET borné commun au contrôle
# EPN et à l'indice Kp (fichier identique dans les deux branches, à n'inclure qu'une fois).
HUB_SRC += src/meteo_http.c
$(B)/mh-backoffice: $(B)/meteo_http.o
$(B)/mh-backoffice-san: src/meteo_http.c src/meteo_http.h

$(B)/test-meteo-http-san: tests/test_meteo_http.c src/meteo_http.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_meteo_http.c src/meteo_http.c src/buf.c -levent_openssl -levent_pthreads -levent -lssl -lcrypto -lpthread -o $@
$(B)/test-meteo-http-vg: tests/test_meteo_http.c src/meteo_http.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_meteo_http.c src/meteo_http.c src/buf.c -levent_openssl -levent_pthreads -levent -lssl -lcrypto -lpthread -o $@
ALL_C += tests/test_meteo_http.c
.PHONY: meteo-http-check meteo-http-valgrind
check: meteo-http-check
meteo-http-check: $(B)/test-meteo-http-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-meteo-http-san
valgrind: meteo-http-valgrind
meteo-http-valgrind: $(B)/test-meteo-http-vg
	$(VG) $(B)/test-meteo-http-vg
