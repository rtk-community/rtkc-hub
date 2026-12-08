# API pour développeurs — drones et autres applications (plan du 2 novembre 2026)

Demande du propriétaire (2/11, 02:19) : des API pour développeurs, pour les drones et les autres
applications qui ont besoin de ce que la chaîne RTK Community fait **ensemble** : hub, NTRIP et caster,
stations, rovers.

Gratuites et libres comme le reste, avec les deux mêmes niveaux d'usage : une prise en main simple
(quelques lignes pour obtenir une position corrigée) et un usage professionnel (flottes, post-traitement,
intégrité, supervision).

## Principe : trois API, un seul jeu de conventions

| API | Où elle tourne | Pour quoi |
| --- | --- | --- |
| **API des stations** (existe : `docs/contrat-api/`) | hub ↔ station | état de la base, contrôle de position, télémétrie |
| **API des applications** (nouvelle) | hub, en HTTPS | trouver la bonne base, recevoir les corrections, suivre l'état du réseau, récupérer les données de post-traitement |
| **API locale du rover** (nouvelle) | sur l'appareil (téléphone, ordinateur, ordinateur de bord du drone) | lire la position corrigée et son état depuis une autre application, sans toucher au récepteur |

Mêmes conventions que l'API des stations, déjà éprouvées avec un agent : version dans le chemin
(`/api/v1/…`), erreurs toujours en JSON `{error, code, retryable, retry_after_s, request_id}`, durées
de validité (`stale_after_s`), écritures idempotentes (`Idempotency-Key`), cadences et quotas annoncés,
règles de reconnexion du document 7, HTTPS vérifié, jetons à portées, description OpenAPI 3.1.

## API des applications (hub)

**Accès** : une application s'enregistre auprès de l'opérateur du hub et reçoit un **jeton
d'application** à portées. Pour une flotte, l'application obtient des **identifiants NTRIP par
appareil** (un par drone ou par rover), révocables un à un, pour que la perte d'un appareil n'expose
pas les autres. Les secrets ne passent jamais dans une URL ni dans un journal.

**Lectures** :

- carte et liste des bases : point de montage, systèmes, signaux, santé et fraîcheur (document 3),
  sans coordonnée précise des bases privées ;
- **base conseillée pour une position** (ou pour une zone de mission) : base la plus proche en bonne
  santé, distance, longueur de ligne de base attendue, solution de repli (VBS, réseau) ;
- état du réseau et événements en lecture longue : base dégradée, base rétablie, changement de
  coordonnée de référence (générations du document 4), pour qu'une application change de base
  **avant** de perdre le fixe ;
- flux SSR et PPP du hub (déjà produits par `gnss-ssr`), pour les usages sans base proche.

**Corrections** :

- NTRIP habituel (port 2101), avec NEAR et VBS qui suivent la position envoyée en GGA : c'est déjà
  ce qu'il faut à un appareil qui se déplace (le simulateur `gnss-sim rover` a un profil `drone`) ;
- **passerelle WebSocket** vers le caster, pour les applications web et les environnements sans
  socket TCP brut.

**Post-traitement (PPK)**, le besoin principal de la photogrammétrie par drone :

- fichiers d'observation **RINEX de la base** sur une fenêtre de temps (vol), avec la coordonnée de
  référence en vigueur et sa génération, les éphémérides de la période, et un reçu
  (somme de contrôle, base, période) ;
- les stations enregistrent déjà (fichiers horaires de Station Master) ; le hub rassemble et sert.
  À prévoir : conservation et volume, choix de l'opérateur ;
- service de calcul PPK optionnel avec le moteur `gnss-engine` (le mode `gnss-ppp post` existe) :
  l'application dépose le journal brut du rover, reçoit les positions corrigées et leur qualité.

