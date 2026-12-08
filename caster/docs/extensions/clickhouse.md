# ClickHouse : le caster écrit ses événements

État : étape 7, 04/12/2026, **proposé** (fonction nouvelle, absente de l'ancien caster). Mis en
œuvre par `src/stats/lot.c` (partie sans réseau), `src/stats/clickhouse.c` (client HTTP) et
`src/ntrip/evenements.c` (branchement) ; essais : `tests/test_clickhouse.c`,
`tests/test_config.c`, `tests/test_metriques.c`, instances « clickhouse », « clickhouse-essais »,
« clickhouse-mdp » et « clickhouse-mdp-absent » de `tests/service.py` (faux ClickHouse en Python sur 127.0.0.1), fuzz `fuzz/fuzz_clickhouse.c`.
Règles de fond : [`modules-externes.md`](modules-externes.md) § 1 (règles communes), § 5
(ClickHouse) et § 7.1 (durées) ; format des événements :
[`../contrats/evenements.md`](../contrats/evenements.md).

**Compatibilité.** Sans la clé `clickhouse_url`, rien ne change : aucune connexion, aucune
ligne de journal de plus, aucune série de métriques qui bouge (elles restent à 0), banc
identique. L'ancien caster ne connaît pas ces clés et refuse de démarrer avec elles.

## 1. Ce qui est écrit

Les **mêmes événements** que ceux de la prise vers `caster-nats` (contrat des événements, § 3 et
§ 4), construits une seule fois : mêmes champs, mêmes empreintes HMAC à la place des adresses IP
et des noms de compte, même preuve. Aucune position de rover, aucun mot de passe (règle 7 de la
note). ClickHouse peut être allumé **sans** la prise (`events_socket`) : il demande alors
seulement les clés d'empreinte et le nom (`events_key_file`, `events_name`).

Une ligne de la table par événement : une colonne par champ du contrat, plus `brut`, l'événement
octet pour octet, pour que sa preuve (§ 5.3 du contrat) se vérifie encore dans ClickHouse.

## 2. Clés de `caster.yaml`

Toutes lues **au démarrage seulement**, sauf `clickhouse_ttl_days` et `clickhouse_max_mb`.
Les autres, changées au rechargement (SIGHUP), sont gardées telles qu'au démarrage, avec une ligne
WARNING `clickhouse_* keys changed: restart the caster to apply them`. `clickhouse_ttl_days` et
`clickhouse_max_mb` changées au rechargement sont appliquées tout de suite au client en marche,
sans redémarrage (ligne INFO `ClickHouse: reloaded clickhouse_ttl_days <j>, clickhouse_max_mb
<m>`) : la durée de vie de la table est relue et corrigée (§ 4), et la taille est contrôlée
aussitôt avec le nouveau plafond (§ 3). Ce sont les réglages que le back-office pourra changer
(décision du propriétaire du 04/12/2026 : « 6 mois pour tous, avec expulsion auto si le poids est
trop important, à paramétrer dans le back-office »).

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `clickhouse_url` | `http://hôte[:port][/chemin]` | absente : éteint | serveur ClickHouse, interface HTTP. Hôte : nom (`a-z A-Z 0-9 . -`), IPv4, ou IPv6 entre crochets ; port 8123 par défaut. Refusés : `https` (§ 6), identifiants (`@`), paramètres (`?`), fragment (`#`) |
| `clickhouse_database` | `[A-Za-z_][A-Za-z0-9_]{0,63}` | `caster` | base de la table |
| `clickhouse_table` | même forme | `evenements` | table des événements |
| `clickhouse_user` | 1 à 64 caractères `A-Z a-z 0-9 _ . @ -` | aucun (compte `default` du serveur) | utilisateur ClickHouse, envoyé dans l'en-tête `X-ClickHouse-User` |
| `clickhouse_password_file` | chemin (relatif au dossier de `caster.yaml`) | aucun | fichier du mot de passe (§ 6) ; demande `clickhouse_user` |
| `clickhouse_queue_max` | entier, 10 à 1 000 000 | 20 000 | événements en attente au plus (§ 3) |
| `clickhouse_batch_max` | entier, 1 à 10 000 | 1 000 | événements par `INSERT` au plus |
| `clickhouse_flush_ms` | entier (ms), 100 à 60 000 | 5 000 | délai au plus entre l'arrivée d'un événement et le départ de son lot, quand ClickHouse répond |
| `clickhouse_timeout` | entier (s), 1 à 120 | 10 | délai **total** d'une requête (résolution, connexion, envoi, réponse) ; au-delà, la requête est annulée : échec et nouvel essai (§ 3) |
| `clickhouse_max_attempts` | entier, 1 à 1 000 | 10 | essais d'un même lot ; le dernier en échec, le lot est jeté et compté (§ 3) |
| `clickhouse_ttl_days` | entier (jours), 0 à 36 500 | 182 | durée de vie des lignes, `TTL … DELETE` de la table (§ 4) ; 0 : aucun effacement par l'âge. Appliquée au rechargement |
| `clickhouse_max_mb` | entier (Mio), 0 à 1 048 576 | 1 024 | taille de la table sur disque au-delà de laquelle les plus vieux jours sont supprimés (§ 3, § 4) ; 0 : pas de plafond. Appliquée au rechargement |

- `clickhouse_url` demande `events_key_file` et `events_name` (erreur de configuration sinon).
- `clickhouse_database`, `clickhouse_table`, `clickhouse_user` ou `clickhouse_password_file` sans
  `clickhouse_url` : erreur (un réglage qui ne servirait à rien ne passe pas inaperçu).
- Un message d'erreur ne recopie jamais l'adresse, ni le chemin ni le contenu du fichier du mot
  de passe (§ 6).

## 3. Fonctionnement

- **Jamais d'attente.** Le client HTTP de libevent (`evhttp`, déjà dans libevent 2.1 :
  aucune bibliothèque de plus, `AGENTS.md` § 1) travaille dans la boucle du service, par rappels,
  sur des prises non bloquantes ; un nom d'hôte est résolu par `evdns`, lui aussi sans attente
  (`getaddrinfo` bloquerait). Une adresse IP n'utilise pas de résolution. Une seule requête à la
  fois, sur une connexion gardée ouverte.
