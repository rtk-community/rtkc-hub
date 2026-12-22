Version ea0e805, ralenti 4 ×, 5 tours ; calibrage : 64.6 ms sans ralenti, médiane 177.9 ms pendant les tours ; charge {'debut': [15.86, 9.85, 6.42], 'fin': [8.9, 8.89, 6.67], 'coeurs': 4} ; erreurs de script : 0

| Page | Complète, médiane (ms) | Complète, pire (ms) | Premier rendu, médiane (ms) | Requêtes | En cache | Octets | En série |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Accueil | 764 | 841 | 764 | 24 | 14 | 1965867 | 5 |
| Bases | 819 | 968 | 610 | 15 | 16 | 1881555 | 4 |
| Rovers | 336 | 364 | 336 | 11 | 15 | 105956 | 5 |
| Alertes | 380 | 450 | 380 | 12 | 12 | 1965028 | 4 |
| Statistiques | 1109 | 1380 | 912 | 18 | 12 | 311678 | 4 |
| Réseau › Caster | 271 | 452 | 271 | 15 | 12 | 13341 | 8 |
| Réseau › Flux | 173 | 331 | 173 | 10 | 12 | 5705 | 5 |
| Réseau › Sessions | 254 | 385 | 254 | 11 | 12 | 129319 | 3 |
| Réseau › Transformations | 398 | 611 | 398 | 10 | 12 | 1825729 | 3 |
| Réseau › VBS | 123 | 247 | 123 | 11 | 13 | 5255 | 5 |
| Réseau › Calculs GNSS | 391 | 547 | 391 | 12 | 13 | 1827358 | 5 |
| Système › Serveur | 169 | 380 | 169 | 17 | 12 | 18258 | 5 |
| Système › Secours | 111 | 173 | 111 | 9 | 12 | 5531 | 3 |
| Système › Mises à jour | 164 | 306 | 164 | 13 | 12 | 11678 | 5 |
| Système › Casters publics | 94 | 196 | 94 | 9 | 12 | 3735 | 4 |
| Système › Ressources | 176 | 195 | 176 | 9 | 12 | 10457 | 4 |
| Système › Déplacement SSD | 133 | 169 | 133 | 9 | 12 | 10456 | 5 |
| Système › Textes légaux | 116 | 296 | 116 | 10 | 12 | 14619 | 5 |
| Système › Comptes | 340 | 413 | 340 | 17 | 12 | 1184637 | 7 |
| Système › Données | 235 | 388 | 235 | 23 | 12 | 17688 | 4 |
| Système › DNS dynamique | 125 | 295 | 125 | 10 | 12 | 7511 | 4 |

