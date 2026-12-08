# Pistes : l'étape qui suit le nouveau caster

Note de réflexion demandée par le propriétaire le 29 novembre 2026, à discuter au point du
3 décembre. **Ce n'est pas pour 2027** (décision du propriétaire du 29/11/2026) : on enchaîne
sur ces pistes dès que le nouveau caster est fini, et certaines entrent directement dans le
nouveau caster (§ 5). Le nom du fichier est gardé pour ne pas casser les liens. **Rien n'est développé** avant la fin de la vérification de la migration en C
(décision du 28 novembre 2026). Pour chaque piste : ce qui existe déjà dans le projet, ce qui est
prouvé (et comment), ce qui manque, et l'ordre proposé.

## 1. Le plafond des réseaux collaboratifs à une seule base

Les réseaux comme Centipede-RTK ont montré qu'un matériel bi ou tri-fréquence à moins de 300 €
(u-blox F9P, Unicore UM980, Septentrio mosaic) suffit pour une maille de 10 à 30 km. Leur limite
vient de l'architecture « une base, un rover » (OSR à base unique) :

| Limite | Déjà dans RTK Community | Prouvé ? | Ce qui manque |
|---|---|---|---|
| **Confiance dans chaque base** (antenne qui bouge, multitrajets, coordonnées approximatives) | contrôle de position de la Station (ligne de base vers une autre chaîne, alerte de dérive) ; contrôle qualité temps réel du hub (score santé, alertes de position, doublons de récepteur) ; ajustement du réseau (`gnss_net`) | simulation et banc seulement ; rien en service réel | un **indice de confiance par base**, publié et recalculé en continu, qui écarte une base douteuse du service sans intervention |
| **Continuité** (une base tombe, le rover saute vers une autre, petit saut de repère) | station virtuelle (VRS) calculée sur plusieurs bases ; choix de la base la plus proche et bascule ; état du réseau et PPP-RTK régional (`c_port/ppp-rtk`, mission un agent) | VRS : mesures du laboratoire encore en échec au-delà de 20 km (mesures 8 à 10), réussite sous 20 km (mesure 12) ; PPP-RTK : banc simulé, bon par temps calme, fausses fixations de plus par atmosphère troublée, **livré éteint** | une correction de réseau qui garde **le même repère** quand une base disparaît (PPP-RTK, ou un flux unique pour tout le réseau comme SSR-X), prouvée selon le protocole (AGENTS.md § 4 ter) |
| **Données jetées** (des centaines de bases observent l'atmosphère et le spectre radio en continu) | archive RTCM des bases ; analyse des flux par fenêtres de 10 s ; modèle régional d'atmosphère du PPP-RTK (simulé) | non | cartes de l'**ionosphère** et de l'**humidité** (troposphère) tirées de toutes les bases, utiles aussi au PPP-RTK ; **carte du brouillage** (voir § 3) |

**Droits sur les données** : les flux de Centipede-RTK n'appartiennent ni au propriétaire ni au
projet. Leurs conditions publiques interdisent l'usage commercial (AGENTS.md § 5). Toute
exploitation scientifique de leurs flux demande l'accord du propriétaire **et** des exploitants de
Centipede. Les bases du propriétaire et celles du réseau RTK Community sont libres d'usage.

## 2. LEO-PNT : satellites de navigation en orbite basse

Exemples : Pulsar de Xona Space Systems, projets de l'ESA. Signaux annoncés bien plus puissants
(résistance au brouillage, réception en ville et à l'intérieur) et défilement rapide dans le ciel,
ce qui accélère beaucoup la convergence du PPP.

- **Dans RTK Community** : rien.
- **Pourquoi attendre** : pas de service ouvert au public, pas de récepteur courant, pas de format de
  corrections normalisé ; rien ne peut être essayé. Aucune date d'ouverture fiable connue.
- **Proposé** : une veille, puis une note de conception sur ce que le moteur devrait accepter
  (orbites basses, nouvelles fréquences, horloges) le jour où un récepteur et des données existent.

## 3. Intégrité et cybersécurité

Avec le brouillage et le leurrage qui se répandent, une position au centimètre ne vaut rien sans
authentification ni niveau de protection garanti.

| Sujet | Déjà dans RTK Community | Prouvé ? | Ce qui manque |
|---|---|---|---|
| **Authentification Galileo OSNMA** | rien (le mosaic-X5 sait la vérifier lui-même) | non | lire l'état OSNMA du récepteur dans la Station, l'afficher, le transmettre au hub puis au rover ; option « refuser un satellite non authentifié » |
| **Brouillage et leurrage** | la Station lit l'indicateur de brouillage du u-blox (`UBX-MON-RF`) et alerte (`crates/gnss-engine/src/rxhealth.rs`, `station-core/src/monitor.rs`) | essais unitaires | signes plus larges, côté Station : chute du rapport signal sur bruit sur plusieurs satellites à la fois, saut d'horloge, position incohérente avec le contrôle de position ; **carte du brouillage** à l'échelle du réseau (rejoint l'anti-minage) |
| **Niveaux de protection** (le rover dit « juste à N cm près, avec moins d'une chance sur mille de me tromper ») | bibliothèque `c_port/rover-integrite/` (mission un agent), résultats dans `docs/rover-integrite/resultats.md` | **banc simulé seulement** : 1,2 million d'époques, une seule époque trompeuse, à 53 km | données réelles selon le protocole (AGENTS.md § 4 ter), puis branchement dans le rover |

## 4. Fusion GNSS + capteurs inertiels + vision

Le GNSS devient l'ancre absolue d'un filtre à plusieurs capteurs.

- **Dans RTK Community** : rien.
- **Proposé** : côté rover seulement, plus tard. Le téléphone Android a déjà des capteurs
  inertiels : une fusion simple (tenir la position pendant une coupure de quelques secondes sous un
  pont ou un arbre) est possible. La caméra et le LiDAR sont un chantier bien plus gros, après
  l'intégrité.

## 5. Idées retenues de la proposition « Mesh-SSR » d’un agent (29/11/2026)

un agent a proposé une API de back-office V3 pour son propre projet (PPP-RTK par tuiles H3, IA,
anti-Sybil, gRPC, NATS, ClickHouse, WASM). Elle n'est **pas reprise telle quelle** : le projet
est en C avec peu de dépendances, le back-office a ses conventions (`/api/v1`, rôles existants,
PostgreSQL), et les mentions « safety of life » et « défense » ne sont pas reprises (elles
demandent des certifications et une responsabilité que le projet n'a pas). Le projet d’un agent
reste à part, comme le laboratoire. Quatre idées sont retenues, à réécrire chez nous selon nos
règles :

- **score de confiance par base, quarantaine, bases de référence** (rejoint le § 1, « confiance
  dans chaque base », et l'anti-minage) ;
- **alertes de brouillage et de leurrage, et leur carte** (rejoint le § 3) ;
- **numéro de révision de la configuration, journal des changements que rien n'efface, retour
  arrière en un appel** : pour le pilotage du caster par le back-office ;
- **arrêt d'urgence** d'une correction devenue suspecte, qui revient au calcul sans elle.

**Où va chaque idée** (décision du propriétaire du 29/11/2026 : finir le caster, puis enchaîner,
ou les mettre directement dans le nouveau caster) :

| Idée | Où |
|---|---|
| quarantaine et blocage d'une base, levée en un clic | **dans le nouveau caster**, piloté par le back-office |
| révision de la configuration, journal immuable, retour arrière en un appel | **dans le nouveau caster** : c'est le cœur de son pilotage par le back-office (note de conception du pilotage) |
| arrêt d'urgence d'un flux de corrections suspect | **dans le nouveau caster** : il cesse de le servir aux rovers |
| score de confiance par base | contrôle qualité du hub, qui déclenche la quarantaine dans le caster |
| alertes et carte du brouillage ou du leurrage | Station et hub |

**Ordre** : finir la vérification de la migration en C (décision du 28/11/2026), finir le caster
(base la plus proche, VBS, API d'administration), puis enchaîner aussitôt sur ces idées.

## 6. Outils pour la grande échelle (étape d'après la fin du caster)

À réexaminer **quand le nouveau caster sera terminé**, et seulement si la taille du réseau le
justifie. Chacun ajoute un gros morceau à installer, surveiller, sauvegarder et sécuriser.

| Outil | Ce qu'il apporte | Aujourd'hui chez nous | Seuil où il deviendrait utile |
|---|---|---|---|
| **ClickHouse** (base pour très grandes séries de mesures) | analyser des milliards de lignes en secondes | PostgreSQL suffit (la base du serveur d'essai fait 2,5 Go) | cartes de l'atmosphère tirées de centaines de bases sur plusieurs années (§ 1, « données jetées ») : **premier candidat** |
| **NATS** (distribution de messages entre programmes) | diffuser un événement à beaucoup de programmes sur plusieurs machines | `LISTEN/NOTIFY` de PostgreSQL le fait sur une machine | plusieurs serveurs dans plusieurs villes qui reçoivent les mêmes événements |
| **gRPC / Protobuf** (échanges compacts et typés entre programmes) | messages plus petits, flux dans les deux sens, contrat vérifié | JSON sur HTTP et WebSocket suffisent (navigateur, Android, Station) ; le navigateur ne parle pas gRPC directement | fédération de plusieurs serveurs RTK Community qui échangent de gros volumes |
| **WebAssembly (WASM)** (petits modules dans un bac à sable) | envoyer à distance un module de calcul sur les Stations | la Station a ses mises à jour signées ; du code envoyé à distance sur des machines d'autres personnes est surtout un risque | des tiers qui écrivent leurs propres modules (magasin d'extensions) |

## 7. Ordre proposé pour le reste (après le caster)

1. **OSNMA** dans la Station (petit, utile tout de suite, le mosaic-X5 le fait déjà).
2. **Signes de brouillage et de leurrage** côté Station, puis carte à l'échelle du réseau.
3. **Indice de confiance par base**, recalculé en continu, avec mise à l'écart automatique.
4. **Niveaux de protection** du rover sur données réelles (protocole commité avant).
5. **Correction de réseau à repère stable** (PPP-RTK ou SSR-X), avec le laboratoire qui travaille
   le PPP-RTK au-delà de 50 km.
6. **Cartes de l'atmosphère** tirées des bases (avec l'accord sur les données, § 1).
7. **Fusion inertielle simple** dans le rover.
8. **LEO-PNT** : veille seulement, tant qu'aucun service n'est ouvert.
9. **Quand le nouveau caster sera terminé** : réexaminer les outils de grande échelle (§ 6), ClickHouse d'abord, selon la taille du réseau.

Aucun de ces points n'est commencé ; chacun aura sa note de conception et son protocole avant
tout développement.
