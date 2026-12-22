| Page | Médiane avant (ms) | Médiane après (ms) | Pire avant (ms) | Pire après (ms) | Requêtes avant → après | Octets avant → après | En série avant → après | Seuils manqués |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Accueil | 764 | 988 | 841 | 1354 | 24 → 23 | 1965867 → 241276 | 5 → 6 | S2, S5, S8 |
| Bases | 819 | 1519 | 968 | 1879 | 15 → 14 | 1881555 → 223938 | 4 → 5 | S2, S5, S8 |
| Rovers | 336 | 716 | 364 | 1085 | 11 → 10 | 105956 → 18933 | 5 → 5 | S2, S5, S8 |
| Alertes | 380 | 743 | 450 | 1040 | 12 → 11 | 1965028 → 236320 | 4 → 4 | S2, S5 |
| Statistiques | 1109 | 1005 | 1380 | 1619 | 18 → 17 | 311678 → 49124 | 4 → 4 | S1, S5 |
| Réseau › Caster | 271 | 347 | 452 | 432 | 15 → 14 | 13341 → 7876 | 8 → 5 | S8 |
| Réseau › Flux | 173 | 311 | 331 | 421 | 10 → 10 | 5705 → 5705 | 5 → 6 | S2, S5, S8 |
| Réseau › Sessions | 254 | 418 | 385 | 766 | 11 → 10 | 129319 → 27859 | 3 → 3 | S2, S5 |
| Réseau › Transformations | 398 | 835 | 611 | 913 | 10 → 9 | 1825729 → 219054 | 3 → 5 | S2, S5, S8 |
| Réseau › VBS | 123 | 331 | 247 | 382 | 11 → 10 | 5255 → 4889 | 5 → 4 | S2, S5 |
| Réseau › Calculs GNSS | 391 | 874 | 547 | 1078 | 12 → 11 | 1827358 → 220682 | 5 → 6 | S2, S5, S8 |
| Système › Serveur | 169 | 350 | 380 | 652 | 17 → 14 | 18258 → 9545 | 5 → 3 | S2, S5 |
| Système › Secours | 111 | 501 | 173 | 560 | 9 → 8 | 5531 → 4375 | 3 → 4 | S2, S5, S8 |
| Système › Mises à jour | 164 | 245 | 306 | 520 | 13 → 12 | 11678 → 6594 | 5 → 5 | S2, S5, S8 |
| Système › Casters publics | 94 | 322 | 196 | 773 | 9 → 8 | 3735 → 3369 | 4 → 4 | S2, S5 |
| Système › Ressources | 176 | 427 | 195 | 508 | 9 → 8 | 10457 → 5373 | 4 → 3 | S2, S5 |
| Système › Déplacement SSD | 133 | 360 | 169 | 386 | 9 → 8 | 10456 → 5372 | 5 → 5 | S2, S5, S8 |
| Système › Textes légaux | 116 | 368 | 296 | 536 | 10 → 9 | 14619 → 6923 | 5 → 4 | S2, S5 |
| Système › Comptes | 340 | 851 | 413 | 972 | 17 → 16 | 1184637 → 146907 | 7 → 6 | S2, S5, S8 |
| Système › Données | 235 | 638 | 388 | 796 | 23 → 21 | 17688 → 12216 | 4 → 5 | S2, S5, S8 |
| Système › DNS dynamique | 125 | 469 | 295 | 587 | 10 → 9 | 7511 → 5347 | 4 → 5 | S2, S5, S8 |

S3 : somme des médianes 6681 ms avant, 12618 ms après (189 %) : manqué.

