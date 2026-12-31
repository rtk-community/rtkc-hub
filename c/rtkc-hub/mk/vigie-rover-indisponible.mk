# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-rover-indisponible-check
check: vigie-rover-indisponible-check
vigie-rover-indisponible-check:
	node ../../scripts/test-vigie-rover-indisponible.cjs
