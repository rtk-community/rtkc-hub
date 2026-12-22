Version 1b4d924, ralenti 4 ×, 5 tours ; calibrage : 96 ms sans ralenti, médiane 291.3 ms pendant les tours ; charge {'debut': [11.74, 12.87, 10.52], 'fin': [13.25, 12.81, 11.04], 'coeurs': 4} ; erreurs de script : 0

| Page | Complète, médiane (ms) | Complète, pire (ms) | Premier rendu, médiane (ms) | Requêtes | En cache | Octets | En série |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Accueil | 988 | 1354 | 988 | 23 | 14 | 241276 | 6 |
| Bases | 1519 | 1879 | 952 | 14 | 16 | 223938 | 5 |
| Rovers | 716 | 1085 | 716 | 10 | 15 | 18933 | 5 |
| Alertes | 743 | 1040 | 743 | 11 | 12 | 236320 | 4 |
| Statistiques | 1005 | 1619 | 656 | 17 | 12 | 49124 | 4 |
| Réseau › Caster | 347 | 432 | 347 | 14 | 12 | 7876 | 5 |
| Réseau › Flux | 311 | 421 | 311 | 10 | 12 | 5705 | 6 |
| Réseau › Sessions | 418 | 766 | 418 | 10 | 12 | 27859 | 3 |
| Réseau › Transformations | 835 | 913 | 835 | 9 | 12 | 219054 | 5 |
| Réseau › VBS | 331 | 382 | 331 | 10 | 13 | 4889 | 4 |
| Réseau › Calculs GNSS | 874 | 1078 | 874 | 11 | 13 | 220682 | 6 |
| Système › Serveur | 350 | 652 | 350 | 14 | 12 | 9545 | 3 |
| Système › Secours | 501 | 560 | 501 | 8 | 12 | 4375 | 4 |
| Système › Mises à jour | 245 | 520 | 245 | 12 | 12 | 6594 | 5 |
| Système › Casters publics | 322 | 773 | 322 | 8 | 12 | 3369 | 4 |
| Système › Ressources | 427 | 508 | 427 | 8 | 12 | 5373 | 3 |
| Système › Déplacement SSD | 360 | 386 | 360 | 8 | 12 | 5372 | 5 |
| Système › Textes légaux | 368 | 536 | 368 | 9 | 12 | 6923 | 4 |
| Système › Comptes | 851 | 972 | 851 | 16 | 12 | 146907 | 6 |
| Système › Données | 638 | 796 | 638 | 21 | 12 | 12216 | 5 |
| Système › DNS dynamique | 469 | 587 | 469 | 9 | 12 | 5347 | 5 |

