# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-tramage-client-check
check: vigie-tramage-client-check
vigie-tramage-client-check:
	node ../../clients/js/test-tramage.mjs
