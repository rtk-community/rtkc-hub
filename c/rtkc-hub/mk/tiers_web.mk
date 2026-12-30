# Leaflet, ECharts et MapLibre : pas dans le dépôt (tiers/). Posés, vérifiés, dans le dossier des pages
# avant tout ce qui les sert ou les lit ; sans réseau quand ils y sont déjà (tiers/bibliotheques.sh).
.PHONY: bibliotheques-web
bibliotheques-web:
	@TIERS_STATIC="$(HUB_STATIC)" ../../tiers/bibliotheques.sh leaflet echarts maplibre

$(B)/mh-backoffice $(B)/mh-backoffice-san $(B)/test-carte-san $(B)/test-carte-vg: | bibliotheques-web