- **File bornée.** Chaque événement est copié dans une file de `clickhouse_queue_max` entrées.
  Pleine, la **plus ancienne** entrée est jetée et comptée (`caster_clickhouse_dropped_total`) :
  les événements récents comptent plus pour suivre le réseau. Le lot en cours d'envoi (au plus
  `clickhouse_batch_max` événements, 8 Mio au plus) est à part : la mémoire prise est bornée par
  `clickhouse_queue_max + clickhouse_batch_max` événements de 2 048 octets au plus.
- **Lots.** Un lot part dès que la file atteint `clickhouse_batch_max` événements, sinon au plus
  tard `clickhouse_flush_ms` après le premier événement en attente. Requête :
  `POST <chemin>?query=INSERT%20INTO%20%60base%60.%60table%60%20FORMAT%20JSONEachRow&input_format_skip_unknown_fields=1&date_time_input_format=best_effort`,
  corps : une ligne JSON par événement, `{"brut":"<événement échappé>",<champs de l'événement>}`.
  `input_format_skip_unknown_fields=1` : un champ ajouté plus tard au contrat des événements ne
  fait pas refuser les lots par une table plus ancienne (il reste dans `brut`).
- **Délai total.** Chaque requête a un délai total de `clickhouse_timeout` secondes, tenu par une
  minuterie de la boucle : au-delà, la requête est annulée (`evhttp_cancel_request`, la connexion
  est remise à zéro) et compte pour un essai sans réponse. Un serveur qui répond au
  goutte-à-goutte ne retient donc pas le client plus longtemps. libevent applique en plus le même
  délai à chaque lecture et à chaque écriture.
- **Nouvels essais.** Pas de réponse (connexion refusée, coupée, délai dépassé, réponse
  illisible ou plus longue que 64 Kio) ou réponse autre que 2xx : le **même lot** est réessayé
  après 0,5 s, puis 1 s, 2 s… jusqu'à 30 s entre deux essais. Pendant ce temps la file se
  remplit, puis jette ses plus anciennes entrées. À la première réussite, l'attente revient à
  zéro et la file se vide lot après lot.
