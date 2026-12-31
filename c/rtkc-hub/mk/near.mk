# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# NEAR base par base, PROPRE AU HUB C (migration 0192 ; docs/hub-c/near-bases.md). Les sources sont
# dans les listes communes du Makefile : near_db.c et near.c partout où castercfg.c est lié,
# near_poller.c dans mh-poller, routes_near.c dans mh-backoffice.
#   make near-check      partie pure sous ASan/UBSan (fuites comprises)
#   make near-valgrind   la même sous valgrind
#   make fuzz-near       motif, caster.yaml et aperçu
#   make vigie-near-check  écrans « Servie par NEAR » dans Chromium contre un faux hub (127.0.0.1)
#   make essai-near      de bout en bout : vrai caster C23, hub, mh-poller, sources et rovers NTRIP
NEAR_PUR = src/near.c src/text.c src/http.c src/buf.c
ALL_C += tests/test_near.c fuzz/fuzz_near.c
FUZZ_TARGETS += fuzz_near
fuzz: $(B)/fuzz_near

$(B)/test-near-san: tests/test_near.c $(NEAR_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_near.c $(NEAR_PUR) -lm -o $@
$(B)/test-near-vg: tests/test_near.c $(NEAR_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_near.c $(NEAR_PUR) -lm -o $@
$(B)/fuzz_near: fuzz/fuzz_near.c $(NEAR_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(NEAR_PUR) -lm -o $@

.PHONY: near-check near-valgrind fuzz-near vigie-near-check essai-near
check: near-check vigie-near-check
near-check: $(B)/test-near-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-near-san
valgrind: near-valgrind
near-valgrind: $(B)/test-near-vg
	$(VG) $(B)/test-near-vg
fuzz-near: $(B)/fuzz_near
	mkdir -p fuzz/corpus/fuzz_near
	$(B)/fuzz_near -max_total_time=$(FUZZ_SECONDS) -max_len=1024 -timeout=10 fuzz/corpus/fuzz_near
vigie-near-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-near.cjs vigie $(B)/gen/vigie
# Hors de `make check`, comme essai-comptes-rovers : il faut le caster C23.
.PHONY: essai-diffusion essai-arret-base
essai-arret-base: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_arret_base.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --caster $(CASTER)

essai-diffusion: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_diffusion.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --caster $(CASTER)

essai-near: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_near_bases.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --caster $(CASTER)

.PHONY: near-general-check
check: near-general-check
near-general-check: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_near_general.py $(B)/mh-backoffice-san

# Position donnée par le propriétaire d'une base : refusée loin de la 1005, sinon confirmée avant d'entrer dans NEAR.
.PHONY: check-position-proprietaire
check: check-position-proprietaire
check-position-proprietaire: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_position_proprietaire.py $<
