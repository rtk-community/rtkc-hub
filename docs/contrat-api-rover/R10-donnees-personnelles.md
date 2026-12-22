# R10. Données personnelles des rovers

**Objet.** La position d'un rover est celle d'une personne, d'un engin ou d'un chantier : une donnée
personnelle au sens du RGPD. Le contrat fixe ce que le hub en garde, en montre et en efface.

## Ce que le hub reçoit

- La GGA du rover (NTRIP), indispensable à NEAR et VBS.
- Pour l'API : la position d'une demande de conseil (R4), l'identité d'un appareil enregistré (R2).

## Ce qu'il en garde

| Donnée | Conservation |
| --- | --- |
| GGA reçues (trace de la session) | **aucune trace gardée par défaut** (décembre 2026) : la position sert en direct (NEAR, VBS), puis la session n'en garde qu'un arrondi à 0,1°. Garder une trace (`gga_points`, un point par minute, pour le détail d'une session réservé à l'équipe, la carte de densité et l'âge des corrections) est un **réglage de l'administrateur**, « Traces des rovers » dans Vigie (Système › Données), de 1 à 8784 h (24 h proposées), journalisé ; à défaut de réglage, `ROVER_TRACK_HOURS` de la machine (0 ou absente : aucune). Le couper ou raccourcir la durée efface aussitôt ce qui dépasse. L'administrateur qui l'allume l'indique dans sa politique de confidentialité ; la page « Vie privée » du hub affiche la durée en vigueur. *Historique : le 2/11, la trace était gardée 24 h (auparavant 30 jours).* |
| Dernière position d'une session | une seule, remplacée à chaque GGA, le temps de la session (modération) ; **arrondie à 0,1° (≈ 10 km) à la fin de la session** (implémenté le 2/11, y compris pour les sessions déjà terminées) |
| Position dans les listes de l'équipe | arrondie à ≈ 100 m (≈ 10 m dans le détail d'une session, réservé à l'équipe) — déjà en place |
| Carte de densité | mailles de 0,1° vues par au moins 3 sessions — déjà en place |
| Demande de conseil (R4) | arrondie à 0,1°, sans identifiant, pour la couverture |
| Sessions terminées | début, fin, base servie, octets, classe, logiciel ; **sans position** ; rétention 30 jours |
| Appareil enregistré | identifiant, nom donné par le propriétaire, dates ; jusqu'à sa suppression |

## Ce qu'il montre

- Au rover : sa propre session, sans sa position (R6).
- À un propriétaire de base : des statistiques agrégées de ses bases, jamais une session.
- Au public : rien sur les rovers.

## Effacement

`POST /api/v1/rover/devices/{id}/erase` (portée `privacy:erase`, `Idempotency-Key`) : supprime
l'appareil, ses sessions terminées et ses événements ; les sessions en cours sont coupées. Réponse
`202` puis effet sous 24 h.

## Règles

- Aucune donnée de rover n'est vendue, partagée ou utilisée à d'autres fins que le service et sa
  sécurité (modération des abus, document opérateur `/rovers`).
- Les journaux techniques ne contiennent pas de GGA.
- La politique est publiée sur le hub (page « Vie privée ») avec le nom du responsable du
  traitement : l'opérateur du hub.

## Côté hub

Arrondis et densité en place ; arrondi à 0,1° des sessions terminées (2/11) ; nom d'utilisateur
NTRIP gardé seulement par son empreinte. **Ajoutés le 2/11** :

- **Rétention des sessions de rover** : 30 jours (`RETENTION_DAYS`) ; celles des sources restent
  gardées 4 fois plus longtemps (historique d'exploitation).
- **Vérification automatique**, après chaque purge horaire : aucune GGA au-delà de la durée des
  traces des rovers (réglage de Vigie, sinon `ROVER_TRACK_HOURS`, 0 par défaut) + 2 h, aucune session de rover terminée avec une position plus fine que 0,1°,
  aucune au-delà de la rétention ; sinon alerte `privacy:rovers` à l'opérateur (levée d'elle-même
  quand tout rentre dans l'ordre). Même contrôle dans `scripts/e2e.sh`.
- **Effacement** : `POST /api/v1/rover/devices/{id}/erase`, par l'appareil lui-même (portée
  `privacy:erase`, donnée à tous les appareils, existants compris) ou par qui le gère (compte
  propriétaire, application, opérateur). Effet **immédiat**, réponse `202` : appareil, sessions
  terminées, traces GGA, événements, travaux et fichiers RINEX et PPK (journal du rover compris)
  supprimés ; sessions en cours
  détachées, ramenées à 0,1° et coupées ; sessions de la passerelle comprises. Idempotent par
  identifiant (même réponse, même date ; `Idempotency-Key` accepté mais inutile) : le hub ne garde
  de l'appareil effacé que son identifiant, son rattachement et la date. Un appareil ne peut effacer
  que lui-même (`403`).
- **Page publique** `/vie-privee` : données gardées et durées en vigueur, ce qui est montré,
  effacement, responsable du traitement (`HUB_OPERATOR_NAME`, `HUB_OPERATOR_CONTACT`).