- **Essais bornés.** Chaque fin sans réussite compte pour un essai du lot, quelle qu'en soit la
  cause. Au `clickhouse_max_attempts`-ième essai en échec (10 par défaut, soit environ 2 min 30
  d'attentes), le lot est jeté et compté (`caster_clickhouse_abandoned_total`, aussi dans
  `caster_clickhouse_dropped_total`), avec une ligne WARNING ; la file passe au lot suivant.
- **Déduplication.** Chaque lot porte un jeton, `insert_deduplication_token=<instance>-<premier
  seq>-<dernier seq>` (champs `instance` et `seq` du contrat des événements : unique d'une vie du
  caster à l'autre), ajouté à l'adresse de l'`INSERT` et **gardé pour tous les essais du lot**.
  Un `INSERT` dont la réponse s'est perdue (délai dépassé alors que le serveur avait écrit le
  lot) puis réessayé n'est donc écrit qu'une fois, **si la table déduplique** : pour une
  `MergeTree` simple, il faut `non_replicated_deduplication_window` non nul, posé à 1 000 par le
  `CREATE TABLE` du § 4 (une `ReplicatedMergeTree` déduplique déjà). Une table créée à la main
  sans ce réglage reçoit les lots **au moins une fois** : un lot réessayé peut y être écrit deux
  fois (même `instance` et même `seq` : les doubles se retrouvent par ces deux colonnes). Pour
  corriger une table existante : `ALTER TABLE caster.evenements MODIFY SETTING
  non_replicated_deduplication_window = 1000`.
- **Lot refusé.** Réponse `400` ou `413` (le serveur refuse les données : il les refuserait
  encore) : le lot est jeté et compté, puis l'envoi continue après l'attente.
- **Création de la table.** Au démarrage, avant tout `INSERT`, le caster envoie le
  `CREATE TABLE IF NOT EXISTS` du § 4 (durée de vie comprise : note § 5 et § 7.1). Sans réponse :
  réessayé comme un lot. Réponse d'erreur (compte sans droit de création, table créée par
  l'exploitant) : WARNING, puis les `INSERT` commencent. Le nombre d'essais n'est pas borné ici :
  aucun événement n'est perdu en attendant (la file jette ses plus anciens, comme pendant une
  panne).
- **Durée de vie d'une table existante.** Juste après le `CREATE TABLE`, puis à chaque
  rechargement qui change `clickhouse_ttl_days`, le caster relit la durée de vie de la table et
  la corrige s'il le faut (§ 4). Échec (pas de réponse, erreur, réponse illisible) : WARNING,
  nouvel essai une heure plus tard ; les `INSERT` continuent.
- **Contrôle de taille** (décision du propriétaire du 04/12/2026 : 6 mois, plafond de taille).
  Quand `clickhouse_max_mb` n'est pas 0 : après la création de la table, puis toutes les heures,
  par le même client et sans attente, le caster lit la taille de chaque partition :
  `SELECT partition_id, sum(bytes_on_disk) FROM system.parts WHERE active AND database = 'caster'
  AND table = 'evenements' GROUP BY partition_id ORDER BY partition_id FORMAT TabSeparated`.
  Si le total dépasse le plafond, il supprime les partitions les plus anciennes, une par une
  (``ALTER TABLE `caster`.`evenements` DROP PARTITION ID '20260601'``), jusqu'à passer sous le
  plafond, 64 au plus par contrôle. Ne sont jamais supprimées : la partition d'aujourd'hui (UTC)
  ni d'un jour à venir, la plus récente de la table, et toute partition qui n'est pas un jour
  (`AAAAMMJJ` : table créée autrement). Une ligne INFO par contrôle qui supprime, compte dans
  `caster_clickhouse_partitions_dropped_total`. Une réponse illisible ou en erreur : WARNING,
  rien n'est supprimé, nouveau contrôle une heure plus tard. Un rechargement qui change
  `clickhouse_max_mb` abandonne les suppressions décidées avec l'ancien plafond et pas encore
  faites, puis lance un contrôle tout de suite (0 : plus de contrôle). Une réponse de
  `system.parts` lue pour un plafond qui a changé depuis l'envoi du `SELECT` (ou devenu 0) ne
  décide rien. Le compte ClickHouse doit avoir le droit de lire
  `system.parts` et `system.tables`, et les droits `ALTER DELETE` (ou `DROP PARTITION`) et
  `ALTER MODIFY TTL` (et `ALTER REMOVE TTL` pour 0) sur la table.
