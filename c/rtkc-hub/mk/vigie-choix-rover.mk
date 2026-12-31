# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-choix-rover-check
check: vigie-choix-rover-check
vigie-choix-rover-check:
	node ../../scripts/test-vigie-choix-rover.cjs
check: essai-near
