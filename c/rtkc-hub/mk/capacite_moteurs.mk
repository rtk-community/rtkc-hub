# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-capacite-moteurs-check
check: vigie-capacite-moteurs-check
vigie-capacite-moteurs-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-capacite-moteurs.cjs vigie $(B)/gen/vigie