| Route | Attente médiane avant (ms) | Après (ms) | Pire avant (ms) | Pire après (ms) | Seuil |
| --- | ---: | ---: | ---: | ---: | --- |
| `/api/v1/stats/network?hours=720` | 772.5 | 147.6 | 893.4 | 181.2 | S9 tenu |
| `/api/v1/stats/network/peaks?days=30` | 676.9 | 123.1 | 919.8 | 187.9 | S9 tenu |
| `/api/v1/rovers/stats?days=30&part=summary` | 298.1 | 275.0 | 399.6 | 305.3 | S9 manqué |
| `/api/v1/stats/availability?days=30` | 245.7 | 162.2 | 277.9 | 219.0 | S9 manqué |
| `/api/v1/bases-compact` | 241.2 | 8.6 | 343.7 | 22.0 | S9 tenu |
| `/api/v1/bases?limit=2000` | 155.9 | 281.2 | 221.0 | 352.0 | S9 manqué |
| `/api/v1/stats/rtcm/counts?hours=720` | 131.7 | 103.2 | 185.6 | 117.5 | S9 manqué |
| `/api/v1/stats/rovers/distinct?days=30` | 126.6 | 99.9 | 148.9 | 136.9 | S9 tenu |
| `/api/v1/rovers/stats?hours=1` | 125.0 | 119.0 | 251.2 | 253.0 | S9 manqué |
| `/api/v1/bases?limit=1000` | 106.2 | 187.4 | 165.5 | 250.0 | S9 manqué |
| `/api/v1/stats/network?hours=24` | 105.5 | 25.4 | 122.3 | 31.5 | S9 tenu |
| `/api/v1/stats/network/concurrent?hours=24` | 86.4 | 20.1 | 105.2 | 36.1 | S10 tenu |
| `/api/v1/rovers/stats?days=30&part=heatmap` | 66.2 | 120.2 | 100.8 | 182.9 | S10 manqué |
| `/api/v1/sessions?active=false&limit=100` | 54.5 | 75.1 | 74.4 | 81.5 | S10 manqué |
| `/api/v1/stats/availability?hours=24` | 30.4 | 29.6 | 56.6 | 31.4 | S10 tenu |
| `/api/v1/rovers/map?kind=base&max=300` | 30.2 | 16.8 | 39.3 | 23.8 | S10 tenu |
| `/api/v1/overview` | 23.8 | 18.7 | 54.2 | 30.4 | S10 tenu |
| `/api/v1/rovers/browse?vue=liste&zone=%2C%2C&tri=0&limit=100&offset=0` | 17.7 | 25.6 | 25.1 | 34.0 | S10 manqué |
| `/api/v1/sessions?active=true&limit=500` | 17.3 | 18.3 | 37.4 | 29.8 | S10 tenu |
| `/api/v1/alerts?open=true&limit=200&codes=1` | 16.4 | 12.2 | 21.0 | 28.4 | S10 tenu |
| `/api/v1/overview?unacked=true` | 15.2 | 19.4 | 54.3 | 40.5 | S10 tenu |
| `/api/v1/rovers` | 15.0 | 19.0 | 19.5 | 27.6 | S10 tenu |
| `/api/v1/watch/bases?codes=1` | 13.8 | 12.7 | 23.7 | 22.7 | S10 tenu |
| `/api/v1/vbs/stats?days=30` | 13.0 | 5.8 | 20.2 | 16.7 | S10 tenu |
| `/api/v1/pairing` | 12.4 | 9.2 | 28.2 | 22.3 | S10 tenu |
| `/api/v1/monitoring` | 12.3 | 12.8 | 22.6 | 21.9 | S10 tenu |
| `/api/v1/vbs` | 11.4 | 12.2 | 27.0 | 29.2 | S10 tenu |
| `/api/v1/host` | 11.1 | 16.1 | 44.7 | 45.9 | S10 tenu |
| `/api/v1/host?detail=c` | 10.7 | 14.8 | 18.8 | 32.4 | S10 tenu |
| `/api/v1/transforms` | 8.6 | 2.9 | 20.2 | 10.9 | S10 tenu |
| `/api/v1/stats/retention` | 8.0 | 2.8 | 39.4 | 13.6 | S10 tenu |
| `/api/v1/account-invitations` | 7.3 | 1.7 | 10.8 | 4.8 | S10 tenu |
| `/api/v1/host/history?hours=24` | 7.2 | 7.4 | 11.6 | 9.1 | S10 tenu |
| `/api/v1/demo/ssr` | 6.5 | 4.0 | 12.8 | 9.3 | S10 tenu |
| `/api/v1/users/last-seen` | 6.5 | 2.4 | 10.6 | 7.6 | S10 tenu |
| `/api/v1/caster/settings` | 6.0 | 8.1 | 17.0 | 28.9 | S10 tenu |
| `/api/v1/alerts?open=false&limit=500` | 5.8 | 17.9 | 13.0 | 23.1 | S10 tenu |
| `/api/v1/bases-extras` | 5.8 | 5.8 | 12.0 | 22.7 | S10 tenu |
| `/api/v1/host/resources` | 5.6 | 6.9 | 9.2 | 15.0 | S10 tenu |
| `/api/v1/maintenance/windows` | 5.3 | 2.7 | 15.4 | 8.3 | S10 tenu |
| `/api/v1/host/redundancy` | 5.3 | 8.0 | 14.2 | 28.0 | S10 tenu |
| `/api/v1/ssr` | 5.1 | 4.7 | 12.4 | 16.3 | S10 tenu |
| `/api/v1/alerts?open=true&limit=2000` | 5.0 | 4.9 | 14.6 | 23.5 | S10 tenu |
| `/api/v1/auth/totp` | 4.9 | 3.4 | 9.7 | 23.6 | S10 tenu |
| `/api/v1/bascule/caster` | 4.7 | 1.1 | 7.3 | 18.9 | S10 tenu |
| `/api/v1/vbs/settings` | 4.6 | 5.9 | 6.8 | 11.0 | S10 tenu |
| `/api/v1/caster/virtual` | 4.5 | 3.2 | 9.7 | 16.4 | S10 tenu |
| `/api/v1/bases-motion` | 4.5 | 9.5 | 8.3 | 12.1 | S10 tenu |
| `/api/v1/meteo/sinex-tro/settings` | 4.4 | 3.5 | 4.5 | 8.7 | S10 tenu |
| `/api/v1/public-pages/settings` | 4.2 | 2.6 | 5.2 | 3.7 | S10 tenu |
| `/api/v1/security/csp` | 4.2 | 0.6 | 5.7 | 9.7 | S10 tenu |
| `/api/v1/vbs/vigie/settings` | 4.2 | 3.5 | 4.4 | 15.2 | S10 tenu |
| `/api/v1/bascule/assistant` | 4.2 | 3.5 | 7.4 | 19.2 | S10 tenu |
| `/api/v1/dns/repartition/journal?limit=50` | 3.9 | 0.6 | 4.2 | 10.0 | S10 tenu |
| `/api/v1/dns/repartition/settings` | 3.8 | 2.9 | 5.3 | 9.3 | S10 tenu |
| `/api/v1/stats/corrections-age/settings` | 3.8 | 5.5 | 5.6 | 9.4 | S10 tenu |
| `/api/v1/users` | 3.7 | 4.5 | 19.8 | 24.0 | S10 tenu |
| `/api/v1/dns/repartition/status` | 3.7 | 1.7 | 4.7 | 4.4 | S10 tenu |
| `/api/v1/me/channels` | 3.6 | 2.5 | 14.3 | 15.1 | S10 tenu |
| `/api/v1/bases-live` | 3.6 | 5.9 | 9.2 | 17.1 | S10 tenu |
| `/api/v1/rovers/motion` | 3.5 | 0.8 | 5.8 | 2.7 | S10 tenu |
| `/api/v1/rovers/motion/settings` | 3.5 | 6.0 | 5.5 | 10.1 | S10 tenu |
| `/api/v1/public-status/consent` | 3.4 | 1.1 | 8.3 | 16.3 | S10 tenu |
| `/api/v1/meteo/iono/settings` | 3.4 | 1.3 | 4.8 | 5.2 | S10 tenu |
| `/api/v1/meteo/epn/settings` | 3.3 | 2.8 | 4.7 | 13.1 | S10 tenu |
| `/api/v1/vbs/journal/settings` | 3.2 | 7.1 | 5.8 | 14.9 | S10 tenu |
| `/api/v1/rover-messages/settings` | 3.2 | 6.8 | 6.0 | 18.8 | S10 tenu |
| `/api/v1/me/sessions` | 3.2 | 8.3 | 10.4 | 23.1 | S10 tenu |
| `/api/v1/rovers/agl/settings` | 3.2 | 3.1 | 4.2 | 5.4 | S10 tenu |
| `/api/v1/roles` | 2.9 | 4.8 | 10.4 | 24.1 | S10 tenu |
| `/api/v1/agent/proposals?status=pending` | 2.8 | 3.3 | 9.9 | 4.0 | S10 tenu |
| `/api/v1/altimetry/settings` | 2.7 | 4.5 | 5.3 | 11.3 | S10 tenu |
| `/api/v1/updates/fleet` | 2.7 | 3.5 | 9.2 | 8.4 | S10 tenu |
| `/api/v1/demo/settings` | 2.6 | 4.9 | 17.4 | 24.4 | S10 tenu |
| `/api/v1/legal` | 2.6 | 3.6 | 4.8 | 7.5 | S10 tenu |
| `/api/v1/public-pages/operator` | 2.4 | 1.9 | 5.3 | 7.0 | S10 tenu |
| `/api/v1/agents` | 2.3 | 3.6 | 6.7 | 22.7 | S10 tenu |
| `/api/v1/alert-deliveries` | 2.2 | 4.7 | 12.9 | 15.3 | S10 tenu |
| `/api/v1/rovers/kinds/rules` | 2.2 | 3.0 | 4.9 | 15.1 | S10 tenu |
| `/api/v1/conservation/base-positions` | 2.2 | 2.6 | 2.7 | 12.1 | S10 tenu |
| `/api/v1/updates/releases` | 2.1 | 6.6 | 10.1 | 9.5 | S10 tenu |
| `/api/v1/alert-deliveries/settings` | 2.0 | 2.5 | 10.5 | 16.3 | S10 tenu |
| `/api/v1/demo/vbs?tiles=false` | 1.9 | 6.0 | 5.9 | 15.3 | S10 tenu |
| `/api/v1/public-status/settings` | 1.9 | 5.1 | 8.4 | 16.2 | S10 tenu |
| `/api/v1/bascule/controle` | 1.9 | 1.9 | 6.2 | 12.9 | S10 tenu |
| `/api/v1/conservation` | 1.8 | 6.0 | 5.4 | 16.0 | S10 tenu |
| `/api/v1/legal/mentions?lang=fr` | 1.7 | 4.4 | 5.3 | 6.9 | S10 tenu |
| `/api/v1/updates/rollouts` | 1.5 | 5.1 | 4.5 | 9.0 | S10 tenu |
| `/api/v1/me` | 1.5 | 1.9 | 28.1 | 29.9 | S10 tenu |
| `/api/v1/branding` | 1.4 | 1.5 | 22.7 | 24.2 | S10 tenu |
| `/api/v1/sessions?active=true&kind=client&mountpoint=GINAN0&limit=5000` | 1.3 | 1.1 | 4.9 | 10.3 | S10 tenu |
| `/api/v1/host/outage` | 1.3 | 2.2 | 3.3 | 10.0 | S10 tenu |
| `/api/v1/branding/name` | 1.2 | 1.4 | 32.3 | 23.1 | S10 tenu |
| `/api/v1/fond-carte/settings` | 1.1 | 1.8 | 8.0 | 14.5 | S10 tenu |
| `/api/v1/update-offers/summary` | 1.0 | 4.5 | 5.1 | 8.8 | S10 tenu |
| `/api/v1/ssr/history?hours=24` | 1.0 | 4.0 | 2.2 | 8.7 | S10 tenu |
| `/vigie/disques.html` | 0.8 | 0.1 | 2.3 | 4.2 | S10 tenu |
| `/api/v1/bases-settings` | 0.7 | 3.4 | 6.9 | 15.7 | S10 tenu |
| `/api/v1/dns-credentials` | 0.7 | 3.6 | 3.5 | 18.7 | S10 tenu |
| `/vigie/alertes.html` | 0.7 | 1.9 | 4.2 | 14.5 | S10 tenu |
| `/vigie/dns-repartition.html` | 0.6 | 0.6 | 0.9 | 3.4 | S10 tenu |
| `/vigie/sessions.html` | 0.6 | 0.6 | 1.4 | 1.2 | S10 tenu |
| `/api/v1/public-casters` | 0.6 | 1.2 | 2.0 | 18.5 | S10 tenu |
| `/api/v1/host/storage` | 0.6 | 0.7 | 1.2 | 4.4 | S10 tenu |
| `/api/v1/caster/status` | 0.6 | 1.5 | 2.7 | 9.0 | S10 tenu |
| `/vigie/mises-a-jour.html` | 0.5 | 0.2 | 1.3 | 1.3 | S10 tenu |
| `/vigie/caster.html` | 0.5 | 0.3 | 1.3 | 2.6 | S10 tenu |
| `/vigie/bases.html` | 0.5 | 0.2 | 1.4 | 3.8 | S10 tenu |
| `/vigie/ressources.html` | 0.5 | 1.3 | 2.6 | 3.1 | S10 tenu |
| `/vigie/accueil.html` | 0.4 | 0.2 | 0.9 | 4.0 | S10 tenu |
| `/vigie/statistiques.html` | 0.4 | 0.5 | 1.9 | 3.5 | S10 tenu |
| `/api/v1/legal/mentions?lang=en` | 0.4 | 0.7 | 6.1 | 11.0 | S10 tenu |
| `/vigie/serveur.html` | 0.4 | 3.2 | 1.4 | 6.6 | S10 tenu |
| `/vigie/systeme-donnees.html` | 0.4 | 1.4 | 2.5 | 6.6 | S10 tenu |
| `/vigie/casters-publics.html` | 0.3 | 1.3 | 0.7 | 2.7 | S10 tenu |
| `/vigie/textes-legaux.html` | 0.3 | 0.3 | 0.6 | 5.2 | S10 tenu |
| `/vigie/secours.html` | 0.3 | 0.3 | 0.4 | 2.3 | S10 tenu |
| `/vigie/ssr.html` | 0.2 | 0.6 | 0.7 | 1.7 | S10 tenu |
| `/vigie/vbs.html` | 0.2 | 0.2 | 1.7 | 4.1 | S10 tenu |
| `/vigie/comptes.html` | 0.2 | 0.5 | 2.3 | 1.3 | S10 tenu |
| `/api/v1/collectes` | 0.2 | 5.0 | 3.5 | 9.1 | S10 tenu |
| `/vigie/rovers.html` | 0.1 | 4.0 | 0.3 | 8.4 | S10 tenu |
| `/vigie/transformations.html` | 0.1 | 0.1 | 0.7 | 1.3 | S10 tenu |
| `/vigie/flux.html` | 0.1 | 0.6 | 8.1 | 4.5 | S10 tenu |

