# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-noms-montages vigie-noms-appairage-check
check: check-noms-montages vigie-noms-appairage-check
check-noms-montages: $(B)/test-noms-montages-san
	tools/base_jetable.sh $<
$(B)/test-noms-montages-san: tests/test_noms_montages.c src/db.c src/log.c src/buf.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/db.c src/log.c src/buf.c $(HUB_LIBS) -o $@
vigie-noms-appairage-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-noms-appairage.cjs vigie $(B)/gen/vigie

ALL_C += tests/test_noms_montages.c
