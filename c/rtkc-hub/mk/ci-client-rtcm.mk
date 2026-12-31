# SPDX-License-Identifier: AGPL-3.0-or-later
check: client-rtcm-check
.PHONY: client-rtcm-check
client-rtcm-check:
	node ../../clients/js/test-rtcm.mjs
