# Hub en C — 2. Architecture proposée et preuve d'équivalence

L'inventaire et l'estimation qui ont précédé ce document ne sont pas dans ce dépôt.
La preuve de faisabilité (un module réellement converti et comparé) est dans `c/rtkc-hub/`.

## 1. Principes

1. **La version Rust reste la référence** tant que la version C n'a pas prouvé, module par
   module, qu'elle répond pareil. C'est la méthode qui a marché pour le cœur réseau (PR #266 :
   le programme Rust sert d'« oracle », le C est comparé à lui sur les mêmes entrées).
2. **Même base de données, mêmes migrations, inchangées.** Les deux versions peuvent tourner
   l'une après l'autre (ou l'une à côté de l'autre) sur la même base PostgreSQL.
3. **Même découpage en services que le Rust** : chaque conteneur du `docker-compose.yml`
   (`backoffice`, `qc`, `transform`, `ppp`, `ssr`, `host`) peut être remplacé seul par son
   équivalent C. On peut donc livrer par étapes, et garder en Rust ce qui n'est pas converti.
4. **Une PR par fonction**, chacune avec ses essais et sa comparaison avec l'oracle (règle 3 de
   `AGENTS.md`).

## 2. Processus

| Conteneur | Programme C | Contenu |
|---|---|---|
| `backoffice` | `mh-backoffice` | API HTTP (8080) et HTTPS des stations (8443), WebSocket, fichiers statiques |
| `backoffice` (même conteneur, 2ᵉ processus) | `mh-poller` | boucles de fond : sessions et trafic (5 s), sourcetables et positions (60 s), alertes, surveillance des bases, fichiers du caster |
| `qc`, `transform`, `host` | `mh-qc`, `mh-transform`, `mh-host` | étape 5 (utiles) |
| `ppp`, `ssr` | restent en Rust, ou RTKLIB/MRTKLIB (voir estimation) | étape 6 |

Le Rust fait tourner le poller dans le même processus que l'API ; en C on les **sépare** : un
plantage d'une boucle de fond n'arrête pas l'API, et chaque programme reste petit. Ils se parlent
seulement par la base : `LISTEN/NOTIFY` de PostgreSQL remplace le canal `tokio::broadcast` qui
pousse les événements vers les navigateurs (WebSocket).

### Boucle d'événements de `mh-backoffice`

