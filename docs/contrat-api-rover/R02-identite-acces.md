# R2. Identité et accès des rovers

**Objet.** Laisser l'usage anonyme, qui fait la force du réseau Centipède, tout en permettant à un
appareil qui le souhaite d'être reconnu (pour voir **sa** session, recevoir **ses** événements) et à
une flotte d'être gérée appareil par appareil.

## Anonyme (par défaut)

- NTRIP sans compte, comme aujourd'hui. Accès API `public` seulement (R3, R4).
- Le hub ne peut pas relier une requête d'API à une session NTRIP anonyme : il ne le tente pas
  (pas de rapprochement par adresse IP, partagée en CGNAT, ni par empreinte du client).

## Appareil

- Enregistrement par le propriétaire de l'appareil, connecté à son compte du hub (rôle `owner` ou
  un nouveau rôle `rover`) : `POST /api/v1/rover/devices` → identifiant d'appareil, **jeton**
  `rv1.<id12>.<secret32>` et **identifiants NTRIP propres** (utilisateur = identifiant d'appareil,
  mot de passe distinct du jeton). Secrets rendus **une seule fois** ; le hub garde l'empreinte
  argon2 du jeton (comme `st1`).
- Le lien entre l'API et la session NTRIP se fait **par ces identifiants NTRIP** : une session
  ouverte avec l'utilisateur `<id>` est la session de l'appareil `<id>` (R6). C'est la seule liaison
  admise.
- **Dépendance** : le caster amont n'authentifie pas les rovers aujourd'hui. Il faut soit le patch
  amont 05 (« authentification des rovers par mountpoint », `client_auth_file`, à discuter avec
  CentipedeRTK), soit, en attendant, que le caster **publie le nom d'utilisateur annoncé** dans
  `/adm/api/v1/net` sans le vérifier (patch local, plus petit). Sans l'un des deux, le niveau
  `device` se limite à la passerelle WebSocket (R5), où le hub voit lui-même la session.
- Portées : `session:read` (R6, R7), `files:request` (R9), `privacy:erase` (R10).
- Révocation par le propriétaire ou un opérateur ; rotation : un nouveau jeton coexiste 24 h.

## Application (flotte)

- Un développeur obtient un **jeton d'application** `ra1.<id>.<secret>` (opérateur), qui ne sert
  qu'à **créer, lister et révoquer ses appareils** ; il ne lit aucune session lui-même.
- Chaque drone, tracteur ou rover d'une flotte a son propre appareil : la perte d'un engin
  n'expose pas les autres.
- Quotas par application (R11).

## Règles communes

- Jetons uniquement dans `Authorization: Bearer …`, jamais dans une URL (refus `401 token_in_url`,
  comme pour les stations), ni dans un journal.
- Le mot de passe NTRIP d'un appareil ne vaut pas jeton d'API, et inversement.
- Codes d'erreur repris du document 2 des stations : `token_missing`, `token_format`,
  `token_unknown`, `token_revoked`, `token_expired`, `forbidden`.

## Côté hub

**Implémenté le 2/11** (`crates/hub/src/api/rover_devices.rs`, migration 0020, patch caster 0005) :

- `POST /api/v1/rover/devices` (compte du hub, sauf lecture seule ; 50 appareils actifs au plus par
  compte) → `id`, jeton `rv1.<id>.<secret>`, identifiants NTRIP (`user` aléatoire `rv-…`,
  `password`), rendus une seule fois. Le hub garde l'empreinte argon2 du jeton et l'**empreinte
  SHA-256** du nom NTRIP ; il ne garde pas le mot de passe NTRIP.
- `GET /api/v1/rover/devices` (ses appareils ; tous pour un opérateur), sans secret ;
  `DELETE /api/v1/rover/devices/{id}` (révocation).
- **Rattachement** : le caster publie le nom d'utilisateur annoncé par un client
  (`/adm/api/v1/net`, patch 0005, jamais le mot de passe) ; le hub en garde l'empreinte dans la
  session et la compare à celle de l'appareil. Le caster ne vérifie pas encore les rovers : le nom
  NTRIP, aléatoire et jamais publié, tient lieu de secret de rattachement. Par la passerelle
  WebSocket, un ticket demandé avec le jeton de l'appareil donne un nom à usage unique, rattaché
  en mémoire.
- Jeton de station ou d'application sur une route de rover : `403 wrong_audience` ; jeton dans
  l'URL : `401 token_in_url`.
- **Jetons d'application (`ra1`), ajoutés le 2/11** (`crates/hub/src/api/rover_apps.rs`, migration
  0026) : un opérateur crée l'application (`POST /api/v1/rover-apps` : `name`, `quota_per_min`
  1–600, défaut 60, `max_devices` 1–10 000, défaut 500) et reçoit une seule fois
  `ra1.<id12>.<secret32>` (empreinte argon2). Avec ce jeton, `POST`, `GET` et `DELETE` sur
  `/api/v1/rover/devices` ne portent que sur **les appareils de l'application** (`app_id` dans la
  liste) ; il est refusé sur toute route d'appareil (`403 wrong_audience`) et dans une URL
  (`401 token_in_url`). Quota de l'application compté après vérification du jeton, en plus des
  60 requêtes par minute et par adresse. `GET /api/v1/rover-apps` (sans secret, avec le nombre
  d'appareils actifs) ; `DELETE /api/v1/rover-apps/{id}` révoque l'application, et ses appareils
  avec `?with_devices=true` (jeton perdu ou compromis).

**Limites connues (revue de sécurité indépendante du 2/11)** :

- **Ce n'est pas une authentification.** Le nom NTRIP de l'appareil voyage en clair sur NTRIP sans
  TLS (port 2101) et le caster ne le vérifie pas. Quelqu'un qui l'intercepte peut ouvrir une session
  qui apparaîtra dans « ma session » de l'appareil (usurpation de l'affichage), sans pouvoir lire
  quoi que ce soit de l'appareil. Parade : NTRIP sur TLS (443) dès qu'il est en service, puis
  l'authentification des rovers dans le caster.
- **Révocation** : elle ferme les sessions de la passerelle de l'appareil (contrôle toutes les 5 s)
  et oublie leurs noms ; une session NTRIP directe continue (le caster ne connaît pas l'appareil),
  elle n'est simplement plus rattachée à l'appareil dans l'API.
- **Noms gardés** : seuls les noms émis par le hub (`rv-…`, `ws-…`) sont publiés par le caster
  (patch 0005) et gardés par leur empreinte ; un nom choisi par une personne n'est ni publié ni
  conservé (son empreinte serait réversible par dictionnaire).
- Un jeton est vérifié (secret compris) avant de dire s'il est révoqué : pas d'oracle sur les
  identifiants.
