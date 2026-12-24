# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Versions publiées du hub (/api/v1/host/release, bandeau de Vigie, Système › Mises à jour), propre au
# hub C. Inclus à la fin du Makefile : sources ajoutées au hub, essais à check, valgrind, fuzz.
VERSIONS_SRC = src/versions_hub.c src/versions_etiquette.c src/host.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c \
               src/http.c src/buf.c
HUB_SRC += src/versions_hub.c src/versions_etiquette.c src/routes_versions.c
ALL_C += tests/test_versions_hub.c
$(B)/mh-backoffice: $(B)/versions_hub.o $(B)/versions_etiquette.o $(B)/routes_versions.o
$(B)/mh-backoffice-san: src/versions_hub.c src/versions_hub.h src/versions_etiquette.c src/versions_etiquette.h \
  src/routes_versions.c src/versions_routes.h

$(B)/test-versions-hub-san: tests/test_versions_hub.c $(VERSIONS_SRC) src/versions_hub.h src/versions_etiquette.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_versions_hub.c $(VERSIONS_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-versions-hub-vg: tests/test_versions_hub.c $(VERSIONS_SRC) src/versions_hub.h src/versions_etiquette.h $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_versions_hub.c $(VERSIONS_SRC) -ljansson -lcrypto -lm -o $@
$(B)/fuzz_versions_hub: fuzz/fuzz_versions_hub.c $(VERSIONS_SRC) src/versions_hub.h src/versions_etiquette.h $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(VERSIONS_SRC) -ljansson -lcrypto -lm -o $@

.PHONY: check-versions-hub valgrind-versions-hub essai-versions-hub fuzz-versions-hub
check: check-versions-hub essai-versions-hub
check-versions-hub: $(B)/test-versions-hub-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-versions-hub-san
valgrind: valgrind-versions-hub
valgrind-versions-hub: $(B)/test-versions-hub-vg
	$(VG) $(B)/test-versions-hub-vg
fuzz: fuzz-versions-hub
fuzz-versions-hub: $(B)/fuzz_versions_hub
	mkdir -p fuzz/corpus/fuzz_versions_hub
	$(B)/fuzz_versions_hub -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_versions_hub fuzz/seeds/fuzz_versions_hub
# De bout en bout : le hub C seul sur une base jetable (127.0.0.1).
essai-versions-hub: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_versions_hub.py --c $(B)/mh-backoffice-san
# Bandeau et Système › Mises à jour dans Chromium contre un faux hub (127.0.0.1).
.PHONY: vigie-annonce-version-check
check: vigie-annonce-version-check
vigie-annonce-version-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-annonce-version.cjs vigie $(B)/gen/vigie
