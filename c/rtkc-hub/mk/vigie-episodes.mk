# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-episodes-check
check: vigie-episodes-check
vigie-episodes-check:
	node ../../scripts/test-vigie-episodes.cjs