- **Arrêt.** À l'arrêt (SIGTERM), ce qui attend encore est perdu : le caster n'attend pas
  ClickHouse pour s'arrêter.

## 4. La table

Envoyée par le caster au démarrage, à créer à la main si le compte n'a pas le droit `CREATE`
(ici avec les défauts) :

```sql
CREATE TABLE IF NOT EXISTS `caster`.`evenements`
(
  v UInt8,
  type LowCardinality(String),
  caster LowCardinality(String),
  instance FixedString(16),
  seq UInt64,
  heure DateTime64(3, 'UTC'),
  source_module LowCardinality(String),
  reason_code LowCardinality(String),
  connexion Nullable(UInt64),
  role LowCardinality(Nullable(String)),
  montage Nullable(String),
  protocole LowCardinality(Nullable(String)),
  chunked Nullable(Bool),
  adresse Nullable(FixedString(64)),
  compte Nullable(FixedString(64)),
  duree_ms Nullable(UInt64),
  octets_recus Nullable(UInt64),
  octets_envoyes Nullable(UInt64),
  rovers_coupes Nullable(UInt64),
  duree_s Nullable(UInt64),
  echecs Nullable(UInt64),
  fin Nullable(DateTime64(3, 'UTC')),
  revision Nullable(UInt64),
  jetes Nullable(UInt64),
  fichiers_gardes Array(String),
  montages_ajoutes Nullable(UInt64),
  montages_retires Nullable(UInt64),
  periode Nullable(DateTime64(3, 'UTC')),
  resolution Nullable(UInt8),
  lat Nullable(String),
  lon Nullable(String),
  nombre Nullable(UInt64),
  cle FixedString(8),
  preuve FixedString(64),
  brut String
)
ENGINE = MergeTree
PARTITION BY toYYYYMMDD(heure)
ORDER BY (type, heure)
TTL toDateTime(heure) + INTERVAL 182 DAY DELETE
SETTINGS non_replicated_deduplication_window = 1000
```

- **Durée de vie (RGPD).** Les événements portent des empreintes d'adresses et de comptes :
  données pseudonymisées, à garder **6 mois** au plus (note § 7.1 ; **décision du propriétaire
  du 04/12/2026 : « 6 mois pour tous, avec expulsion auto si le poids est trop important, à
  paramétrer dans le back-office »**). 182 jours par défaut, comme le changement de la clé des
  empreintes (contrat des événements, § 5.4) : une ligne disparaît au plus tard quand sa clé
  n'existe plus. `clickhouse_ttl_days` va de 0 à 36 500 jours ; 0 retire la ligne `TTL` (rien
  n'est effacé par l'âge, seul le plafond de taille borne la table). Une valeur au-delà de 182, ou
  0, sort de la règle des 6 mois : le caster le dit au démarrage et au rechargement (NOTICE, § 5),
  et c'est à l'exploitant d'en répondre.
