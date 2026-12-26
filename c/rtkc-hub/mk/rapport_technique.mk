# SPDX-License-Identifier: AGPL-3.0-or-later
ALL_C += tests/test_rapport_technique.c tests/test_pertes_journal.c
RT_SRC = tests/test_rapport_technique.c src/rapport_technique.c
$(B)/test-rapport-technique-san: $(RT_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(RT_SRC) -lm -o $@
$(B)/test-rapport-technique-vg: $(RT_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(RT_SRC) -lm -o $@
$(B)/test-pertes-journal-san: tests/test_pertes_journal.c src/journal.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections $< -Wl,--gc-sections -lpthread -o $@
.PHONY: rapport-technique-check rapport-technique-valgrind essai-rapport-technique
check: rapport-technique-check essai-rapport-technique vigie-rapport-technique-check
valgrind: rapport-technique-valgrind
rapport-technique-check: $(B)/test-rapport-technique-san $(B)/test-pertes-journal-san
	cd $(CURDIR) && sha256sum --check rapport-technique.sha256
	$(B)/test-rapport-technique-san
	$(B)/test-pertes-journal-san
rapport-technique-valgrind: $(B)/test-rapport-technique-vg
	$(VG) $<
essai-rapport-technique: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rapport_technique.py $<

.PHONY: vigie-rapport-technique-check
vigie-rapport-technique-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-rapport-technique.cjs vigie $(B)/gen/vigie
