# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-filtres-zones-check
check: vigie-filtres-zones-check
vigie-filtres-zones-check:
	node ../../scripts/test-vigie-filtres-zones.cjs