- **Changer la durée d'une table existante.** `IF NOT EXISTS` ne touche pas une table déjà là.
  Le caster relit donc sa durée de vie après le `CREATE TABLE` (au démarrage) et à chaque
  rechargement qui change `clickhouse_ttl_days` :

  ```sql
  SELECT position(create_table_query, ' TTL ') > 0, extract(create_table_query,
    'TTL toDateTime\\(heure\\) \\+ (?:toIntervalDay\\(|INTERVAL )(\\d+)')
  FROM system.tables WHERE database = 'caster' AND name = 'evenements' FORMAT TabSeparated
  ```

  (`create_table_query` est le texte normalisé par ClickHouse, où `INTERVAL 182 DAY` devient
  `toIntervalDay(182)` ; les deux formes sont reconnues.) Réponse « `1 TAB <j>` » avec `<j>` égal
  au réglage, ou « `0 TAB` » avec le réglage à 0, ou aucune ligne (table absente) : rien à faire.
  Sinon, le caster envoie, par exemple pour 90 jours :

  ```sql
  ALTER TABLE `caster`.`evenements` MODIFY TTL toDateTime(heure) + INTERVAL 90 DAY DELETE
  ```

  ou, pour 0, ``ALTER TABLE `caster`.`evenements` REMOVE TTL``, avec une ligne INFO. Une ligne
  `TTL` d'une autre forme (posée à la main) est remplacée par celle du caster : la clé fait foi.
  ClickHouse applique la nouvelle durée aux données déjà là en tâche de fond
  (`materialize_ttl_after_modify`, actif par défaut) ; la réponse n'attend pas cette réécriture.
  **Coût** : chaque `MODIFY TTL` avec `materialize_ttl_after_modify = 1` lance une mutation sur
  **toutes** les parties de la table (relecture et réécriture sur disque). Si la détection de la
  durée déjà en place échouait (forme de `create_table_query` autre que celle attendue), un
  `MODIFY TTL` partirait à **chaque démarrage**, et donc une telle charge disque à chaque
  démarrage. Rien de cela n'a été essayé contre un vrai ClickHouse (§ 7).
  Limite : un `TTL` de colonne (et non de table) compte comme une ligne `TTL` ; avec le réglage à
  0, le `REMOVE TTL` est alors refusé (WARNING), sans autre effet.
- **Partitions par jour.** Elles portent le contrôle de taille (§ 3) : supprimer une partition
  est immédiat et ne réécrit rien. 182 jours font 182 partitions au plus, loin des limites de
  ClickHouse. Une table créée avant ce changement, par mois (`toYYYYMM`), garde ses partitions :
  le contrôle de taille ne touche pas ce qui n'est pas un jour.
- **Plafond de taille.** `clickhouse_max_mb` (1 024 Mio par défaut ; 0 : pas de plafond) borne
  la place prise par la table, en plus de la durée de vie : les plus vieux jours partent d'abord
  (§ 3). Le jour en cours n'est jamais supprimé : si lui seul dépasse le plafond, une ligne
  WARNING le dit et rien n'est supprimé.
- `lat` et `lon` (totaux de rovers par case) restent en texte, tels qu'écrits par le caster.
- Un champ absent d'un événement donne `NULL` (ou une liste vide).

## 5. Métriques et journal

Séries ajoutées à la page des métriques ([`../contrats/metrics.md`](../contrats/metrics.md)) :

| Série | Type | Sens |
|---|---|---|
| `caster_clickhouse_enabled` | gauge | 1 si l'écriture vers ClickHouse est allumée et prête |
| `caster_clickhouse_up` | gauge | 1 si la dernière requête a réussi |
| `caster_clickhouse_queue_events` | gauge | événements en attente (lot en cours compris) |
| `caster_clickhouse_inserted_total` | counter | événements acceptés par ClickHouse |
| `caster_clickhouse_dropped_total` | counter | événements jetés : file pleine (les plus anciens), lot refusé (`400`, `413`), essais épuisés, mémoire |
| `caster_clickhouse_failures_total` | counter | requêtes en échec (pas de réponse, délai, réponse autre que 2xx) |
| `caster_clickhouse_abandoned_total` | counter | dont : événements de lots jetés après `clickhouse_max_attempts` essais |
| `caster_clickhouse_partitions_dropped_total` | counter | partitions (jours) supprimées par le contrôle de taille |

