# Contrat d’API des rovers v1

Les documents décrivent le transport des corrections, les données que le Hub expose aux rovers et
les opérations accessibles à chaque type de client.

## Connexions

1. **NTRIP**, port 2101, et port 443 lorsque le service NTRIP sur TLS est déployé. Ce canal transporte
   les corrections et, si nécessaire, les phrases GGA du récepteur. Voir [R5](R05-corrections.md).
2. **API HTTPS** du Hub. Les routes `/api/v1/rover/…` servent notamment les bases, la session, les
   événements et le post-traitement. La route partagée `POST /api/v1/reports` accepte les
   signalements explicites. Voir [R6](R06-session.md) et [R13](R13-signalements.md).

L’adresse HTTPS du Hub et le profil NTRIP sont deux réglages distincts. Pour consulter une session,
l’appareil présente son jeton `rv1` au Hub qui observe la connexion NTRIP associée. La consultation
et le signalement sont des actions facultatives. L’API ne commande aucun récepteur ni engin.

## Les documents

| N° | Document | En une ligne | Hub aujourd'hui |
| --- | --- | --- | --- |
| R1 | [R01-perimetre-version.md](R01-perimetre-version.md) | `/api/v1/rover/…`, `GET /api/v1/meta`, trois niveaux d'accès | entrée `rover` de `meta` implémentée (niveau public) |
| R2 | [R02-identite-acces.md](R02-identite-acces.md) | anonyme, appareil (`rv1.<id>.<secret>` + identifiants NTRIP propres), application | **appareils et applications implémentés** (2/11, patch caster 0005) |
| R3 | [R03-bases-reseau.md](R03-bases-reseau.md) | carte publique des bases : signaux, santé, fraîcheur, position arrondie | **implémenté** (2/11) |
| R4 | [R04-base-conseillee.md](R04-base-conseillee.md) | base conseillée pour un point ou une zone, repli, raisons codées | **implémenté** (2/11) |
| R5 | [R05-corrections.md](R05-corrections.md) | NTRIP bien utilisé ; passerelle WebSocket pour le web | NTRIP ; **passerelle WebSocket implémentée** (2/11) |
| R6 | [R06-session.md](R06-session.md) | sessions de l’appareil, base servie, âge des corrections, compteurs GGA et alertes | **implémenté** (2/11) |
| R7 | [R07-evenements.md](R07-evenements.md) | événements en lecture longue : base dégradée, bascule NEAR, nouvelle référence | **implémenté** (2/11) |
| R8 | [R08-integrite.md](R08-integrite.md) | ce que chaque réponse dit de la fiabilité des corrections, et ce qu'elle ne dit pas | santé des bases, contrôle de position |
| R9 | [R09-post-traitement.md](R09-post-traitement.md) | RINEX de la base sur une période (PPK), coordonnée et génération | **implémenté** (2/11 ; archive désactivée par défaut) |
| R10 | [R10-donnees-personnelles.md](R10-donnees-personnelles.md) | positions des rovers : minimisation, arrondis, rétention, effacement | arrondis 100 m / 10 m, densité ≥ 3 sessions, arrondi à 0,1° en fin de session ; rétention, contrôle automatique, effacement, page « Vie privée » (2/11) |
| R11 | [R11-cadences-reconnexion.md](R11-cadences-reconnexion.md) | GGA, reconnexion NTRIP, cadences de l'API, quotas | **quotas par adresse et par appareil implémentés** (2/11) |
| R12 | [R12-transport-erreurs.md](R12-transport-erreurs.md) | HTTPS public (nom DNS, certificat reconnu), erreurs JSON du document 5 | **frontal public implémenté** (7/11 : NTRIP TLS et API rover sur 443, Let's Encrypt) ; noms DNS et premier certificat à faire sur le serveur |
| R13 | [R13-signalements.md](R13-signalements.md) | signalement explicite et empreinte de regroupement | route partagée `POST /api/v1/reports` |

## Ce qui est repris tel quel du contrat des stations

Version dans le chemin et `GET /api/v1/meta` (document 1) ; erreurs JSON
`{error, code, retryable, retry_after_s, request_id}` (5) ; `Idempotency-Key` pour les opérations qui le demandent (6) ; reculs, minimums prioritaires sur la gigue, `Retry-After` (7) ; événements contigus
avec `oldest_available_seq`, `410 events_expired`, `409 cursor_ahead` et `hub_instance_id` (11).

## Ce qui change par rapport aux stations

| | Stations | Rovers |
| --- | --- | --- |
| Nombre | dizaines | milliers, souvent anonymes |
| Réseau | réseau local ou tunnel | internet mobile, adresses partagées (CGNAT) |
| Transport | AC propre au hub, adresse IP | **certificat public, nom DNS** (R12) |
| Identité | jeton par base | anonyme par défaut ; jeton d'appareil facultatif (R2) |
| Données sensibles | coordonnée de la base | **position de la personne** (R10) |
| Écritures | télémétrie, déclarations | demande de fichiers (R9), effacement (R10), signalement explicite (R13) |

## Données locales

Le projet, les mesures et leurs attributs, les parcelles et leur historique, les pièces jointes,
les nuages de points et les questions saisies dans l’assistance restent sur l’appareil. Les exports
manuels passent par le sélecteur de fichiers de l’appareil. Le contrat ne prévoit aucun transfert de
projet, télépilotage ou pilotage de machine. Les phrases GGA nécessaires au service de corrections
circulent sur le canal NTRIP selon le profil choisi.

## Bibliothèques clientes

Les bibliothèques clientes sans dépendance couvrent la lecture des événements, le tramage RTCM 3
et les flux NTRIP ou WebSocket. La liste des méthodes disponibles figure dans leur documentation.
Le corps attendu pour un signalement est décrit dans [R13](R13-signalements.md) et
dans [la spécification OpenAPI](openapi-rover-v1.yaml).

- [`clients/README.md`](../../clients/README.md) : présentation, exemples, bon usage (R10, R11) ;
- [`clients/python/rtkc_rover.py`](../../clients/python/rtkc_rover.py) : Python 3.9+, bibliothèque standard ;
- [`clients/js/rtkc-rover.mjs`](../../clients/js/rtkc-rover.mjs) : navigateur et Node 18+.