| Route | Attente serveur, médiane (ms) | Pire (ms) | Requêtes |
| --- | ---: | ---: | ---: |
| `/api/v1/stats/network?hours=720` | 772.5 | 893.4 | 5 |
| `/api/v1/stats/network/peaks?days=30` | 676.9 | 919.8 | 5 |
| `/api/v1/rovers/stats?days=30&part=summary` | 298.1 | 399.6 | 5 |
| `/api/v1/stats/availability?days=30` | 245.7 | 277.9 | 5 |
| `/api/v1/bases-compact` | 241.2 | 343.7 | 10 |
| `/api/v1/bases?limit=2000` | 155.9 | 221.0 | 25 |
| `/api/v1/stats/rtcm/counts?hours=720` | 131.7 | 185.6 | 5 |
| `/api/v1/stats/rovers/distinct?days=30` | 126.6 | 148.9 | 5 |
| `/api/v1/rovers/stats?hours=1` | 125.0 | 251.2 | 5 |
| `/api/v1/bases?limit=1000` | 106.2 | 165.5 | 5 |
| `/api/v1/stats/network?hours=24` | 105.5 | 122.3 | 5 |
| `/api/v1/stats/network/concurrent?hours=24` | 86.4 | 105.2 | 5 |
| `/api/v1/rovers/stats?days=30&part=heatmap` | 66.2 | 100.8 | 5 |
| `/api/v1/sessions?active=false&limit=100` | 54.5 | 74.4 | 5 |
| `/api/v1/stats/availability?hours=24` | 30.4 | 56.6 | 5 |
| `/api/v1/rovers/map?kind=base&max=300` | 30.2 | 39.3 | 5 |
| `/api/v1/overview` | 23.8 | 54.2 | 20 |
| `/api/v1/rovers/browse?vue=liste&zone=%2C%2C&tri=0&limit=100&offset=0` | 17.7 | 25.1 | 5 |
| `/api/v1/sessions?active=true&limit=500` | 17.3 | 37.4 | 5 |
| `/api/v1/alerts?open=true&limit=200&codes=1` | 16.4 | 21.0 | 5 |
| `/api/v1/overview?unacked=true` | 15.2 | 54.3 | 105 |
| `/api/v1/rovers` | 15.0 | 19.5 | 5 |
| `/api/v1/watch/bases?codes=1` | 13.8 | 23.7 | 5 |
| `/api/v1/vbs/stats?days=30` | 13.0 | 20.2 | 5 |
| `/api/v1/pairing` | 12.4 | 28.2 | 5 |
| `/api/v1/monitoring` | 12.3 | 22.6 | 5 |
| `/api/v1/vbs` | 11.4 | 27.0 | 30 |
| `/api/v1/host` | 11.1 | 44.7 | 15 |
| `/api/v1/host?detail=c` | 10.7 | 18.8 | 10 |
| `/api/v1/transforms` | 8.6 | 20.2 | 5 |
| `/api/v1/stats/retention` | 8.0 | 39.4 | 5 |
| `/api/v1/account-invitations` | 7.3 | 10.8 | 5 |
| `/api/v1/host/history?hours=24` | 7.2 | 11.6 | 5 |
| `/api/v1/demo/ssr` | 6.5 | 12.8 | 5 |
| `/api/v1/users/last-seen` | 6.5 | 10.6 | 5 |
| `/api/v1/caster/settings` | 6.0 | 17.0 | 10 |
| `/api/v1/alerts?open=false&limit=500` | 5.8 | 13.0 | 5 |
| `/api/v1/bases-extras` | 5.8 | 12.0 | 10 |
| `/api/v1/host/resources` | 5.6 | 9.2 | 5 |
| `/api/v1/maintenance/windows` | 5.3 | 15.4 | 10 |
| `/api/v1/host/redundancy` | 5.3 | 14.2 | 10 |
| `/api/v1/ssr` | 5.1 | 12.4 | 10 |
| `/api/v1/alerts?open=true&limit=2000` | 5.0 | 14.6 | 5 |
| `/api/v1/auth/totp` | 4.9 | 9.7 | 10 |
| `/api/v1/bascule/caster` | 4.7 | 7.3 | 5 |
| `/api/v1/vbs/settings` | 4.6 | 6.8 | 5 |
| `/api/v1/caster/virtual` | 4.5 | 9.7 | 5 |
| `/api/v1/bases-motion` | 4.5 | 8.3 | 5 |
| `/api/v1/meteo/sinex-tro/settings` | 4.4 | 4.5 | 5 |
| `/api/v1/public-pages/settings` | 4.2 | 5.2 | 5 |
| `/api/v1/security/csp` | 4.2 | 5.7 | 5 |
| `/api/v1/vbs/vigie/settings` | 4.2 | 4.4 | 5 |
| `/api/v1/bascule/assistant` | 4.2 | 7.4 | 5 |
| `/api/v1/dns/repartition/journal?limit=50` | 3.9 | 4.2 | 5 |
| `/api/v1/dns/repartition/settings` | 3.8 | 5.3 | 5 |
| `/api/v1/stats/corrections-age/settings` | 3.8 | 5.6 | 5 |
| `/api/v1/users` | 3.7 | 19.8 | 10 |
| `/api/v1/dns/repartition/status` | 3.7 | 4.7 | 5 |
| `/api/v1/me/channels` | 3.6 | 14.3 | 10 |
| `/api/v1/bases-live` | 3.6 | 9.2 | 10 |
| `/api/v1/rovers/motion` | 3.5 | 5.8 | 5 |
| `/api/v1/rovers/motion/settings` | 3.5 | 5.5 | 5 |
| `/api/v1/public-status/consent` | 3.4 | 8.3 | 5 |
| `/api/v1/meteo/iono/settings` | 3.4 | 4.8 | 5 |
| `/api/v1/meteo/epn/settings` | 3.3 | 4.7 | 5 |
| `/api/v1/vbs/journal/settings` | 3.2 | 5.8 | 5 |
| `/api/v1/rover-messages/settings` | 3.2 | 6.0 | 5 |
| `/api/v1/me/sessions` | 3.2 | 10.4 | 5 |
| `/api/v1/rovers/agl/settings` | 3.2 | 4.2 | 5 |
| `/api/v1/roles` | 2.9 | 10.4 | 5 |
| `/api/v1/agent/proposals?status=pending` | 2.8 | 9.9 | 5 |
| `/api/v1/altimetry/settings` | 2.7 | 5.3 | 5 |
| `/api/v1/updates/fleet` | 2.7 | 9.2 | 5 |
| `/api/v1/demo/settings` | 2.6 | 17.4 | 110 |
| `/api/v1/legal` | 2.6 | 4.8 | 5 |
| `/api/v1/public-pages/operator` | 2.4 | 5.3 | 5 |
| `/api/v1/agents` | 2.3 | 6.7 | 5 |
| `/api/v1/alert-deliveries` | 2.2 | 12.9 | 5 |
| `/api/v1/rovers/kinds/rules` | 2.2 | 4.9 | 5 |
| `/api/v1/conservation/base-positions` | 2.2 | 2.7 | 5 |
| `/api/v1/updates/releases` | 2.1 | 10.1 | 5 |
| `/api/v1/alert-deliveries/settings` | 2.0 | 10.5 | 5 |
| `/api/v1/demo/vbs?tiles=false` | 1.9 | 5.9 | 5 |
| `/api/v1/public-status/settings` | 1.9 | 8.4 | 5 |
| `/api/v1/bascule/controle` | 1.9 | 6.2 | 5 |
| `/api/v1/conservation` | 1.8 | 5.4 | 5 |
| `/api/v1/legal/mentions?lang=fr` | 1.7 | 5.3 | 5 |
| `/api/v1/updates/rollouts` | 1.5 | 4.5 | 5 |
| `/api/v1/me` | 1.5 | 28.1 | 205 |
| `/api/v1/branding` | 1.4 | 22.7 | 110 |
| `/api/v1/sessions?active=true&kind=client&mountpoint=GINAN0&limit=5000` | 1.3 | 4.9 | 5 |
| `/api/v1/host/outage` | 1.3 | 3.3 | 5 |
| `/api/v1/branding/name` | 1.2 | 32.3 | 110 |
| `/api/v1/fond-carte/settings` | 1.1 | 8.0 | 20 |
| `/api/v1/update-offers/summary` | 1.0 | 5.1 | 5 |
| `/api/v1/ssr/history?hours=24` | 1.0 | 2.2 | 5 |
| `/vigie/disques.html` | 0.8 | 2.3 | 5 |
| `/api/v1/bases-settings` | 0.7 | 6.9 | 5 |
| `/api/v1/dns-credentials` | 0.7 | 3.5 | 5 |
| `/vigie/alertes.html` | 0.7 | 4.2 | 5 |
| `/vigie/dns-repartition.html` | 0.6 | 0.9 | 5 |
| `/vigie/sessions.html` | 0.6 | 1.4 | 5 |
| `/api/v1/public-casters` | 0.6 | 2.0 | 5 |
| `/api/v1/host/storage` | 0.6 | 1.2 | 5 |
| `/api/v1/caster/status` | 0.6 | 2.7 | 5 |
| `/vigie/mises-a-jour.html` | 0.5 | 1.3 | 5 |
| `/vigie/caster.html` | 0.5 | 1.3 | 5 |
| `/vigie/bases.html` | 0.5 | 1.4 | 5 |
| `/vigie/ressources.html` | 0.5 | 2.6 | 5 |
| `/vigie/accueil.html` | 0.4 | 0.9 | 5 |
| `/vigie/statistiques.html` | 0.4 | 1.9 | 5 |
| `/api/v1/legal/mentions?lang=en` | 0.4 | 6.1 | 5 |
| `/vigie/serveur.html` | 0.4 | 1.4 | 5 |
| `/vigie/systeme-donnees.html` | 0.4 | 2.5 | 5 |
| `/vigie/casters-publics.html` | 0.3 | 0.7 | 5 |
| `/vigie/textes-legaux.html` | 0.3 | 0.6 | 5 |
| `/vigie/secours.html` | 0.3 | 0.4 | 5 |
| `/vigie/ssr.html` | 0.2 | 0.7 | 5 |
| `/vigie/vbs.html` | 0.2 | 1.7 | 5 |
| `/vigie/comptes.html` | 0.2 | 2.3 | 5 |
| `/api/v1/collectes` | 0.2 | 3.5 | 5 |
| `/vigie/rovers.html` | 0.1 | 0.3 | 5 |
| `/vigie/transformations.html` | 0.1 | 0.7 | 5 |
| `/vigie/flux.html` | 0.1 | 8.1 | 5 |