- **Un fil réseau** : boucle **libevent 2.1** (comme le caster d'origine) ; il accepte les
  connexions, fait le TLS (`bufferevent_openssl`), lit les requêtes avec **llhttp** (l'analyseur
  HTTP de Node.js, MIT, déjà fuzzé à grande échelle), gère les WebSocket. `evhttp` de libevent
  2.1 ne sait pas passer une connexion en WebSocket : d'où llhttp et un petit routeur maison.
- **Un groupe de fils de travail** (8 par défaut), chacun avec **sa propre connexion libpq**.
  Une route s'exécute en entier dans un fil de travail, en code C **séquentiel et bloquant** :
  lire la requête, interroger la base, écrire la réponse. C'est plus simple à écrire, à relire et
  à comparer au Rust que des fonctions de rappel en cascade. La réponse revient au fil réseau par
  une file protégée et `event_active`.
- **Calculs lourds** (argon2 : 19 Mio et ≈ 30 ms par vérification) : dans les fils de travail,
  avec un plafond de vérifications simultanées (comme `spawn_blocking` côté Rust).
- **Limites** reprises du Rust (`tower-http`) : taille des en-têtes et du corps, délais, nombre de
  connexions ; une requête qui dépasse est refusée avant d'atteindre une route.
- **Base hors du fil réseau** : une fois la boucle lancée, ce fil n'attend jamais PostgreSQL. Les
  lectures de la passerelle des rovers passent par un fil à part (`src/rover_ws_base.c`), la
  réouverture de l'écoute des événements par un fil détaché (`src/server.c`), avec des délais
  bornés (`mh_db_connect_borne`).

### Mémoire d'une requête

Chaque requête reçoit une **arène** : toutes ses allocations (JSON lu, chaînes, résultats SQL)
y sont prises et libérées d'un coup à la fin. On supprime ainsi la plupart des fuites et des
« utilisation après libération », les deux défauts les plus courants d'un serveur C.

## 3. PostgreSQL

- **libpq**, requêtes **toujours paramétrées** (`PQexecParams`) ; aucune requête construite par
  concaténation de chaînes (règle vérifiée par un script en CI : pas de `snprintf` vers une
  variable passée à `PQexec`).
- Les ≈ 790 requêtes du hub sont recopiées **mot pour mot** depuis le Rust (même SQL, mêmes
  paramètres) : la base ne voit aucune différence, et la comparaison de l'état final est
  directe.
- **Migrations** : les fichiers de `crates/hub/migrations/` sont lus tels quels. Le C tient la
  même table de suivi que sqlx (`_sqlx_migrations` : version, description, empreinte **SHA-384**
  du fichier, succès, durée). Il refuse de démarrer si la base contient une migration qu'il ne
  connaît pas ou dont l'empreinte diffère (comme sqlx). Rust et C peuvent ainsi alterner sur la
  même base sans rien réappliquer.
- Transactions : un petit utilitaire `BEGIN … COMMIT/ROLLBACK` avec nettoyage garanti (`goto`
  unique de sortie).

## 4. HTTP, TLS, client HTTP

- **OpenSSL 3** pour tout le TLS : HTTPS des stations (8443) avec l'autorité de certification du
  hub (`tls.rs` → API X509 d'OpenSSL), NTRIP chiffré, webhooks. TLS 1.2 minimum, mêmes suites
  que rustls par défaut (TLS 1.3, ECDHE + AES-GCM ou ChaCha20-Poly1305 en 1.2). Vérification du
  certificat **toujours** active côté client, comme dans `crates/ntrip`.
- **libcurl** pour les appels sortants (webhook, Telegram, API d'administration du caster,
  courriel SMTP).
- **JSON** : jansson, avec `JSON_REJECT_DUPLICATES`. La comparaison avec l'oracle a montré que
  serde_json et jansson ne lisent pas exactement les mêmes textes (section 7) : chaque route a
  ses cas limites dans le banc d'équivalence.

## 5. Sécurité mémoire

Le C ne protège pas la mémoire tout seul ; ces règles sont la contrepartie. Elles sont déjà
appliquées dans `c/rtkc-hub/`.

**Règles d'écriture**
- C23 (décision du 20/11/2026 ; C11 dans le premier plan), compilé avec `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wvla
  -Wformat=2 -Werror` ; durcissement `-D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE -pie`,
  et `-Wl,-z,relro,-z,now` pour les programmes.
- Toute entrée est un couple **(pointeur, longueur)** : jamais de chaîne supposée terminée par un
  zéro venant du réseau ; un octet nul au milieu est une donnée comme une autre.
- Interdits (empoisonnés par `#pragma GCC poison` dans l'en-tête commun) : `strcpy`, `strcat`,
  `sprintf`, `gets`, `strtok` ; `alloca` et les tableaux de taille variable sont refusés par
  `-Walloca -Wvla`.
- Toute taille est un `size_t` ; toute addition ou multiplication de tailles venant de l'extérieur
  est vérifiée avant usage.
- Une seule sortie par fonction pour libérer (`goto out`), une arène par requête.
- Secrets effacés après usage (`OPENSSL_cleanse`), comparaisons de secrets à temps constant
  (`CRYPTO_memcmp`).
- Pas d'état global modifiable hors du fil réseau ; les fils ne se parlent que par des files.

**Outils, dès le premier jour**
- **AddressSanitizer + UndefinedBehaviorSanitizer** sur tous les essais et sur toute la
  comparaison avec l'oracle (`make check`, `make compare` : le programme C comparé est celui
  compilé avec les deux assainisseurs ; une seule erreur arrête tout).
- **Fuzzing libFuzzer** de chaque entrée réseau : requête HTTP et routeur, corps JSON de chaque
  famille de routes, jetons (JWT, `st1.`, cookie), sourcetable NTRIP, trames RTCM, GGA, chaînes
  PHC, messages WebSocket. Le corpus produit par `make fuzz` (`fuzz/corpus/`, hors de Git depuis
  l'entrée dans le dépôt final ; graines écrites à la main dans `fuzz/seeds/`) est **rejoué contre
  l'oracle Rust** par `make compare`.
  Le fuzzing a déjà trouvé une fuite et deux lectures hors limites dans le caster d'origine
  (PR #210) : c'est l'outil qui rend le C acceptable.
- Analyse statique (`scan-build` de clang, `cppcheck`) en CI.

## 6. Ce que la preuve de faisabilité a montré

Le module converti (`c/rtkc-hub/`) reprend les
mots de passe argon2 et les jetons de session du hub. Dès la première comparaison avec le Rust (4 500 cas), on a trouvé
**un vrai écart** (le C acceptait un jeton que le Rust refuse : `"sub": -0`, que serde_json lit
comme un nombre à virgule) et plusieurs **comportements cachés** des bibliothèques Rust qu'il a
fallu reproduire :

- un rôle écrit `{"admin": null}` est accepté comme `"admin"` (forme d'énumération de serde) ;
- un champ `nbf` vide (`[]` ou `{}`) est accepté, mais non vide il fait **refuser** le jeton (le
  lecteur serde perd sa place dans le texte) ;
- `iss` et les champs inconnus de l'en-tête sont lus avec une limite de 126 niveaux d'imbrication ;
- depuis jsonwebtoken 12, `aud` illisible (nombre, objet…), une extension `crit` inconnue et une clé
  vide font refuser le jeton ;
- dans une chaîne PHC, un paramètre en double (`m=8,m=16`) est permis et **le dernier gagne** ;
- `str::trim()` de Rust retire 25 sortes de blancs Unicode, pas seulement les espaces ASCII.

Aucun de ces cas n'est une faille du Rust (il faut connaître le secret pour signer un jeton),
mais chacun aurait été un écart de comportement silencieux sans l'oracle. Leçon : **l'équivalence
ne se relit pas, elle se mesure.**

## 7. Preuve d'équivalence, module par module

### Niveau 1 — fonctions pures (fait pour `mh_auth`)

```
          lignes de commande identiques (arguments en hexadécimal)
cas ──┬──▶ oracle Rust (oracle/, appelle le VRAI code de crates/hub) ──▶ réponses ─┐
      └──▶ programme C (compilé avec ASan + UBSan)                    ──▶ réponses ─┴─▶ comparaison
```

- L'**oracle** est un petit programme Rust, dans son propre espace de travail
  (`c/rtkc-hub/oracle/`), qui dépend de `crates/hub` par chemin et appelle ses fonctions
  publiques. Aucun code Rust existant n'est modifié.
- Les **cas** viennent de trois sources : des cas limites écrits à la main (un par règle de
  lecture), des mutations aléatoires d'entrées valides, et le **corpus du fuzzing** rejoué.
- **Verdicts** : *identique* ; *C plus strict* (le Rust accepte, le C refuse) seulement pour des
  familles d'entrées listées et justifiées (formes que le hub n'émet jamais) ; *ÉCART* pour tout
  le reste, qui fait échouer la comparaison.

### Niveau 2 — routes HTTP (étapes 1 à 5)

Un **banc jumeau** :

1. Deux bases PostgreSQL créées par **les mêmes migrations** et remplies par **le même jeu de
   données fictif** (aucune donnée réelle, aucune donnée personnelle).
2. Le hub Rust sur l'une, le hub C sur l'autre, avec la même configuration d'essai et la **même
   horloge figée** (libfaketime, outil d'essai seulement, jamais livré).
3. Un **scénario** = une suite de requêtes HTTP (connexion, jeton, appels…). Chaque requête part
   vers les deux hubs. On compare : code de réponse, en-têtes utiles (`Content-Type`,
   attributs de `Set-Cookie`), **corps JSON** (comparés comme données ; l'ordre des clés est
   vérifié à part), en remplaçant les valeurs volatiles (identifiants aléatoires, jetons) par des
   marqueurs selon des règles écrites par route.
4. Après chaque scénario, **état des deux bases** : chaque table lue triée par clé primaire, même
   remplacement des valeurs volatiles, différence ligne à ligne.

Sources des scénarios : les essais d'intégration Rust existants (`crates/hub/tests/liaison_station.rs`
emploie le vrai client de la Station : il suffit de le pointer vers le hub C), le contrat OpenAPI
des stations (`docs/contrat-api/openapi-station-v1.yaml`, requêtes générées), des requêtes
fuzzées, et des parcours écrits pour chaque route.

### Niveau 3 — services de fond (poller, alertes, fichiers du caster)

Mêmes entrées pour les deux : un **faux caster** (le hub en a déjà un, `sim_flotte/faux_caster.rs`)
et une fausse API d'administration, un faux serveur webhook et un faux serveur SMTP qui
enregistrent tout. Les deux versions tournent le même temps sous la même horloge ; on compare
l'état des bases, les fichiers écrits (`sourcetable.dat`, `source.auth`, blocklist) et les
messages envoyés.

### Niveau 4 — essai réel (à décider)

« Mode ombre » : le hub C reçoit une copie des requêtes d'un hub d'essai, sur une copie de sa
base, sans répondre à personne ; on compare les journaux. Rien sur le serveur d'essai ni la station d'essai sans accord.

### Règles qui empêchent la dérive

- **0 ÉCART** pour fusionner une étape ; chaque écart trouvé devient un essai permanent.
- Tant que les deux versions existent, une PR qui modifie un module Rust **déjà converti** doit
  modifier la version C et les cas de l'oracle **dans la même PR** ; la comparaison tourne en CI
  et échoue sinon.
- Les divergences permises (« C plus strict ») sont listées ici et dans `tools/compare.py` :

| Famille | Rust | C | Pourquoi c'est sans risque |
|---|---|---|---|
| Revendications JWT en **tableau** au lieu d'un objet | accepte | refuse | le hub n'émet que des objets |
| En-tête JWT avec une clé `jwk` | accepte tout objet lisible, même vide (depuis jsonwebtoken 12) | refuse | le hub n'émet jamais de `jwk` |
| Clé **inconnue** en double dans un JSON | accepte | refuse | doublons interdits par jansson |
| UTF-8 invalide ou surrogat isolé dans une chaîne **ignorée** | accepte | refuse | jansson valide toutes les chaînes |
| Nombre hors limites dans un champ **ignoré** (`1e400`, 30 chiffres) | accepte | refuse | jansson refuse le nombre |
| `exp` ≥ 2⁶³ | accepte | refuse | échéance après l'an 292 milliards |
| Imbrication > 2 048 niveaux dans un champ ignoré | accepte | refuse | limite de jansson |
| `-0` n'importe où dans les revendications | refuse dans `sub`/`exp`/`gen`, accepte ailleurs | refuse partout | voir section 6 |
| Variable `WG_*`/`VBS_*` en octets non UTF-8 (#286) | ignorée | lue telle quelle | écrites par l'installation, en ASCII |
| Entier au-delà de i64 dans un instantané `stream_sky` (#286, `stats_rtcm`) | `as_u64` le lit | relu en réel, ignoré | le moteur n'écrit que de petits entiers |
| Heure UTC d'une GGA coupant un caractère UTF-8 aux octets 2 ou 4 (#287) | panique du poller | « pas d'heure » | défaut du Rust ; le caster n'écrit que des chiffres |
| Fenêtres du suivi d'un rover (#287) | sans borne | 4 096 éléments | borne mémoire (120 en usage normal) |
| Jeton `ai1` révoqué par désactivation du compte (#287) | accepté 60 s (cache) | refusé aussitôt | plus strict |
| Lectures d'un compte IA | tout, sauf une liste d'interdits | liste fermée, réponses sans donnée personnelle ([assistant-ia](assistant-ia.md)) | plus strict ; `make essai-portee-ia` |
| `GET /metrics` par l'HTTPS des Stations, hors du tunnel, avec `HUB_TLS_ADMIN=vpn` | servi sans compte | 403, comme les routes des comptes | plus strict : ce port est ouvert à internet sur un serveur loué ; `make essai-port-stations`. Aucun scénario du banc ne le demande |
| Connexions du back-office | sans limite | 4 096 en tout, 128 par adresse (IPv6 : par réseau /64), 60 s pour envoyer une requête, places gardées à la machine elle-même ([réglages](../exploitation/securite-par-defaut.md)) ; limite de descripteurs relevée au démarrage, ou nombre de places réduit d'autant | le back-office reste joignable ; `src/places.c`, `admettre` dans `src/server.c`, `make essai-places` |
| Connexions de l'HTTPS des Stations, hors de la boucle locale et du tunnel | sans limite | de plus, trois quarts des places au plus (le reste est gardé à l'administration et au tunnel) et 15 s pour la première requête | port ouvert à internet sur un serveur loué ; `make essai-port-stations` |
| Mot de passe généré du compte « admin » au premier démarrage | affiché sur la sortie d'erreur (journal du conteneur) | fichier privé 0600, effacé à la première connexion ; jamais dans le journal | audit de conservation, G3, décision D5 du 08/12/2026 |
| Identifiants dans les journaux et les alertes | adresse IP entière, nom du compte, texte tapé dans le champ « identifiant » | adresse abrégée (`198.51.100.x`, `2001:db8:1234::x`), « compte n° N », « compte inconnu » ; l'adresse entière reste dans les tables affichées par le back-office | audit de conservation, G2 et M8, décision D4 du 08/12/2026 |
| Lien « mot de passe oublié » sans `HUB_PUBLIC_URL` | l'en-tête `Host` est recopié | adresse reconstruite à partir du nom et du port validés, en minuscules ; autre forme : aucun lien, même réponse | plus strict ; `make essai-lien-mot-de-passe` |
| `SMTP_URL` avec un mot de passe, serveur non local, sans `tls=` ou avec `tls=opportunistic` | chiffrement selon `tls=` | STARTTLS exigé, sinon rien n'est envoyé ; `tls=none` (refusé par le Rust) demande le clair ; alerte au démarrage ; raison d'un échec TLS au journal | plus strict ; `make essai-smtp-tls`. Les scénarios du banc emploient 127.0.0.1, sans écart |
| Liens « mot de passe oublié » en cours quand le mot de passe ou l'adresse de courriel du compte change, ou quand le compte est désactivé | gardés jusqu'à 30 minutes (inutilisables pendant la désactivation seulement) | annulés, même si la demande croise un changement d'adresse ou une désactivation | plus strict ; même essai |
| Canal d'alerte en panne (webhook, Telegram, courriel) | les alertes suivantes attendent, sur tous les canaux, qu'il revienne ; mémoire des envois perdue au redémarrage | chaque canal avance seul (`src/notify.c`) ; envois partiels inscrits dans `settings` (`alertes:canaux_servis`), ligne retirée dès que tous les canaux sont servis ; arriéré (plus de 2 min) rendu à raison de 3 messages par tour ; un tour commence au plus toutes les 10 s, un tour long n'est pas rattrapé en rafale (le Rust le rattrape) ; l'administrateur passe avant les propriétaires | défaut du Rust ; mêmes messages quand tout marche ; `make essai-alertes-canaux` |
| Journal des erreurs en base après une coupure de PostgreSQL | un message émis pendant la coupure est perdu | la connexion se rouvre (jusqu'à 30 s entre deux essais) et les messages en attente, 1 000 au plus, sont écrits au retour, à l'heure de leur écriture ; ouverture abandonnée après 5 s sans réponse | `src/journal.c` ; `make essai-journal-reprise` |
| Arrêt demandé alors que PostgreSQL ne répond plus | attend sans limite de durée | arrêt forcé, dit au journal : `mh-poller` 30 s après son signal, le hub 50 s après le sien ; code de sortie 1 | `src/arret.h`, `stop_grace_period` de 60 s dans `docker-compose.yml` ; `make essai-arret-base-muette` |
| Tâches de fond qui s'arrêtent ou se bloquent | dans le back-office, sans relance | `mh-backoffice` relance `mh-poller` (1 s, puis le double, 5 min au plus) s'il s'arrête, ou s'il ne donne plus signe de vie depuis 2 min alors que PostgreSQL répond ; signe de vie qui ne peut pas s'écrire : aucun jugement, alerte `hub:archives` ; alerte critique `hub:poller`, envoyée même sans `mh-poller` ; `"poller"` dans `/health` et `background_tasks` dans `GET /host?detail=c` ; `mh-poller` meurt avec le hub qui l'a lancé, et un verrou interdit d'en avoir deux | `src/poller_relance.c`, `src/poller_vie.h` ; `make essai-poller-relance` |
| Passerelle WebSocket des rovers : rover qui ne lit plus | attendu sans limite de durée, place gardée | coupé après 30 s sans que le noyau prenne un octet de plus, ou dès que la file de sortie dépasserait 256 Kio (PONG et événements compris) ; la lecture du caster est suspendue avant, à 224 Kio. Limites du délai de 30 s : il ne part qu'une fois les tampons du noyau pleins (un client qui ne lit pas un flux à très faible débit garde sa place bien plus longtemps, mémoire bornée) ; un rover qui lit à quelques ko/s un flux plus rapide que lui peut être coupé | borne mémoire et places de session ; `src/rover_ws.c` ; `make essai-rover-ws-limites` |
| Silence du flux rover | attente relancée par les contrôles périodiques | fermeture 1011 après 30 s sans données hors pause de lecture | R05 et R11, essai des limites de la passerelle |
| Alertes de base du rover | reprise des alertes précédentes | état courant remis à zéro après reconnexion ou resynchronisation, historique gardé | un ancien événement livré tardivement peut encore être affiché |
| Passerelle WebSocket des rovers : événements d'un appareil, base lente ou muette | lecture sur le groupe de connexions ; curseur non lu au début de la session : aucun événement jusqu'à sa fin | un fil et une connexion à part (`src/rover_ws_base.c`), abandon après 5 s par étape, nouvel essai au tic suivant ; curseur redemandé à chaque tic (un événement arrivé avant qu'il soit lu n'est pas poussé) | rien de bloquant dans le fil réseau ; mêmes messages quand la base répond ; `make essai-rover-ws-limites` |
| Repère, date et vitesse de la position d'une base | repère vide = celui de `REF_FRAME` ; ni date ni vitesse | repère toujours écrit ; date et vitesse facultatives, employées par l'écart PPP (alerte et surveillance) seulement | mouvement du sol hors d'Europe ; `docs/hub-c/point-reference.md` ; `make essai-repere-reference` |
| Référence d'une base au repère au sol (« marker ») | diffusée, annoncée et adoptée telle quelle, sans regarder son point | ramenée à l'ARP par la hauteur d'antenne, ou refusée sans hauteur sûre : relais 1005/1006, reçus RINEX, calcul PPK, alignement sur le réseau | défaut du Rust ; `docs/hub-c/point-reference.md` ; `make essai-point-reference` |
| Adoption d'une moyenne PPP calculée avec un autre repère, point, hauteur ou antenne que ceux de la base | acceptée | refusée (409), à la main comme automatiquement ; les réglages employés sont notés avec la moyenne (`base_ppp_mean_settings`, migration 0191) | défaut du Rust ; `docs/hub-c/point-reference.md` ; `make essai-point-reference` |
| Adoption d'un levé absolu douteux | acceptée | jugé par la règle N (`src/leve_controle.c`) : confirmation exigée (`confirm`) ou refus (409), par exemple sans antenne étalonnée ou si l'antenne a bougé pendant les mesures ; accord lié au levé montré (`survey_changed`) | défaut du Rust ; `docs/hub-c/adoption-leve.md` ; `make essai-point-reference` |
| Repère, antenne, hauteur ou point de référence d'une base changé pendant son suivi PPP ou RTK | l'ancien réglage sert jusqu'au redémarrage du service | suivi relancé au tour suivant (15 s) ; état PPP et RTK de l'ancien réglage effacé (moyennes comprises), alerte `ppp:offset` fermée ; au démarrage du service, moyennes gardées en base oubliées | défaut du Rust (fausse alerte de déplacement) ; `src/ppp_live.c` ; `make essai-ppp-relance` |
| Position de référence ou banc d'une base changé pendant son contrôle qualité | l'écoute de la base est fermée puis rouverte (tour de 30 s) ; une époque reçue entre les deux est perdue | l'écoute reste ouverte ; la référence sert dès le tour suivant, le banc dès le prochain relevé du ciel ; si l’origine change ou si la base distante change d’adresse, de port, d’utilisateur ou de mot de passe, le suivi repart sur la nouvelle source avec la référence du même relevé | défaut du Rust (époque annoncée manquante, absente de l'archive) ; `src/qc_main.c` ; `make essai-qc-reference` |
| Base qui n'a plus de solution PPP après en avoir eu une | aucune alerte | alerte `ppp:silent` après `PPP_SILENT_AFTER_S` (30 min ; le délai repart au redémarrage du service), résolue à la solution suivante ou au tour qui suit la sortie de la base du suivi, même après un redémarrage | défaut du Rust ; `make essai-ppp-relance` |
| Variation du centre de phase des antennes de satellite (levés, `mh-ppp post` avec produits précis) | ignorée | appliquée quand la table ANTEX la donne ; position identique au bit près sans elle ; levé refusé si la table n'a l'antenne d'aucun satellite employé | hauteur trop basse de 1 à 3 cm en GPS seul au masque de 10°, d'environ 1 cm ou moins en GPS + Galileo, selon le lieu et le ciel ; `make check-antenne-satellite`, `make compare-survey` |
| Époque en avance de plus de 5 s sur l'heure du serveur, liaison RTK de contrôle | gardée ; toutes les époques normales sont ensuite jetées | refusée, et dite dans l'état de la liaison si le flux entier est en avance ; une horloge du serveur en retard de plus de 5 s arrête donc toutes les liaisons | défaut du Rust ; `make essai-ppp-relance` |
| En-têtes de protection du navigateur et politique de sécurité de contenu (audit F-09) | aucun | posés sur toute réponse (`src/csp.c`) | propre au C ; corps identiques ; `make verif-csp` ; voir `docs/securite/csp-hub-c.md` |
| Date du journal d'un rover (PPK) | semaine la plus proche d'aujourd'hui, sans le dire | date donnée (`near`), sinon lue dans le journal, sinon dernière semaine écoulée ; annoncée dans le bilan ou l'erreur ; aucune position si les mesures ne collent pas à cette date | un journal de plus de 3,5 jours était calculé avec l'archive d'une autre semaine ; `make essai-ppk-date` |
| Position PPK d'un rover quand un satellite est défaillant, ou avec trop peu de satellites | rendue, parfois fausse de centaines de kilomètres | retirée et comptée (`summary.withdrawn`), sauf si les distances mesurées la confirment ; le filtre repart après une position démentie ; « fixed » seulement si ces distances la redonnent à 10 m près sans n’importe quel satellite, sinon « float » et sigma élargis (`summary.downgraded`) ; état « done » calculé sur les positions rendues, plus sur les époques appariées | mieux vaut une époque en moins qu'une position fausse ; bilan et positions inchangés quand rien n’est retiré ni réduit ; `make test-ppk` |
| Calcul PPK d'un rover qui attend sa place | déjà « running » | « queued » jusqu'à son tour ; connexion à la base prise ensuite | l'attente n'occupe rien ; `make essai-ppk-file` |
| Calcul RINEX demandé par un rover | plusieurs calculs simultanés | un calcul à la fois, les suivants restent en « queued » | la connexion est prise au tour du calcul. Le portail prend le même tour : quand les deux attendent, un calcul du portail passe entre deux travaux de rovers. `make essai-rinex-file` |
| Taille d'une demande de RINEX (rover et portail) | sans plafond : 24 h à 1 s | 14 400 époques au plus (4 h à 1 s, 24 h à 6 s) ; au-delà, refus avec la durée et le pas possibles | mémoire du calcul bornée et rendue au système après chaque calcul ; `make essai-rinex-memoire` |
| Message MSM sans toutes ses mesures (tronqué, sans satellite, sans signal, sans cellule, ou mesures toutes réservées) | compté comme une observation dès que son en-tête se lit | compté dans les trames et les octets, jamais dans les époques, la latence, les satellites ni les bandes ; d'un MSM partiel, seuls les satellites et les signaux mesurés sont gardés | un en-tête seul ne sert pas à un rover ; `make compare-qc` envoie ces messages aux deux et vérifie l'écart exact |
| Fraîcheur des sources SSR | activité du flux | horloge récente exigée pour la combinaison, y compris les biais | deux relevés périmés et une minute de connexion avant alerte. Sans horloge, la source reste exclue sans alerte de péremption. |
| Calcul PPK interrompu par un arrêt brutal, ou resté ouvert | « running » sans fin, journal du rover jamais effacé | « failed » au démarrage suivant, fichiers effacés 24 h après ; à défaut, « failed » au passage de l'heure 24 h après le dépôt, fichiers effacés aussitôt | tient la durée promise par le contrat des rovers (R9) ; `make essai-ppk-file` |
| Fichiers des travaux RINEX et PPK d'un compte supprimé | restent sur le disque | effacés avec le compte, y compris ceux d'un travail RINEX en cours, à sa fin ; dossier sans travail en base ramassé à l'heure suivante (plus d'une heure d'âge) | règle « données personnelles » du projet ; `make essai-ppk-file` |

## 8. Corrections apportées pendant l'étape 0 (20/11/2026)

Le plan ci-dessus a été suivi ; ces points ont changé en le réalisant :

- **Pas de llhttp** : il n'est pas empaqueté dans Ubuntu 24.04 et l'embarquer ajoute ≈ 10 000
  lignes générées. Le hub C a sa propre lecture HTTP/1.x (`src/http.c`, ≈ 450 lignes), stricte,
  bornée comme hyper (100 en-têtes, tête de 408 Kio), fuzzée (`fuzz_http`), et comparée à hyper
  au banc (fins de ligne, `Transfer-Encoding` avec `Content-Length`, forme absolue, versions…).
- **Table des routes produite depuis le Rust** (`tools/routes_rust.py` → `src/routes_table.c`,
  vérifiée par `make routes-check`) : le hub C connaît les 270 routes dès le premier jour, avec les
  mêmes 404/405/`allow` ; une route non convertie répond 501. Convertir une route = écrire une
  fonction (référence « faible »).
- **Lecture des corps JSON** : jansson ne suffit pas à reproduire les réponses 400 du Rust ; le
  hub C reproduit serde_json + serde_path_to_error (`src/serde.c`), messages au caractère près.
- **Réglages de session PostgreSQL de sqlx** repris à chaque connexion (`TimeZone=UTC`,
  `DateStyle=ISO, MDY`, `extra_float_digits=2`) : sans eux, dates et réels différeraient.
- **Migrations** : le hub C les applique lui-même comme sqlx (pas seulement la vérification) ;
  prouvé dans les deux sens (`banc.py migrations`).
- **Norme C23 seule** (décisions du 20/11 : d'abord C17 avec protections C23, puis C23 sans
  compatibilité C17, gcc 14 et clang 18) : `src/compat.h`, `make normes` (voir
  [regles-c.md](regles-c.md)).
- **PR #278** : C23 seul (gcc 14, clang 18) ; POSIX.1-2008 (`_POSIX_C_SOURCE=200809L`) ;
  libevent pour toute entrée/sortie réseau (clients evhttp et bufferevent, une boucle par
  échange dans le fil de travail) ; pas de libcurl (absente de la machine, et inutile) ; JSON
  écrit comme serde_json (`src/json.c`, réels de zmij) et non par `json_dumps` de jansson ;
  bibliothèques Rust reproduites octet pour octet et prouvées par l'oracle : qrcode (QR code
  SVG), lettre (courriel), sha-crypt (source.auth), serde_json.
- **Arène par requête** : pas retenue pour l'instant ; la propriété est explicite (contexte de
  requête libéré d'un bloc, tampons `mh_buf` bornés à erreur collante) et ASan/LSan tournent sur
  tout le banc. À reconsidérer si les routes deviennent plus complexes.
- **PR #283** (étape 2, suite) : `mh-poller` est un programme à part, lancé par mh-backoffice
  (`posix_spawn`, chemin `MH_POLLER`) après la première génération des fichiers du caster, relancé
  s'il s'arrête ou se bloque (`src/poller_relance.c`), arrêté par SIGTERM à la fin ; les deux programmes partagent l'état « rechargement du caster en attente »
  par un fichier du dossier du caster, sous verrou fcntl (le Rust : un `AtomicBool` et un mutex
  dans un seul processus). **LISTEN/NOTIFY** remplace bien le canal `tokio::broadcast` : la
  connexion LISTEN est surveillée par la boucle libevent du fil réseau (`PQsocket`), qui écrit les
  événements dans les WebSocket ; le poller envoie ses événements temps réel par NOTIFY. Les suites
  détachées du chemin de réponse (`tokio::spawn` d'un futur non attendu) sont des fils comptés,
  attendus à l'arrêt (`src/fond.c`). Envoi SMTP chiffré par `bufferevent_openssl` (STARTTLS : filtre
  OpenSSL au-dessus de la socket). Pas de llhttp ni de code tiers pour le WebSocket : trames lues
  par `src/ws.c` (fuzzé), comme tungstenite.