**Intégrité** : chaque réponse et chaque événement disent l'âge des corrections, la santé de la base,
sa génération de référence et la distance. Le hub ne garantit pas la sécurité d'un vol : ces données
aident une application à décider, elles ne remplacent ni les règles de l'aviation civile ni les
contrôles du pilote automatique. C'est écrit dans le contrat.

## API locale du rover (sur l'appareil)

Servie par Rover de RTK Community et par le programme `rtkc-rover` (ordinateur, ordinateur de bord) :

- **flux de position** en WebSocket et en HTTP : position, état (autonome, DGNSS, flottant, fixe),
  précisions (GST), âge des corrections, base utilisée, satellites ;
- **NMEA** en TCP et UDP (déjà prévu pour SW Maps, QField, QGIS) ;
- commandes : choisir la base ou laisser NEAR, démarrer ou arrêter un relevé, marquer un point,
  démarrer un journal brut pour le PPK ;
- accès réservé à l'appareil par défaut (`127.0.0.1`), ouverture au réseau local sur choix explicite.

## Drones

- **MAVLink** (ArduPilot, PX4) : `rtkc-rover` en compagnon (Raspberry Pi, ordinateur de bord)
  ou à la station sol pousse les RTCM vers le pilote automatique avec le message `GPS_RTCM_DATA`
  (fragments de 180 octets) et lit sa position en retour pour la GGA envoyée au caster ;
- **station sol** : même fonction depuis l'ordinateur ou le téléphone du pilote (relais vers la
  radio télémétrie), comme le font déjà QGroundControl et Mission Planner avec un client NTRIP ;
- **PPK** : journal brut à bord, puis RINEX de la base et calcul (ci-dessus) ;
- choix de la base pour toute la zone de mission avant le décollage, et bascule annoncée par
  événement en vol.

## Bibliothèques (SDK)

Construites sur `rover-core` et sur la description OpenAPI, toutes libres :

- **Rust** (`rover-core`, `rtkc-client`) ;
- **C** (interface stable, pour l'embarqué et les autres langages) ;
- **Python** (scripts, traitement, prototypes de drones) ;
- **JavaScript / TypeScript** (web, Node) ;
- **Kotlin et Swift** (applications mobiles, par UniFFI).

Avec des exemples courts : « position corrigée en dix lignes », « drone ArduPilot en MAVLink »,
« RINEX de la base pour mon vol », « me prévenir si ma base se dégrade ».

## Données personnelles

Une position de rover ou de drone est une donnée personnelle (RGPD). Par défaut : la GGA envoyée au
caster sert au choix de la base et n'est pas conservée en trace ; aucune position de rover n'est
rendue à un autre utilisateur ; journaux et statistiques agrégés seulement ; durée de conservation
écrite dans le contrat.

## Ordre de travail

1. Rédiger le contrat de l'API des applications, dans le même format que `docs/contrat-api/`
   (documents numérotés et OpenAPI), avant tout code.
2. Lectures (bases, base conseillée, état du réseau, événements) et passerelle WebSocket dans le hub.
3. API locale du rover et SDK Rust et Python ✔ ; MAVLink : **fait le 4/11** dans `rover-core`
   (`[receiver] kind = "mavlink"` : `GPS_RTCM_DATA` vers le pilote, `GPS_RAW_INT` en retour,
   `CRC_EXTRA` vérifiés, faux pilote en mémoire dans les essais) ; l'essai sur SITL d'ArduPilot
   reste à faire sur le PC du propriétaire.
4. RINEX de la base sur une fenêtre de temps ✔ ; service PPK : **fait le 4/11** (`POST
   /rover/ppk`, `crate::ppk` sur `gnss-engine::baseline` cinématique, CSV des positions, bilan ;
   `gnss-ppp ppk` en ligne de commande ; e2e sur un rover simulé en cercle).
5. SDK JavaScript, Kotlin, Swift, C ; documentation en anglais avant toute proposition amont.

Aucun essai en vol ni sur matériel sans l'accord du propriétaire ; rien avant le 6/11.
