# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-trafic-sessions-check
check: vigie-trafic-sessions-check
vigie-trafic-sessions-check:
	node ../../scripts/test-vigie-trafic-sessions.cjs
