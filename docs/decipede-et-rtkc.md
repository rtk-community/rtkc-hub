# Decipede et RTK Community : ce qui diffère (4 novembre 2026)

Un firmware libre de station de base, **Decipede**, est en préparation
(<https://github.com/philippebourcier/decipede>), avec un « pack station de base Centipède ».
Lecture du dépôt au 4/11 et comparaison avec Station de RTK Community et Hub de RTK Community.

## 1. Ce qu'est Decipede

Un **firmware C11 pour micro-contrôleur** (RP2350 + Ethernet W5500, carte WIZnet W5500-EVB-Pico2,
≈ 15 €) pilotant **un seul récepteur Unicore UM980**. Au démarrage, il configure le UM980, pousse
MSM7 (GPS, GLONASS, Galileo, BeiDou, QZSS, SBAS) + éphémérides + information de station vers **un**
caster NTRIP, va chercher un `config.json` central (`CONFIG_URL?b=<identifiant de puce>`), envoie
une télémétrie JSON toutes les 5 min (température, humidité, AGC L1/L2/L5, vibrations et
inclinaison par IMU, PPS, resets GNSS), se met à jour par OTA (manifeste JSON, partitions A/B avec
retour arrière, fenêtre de maintenance) et sert un tableau de bord SVG de 14 ko (ciel, AGC, débit
RTCM, historique d'une heure). Option : serveur NTP stratum 1 sur le PPS. Licence BSD-3 ; dépôt
jeune (8 commits) ; réécriture en C de son uPyRTKBase (MicroPython). Le « pack Centipède » apparaît
dans `provision/centipede.env` (marque, logo, URL de configuration du réseau).

## 2. Comparaison

| | Decipede | Station de RTK Community | Hub de RTK Community |
| --- | --- | --- | --- |
| Nature | firmware sans OS, démarre en secondes, ≈ 1–2 W, PoE | service Rust sur Linux (Pi Zero 2 W → Pi 5), Docker | caster C + back-office + moteur GNSS sur Pi 5 / x86 |
| Récepteur | **UM980 seul**, **configuré par le firmware** à chaque démarrage | **n'importe lequel** (F9P, UM98x, Septentrio, Mosaic…), **lecture seule, aucune commande** | — |
| Chaînes | 1 récepteur → 1 caster | plusieurs récepteurs ; **jusqu'à 3 casters** (Station) ou sans limite + secours, serveur TCP, fichiers, RINEX (Master) | — |
| Position de base | `time` (moyenne 60 s, PDOP) ou `fixed` saisie | saisie, moyenne mesurée ou levé PPP ; références **contrôlées par le hub** (PPP, RTK par les voisines, ajustement réseau, adoption) | oui |
| Gestion de flotte | `config.json` par identifiant matériel, télémétrie POST, OTA | liaison au hub : jeton tournant, télémétrie, **conseils** (multitrajet, sauts de cycle, 1230 manquante…), références, flux EPH | tableau de bord, QC par signal, ciel, surveillance par règles, alertes |
| Capteurs | **IMU** (inclinaison, vibrations), **AGC** (brouillage), PPS | télémétrie logicielle (bascules, contrôle croisé) ; antenne « déplacée » détectée **par PPP** au hub | — |
| Sécurité | HTTPS avec magasin de confiance, **repli HTTP** après 3 échecs, tableau de bord sans authentification | TLS avec l'AC du hub, secrets en 0600, JWT | comptes, rôles, VPN WireGuard |
| Rovers, SSR, VBS, PPK, API | aucun | — | tout le reste du projet |
| Matériel hors récepteur | ≈ 15–25 € | ≈ 50–150 € (`docs/materiel/micro-ordinateurs.md`) | — |

## 3. Lecture

Decipede occupe exactement la niche de notre **édition conviviale** (un UM980, un caster) avec un
objet moins cher, moins gourmand et très robuste (watchdog, OTA A/B, configuration résistante aux
coupures). Il est fermé sur un seul récepteur, **qu'il reconfigure** — à l'opposé de notre règle
« jamais de commande au récepteur » —, sans multi-caster, sans RINEX, sans récepteurs d'autres
marques. Il n'a **pas de serveur** : il attend que l'opérateur fournisse `CONFIG_URL`,
`telemetry_url` et `firmware_url`. Ce n'est donc pas un concurrent du hub, mais un autre
« client » possible pour lui.

## 4. Ce que cela change pour nous

1. **Le hub peut être ce serveur.** Servir `GET /config.json?b=<id>`, recevoir la télémétrie POST,
   exposer le manifeste OTA : une station Decipede apparaîtrait dans le back-office comme une
   Station de RTK Community (AGC, inclinaison, PPS dans la fiche de base ; la 1005 fournie par
   `base_lat/lon/alt` après contrôle PPP). Un ou deux jours de travail, surtout côté API des
   stations. C'est la synergie la plus naturelle avec l'auteur du caster.
2. **Station de RTK Community garde sa raison d'être** : édition Master (plusieurs récepteurs sur une
   antenne, secours, RINEX), autres marques de récepteurs, lecture seule, et les bases existantes
   sur Pi (la station d'essai).
3. **Idées à reprendre** (déjà proches du lot C) : AGC/brouillage dans la télémétrie quand le
   récepteur l'expose, alarme d'inclinaison si un IMU est présent, page « basique » sans
   JavaScript, serveur NTP stratum 1 sur PPS en option Master, mise à jour automatique de la
   station avec retour arrière.

## Sources

- Dépôt Decipede : <https://github.com/philippebourcier/decipede> (README, 4/11/2026).
- RTK Community : `docs/manuel/fr/manuel.md`, `docs/station/PLAN.md`, `docs/materiel/micro-ordinateurs.md`.