Lignes du journal général (jamais l'adresse complète, jamais le mot de passe) :

| Niveau | Ligne | Quand |
|---|---|---|
| INFO | `ClickHouse: writing events to table <base>.<table>` | démarrage |
| NOTICE | `ClickHouse: clickhouse_ttl_days is 0, rows are never deleted by age` ou `ClickHouse: clickhouse_ttl_days is <j>, over the 182 days (6 months) rule` | démarrage et rechargement, durée hors de la règle des 6 mois |
| INFO | `ClickHouse: reloaded clickhouse_ttl_days <j>, clickhouse_max_mb <m>` | rechargement qui change l'une des deux |
| INFO | `ClickHouse: table TTL set to <j> day(s)` ou `ClickHouse: table TTL removed, rows are no longer deleted by age` | durée de vie de la table corrigée (§ 4) |
| WARNING | `ClickHouse: TTL check failed (no response)`, `… (HTTP <code>: <extrait>)` ou `… (unreadable answer)`, ou `ClickHouse: ALTER TABLE TTL failed (…)`, suivis de `, next check in an hour` | lecture ou correction de la durée de vie en échec |
| ERR | `ClickHouse: password file refused (<raison>), ClickHouse disabled` | fichier absent, illisible ou trop gros (`fichier absent, illisible ou trop gros`), vide, plusieurs lignes, caractère interdit ; la raison ne recopie ni le chemin ni rien du fichier |
| ERR | `ClickHouse: can't start (<raison>), ClickHouse disabled` | mémoire, résolution de noms impossible à préparer, aléa indisponible |
| WARNING | `ClickHouse: INSERT failed (no response), retrying with backoff` ou `… (HTTP <code>: <extrait>) …` | **premier** échec d'une suite (pas une ligne par essai) ; extrait : 160 octets au plus de la réponse, octets hors `0x20`-`0x7E` écrits `?` |
| WARNING | `ClickHouse: CREATE TABLE refused (HTTP <code>: <extrait>), inserting anyway` | création refusée |
| WARNING | `ClickHouse: batch of <n> event(s) rejected (HTTP <code>: <extrait>), dropped` | lot refusé |
| WARNING | `ClickHouse: batch of <n> event(s) dropped after <k> failed attempt(s)` | essais épuisés (`clickhouse_max_attempts`) |
| INFO | `ClickHouse: table uses <t> MiB, over the <p> MiB cap: dropping <n> oldest day partition(s), <premier> to <dernier>` | contrôle de taille qui supprime (une ligne par contrôle) |
| WARNING | `ClickHouse: table uses <t> MiB, over the <p> MiB cap, but no older day partition is left` | plafond dépassé par le jour en cours seul |
| WARNING | `ClickHouse: size check failed (no response)`, `… (HTTP <code>: <extrait>)` ou `… (unreadable answer)`, suivi de `, next check in an hour` | lecture de `system.parts` en échec |
| WARNING | `ClickHouse: DROP PARTITION <id> failed (HTTP <code>: <extrait>), next check in an hour` | suppression refusée (droits) ; le contrôle s'arrête là |
| WARNING | `ClickHouse: <n> event(s) dropped so far (queue of <max> full, oldest dropped)` | au plus une fois par minute, tant que des événements sont jetés |
| NOTICE | `ClickHouse: reachable again after <n> failed attempt(s)` | première réussite après des échecs |

Une erreur de ClickHouse **n'arrête jamais** le service NTRIP (note § 1, règle 4) : fichier du
mot de passe refusé ou client impossible à créer, ClickHouse est éteint (ERR) et le reste du
caster, prise des événements comprise, continue.

## 6. Sécurité

- **Mot de passe.** Lu au démarrage dans `clickhouse_password_file` (une ligne, 1 à 256
  octets ASCII visibles, `\n` ou `\r\n` final admis, rien après), envoyé dans l'en-tête
  `X-ClickHouse-Key`, jamais dans l'adresse, jamais au journal ni dans le résumé de `--check`
  (qui dit « lu dans un fichier »). La clé est **secrète**, chemin compris : ni le contenu ni le
  chemin n'apparaissent au journal (fichier absent : « fichier absent, illisible ou trop gros »),
  aux événements (aucun champ de configuration n'y entre) ni aux métriques (séries de nombres
  seulement). Le schéma des réglages à venir la marquera `secret`. Le tampon de lecture et la copie du caster sont effacés
  (`OPENSSL_cleanse`) ; la copie que libevent garde dans les en-têtes d'une requête est effacée
  à sa réponse, avant son annulation (délai total) et à l'arrêt. **Limites** : libevent recopie
  aussi l'en-tête dans ses tampons d'envoi, qu'il libère sans les effacer ; et quand
  `evhttp_make_request` échoue, libevent 2.1 libère lui-même la requête (`event2/http.h` : « On
  failure, the request object is no longer valid as it has been freed ») : le caster ne peut ni
  la libérer (double libération) ni l'effacer. Des octets du mot de passe peuvent donc rester un
  temps dans la mémoire libérée du processus. Fichier conseillé : à l'utilisateur du caster, droits 0600, hors de Git.
- **HTTP en clair seulement.** `https` est refusé à la lecture de la configuration : pour un
  ClickHouse sur une autre machine, passer par un réseau privé ou un tunnel (WireGuard, stunnel),
  ou attendre TLS (décision du § 8). Le mot de passe passe en clair sur ce lien.
- **Réponses du serveur** : seuls le code HTTP et un extrait borné et nettoyé sont lus ; corps
  de réponse au plus 64 Kio, en-têtes au plus 16 Kio (au-delà : échec).
- **Ce qui est écrit** : seulement les événements du contrat, déjà sans adresse IP ni nom de
  compte en clair (empreintes HMAC), sans mot de passe ni position de rover. Le numéro de
  `connexion` relie un événement aux journaux de la machine (contrat § 3).

## 7. Preuves

- `tests/test_clickhouse.c` : adresse (formes admises et refusées, bornes), noms, fichier du mot
  de passe, échappement JSON (guillemet, barre, contrôle, octets hauts, place juste), encodage
  d'adresse, ligne JSONEachRow (une seule ligne, `brut` identique), file (la plus ancienne jetée
  et comptée, ordre gardé dans l'anneau), lots (taille en événements et en octets), texte du
  `CREATE TABLE` (une colonne par champ du contrat, durée de vie, partitions par jour, fenêtre de
  déduplication), jeton d'un lot (premier et dernier `seq`, champs lus hors de `brut`, refus),
  choix des partitions à supprimer (plus anciennes d'abord, jamais aujourd'hui ni la plus récente
  ni ce qui n'est pas un jour, réponses mal formées refusées), textes du `SELECT` et du `DROP` ;
  durée de vie : `CREATE TABLE` sans ligne `TTL` pour 0, bornes 0 et 36 500, texte exact du
  `SELECT` de `system.tables`, décision (garder, modifier, retirer) pour chaque forme de réponse,
  réponses mal formées refusées, textes du `MODIFY TTL` et du `REMOVE TTL`.
- `tests/test_config.c` : bornes de `clickhouse_ttl_days` (0 et 36 500 admis, -1 et 36 501
  refusés) et de `clickhouse_max_mb` (1 048 576 admis, 1 048 577 refusé).
- `tests/service.py`, instance « clickhouse » (faux ClickHouse en Python sur 127.0.0.1) :
  `CREATE TABLE` en premier avec sa durée de vie ; contrôle de taille au démarrage (plafond de
  1 Mio, 3,5 Mo dont 2 Mo aujourd'hui : `SELECT` exact, `DROP PARTITION` des trois jours anciens
  dans l'ordre, jamais aujourd'hui, ligne INFO, métrique) ; identifiants en en-têtes ; jeton de
  chaque lot (`instance-premier-dernier`, un par lot) ; lot parti au délai
  (2 événements) et lots de 5 au plus (12 événements) ; contenu (`brut` identique aux champs,
  `seq` sans trou, ni adresse ni mot de passe en clair) ; serveur lent (délai dépassé), puis
  réponses 503 : même lot réessayé **sous le même jeton** que l'essai lent, essais espacés, une
  seule ligne de journal, service NTRIP servi sans délai ; le faux serveur garde **toutes** les
  requêtes et déduplique par jeton comme ClickHouse : le lot lent (écrit par le serveur après le
  délai du caster) n'est compté qu'une fois ; serveur arrêté et file pleine : 23 jetés comptés, les plus anciens ; reprise :
  tout ce qui attendait inséré une fois, dans l'ordre, et `inserted + dropped` = événements
  construits ; métriques à chaque étape ; mot de passe absent des journaux. Instance
  « clickhouse-essais » (`clickhouse_max_attempts: 2`, sans plafond) : pas de `SELECT` ;
  réponse au goutte-à-goutte (un octet toutes les 0,5 s, 7 s en tout) coupée au délai total de
  2 s, lot repris sous le même jeton et écrit une fois ; réponse de 100 Kio (trop longue) deux
  fois, même jeton, puis lot de 3 abandonné, compté (`abandoned`, `dropped`) et dit au journal ;
  la suite écrite. Dans l'instance « clickhouse », la durée de vie relue après le `CREATE
  TABLE` (déjà 182 : aucun `ALTER`), puis rechargement à 30 jours et 2 Mio : `MODIFY TTL` de 30
  jours, contrôle de taille aussitôt (sous le plafond : rien de jeté), puis à 0 : `REMOVE TTL`,
  NOTICE, plafond inchangé sans nouveau contrôle, aucun « restart the caster », `INSERT` qui
  continuent ; mot de passe et chemin absents de la page des métriques (le faux serveur tient
  la durée de vie et les partitions comme ClickHouse). Courses (relecture de la PR 63, rouges
  avant le correctif, vertes après) : `SELECT` de `system.parts` en vol (réponse retardée de
  1,5 s) et plafond passé à 0 : aucun `DROP` ; premier `DROP` en vol et plafond changé (4 Mio) :
  les deux autres `DROP` décidés sont abandonnés, le nouveau contrôle n'en demande pas ; `DROP`
  en vol puis refusé (500) après un changement de plafond : le WARNING nomme la partition
  réellement envoyée (avant le correctif : identifiant vide, lu dans une case périmée). Instance
  « clickhouse-mdp » : fichier du mot de passe refusé, ClickHouse éteint, service servi, rien
  envoyé, contenu du fichier absent du journal. Instance « clickhouse-mdp-absent » : fichier
  absent, chemin absent du journal.
- `fuzz/fuzz_clickhouse.c` : extrait des réponses du serveur, adresse, fichier du mot de passe,
  ligne JSONEachRow relue, suites d'ajouts et de lots, réponse de `system.parts` (choix sûrs),
  jeton d'un lot, réponse de `system.tables` (une durée voulue n'est jamais retirée).
- **Pas encore fait** : essai contre un vrai serveur ClickHouse (le `CREATE TABLE`, la lecture
  de `JSONEachRow`, la forme normalisée de `create_table_query` et les `ALTER … TTL` sont écrits
  d'après la documentation publique de ClickHouse ; si la forme lue différait, le caster
  renverrait un `MODIFY TTL` à chaque démarrage, avec la mutation de toutes les parties qu'il
  lance : charge disque à chaque démarrage, § 4) ; banc de charge
  avec ClickHouse allumé (étape 10, note § 1 règle 8).

## 8. Inconnu ou à décider

- **Fil à part ou boucle du service.** La note (§ 5) prévoit l'écriture « sur un fil à part ».
  Elle se fait ici dans la boucle du service, par le client HTTP non bloquant de libevent : même
  garantie (aucune attente, aucune écriture lente ne retarde un flux), sans verrou ni seconde
  boucle. Le coût dans la boucle est la copie des événements et la mise en forme d'un lot (au
  plus `clickhouse_batch_max` lignes par tour). À confirmer par le propriétaire, et à mesurer au
  banc de charge (étape 10).
- **Durée de vie** : tranchée (décision du propriétaire du 04/12/2026 : « 6 mois pour tous,
  avec expulsion auto si le poids est trop important, à paramétrer dans le back-office »).
  182 jours par défaut, `clickhouse_ttl_days` (0 à 36 500) ; plafond `clickhouse_max_mb`
  (1 024 Mio par défaut) ; les deux changés au rechargement, sans redémarrage.
- **TLS** vers ClickHouse (`https`, avec `libevent_openssl` et vérification du certificat) :
  pas fait ; à décider si ClickHouse peut être sur une autre machine que le caster.
- Publication en clair des comptes et adresses : non décidée (note § 7.2) ; rien n'est prévu ici
  pour la permettre.
