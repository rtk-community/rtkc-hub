# Les deux interfaces de relevé doivent conserver les mêmes calculs et exports.
.PHONY: rover-pwa-check
check: rover-pwa-check
rover-pwa-check:
	node ../../scripts/rover-pwa-check.mjs
	node ../../scripts/rover-pwa-check.mjs --vigie