| Route | Attente serveur, médiane (ms) | Pire (ms) | Requêtes |
| --- | ---: | ---: | ---: |
| `/api/v1/bases?limit=2000` | 281.2 | 352.0 | 25 |
| `/api/v1/rovers/stats?days=30&part=summary` | 275.0 | 305.3 | 5 |
| `/api/v1/bases?limit=1000` | 187.4 | 250.0 | 5 |
| `/api/v1/stats/availability?days=30` | 162.2 | 219.0 | 5 |
| `/api/v1/stats/network?hours=720` | 147.6 | 181.2 | 5 |
| `/api/v1/stats/network/peaks?days=30` | 123.1 | 187.9 | 5 |
| `/api/v1/rovers/stats?days=30&part=heatmap` | 120.2 | 182.9 | 5 |
| `/api/v1/rovers/stats?hours=1` | 119.0 | 253.0 | 5 |
| `/api/v1/stats/rtcm/counts?hours=720` | 103.2 | 117.5 | 5 |
| `/api/v1/stats/rovers/distinct?days=30` | 99.9 | 136.9 | 5 |
| `/api/v1/sessions?active=false&limit=100` | 75.1 | 81.5 | 5 |
| `/api/v1/stats/availability?hours=24` | 29.6 | 31.4 | 5 |
| `/api/v1/rovers/browse?vue=liste&zone=%2C%2C&tri=0&limit=100&offset=0` | 25.6 | 34.0 | 5 |
| `/api/v1/stats/network?hours=24` | 25.4 | 31.5 | 5 |
| `/api/v1/stats/network/concurrent?hours=24` | 20.1 | 36.1 | 5 |
| `/api/v1/overview?unacked=true` | 19.4 | 40.5 | 105 |
| `/api/v1/rovers` | 19.0 | 27.6 | 5 |
| `/api/v1/overview` | 18.7 | 30.4 | 20 |
| `/api/v1/sessions?active=true&limit=500` | 18.3 | 29.8 | 5 |
| `/api/v1/alerts?open=false&limit=500` | 17.9 | 23.1 | 5 |
| `/api/v1/rovers/map?kind=base&max=300` | 16.8 | 23.8 | 5 |
| `/api/v1/host` | 16.1 | 45.9 | 15 |
| `/api/v1/host?detail=c` | 14.8 | 32.4 | 10 |
| `/api/v1/monitoring` | 12.8 | 21.9 | 5 |
| `/api/v1/watch/bases?codes=1` | 12.7 | 22.7 | 5 |
| `/api/v1/vbs` | 12.2 | 29.2 | 30 |
| `/api/v1/alerts?open=true&limit=200&codes=1` | 12.2 | 28.4 | 5 |
| `/api/v1/bases-motion` | 9.5 | 12.1 | 5 |
| `/api/v1/pairing` | 9.2 | 22.3 | 5 |
| `/api/v1/bases-compact` | 8.6 | 22.0 | 10 |
| `/api/v1/me/sessions` | 8.3 | 23.1 | 5 |
| `/api/v1/caster/settings` | 8.1 | 28.9 | 10 |
| `/api/v1/host/redundancy` | 8.0 | 28.0 | 10 |
| `/api/v1/host/history?hours=24` | 7.4 | 9.1 | 5 |
| `/api/v1/vbs/journal/settings` | 7.1 | 14.9 | 5 |
| `/api/v1/host/resources` | 6.9 | 15.0 | 5 |
| `/api/v1/rover-messages/settings` | 6.8 | 18.8 | 5 |
| `/api/v1/updates/releases` | 6.6 | 9.5 | 5 |
| `/api/v1/demo/vbs?tiles=false` | 6.0 | 15.3 | 5 |
| `/api/v1/conservation` | 6.0 | 16.0 | 5 |
| `/api/v1/rovers/motion/settings` | 6.0 | 10.1 | 5 |
| `/api/v1/vbs/settings` | 5.9 | 11.0 | 5 |
| `/api/v1/bases-live` | 5.9 | 17.1 | 10 |
| `/api/v1/vbs/stats?days=30` | 5.8 | 16.7 | 5 |
| `/api/v1/bases-extras` | 5.8 | 22.7 | 10 |
| `/api/v1/stats/corrections-age/settings` | 5.5 | 9.4 | 5 |
| `/api/v1/public-status/settings` | 5.1 | 16.2 | 5 |
| `/api/v1/updates/rollouts` | 5.1 | 9.0 | 5 |
| `/api/v1/collectes` | 5.0 | 9.1 | 5 |
| `/api/v1/demo/settings` | 4.9 | 24.4 | 105 |
| `/api/v1/alerts?open=true&limit=2000` | 4.9 | 23.5 | 5 |
| `/api/v1/roles` | 4.8 | 24.1 | 5 |
| `/api/v1/ssr` | 4.7 | 16.3 | 10 |
| `/api/v1/alert-deliveries` | 4.7 | 15.3 | 5 |
| `/api/v1/update-offers/summary` | 4.5 | 8.8 | 5 |
| `/api/v1/users` | 4.5 | 24.0 | 10 |
| `/api/v1/altimetry/settings` | 4.5 | 11.3 | 5 |
| `/api/v1/legal/mentions?lang=fr` | 4.4 | 6.9 | 5 |
| `/vigie/rovers.html` | 4.0 | 8.4 | 5 |
| `/api/v1/demo/ssr` | 4.0 | 9.3 | 5 |
| `/api/v1/ssr/history?hours=24` | 4.0 | 8.7 | 5 |
| `/api/v1/legal` | 3.6 | 7.5 | 5 |
| `/api/v1/dns-credentials` | 3.6 | 18.7 | 5 |
| `/api/v1/agents` | 3.6 | 22.7 | 5 |
| `/api/v1/bascule/assistant` | 3.5 | 19.2 | 5 |
| `/api/v1/vbs/vigie/settings` | 3.5 | 15.2 | 5 |
| `/api/v1/meteo/sinex-tro/settings` | 3.5 | 8.7 | 5 |
| `/api/v1/updates/fleet` | 3.5 | 8.4 | 5 |
| `/api/v1/auth/totp` | 3.4 | 23.6 | 10 |
| `/api/v1/bases-settings` | 3.4 | 15.7 | 5 |
| `/api/v1/agent/proposals?status=pending` | 3.3 | 4.0 | 5 |
| `/api/v1/caster/virtual` | 3.2 | 16.4 | 5 |
| `/vigie/serveur.html` | 3.2 | 6.6 | 5 |
| `/api/v1/rovers/agl/settings` | 3.1 | 5.4 | 5 |
| `/api/v1/rovers/kinds/rules` | 3.0 | 15.1 | 5 |
| `/api/v1/transforms` | 2.9 | 10.9 | 5 |
| `/api/v1/dns/repartition/settings` | 2.9 | 9.3 | 5 |
| `/api/v1/meteo/epn/settings` | 2.8 | 13.1 | 5 |
| `/api/v1/stats/retention` | 2.8 | 13.6 | 5 |
| `/api/v1/maintenance/windows` | 2.7 | 8.3 | 10 |
| `/api/v1/public-pages/settings` | 2.6 | 3.7 | 5 |
| `/api/v1/conservation/base-positions` | 2.6 | 12.1 | 5 |
| `/api/v1/alert-deliveries/settings` | 2.5 | 16.3 | 5 |
| `/api/v1/me/channels` | 2.5 | 15.1 | 10 |
| `/api/v1/users/last-seen` | 2.4 | 7.6 | 5 |
| `/api/v1/host/outage` | 2.2 | 10.0 | 5 |
| `/api/v1/me` | 1.9 | 29.9 | 105 |
| `/api/v1/public-pages/operator` | 1.9 | 7.0 | 5 |
| `/api/v1/bascule/controle` | 1.9 | 12.9 | 5 |
| `/vigie/alertes.html` | 1.9 | 14.5 | 5 |
| `/api/v1/fond-carte/settings` | 1.8 | 14.5 | 20 |
| `/api/v1/account-invitations` | 1.7 | 4.8 | 5 |
| `/api/v1/dns/repartition/status` | 1.7 | 4.4 | 5 |
| `/api/v1/branding` | 1.5 | 24.2 | 105 |
| `/api/v1/caster/status` | 1.5 | 9.0 | 5 |
| `/api/v1/branding/name` | 1.4 | 23.1 | 105 |
| `/vigie/systeme-donnees.html` | 1.4 | 6.6 | 5 |
| `/vigie/casters-publics.html` | 1.3 | 2.7 | 5 |
| `/vigie/ressources.html` | 1.3 | 3.1 | 5 |
| `/api/v1/meteo/iono/settings` | 1.3 | 5.2 | 5 |
| `/api/v1/public-casters` | 1.2 | 18.5 | 5 |
| `/api/v1/public-status/consent` | 1.1 | 16.3 | 5 |
| `/api/v1/bascule/caster` | 1.1 | 18.9 | 5 |
| `/api/v1/sessions?active=true&kind=client&mountpoint=GINAN0&limit=5000` | 1.1 | 10.3 | 5 |
| `/api/v1/rovers/motion` | 0.8 | 2.7 | 5 |
| `/api/v1/host/storage` | 0.7 | 4.4 | 5 |
| `/api/v1/legal/mentions?lang=en` | 0.7 | 11.0 | 5 |
| `/vigie/flux.html` | 0.6 | 4.5 | 5 |
| `/vigie/sessions.html` | 0.6 | 1.2 | 5 |
| `/vigie/ssr.html` | 0.6 | 1.7 | 5 |
| `/vigie/dns-repartition.html` | 0.6 | 3.4 | 5 |
| `/api/v1/security/csp` | 0.6 | 9.7 | 5 |
| `/api/v1/dns/repartition/journal?limit=50` | 0.6 | 10.0 | 5 |
| `/vigie/comptes.html` | 0.5 | 1.3 | 5 |
| `/vigie/statistiques.html` | 0.5 | 3.5 | 5 |
| `/vigie/secours.html` | 0.3 | 2.3 | 5 |
| `/vigie/textes-legaux.html` | 0.3 | 5.2 | 5 |
| `/vigie/caster.html` | 0.3 | 2.6 | 5 |
| `/vigie/accueil.html` | 0.2 | 4.0 | 5 |
| `/vigie/vbs.html` | 0.2 | 4.1 | 5 |
| `/vigie/bases.html` | 0.2 | 3.8 | 5 |
| `/vigie/mises-a-jour.html` | 0.2 | 1.3 | 5 |
| `/vigie/disques.html` | 0.1 | 4.2 | 5 |
| `/vigie/transformations.html` | 0.1 | 1.3 | 5 |
