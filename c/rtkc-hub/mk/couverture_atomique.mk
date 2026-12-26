# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-couverture-atomique
check: check-couverture-atomique
check-couverture-atomique: $(B)/test-couverture-atomique-san
	tools/base_jetable.sh $<
$(B)/test-couverture-atomique-san: tests/test_couverture_atomique.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@

ALL_C += tests/test_couverture_atomique.c
