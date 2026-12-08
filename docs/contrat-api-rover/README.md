# Contrat d'API des rovers — douze propositions (v1, brouillon du 2 novembre 2026)

Demande du propriétaire (2/11, 02:59) : « pour le rover, propose dans un premier temps des API
dédiées aux rovers, comme pour la station et le caster ; on développera les interfaces logicielles
après que le chantier du hub, cœur du système, soit terminé. »

Même méthode que pour les stations (`docs/contrat-api/`) : chaque point est un document autonome,
relisible et acceptable indépendamment des autres ; le contrat précède le code ; les documents font
foi. **Rien n'est implémenté par ce lot** au-delà de ce que le hub fait déjà (colonne « Hub »).

## Principe

Un rover parle au réseau par **deux canaux** :

1. **NTRIP** (port 2101, et 443 en TLS) — inchangé, ce qu'utilisent déjà SW Maps, QField, Lefebure,
   les drones et les tracteurs. Le contrat ne lui ajoute **aucune obligation** ; il en décrit le bon
   usage (GGA, reconnexion, user-agent) et ce que le hub en tire.
2. **API HTTPS des rovers** `/api/v1/rover/…` — **facultative**, pour les applications qui veulent
   davantage : choisir la base, comprendre une perte de fixe, être prévenues, récupérer les données de
   post-traitement. Mêmes conventions que l'API des stations (version, erreurs JSON, durées de
   validité, curseurs, idempotence), mais **transport public** (document R12) : un téléphone ne
   connaît pas l'AC privée du hub.

Le rover **interroge**, le hub **répond**. Aucun appel du hub vers le rover, aucune commande du hub
vers un récepteur.

## Les douze documents

| N° | Document | En une ligne | Hub aujourd'hui |
| --- | --- | --- | --- |
| R1 | [R01-perimetre-version.md](R01-perimetre-version.md) | `/api/v1/rover/…`, `GET /api/v1/meta`, trois niveaux d'accès | entrée `rover` de `meta` implémentée (niveau public) |
| R2 | [R02-identite-acces.md](R02-identite-acces.md) | anonyme, appareil (`rv1.<id>.<secret>` + identifiants NTRIP propres), application | **appareils et applications implémentés** (2/11, patch caster 0005) |
| R3 | [R03-bases-reseau.md](R03-bases-reseau.md) | carte publique des bases : signaux, santé, fraîcheur, position arrondie | **implémenté** (2/11) |
| R4 | [R04-base-conseillee.md](R04-base-conseillee.md) | base conseillée pour un point ou une zone, repli, raisons codées | **implémenté** (2/11) |
| R5 | [R05-corrections.md](R05-corrections.md) | NTRIP bien utilisé ; passerelle WebSocket pour le web | NTRIP ; **passerelle WebSocket implémentée** (2/11) |
| R6 | [R06-session.md](R06-session.md) | « ma session vue du hub » : base servie, distance, âge, signalements | **implémenté** (2/11) |
| R7 | [R07-evenements.md](R07-evenements.md) | événements en lecture longue : base dégradée, bascule NEAR, nouvelle référence | **implémenté** (2/11) |
| R8 | [R08-integrite.md](R08-integrite.md) | ce que chaque réponse dit de la fiabilité des corrections, et ce qu'elle ne dit pas | santé des bases, contrôle de position |
| R9 | [R09-post-traitement.md](R09-post-traitement.md) | RINEX de la base sur une période (PPK), coordonnée et génération | **implémenté** (2/11 ; archive désactivée par défaut) |
| R10 | [R10-donnees-personnelles.md](R10-donnees-personnelles.md) | positions des rovers : minimisation, arrondis, rétention, effacement | arrondis 100 m / 10 m, densité ≥ 3 sessions, arrondi à 0,1° en fin de session ; rétention, contrôle automatique, effacement, page « Vie privée » (2/11) |
| R11 | [R11-cadences-reconnexion.md](R11-cadences-reconnexion.md) | GGA, reconnexion NTRIP, cadences de l'API, quotas | **quotas par adresse et par appareil implémentés** (2/11) |
| R12 | [R12-transport-erreurs.md](R12-transport-erreurs.md) | HTTPS public (nom DNS, certificat reconnu), erreurs JSON du document 5 | **frontal public implémenté** (7/11 : NTRIP TLS et API rover sur 443, Let's Encrypt) ; noms DNS et premier certificat à faire sur le serveur |

## Ce qui est repris tel quel du contrat des stations

Version dans le chemin et `GET /api/v1/meta` (document 1) ; erreurs JSON
`{error, code, retryable, retry_after_s, request_id}` (5) ; `Idempotency-Key` pour les rares
écritures (6) ; reculs, minimums prioritaires sur la gigue, `Retry-After` (7) ; événements contigus
avec `oldest_available_seq`, `410 events_expired`, `409 cursor_ahead` et `hub_instance_id` (11).

## Ce qui change par rapport aux stations

| | Stations | Rovers |
| --- | --- | --- |
| Nombre | dizaines | milliers, souvent anonymes |
| Réseau | réseau local ou tunnel | internet mobile, adresses partagées (CGNAT) |
| Transport | AC propre au hub, adresse IP | **certificat public, nom DNS** (R12) |
| Identité | jeton par base | anonyme par défaut ; jeton d'appareil facultatif (R2) |
| Données sensibles | coordonnée de la base | **position de la personne** (R10) |
| Écritures | télémétrie, déclarations | presque aucune : demande de fichiers (R9), effacement (R10) |

## Ordre proposé

1. Revue des douze documents par le propriétaire (et par un agent pour ce qui touche aux conventions
   communes).
2. Côté hub, dans cet ordre : R3 et R4 (lecture publique, sans compte), R12, R11 ; puis R2, R6, R7 ;
   puis R5 (passerelle WebSocket) et R9.
3. Essais sans matériel : `gnss-sim rover` (profils statique, piéton, agricole, véhicule, drone,
   saut) et `rover-core` contre le hub local ; aucun essai sur le terrain avant la fin de la campagne
   (6/11) ni sans accord.
4. Les interfaces (applications Rover, PWA, bibliothèques) seulement après le hub.

## Bibliothèques clientes

Pour développer soi-même des applications pour les rovers, deux bibliothèques d'un seul fichier,
sans dépendance, couvrent toutes les routes REST de [`openapi-rover-v1.yaml`](openapi-rover-v1.yaml),
la lecture longue des événements, le tramage RTCM 3 et le flux NTRIP ou WebSocket :

- [`clients/README.md`](../../clients/README.md) : présentation, exemples, bon usage (R10, R11) ;
- [`clients/python/rtkc_rover.py`](../../clients/python/rtkc_rover.py) : Python 3.9+, bibliothèque standard ;
- [`clients/js/rtkc-rover.mjs`](../../clients/js/rtkc-rover.mjs) : navigateur et Node 18+.
