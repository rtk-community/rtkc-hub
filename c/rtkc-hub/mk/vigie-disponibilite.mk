# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-disponibilite-check
check: vigie-disponibilite-check
vigie-disponibilite-check:
	node ../../scripts/test-vigie-disponibilite.cjs

DISPO_ESSAI_SRC := $(addprefix src/,auth.c b64.c donnees_dispo_params.c collecte_noms.c query.c resp.c http.c buf.c text.c json.c log.c garde.c)
ALL_C += tests/test_donnees_dispo.c
.PHONY: disponibilite-unite essai-disponibilite
check: disponibilite-unite essai-disponibilite
$(B)/test-donnees-dispo-san: tests/test_donnees_dispo.c $(DISPO_ESSAI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections -Wl,--gc-sections $< $(DISPO_ESSAI_SRC) $(HUB_LIBS) -o $@
disponibilite-unite: $(B)/test-donnees-dispo-san
	$<
essai-disponibilite: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_donnees_dispo.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san --hubctl $(B)/mh-hubctl-san