Seuils manqués : accueil.html (S2), accueil.html (S5), accueil.html (S8), bases.html (S2), bases.html (S5), bases.html (S8), rovers.html (S2), rovers.html (S5), rovers.html (S8), alertes.html (S2), alertes.html (S5), statistiques.html (S1), statistiques.html (S5), caster.html (S8), flux.html (S2), flux.html (S5), flux.html (S8), sessions.html (S2), sessions.html (S5), transformations.html (S2), transformations.html (S5), transformations.html (S8), vbs.html (S2), vbs.html (S5), ssr.html (S2), ssr.html (S5), ssr.html (S8), serveur.html (S2), serveur.html (S5), secours.html (S2), secours.html (S5), secours.html (S8), mises-a-jour.html (S2), mises-a-jour.html (S5), mises-a-jour.html (S8), casters-publics.html (S2), casters-publics.html (S5), ressources.html (S2), ressources.html (S5), disques.html (S2), disques.html (S5), disques.html (S8), textes-legaux.html (S2), textes-legaux.html (S5), comptes.html (S2), comptes.html (S5), comptes.html (S8), systeme-donnees.html (S2), systeme-donnees.html (S5), systeme-donnees.html (S8), dns-repartition.html (S2), dns-repartition.html (S5), dns-repartition.html (S8), toutes (S3), /api/v1/rovers/stats?days=30&part=summary (S9), /api/v1/stats/availability?days=30 (S9), /api/v1/bases?limit=2000 (S9), /api/v1/stats/rtcm/counts?hours=720 (S9), /api/v1/rovers/stats?hours=1 (S9), /api/v1/bases?limit=1000 (S9), /api/v1/rovers/stats?days=30&part=heatmap (S10), /api/v1/sessions?active=false&limit=100 (S10), /api/v1/rovers/browse?vue=liste&zone=%2C%2C&tri=0&limit=100&offset=0 (S10).
