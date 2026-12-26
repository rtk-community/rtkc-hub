# Contrat : clés de `caster.yaml`

État : étape 2 (contrats), 27/11/2026 ; défauts et obligations mesurés sur l'ancien caster dans
[`defauts.md`](defauts.md). Chargement : `src/config/config.c` (`struct caster_config`,
un champ par clé, même nom). Essais : `tests/test_config.c` sur tous les fichiers réels connus
(`tests/donnees/`). Syntaxe admise : [`yaml.md`](yaml.md).

## Règles générales

- **Clé inconnue : avertissement, pas erreur.** Le caster écrit
  `FICHIER: avertissement : ligne N : clé inconnue « section.clé », ignorée` et continue. Raison :
  un fichier écrit pour une autre version (ou pour l'ancien caster avec une clé que nous ne connaissons
  pas encore) ne doit pas empêcher le démarrage ; l'avertissement la rend visible. Au plus 64
  avertissements sont gardés. (L'ancien caster, lui, refuse une clé inconnue : écart voulu,
  `defauts.md` § 3.)
- **Toute autre faute est une erreur** avec la ligne : type faux, valeur hors bornes, clé
  obligatoire absente ou liste obligatoire vide, élément en double. Le caster refuse alors la
  configuration (code 1). Les messages nomment la clé (`« listen.port » : nombre entier
  attendu`) mais **ne recopient jamais la valeur** lue (voir `yaml.md` § 3), pas même un nombre
  hors bornes (`« listen.port » : valeur hors des bornes (1 à 65535)` ; jusqu'au 02/12/2026,
  quatre messages recopiaient le nombre lu).
- **Guillemets** : ils ne changent pas le type (`port: "2101"` vaut `port: 2101`).
- **`clé:` sans valeur** vaut clé absente ; pour une liste, liste vide.
- **Booléens** : `true`/`false`, `yes`/`no`, `on`/`off`, casse indifférente (l'ancien caster les
  accepte). Toute autre valeur est refusée : l'ancien caster lit `n`, `nope`, `2`, `~` ou une valeur vide
  comme **vrai** (écart voulu, `defauts.md` § 3).
- **Entiers** : décimaux, signe facultatif, 64 bits au plus (au-delà : « nombre hors limites ») ;
  pas de `0x`, `0o`, `_`.
- **Réels** : décimaux (`500`, `500.0`, `1e3`) ; `inf`, `nan` et l'hexadécimal sont refusés ; un
  nombre qui déborde ou soupasse (`1e400`, `1e-310`) donne « nombre hors limites ».
- **Niveaux de journal** : `EMERG ALERT CRIT ERR WARNING NOTICE INFO DEBUG EDEBUG`, casse
  indifférente. D'après l'exemple amont, `DEBUG` et `EDEBUG` font apparaître des mots de passe
  dans les journaux de l'ancien caster : ce caster ne reprendra pas ce défaut (objectif 4).
- **Sens** : tiré des commentaires de l'exemple amont (exemple de configuration de l'ancien caster),
  de nos fichiers (`deploy/caster/*.yaml`, banc, scripts) et de nos documents. Rien n'est tiré du
  code de l'ancien caster.
- **Défauts** : **mesurés** sur l'ancien caster à l'étape 2 (`defauts.md` § 1, marque **mes**). Ce qui
  n'a pas pu l'être reste **provisoire** (valeur des fichiers d'exemple) ou **non fixé** (`-1` en
  interne, à décider quand le module qui s'en sert sera écrit). Une valeur `0` vaut « clé
  absente » chez l'ancien caster pour `source_read_timeout` et `hysteresis_m` (mesuré) : le module qui
  s'en sert appliquera la même règle.
- **Obligatoire ici** : obligation décidée par ce caster ; `defauts.md` § 2 compare avec les
  obligations de l'ancien caster.

Légende de la colonne « Source » : **mes** = mesuré sur l'ancien caster (`defauts.md`) ; **ex** =
commentaire de l'exemple amont ; **dep** =
`deploy/caster/caster.yaml` et ses commentaires ; **banc** = configuration du banc ; **charge** =
`docs/validation/charge-caster.md` ; **mod** = `docs/caster-modifications.md` ; **?** = sens
supposé, non confirmé par un document.

## Racine

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `listen` | liste de [`listen`](#listen) | — (au moins un élément exigé, obligatoire ici) | adresses et ports d'écoute | ex, dep |
| `proxy` | liste de [`proxy`](#proxy) | vide | caster amont dont on importe la sourcetable et les flux | ex, dep |
| `vbs` | liste de [`vbs`](#vbs) | vide | aiguillage vers le service VBS (base virtuelle) | ex, dep, mod |
| `syslog` | liste de [`syslog`](#syslog) | vide | journal vers syslog | ex |
| `graylog` | liste de [`graylog`](#graylog) | vide | journal vers un serveur Graylog (GELF sur HTTP) | ex |
| `rtcm_filter` | liste de [`rtcm_filter`](#rtcm_filter) | vide | filtre et conversion RTCM sur un point de montage (l'ancien caster : 1 filtre, 1 conversion au plus ; ici plusieurs, à `apply` différents) : [`rtcm-filtre.md`](rtcm-filtre.md) | ex, mes |
| `trusted_http_proxy` | liste d'adresses IP ou de préfixes `a.b.c.d/n` (bloc ou en ligne) | vide | mandataires de confiance : seule une connexion venant d'eux peut porter l'adresse du client (en-tête, ligne PROXY). Ici, `::ffff:a.b.c.d[/n]` (n ≥ 96) est lu comme l'IPv4 `a.b.c.d[/n − 96]` ; un préfixe IPv6 plus court ne couvre pas les IPv4 (`auth.md` § 4) : avertissement au chargement pour un tel préfixe qui contient `::ffff:0.0.0.0/96` (`::/0`…) | dep, banc |
| `trusted_http_ip_header` | nom d'en-tête HTTP | aucun : aucun en-tête n'est cru (l'adresse du client reste celle de la connexion ou de la ligne PROXY) | en-tête qui porte l'adresse du client derrière un mandataire de confiance (`X-Forwarded-For`) | banc, mod |
| `host_auth_file` | chemin | aucun fichier (l'ancien caster l'exige) | identifiants pour se connecter aux hôtes distants (mode proxy) : [`auth.md`](auth.md) | ex, mes |
| `blocklist_file` | chemin | aucun fichier | liste de blocage et quotas par préfixe IP : [`auth.md`](auth.md) § 4 | ex, charge, mes |
| `blocklist_drop_on_reload` | booléen | false : comme l'ancien caster (les connexions déjà ouvertes d'une adresse bloquée restent jusqu'à leur fin) | extension : à chaque rechargement (signal, API JSON, API Protobuf, révision du hub), les connexions entrantes déjà ouvertes d'une adresse que la liste de blocage bloque (quota 0) sont coupées : [`auth.md`](auth.md) § 4.2 ; relue au rechargement | — |
| `hub_addresses` | liste d'adresses IP ou de préfixes `a.b.c.d/n` (bloc ou en ligne) | vide : aucune adresse protégée | extension : adresses du hub qui pilote ce caster ; la liste de blocage ne leur est pas appliquée (connexions ouvertes jamais coupées par `blocklist_drop_on_reload`, nouvelles connexions acceptées ; des lignes WARNING le disent) : [`auth.md`](auth.md) § 4.3 ; relue au rechargement | — |
| `raw_mountpoints` | liste de noms de points de montage (bloc ou en ligne), chacun une seule fois | vide : tout flux est découpé en trames RTCM, comme l'ancien caster | extension : bases relayées en **flux brut**, octets tels qu'ils arrivent, sans découpage RTCM (flux qui n'est pas du RTCM 3, par exemple un flux SSR propriétaire) : [`ntrip.md`](ntrip.md) § 7.1. Nom exact, casse comprise. Refusée avec un `rtcm_filter` ou un `wasm_rtcm_filter` sur le même point de montage (ils ne verraient jamais une trame) ; relue au rechargement | — |
| `ppp_rtk_mountpoints` | liste de noms de points de montage (bloc ou en ligne), chacun une seule fois | vide : rien de plus n'est écarté | extension : points de montage **PPP-RTK** (corrections d'état), jamais choisis par NEAR ni par le VBS, quelle que soit leur ligne STR ; servis seulement à qui les demande par leur nom : [`ntrip.md`](ntrip.md) § 2.3. Nom exact, casse comprise. Refusée si un nom est aussi un `vbs_mountpoint` ; relue au rechargement (rovers NEAR et VBS déplacés aussitôt) | — |
| `source_auth_file` | chemin | aucun fichier (l'ancien caster l'exige) | identifiants des sources locales et du compte d'administration : [`auth.md`](auth.md) | ex, mes |
| `sourcetable_file` | chemin | aucun fichier (l'ancien caster l'exige) | lignes STR des sources locales : [`sourcetable.md`](sourcetable.md) | ex, mes |
| `access_log` | chemin | non fixé (l'ancien caster l'exige) | journal des accès ; ouvert au démarrage seulement : un rechargement qui change `log` ou `access_log` ne l'applique pas (journaux gardés) et écrit WARNING `log or access_log path changed: restart the caster to apply it`, à chaque rechargement tant que le chemin diffère de celui du démarrage | ex, mes |
| `log` | chemin | non fixé (l'ancien caster l'exige) | journal général ; ouvert au démarrage seulement : un rechargement qui change `log` ou `access_log` ne l'applique pas (journaux gardés) et écrit WARNING `log or access_log path changed: restart the caster to apply it`, à chaque rechargement tant que le chemin diffère de celui du démarrage | ex, mes |
| `log_level` | niveau | `INFO` (charge : « défaut INFO ») | niveau du journal général | ex, charge |
| `log_retention_days` | entier (jours), 0 à 36 500 | **182** (extension, absente de l'ancien caster) ; 0 : ni rotation ni effacement, comme l'ancien caster | un fichier de journal par jour (`nom.AAAA-MM-JJ`), effacé pour qu'aucune ligne ne dépasse ce nombre de jours (borne : [`journaux.md`](journaux.md) § 6 et § 6.1) ; relue au rechargement ; décision du propriétaire du 04/12/2026 (6 mois), à régler depuis le back-office | — |
| `log_max_mb` | entier (Mio), 0 à 1 048 576 | **1 024** (extension) ; 0 : sans plafond | au-delà, les fichiers datés les plus anciens sont effacés (le journal courant jamais) : [`journaux.md`](journaux.md) § 6 ; sans effet si `log_retention_days` vaut 0 ; relue au rechargement ; à régler depuis le back-office | —
| `hysteresis_m` | réel, 0 à 10 000 000 | 500 (mesuré entre 299 et 802) ; 0 vaut absent | avance minimale (m) d'une autre base avant de changer la base servie à un client NEAR | ex, mes |
| `near_respect_rights` | booléen | false : NEAR choisit parmi toutes les bases candidates, sans regarder le compte | extension : avec `rover_auth_file`, NEAR, ses variantes et le repli du VBS ne choisissent que parmi les bases que le rover pourrait demander par leur nom (celles de son compte et celles ouvertes à tous) : [`ntrip.md`](ntrip.md) § 2.3. Sans effet sans `rover_auth_file` ; relue au rechargement ; `true` dans la configuration livrée par le hub | — |
| `backlog_socket` | entier, 1 à 2³⁰ | 114 688 | taille des tampons d'envoi (SO_SNDBUF) des sockets clients, en octets | ex, mes |
| `backlog_evbuffer` | entier, 1 à 2³⁰ | 16 384 | retard maximal en octets dans le caster au-delà duquel un client est coupé | ex, mes |
| `admin_user` | nom de compte sans `:` | `admin` | clé, dans `source.auth`, de l'entrée du compte d'administration (`/adm`) : l'utilisateur est le 2ᵉ champ de cette entrée, le mot de passe le 3ᵉ ([`auth.md`](auth.md) § 3.3) | ex, dep, mes |
| `ntripsrv_default_read_timeout` | entier (s), 0 à 86 400 | 60 | délai de lecture des connexions servies (requête jamais finie, connexion muette, rover muet) ; ici, aussi le temps laissé en tout à un client pour envoyer sa requête entière (`ntrip.md` § 8) | banc, mes |
| `ntripsrv_default_write_timeout` | entier (s), 0 à 86 400 | non fixé (ici : 60) | délai d'écriture **?** (non mesuré : `backlog_evbuffer` coupe avant) ; ici, temps laissé en tout à une réponse pour partir avant d'être abandonnée (`ntrip.md` § 8) | banc |
| `ntripcli_default_read_timeout`, `ntripcli_default_write_timeout` | entier (s), 0 à 86 400 | 60 **provisoire** (non mesuré ; 0 vaut 60) | délais de lecture et d'écriture (connexion comprise) des connexions sortantes : VBS (étape 6), relais amont (`relay`, jusqu'au début du flux ; ensuite `silence_timeout`), puis nœuds | ex, dep |
| `source_read_timeout` | entier (s), 0 à 86 400 | 60 ; 0 vaut 60 | une source muette ce temps est coupée, ses clients ensuite (indépendant du précédent) | banc, mes |
| `idle_max_delay` | entier (s), 0 à 86 400 | 60 | un client à qui rien n'a été envoyé depuis ce temps est coupé | banc, mes |
| `http_content_length_max` | entier (octets), 0 à 2³⁰ | 4 000 000 | `Content-Length` maximal (au-delà, ou négatif : 413), sur toute requête | banc, mes |
| `http_header_max_size` | entier (octets), 1 à 2²⁰ | 8 192 | longueur maximale d'une ligne d'en-tête (au-delà : 431) ou de la ligne de requête (400) ; le nombre d'en-têtes n'est pas borné chez l'ancien caster | banc, mes |

Vérifications d'ensemble : au moins une écoute ; pas deux écoutes sur la même adresse et le
même port (adresses comparées en binaire : `::` et `0::0` sont la même) ; pas deux `vbs` sur le
même point de montage.

### Extensions de ce caster (absentes de l'ancien caster)

Clés ajoutées à l'étape 4, décrites dans [`../extensions/acces.md`](../extensions/acces.md).
**L'ancien caster ne les connaît pas et refuse de démarrer** avec l'une d'elles (« Unexpected key ») :
un `caster.yaml` qui s'en sert n'est plus lisible par l'ancien caster. Sans elles, ce caster se comporte
comme l'ancien caster (rovers servis sans contrôle), à ceci près que le bannissement est actif par
défaut (il ne change rien tant qu'une adresse ne se trompe pas 5 fois en une minute).

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `rover_auth_file` | chemin | aucun : rovers sans contrôle (comme l'ancien caster) | comptes des rovers : droits par point de montage ou groupe, plafond de sessions |
| `ban_failures` | entier, 0 à 1 000 | 5 ; 0 : bannissement désactivé | authentifications fausses (source ou rover) d'une adresse avant son bannissement |
| `ban_window` | entier (s), 1 à 86 400 | 60 | fenêtre où ces échecs sont comptés |
| `ban_duration` | entier (s), 1 à 86 400, ≤ `ban_max_duration` | 60 | durée du premier bannissement ; doublée à chaque nouveau |
| `ban_max_duration` | entier (s), 1 à 2 592 000 | 3 600 | plafond de la durée d'un bannissement |
| `max_clients` | entier, 0 à 10 000 000 | 0 : limite de descripteurs du processus moins 64 | plafond global de connexions ouvertes ; au-delà, fermées sans un octet |
| `mountpoint_name_min` | entier, 1 à 100, ≤ `mountpoint_name_max` | 3 | longueur minimale d'un nom de base admis par le joker `*` de `source.auth` (lettres `A-Z` et chiffres `0-9` seulement, jeu fixe) : [`auth.md`](auth.md) § 3.1 ; relue au rechargement (incohérente : refusée, la précédente gardée) ; décision du propriétaire du 03/12/2026 |
| `mountpoint_name_max` | entier, 1 à 100 (taille d'un nom de point de montage) | 5 | longueur maximale de ce nom ; même règle |
| `events_socket` | chemin | absente : rien n'est envoyé à `caster-nats` ; les événements restent allumés si `events_gelf` ou `clickhouse_url` est présente | prise Unix des événements (étape 5) : [`evenements.md`](evenements.md) § 1 ; demande `events_key_file` et `events_name`. Les trois sorties (`events_socket`, `events_gelf`, `clickhouse_url`) se combinent ; le module des événements s'allume dès qu'une est présente |
| `events_key_file` | chemin | obligatoire dès que `events_socket`, `events_gelf` ou `clickhouse_url` est présente ; refusée sans aucune des trois | clés des empreintes d'événements, créé s'il manque |
| `events_name` | `[a-z0-9_-]{1,32}` | obligatoire dès que `events_socket`, `events_gelf` ou `clickhouse_url` est présente ; refusé sans aucune des trois | nom du caster dans les événements et les sujets NATS |
| `virtual_api` | booléen | false : éteint (`/adm/api/v1/virtual` répond comme un point de montage inconnu) | état des points de montage virtuels (NEAR, VBS) pour le hub, compte d'administration en `Authorization: Basic` : [`admin-api.md`](admin-api.md) § 6 ; relue au rechargement |
| `admin_header_auth` | booléen | false : comme l'ancien caster (`Authorization` admis sur `/adm/net` seulement) | API JSON : `Authorization: Basic` ou `Bearer <mot de passe du compte>` admis sur `/adm/api/v1/…`, `GET` et `POST` : [`admin-api.md`](admin-api.md) § 1.1 ; relue au rechargement |
| `admin_url_credentials` | booléen | true : comme l'ancien caster (`user=…&password=…` dans l'adresse ou le corps) | `false` : ces identifiants sont refusés (401), même justes : [`admin-api.md`](admin-api.md) § 1.1 ; relue au rechargement |
| `events_totals_period` | entier (s), 3 600 à 86 400 | 3 600 | période des totaux de rovers par case (`rovers.totaux`) : [`evenements.md`](evenements.md) § 4.7 |
| `clickhouse_url` | `http://hôte[:port][/chemin]` (port 8123 par défaut ; ni `https`, ni `@`, ni `?`) | absente : écriture éteinte | écriture des événements dans ClickHouse (étape 7) : [`../extensions/clickhouse.md`](../extensions/clickhouse.md) ; demande `events_key_file` et `events_name` ; clés `clickhouse_*` lues au démarrage seulement, sauf `clickhouse_ttl_days` et `clickhouse_max_mb` (appliquées au rechargement) |
| `clickhouse_database` | `[A-Za-z_][A-Za-z0-9_]{0,63}` | `caster` | base de la table ; demande `clickhouse_url` |
| `clickhouse_table` | même forme | `evenements` | table des événements ; demande `clickhouse_url` |
| `clickhouse_user` | 1 à 64 caractères `A-Z a-z 0-9 _ . @ -` | aucun | utilisateur ClickHouse (en-tête `X-ClickHouse-User`) ; demande `clickhouse_url` |
| `clickhouse_password_file` | chemin | aucun | fichier du mot de passe (**secret** : une ligne ; ni son contenu ni le chemin ne sont recopiés au journal, au résumé de `--check`, aux événements ou aux métriques) ; demande `clickhouse_user` |
| `clickhouse_queue_max` | entier, 10 à 1 000 000 | 20 000 | événements en attente au plus ; au-delà, les plus anciens sont jetés et comptés |
| `clickhouse_batch_max` | entier, 1 à 10 000 | 1 000 | événements par `INSERT` au plus |
| `clickhouse_flush_ms` | entier (ms), 100 à 60 000 | 5 000 | délai au plus avant le départ d'un lot incomplet |
| `clickhouse_timeout` | entier (s), 1 à 120 | 10 | délai total d'une requête vers ClickHouse ; au-delà, elle est annulée et compte pour un essai |
| `clickhouse_max_attempts` | entier, 1 à 1 000 | 10 | essais d'un même lot ; après le dernier en échec, le lot est jeté et compté |
| `clickhouse_ttl_days` | entier (jours), 0 à 36 500 | 182 | durée de vie des lignes : `TTL … DELETE` posé à la création de la table ; 0 : aucun effacement par l'âge. Au démarrage et au rechargement, la table est relue et corrigée (`ALTER TABLE … MODIFY TTL`, ou `REMOVE TTL` pour 0) : pas de redémarrage. Au-delà de 182 ou 0 : ligne NOTICE (RGPD : 6 mois, note des modules § 7.1 ; décision du propriétaire du 04/12/2026 : « 6 mois pour tous, avec expulsion auto si le poids est trop important, à paramétrer dans le back-office ») ; `clickhouse.md` § 4 |
| `clickhouse_max_mb` | entier (Mio), 0 à 1 048 576 | 1 024 | plafond de taille de la table (`system.parts`) : au-delà, les plus vieux jours (partitions journalières) sont supprimés, jamais aujourd'hui ; contrôle au démarrage, toutes les heures, et aussitôt quand la valeur change au rechargement ; 0 : pas de plafond (même décision du propriétaire) |
| `metrics` | booléen | false : page éteinte (`/adm/api/v1/metrics` répond comme un point de montage inconnu) | page des métriques Prometheus (étape 7), compte d'administration en `Authorization: Basic` : [`metrics.md`](metrics.md) ; relue au rechargement |
| `history_csv` | chemin | absente : historique éteint | historique des connexions en CSV, une ligne par session finie (objectif 8, étape 7) : [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 1 ; relue au rechargement |
| `history_retention_days` | entier (jours), 0 à 36 500 | 182 (6 mois) ; 0 : un seul fichier, jamais effacé par l'âge | un fichier par jour (`nom.AAAA-MM-JJ.csv`), effacé pour qu'aucune ligne ne dépasse ce nombre de jours (borne : [`journaux.md`](journaux.md) § 6.1 ; RGPD ; décision du propriétaire du 04/12/2026 : 6 mois, plafond de taille) ; relue au rechargement |
| `history_max_mb` | entier (Mio), 0 à 1 048 576 | 1024 ; 0 : pas de plafond | plafond de taille de l'historique : au-delà, fichiers datés les plus vieux effacés d'abord, jamais le fichier courant, indépendamment de l'horloge (décision du propriétaire du 04/12/2026 : 6 mois, plafond de taille) : [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 1.2 ; relue au rechargement |
| `events_gelf` | `a.b.c.d:port` ou `[IPv6]:port` (adresse littérale) | absente : éteinte | événements envoyés en GELF 1.1 sur UDP (étape 7) ; demande `events_key_file` et `events_name`, rend `events_socket` facultative : [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 2 ; lue au démarrage seulement ; l'adresse d'un client n'y part jamais en clair, par deux verrous indépendants : empreinte à l'émission, et événement jeté si son champ d'adresse n'est pas une empreinte |
| `relay` | liste (256 au plus) de relais : `host`, `port`, `mountpoint`, `local_mountpoint`, `credentials_file`, `ntrip_version`, `gga_latitude`, `gga_longitude`, `gga_altitude`, `gga_period`, `retry_delay_min`, `retry_delay_max`, `silence_timeout` | vide : aucun relais, aucune connexion sortante | relais amont (étape 9) : un point de montage d'un autre caster servi sous un nom local ; identifiants dans un fichier à part (0600), jamais dans `caster.yaml` ; relais vers une écoute de ce caster refusé (boucle) ; relue au rechargement : [`../extensions/relais-amont.md`](../extensions/relais-amont.md) |
| `protobuf_api` | booléen | false : éteinte (`POST /adm/api/pb/v1` suit l'ancien chemin, une source NTRIP 2 refusée) | API d'administration en Protobuf (étape 7) : quarantaine, arrêt d'urgence, révision ; clients de la machine même seulement (écoute en clair ou TLS), compte d'administration par le contrôle de l'API JSON (`Authorization: Basic`, ou `Bearer` avec `admin_header_auth`) : [`admin-protobuf.md`](admin-protobuf.md) ; **lue au démarrage seulement** (changée au rechargement : WARNING, l'ancienne valeur gardée) |
| `protobuf_api_state_file` | chemin | obligatoire avec `protobuf_api` (refusée sans elle) | fichier d'état des quarantaines et arrêts d'urgence, réécrit à chaque opération ; illisible au démarrage : **le caster refuse de démarrer** ([`admin-protobuf.md`](admin-protobuf.md) § 5) ; lue au démarrage seulement |
| `wasm_access_rule_file` | chemin | absente : pas de règle, moteur WebAssembly éteint | module WebAssembly de la règle d'accès des rovers (étape 8) : il peut seulement **ajouter** un refus (403) à ce que le caster accorde : [§ Modules WebAssembly](#modules-webassembly) ; demande `wasm_access_rule_sha256` ; relue au rechargement |
| `wasm_access_rule_sha256` | 64 chiffres hexadécimaux | obligatoire avec `wasm_access_rule_file` (refusée sans lui) | empreinte SHA-256 du fichier : un fichier qui ne l'a pas n'est pas chargé |
| `wasm_access_rule_max_instructions` | entier, 1 000 à 10 000 000 | 1 000 000 | plafond d'instructions de chaque appel de la règle, remis à chaque appel ; provisoire, à confirmer sur Raspberry Pi (étape 10) |
| `wasm_access_rule_max_memory_pages` | entier (pages de 64 Kio), 1 à 256 | 4 (256 Kio) | mémoire de la règle au plus ; provisoire |
| `wasm_rtcm_filter` | liste (256 au plus) : `file`, `sha256`, `apply`, `max_instructions`, `max_memory_pages` | vide : aucun filtre | filtres RTCM en WebAssembly, un par point de montage de base : [§ Modules WebAssembly](#modules-webassembly) ; relue au rechargement |
| `wasm_alert_errors` | entier, 1 à 1 000 000 | 10 | erreurs de modules (règle et filtres ensemble) qui lèvent l'alerte `wasm_erreurs` dans la fenêtre `wasm_alert_window` |
| `wasm_alert_window` | entier (s), 1 à 86 400 | 60 | fenêtre où ces erreurs sont comptées |
| `wasm_disable_after_errors` | entier, 0 à 1 000 000 | 20 | erreurs de suite d'un même module (sans appel réussi entre elles) qui le mettent de côté jusqu'au prochain rechargement : le caster décide seul (règle) ou envoie les trames d'origine (filtre) ; événement `mis_de_cote`, alerte `wasm_mis_de_cote`. 0 : jamais (décision Q8 du propriétaire, 05/12/2026) |

## `listen`

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `ip` | adresse IPv4 ou IPv6 littérale | **obligatoire ici** | adresse d'écoute ; `0.0.0.0` ou `::0` pour toutes | ex |
| `port` | 1 à 65 535 | 2101 (ex : « Default port: 2101 » ; mesuré) | port d'écoute | ex, mes |
| `tls` | booléen | false : écoute en clair | écoute en TLS (étape 9, [§ TLS des écoutes](#tls-des-écoutes)) | ex |
| `tls_full_certificate_chain` | chemin | — (obligatoire si `tls`) | chaîne de certificats (PEM) : certificat du caster d'abord, puis les intermédiaires | ex |
| `tls_private_key` | chemin | — (obligatoire si `tls`) | clé privée (PEM, **sans** phrase de passe) | ex |
| `tls_min_version` | `1.2` ou `1.3` | `1.2` | version de TLS la plus basse admise ; TLS 1.0 et 1.1 ne le sont jamais, par deux verrous indépendants : cette version minimale, et la liste fixe des suites TLS 1.2, dont aucune ne sert en TLS 1.0 ou 1.1 (extension, absente de l'ancien caster) | — |
| `no_adm` | booléen | false | l'API d'administration (`/adm/`) n'est pas servie sur cette écoute | dep, mod (n° 11) |
| `proxy_protocol` | booléen | false | chaque connexion doit commencer par une ligne PROXY v1 (frontal TLS) ; seule une connexion venant d'un `trusted_http_proxy` est admise | dep, mod (n° 13) |
| `queue_size` | 1 à 1 000 000 | 2000 (charge : « défaut 2 000 » ; mesuré) | file d'attente des connexions (`listen()`) | charge, mes |

Un certificat donné sans `tls: true` donne un avertissement (ignoré). `tls: true` avec
`proxy_protocol: true` est refusé (voir ci-dessous).

### TLS des écoutes

Étape 9 (avant : une écoute `tls: true` n'était pas ouverte, une ligne le disait au démarrage).
Sans `tls: true`, rien ne change : l'écoute reste en clair. Une écoute TLS sert tout ce que sert
une écoute en clair, avec les mêmes textes : NTRIP 1 et 2 (sources, rovers, sourcetable) et
l'administration (`/adm/…`, sauf `no_adm: true`). OpenSSL 3 (`libssl`), par les bufferevents
OpenSSL de libevent (`libevent_openssl`) : aucune autre bibliothèque.

- **Fichiers** : chemins relatifs au dossier de `caster.yaml`, comme les autres fichiers. Lus
  comme eux : fichier ordinaire seulement (une FIFO, un dossier : refusés sans attente), 1 Mio au
  plus ; le tampon de la clé est effacé après lecture. Une clé chiffrée est refusée (aucune phrase
  de passe n'est demandée : un service n'a pas de terminal). Une clé lisible par le groupe ou les
  autres (`stat`, droits `& 077`) est **avertie**, pas refusée : `CHEMIN: avertissement : clé
  privée lisible par le groupe ou les autres (droits 644) : chmod 600 conseillé` sur la sortie
  d'erreur (démarrage, `--check`), ligne WARNING `TLS private key of listener ADRESSE port PORT is
  readable by group or others (mode 644)` au journal (démarrage et rechargement).
- **Refus de démarrer** : chaîne absente, vide ou illisible, certificat intermédiaire cassé, clé
  absente ou illisible, clé qui ne va pas avec le certificat. Le caster sort avec le code 1 et le
  message `CHEMIN: erreur : …` (CHEMIN : le fichier fautif ; par exemple `…/privkey.pem: erreur :
  la clé privée ne correspond pas au certificat`), comme pour les autres fichiers ; `--check` fait
  la même vérification. Rien du contenu des fichiers n'est recopié, seule la raison d'OpenSSL
  (`no start line`…).
- **Réglages fixes** : TLS 1.2 au moins (`tls_min_version` : 1.3 au moins), quelle que soit la
  configuration d'OpenSSL du système ; suites TLS 1.2 **fixées** : échange de clé ECDHE seulement,
  chiffrement AEAD seulement (`ECDHE-ECDSA-` et `ECDHE-RSA-` avec `AES128-GCM-SHA256`,
  `AES256-GCM-SHA384`, `CHACHA20-POLY1305`) : un échange de clé RSA, DHE, AES-CBC, 3DES… sont
  refusés (`no shared cipher`) ; suites TLS 1.3 : celles d'OpenSSL par défaut (toutes AEAD) ;
  ordre du serveur ; ni compression ni renégociation demandée par le client ; tampons d'OpenSSL rendus
  entre deux échanges (moins de mémoire par rover inactif). Un client qui coupe TCP sans
  `close_notify` (la plupart des récepteurs) donne une fin lue (`Connection closed (EOF)`), comme
  en clair ; le caster envoie `close_notify` en fermant. Pas de certificat demandé au client.
- **Rechargement** (SIGHUP) : la chaîne et la clé de chaque écoute TLS gardée sont **relues**
  (renouvellement d'un certificat Let's Encrypt, par exemple). Les connexions nouvelles prennent
  le nouveau certificat ; les connexions ouvertes **ne sont pas coupées** et gardent celui de leur
  arrivée. Ligne `Listener ADRESSE:PORT: TLS certificate reloaded`. Fichier illisible au
  rechargement : l'ancien certificat est gardé (ligne ERR `Can't reload TLS certificate of listener
  … (CHEMIN: raison), keeping the previous one`), le rechargement est partiel (événement
  `config.revision`, `rechargement_partiel`, `fichiers_gardes` : `certificat_tls`). Une écoute
  passée de `tls: false` à `tls: true` (ou nouvelle) sans certificat lisible fait **refuser le
  rechargement en entier** : l'ancienne configuration reste, l'écoute reste servie comme avant
  (ligne ERR `Can't reload configuration: TLS listener ADRESSE port PORT: CHEMIN: raison, keeping
  the previous one`, événement `config.revision` `rechargement_refuse`) ; elle n'est jamais servie
  en clair sous une configuration qui la dit TLS. (Si le certificat disparaît entre cette
  vérification et l'ouverture, l'écoute est fermée, jamais laissée en clair.) passée de `true` à `false`, elle sert en clair les connexions nouvelles.
  `tls_min_version` est relue de même.
- **Poignée de main ratée** (client en clair sur l'écoute TLS, TLS 1.1 ou moins, aucune suite
  commune, délai écoulé avant la fin de la poignée de main) : ligne INFO
  `ADRESSE:PORT ID TLS handshake failed: raison` (raison d'OpenSSL : `http request`,
  `unsupported protocol`, `timeout`…), alerte `tls_poignee` (une par seconde au plus, `nombre`
  cumulé : [`evenements.md`](evenements.md) § 4.6), chaque cas compté dans
  `caster_alerts_total{reason="tls_poignee"}` ([`metrics.md`](metrics.md) § 4.4), puis fermeture
  sans réponse. Une connexion fermée sans un octet, ou au milieu de la poignée de main sans faute
  de protocole (sonde TCP d'un équilibreur, RST TCP), n'en est pas une : `Connection closed
  (EOF)` ou `Connection reset during TLS handshake`, ni alerte ni compte.
- **Délais de la poignée de main** : le délai de lecture (`ntripsrv_default_read_timeout`) court
  entre deux octets, et le **délai total** de la requête (même valeur, comptée dès l'acceptation,
  comme en clair) court aussi pendant la poignée de main : un client au goutte-à-goutte (un octet toutes les 2 s) est fermé à ce
  délai total (`TLS handshake failed: timeout`, compté). Poignée de main finie, le délai de la
  requête continue avec le temps qui reste, comme en clair.
- **Renégociation** : jamais menée (alerte `no_renegotiation` au client, `SSL_OP_NO_RENEGOTIATION`).
- **Écarts et limites** : `tls_min_version` est un ajout (l'ancien caster ne la connaît pas). `tls` avec
  `proxy_protocol` est **refusé** au chargement : la ligne PROXY d'un frontal qui ne déchiffre
  pas (PROXY puis TLS) n'est pas encore lue ; un frontal qui termine TLS (nginx du hub) parle à
  une écoute sans TLS, comme aujourd'hui. Pas de SNI (un certificat par écoute), pas d'OCSP, pas
  de certificat client.
- **kTLS** (chiffrement par le noyau, `SSL_OP_ENABLE_KTLS` d'OpenSSL 3) : **pas activé**. Question
  laissée à l'étape 10 (`outils-retenus.md`, « à évaluer ») : le gain de processeur, surtout sur
  Raspberry Pi 4 sans AES matériel, n'est pas mesuré, et il reste à savoir si les bufferevents
  OpenSSL de libevent 2.1 (qui lisent et écrivent par `SSL_read`/`SSL_write` sur la prise) en
  profitent : il faut un OpenSSL construit avec kTLS, le module `tls` du noyau et une suite admise
  (AES-GCM, ChaCha20-Poly1305 selon le noyau).

Essais : `tests/test_tls.c` (contexte, refus, version, suites TLS 1.2 admises et refusées,
renégociation refusée, droits de la clé, clés faites à la volée), instance « tls »
de `tests/service.py` (NTRIP 1 et 2, administration, client en clair, TLS 1.1, goutte-à-goutte, RST,
rechargement, rechargement refusé, clé lisible par d'autres, refus de démarrer ; certificats auto-signés faits par `openssl` dans le dossier temporaire de
l'essai, jamais dans Git), instance « tls » de `tests/evenements.py` (alerte).

## `proxy`

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `host` | nom d'hôte ou IP | obligatoire | caster amont | ex, dep |
| `port` | 1 à 65 535 | **obligatoire** (comme l'ancien caster) | port de l'amont | ex, dep, mes |
| `table_refresh_delay` | entier (s), 1 à 604 800 | **obligatoire** (comme l'ancien caster) | période de relecture de la sourcetable amont (5 s mesurées : relectures à 0, 5, 10 s) | ex, dep, mes |
| `filter_file` | chemin | aucun | `sourcetable-filter.json` : post-traitement de la sourcetable importée, identifiants pour les points de montage de l'amont ([`sourcetable.md`](sourcetable.md) § 4) | ex, mes |

## `vbs`

D'après l'exemple amont (bloc ajouté par nos modifications) : un client du point de montage
`vbs_mountpoint` qui envoie une GGA est servi par la base vivante la plus proche quand elle est à
moins de `vbs_min_km` ou à plus de `vbs_max_km` ; entre les deux, le caster ouvre une connexion
vers le caster VBS (`GET /<lat>/<lon>/<alt>`) et y relaie la GGA ; un 404 ramène au NEAR
classique. L'adresse de `host` est exemptée du quota par IP.

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `host` | nom d'hôte ou IP | obligatoire | caster VBS | ex, dep |
| `port` | 1 à 65 535 | 2101 (mesuré) | port du caster VBS | ex, dep, mes |
| `vbs_min_km` | réel, 0 à 20 040 | **obligatoire ici** (l'ancien caster l'admet absent, sans fenêtre visible, `defauts.md`) | en deçà, base la plus proche | ex |
| `vbs_max_km` | réel, 0 à 20 040, ≥ `vbs_min_km` | **obligatoire ici** (idem) | au-delà, base la plus proche | ex |
| `hysteresis_m` | réel, 0 à 10 000 000 | 500 **provisoire** | hystérésis (m) propre au VBS **?** ; ici : un rover servi par le VBS ne le quitte qu'au-delà de la fenêtre élargie de cette valeur de chaque côté (`ntrip.md` § 6.1) | ex |
| `vbs_mountpoint` | point de montage (lettres, chiffres, `_ - .`, 100 au plus : règle du hub) | **obligatoire ici** | point de montage virtuel aiguillé | ex, dep |
| `retry_delay` | entier (s), 30 à 3 600 | 60 (décision du propriétaire du 10/12/2026 ; avant : 5 min fixes) | extension : après la perte du VBS, temps passé sur la base la plus proche avant un nouvel essai du VBS, fait à la première GGA valide qui suit, même pour un rover immobile ([`ntrip.md`](ntrip.md) § 6.1) ; relue au rechargement | — |

Plusieurs éléments sont admis (la répétition VRS en utilise deux : `VBS` et `VBST`).

## `syslog`

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `facility` | `kern user mail daemon auth syslog lpr news uucp cron authpriv ftp local0`…`local7` | **obligatoire ici** | facilité syslog | ex |
| `log_level` | niveau | INFO **provisoire** | niveau envoyé à syslog | ex |

## `graylog`

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `host` | nom d'hôte ou IP | obligatoire | serveur Graylog | ex |
| `port` | 1 à 65 535 | **obligatoire ici** | port | ex |
| `uri` | texte | non fixé (l'ancien caster l'exige) | chemin de l'entrée GELF HTTP (`/gelf`) | ex, mes |
| `tls` | booléen | false | HTTPS | ex |
| `log_level` | niveau | INFO **provisoire** | niveau envoyé | ex |
| `retry_delay` | entier (s), 0 à 86 400 | non fixé | attente avant reconnexion après une perte de connexion | ex |
| `queue_max_size` | entier (octets ?), 0 à 2³⁰ | non fixé | taille maximale de la file en mémoire ; au-delà, vidage dans le fichier `drainfile` (unité **?**) | ex |
| `drainfile` | chemin, avec motifs `strftime` | non fixé | modèle du nom du fichier de vidage | ex |
| `bulk_max_size` | entier (octets), 0 à 2³⁰ | non fixé | taille maximale d'un envoi groupé ; 0 désactive l'envoi groupé | ex |
| `authorization` | texte (**secret**) | non fixé (l'ancien caster l'exige) | valeur de l'en-tête `Authorization:` ; effacée de la mémoire à la libération, jamais affichée (le résumé dit seulement « défini ») | ex |

## `rtcm_filter`

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `apply` | point de montage | obligatoire | point de montage **demandé** par les rovers filtrés : virtuel (`NEAR4`, base choisie par GGA comme NEAR) ou nommé ; deux éléments sur le même : erreur | ex, mes |
| `pass` | types RTCM (1 à 4 095) : `1005,1006` ou séquence `[1005, 1006]` | vide (l'ancien caster l'exige) | types transmis tels quels (CRC faux compris) ; tout type absent de `pass` et de `convert` est jeté | ex, mes |
| `convert` | liste de `convert` | vide | conversions ; un type de `pass` n'est pas converti ; plusieurs `convert` : le premier qui cite le type (l'ancien caster : un seul) | ex, mes |

`convert` :

| Clé | Type | Défaut | Sens | Source |
|---|---|---|---|---|
| `types` | types RTCM, comme `pass` | obligatoire, non vide | types à convertir | ex |
| `conversion` | `msm7_3` ou `msm7_4` | obligatoire | MSM7 (1077, 1087, 1097, 1107, 1117, 1127) vers MSM4 ; `msm7_3` donne aussi un MSM4 chez l'ancien caster, repris tel quel ([`rtcm-filtre.md`](rtcm-filtre.md) § 3.4) | ex, mes |

La forme en séquence (`[1005, 1006]`) est un ajout : l'exemple n'écrit que la forme à virgules.
Appliqué aux rovers depuis le 02/12/2026 (NEAR4) : [`rtcm-filtre.md`](rtcm-filtre.md).

## Modules WebAssembly

Étape 8 : [`../extensions/modules-externes.md`](../extensions/modules-externes.md) § 4, moteur
[`../extensions/wasm-moteur.md`](../extensions/wasm-moteur.md). **Rien n'est allumé par défaut** :
sans `wasm_access_rule_file` ni `wasm_rtcm_filter`, le moteur n'est pas démarré et le caster se
comporte exactement comme avant. L'ancien caster ne connaît aucune de ces clés.

```yaml
wasm_access_rule_file: /etc/caster/regle.wasm
wasm_access_rule_sha256: 0f3a…(64 chiffres hexadécimaux)
wasm_rtcm_filter:
  - file: /etc/caster/filtre.wasm
    sha256: 9c1e…
    apply: BASE1
```

`wasm_rtcm_filter` (un élément par point de montage de base ; deux sur le même : erreur) :

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `file` | chemin | obligatoire | module WebAssembly du filtre |
| `sha256` | 64 chiffres hexadécimaux | obligatoire | empreinte du fichier |
| `apply` | point de montage | obligatoire | base (source) dont les trames passent par ce filtre avant d'aller aux rovers |
| `max_instructions` | entier, 1 000 à 10 000 000 | 1 000 000 | plafond d'instructions par trame |
| `max_memory_pages` | entier (pages de 64 Kio), 1 à 256 | 4 | mémoire du filtre au plus |

Rover NEAR et base filtrée : le rover qui s'abonne reçoit d'abord la dernière trame de position
(1005/1006) de la base, telle que le filtre l'a rendue. Après un rechargement, ou quand le filtre
vient d'être mis de côté, cette trame gardée n'est plus envoyée (elle date d'un autre état du
filtre) : le rover attend la trame de position suivante de la base. Sans filtre sur la base, rien
ne change.

Ce qu'un module doit être, vérifié au chargement (sinon refusé, erreur `module_absent`) :

- un fichier de 1 Mio au plus, à l'empreinte `sha256` donnée ;
- **aucun import** : ni fonction, ni mémoire, ni table, ni globale du caster ; le module ne
  voit rien d'autre que les octets qu'on lui passe ;
- **exports dans une liste fermée** : les deux fonctions du module (ci-dessous) et la mémoire
  `memory`, rien d'autre ; `_initialize`, `__wasm_call_ctors`, `__post_instantiate` ou tout
  autre export est refusé (le moteur les appellerait à l'instanciation, sans plafond
  d'instructions) ;
- pas de fonction de démarrage, une mémoire au plus, non partagée, de 1 page au moins et de
  `max_memory_pages` au plus au départ ; elle ne peut pas grandir au-delà ;
- table de fonctions de 1 024 éléments au plus, 10 000 variables locales par fonction au plus ;
- validé en entier par le lecteur du moteur (WAMR 2.4.6, interprète), dans un réservoir de
  mémoire de 64 Mio pour tout le moteur (un module qui demande plus est refusé).

`memory.fill`, `memory.copy` et `memory.init` comptent 1 instruction par 64 octets (arrondi
au-dessus) dans le plafond d'instructions ([`../extensions/wasm-moteur.md`](../extensions/wasm-moteur.md) § 5).

Échange (un tampon de 2 048 octets dans la mémoire du module, lu et relu dans ses bornes) :

| Module | Exports | Appel | Réponse |
|---|---|---|---|
| règle d'accès | `regle_tampon() -> i32`, `acces(i32 lc, i32 lm, i32 li) -> i32` | le tampon reçoit le compte du rover (vide sans compte), le point de montage demandé, l'adresse IP en texte, à la suite | 1 : rien à redire ; 0 : refus (403) ; autre valeur : erreur |
| filtre RTCM | `filtre_tampon() -> i32`, `filtre(i32 n) -> i32` | le tampon reçoit une trame RTCM 3 entière au CRC juste | 0 : trame retirée ; sinon la longueur de la trame réécrite en place, revérifiée (une trame, longueur, bits réservés nuls, CRC-24Q) ; autre : erreur |

La règle n'est appelée que pour un rover que le caster servirait (compte, droits, bannissement
déjà passés) ; elle ne peut jamais faire servir un rover refusé. Le filtre ne voit que les
trames au CRC juste d'une base qui a des rovers ; les autres passent sans lui.

Une erreur (piège, plafond d'instructions, réponse refusée, entrée trop longue, mémoire du
caster) ne coûte que l'avis du module : **le caster garde sa décision** (règle) ou **envoie la
trame d'origine** (filtre), et le service continue. Chaque erreur donne un événement `wasm.*`
([`evenements.md`](evenements.md)), un compteur `caster_wasm_errors_total`
([`metrics.md`](metrics.md)) et une ligne WARNING (une par seconde au plus) ; `wasm_alert_errors`
erreurs en `wasm_alert_window` secondes lèvent l'alerte `wasm_erreurs`. Après
`wasm_disable_after_errors` erreurs de suite, le module est mis de côté jusqu'au prochain
rechargement (`mis_de_cote`, alerte `wasm_mis_de_cote`, `caster_wasm_modules{state="mis_de_cote"}`).

Rechargement : les modules sont relus ; un module illisible, à l'empreinte fausse ou refusé garde
le précédent (entrée `wasm_regle` ou `wasm_filtre` dans les fichiers gardés). Un module rechargé
repart d'un état neuf ; un rechargement remet en service un module mis de côté.

## Clés connues de l'ancien caster, pas encore lues ici

L'ancien caster accepte ces clés (sondes p4, p14g) ; jeu d'essai fabriqué ici :
`tests/donnees/fabriquees/config-cles-a-venir.yaml` (un avertissement par clé). Ce caster les signale « clé inconnue » jusqu'à leur étape (7 : synchronisation
et fichiers servis).

| Clé | Forme | Sens (supposé d'après les noms et le banc) |
|---|---|---|
| `node` | liste de `{host, port, authorization (secret), tls, retry_delay}` | pairs de synchronisation (`/adm/api/v1/sync`) ; l'ancien caster s'y connecte au démarrage |
| `syncer_auth` | texte (secret) | jeton attendu des pairs sur `/adm/api/v1/sync` |
| `endpoint` | liste ; `port` obligatoire chez l'ancien caster | non établi |
| `webroots` | liste de `{uri, path}` | fichiers servis sous `uri` depuis `path` |

## Schéma des réglages

Décision du propriétaire du 04/12/2026 : « tout doit être paramétrable dans le back-office ». Le
back-office du hub écrit `caster.yaml` puis demande au caster de recharger ; pour afficher et
contrôler **tous** les réglages sans les recopier à la main, il lit le schéma publié par le
caster.

**Où le lire.** `caster --schema` l'écrit sur la sortie standard (code 0 ; 1 si le schéma ne peut
pas être écrit). L'option s'emploie seule : avec une autre option ou un argument, code 2. Copie versionnée, identique octet pour octet :
[`caster-yaml.schema.json`](caster-yaml.schema.json), récrite par `make schema`. Le back-office
lit de préférence celui du binaire installé : il correspond toujours au caster qui tourne.

**Format.** JSON Schema (brouillon 2020-12), qui valide un `caster.yaml` lu comme du JSON,
complété d'annotations `x-…` que tout lecteur de JSON Schema ignore :

| Champ | Où | Sens |
|---|---|---|
| `x-version-format` | racine | version du format de ce fichier (1) ; changée seulement si un champ change de sens ou disparaît |
| `x-groupes` | racine | groupes d'affichage dans l'ordre du back-office : `{id, titre}` (écoutes, accès, NTRIP, base la plus proche et VBS, filtres RTCM, casters amont, journaux, conservation des journaux, administration, événements et NATS) |
| `x-regles` | racine | règles qui lient plusieurs clés : `{cles, regle}` (texte), par exemple `ban_duration` au plus `ban_max_duration`. `cles` liste toutes les clés de premier niveau que le texte nomme (cinq au plus) : le back-office montre la règle sous chacune ; un essai (`tests/test_schema.c`) le vérifie |
| `properties`, `items` | racine, sections | une propriété par clé ; une section (`listen`, `vbs`…) est une liste (`array`) d'objets dont `items.properties` décrit les clés ; une liste de noms (`raw_mountpoints`, `ppp_rtk_mountpoints`) a des `items` texte avec `minLength`, `maxLength` et `pattern`, et `uniqueItems: true` |
| `required`, `minItems` | racine, sections | clés exigées ; `listen` exige au moins un élément |
| `type` | clé | `string`, `integer`, `number`, `boolean` ou `array` ; `["array", "string"]` pour les types RTCM (`pass`, `convert.types`), lus en liste `[1005, 1006]` ou en texte `1005,1006` (`pattern` et `x-forme-texte` décrivent la forme texte) |
| `default` | clé | défaut appliqué quand la clé est absente ; `[]` pour une liste facultative ; absent : pas de défaut (clé exigée, ou absence qui a un sens propre, par exemple `rover_auth_file` absent : rovers sans contrôle) |
| `minimum`, `maximum` | nombre | bornes, comprises |
| `enum`, `x-casse-libre` | texte | valeurs permises (niveaux, facilités, conversions) ; `x-casse-libre: true` : la lecture les accepte dans toute casse (niveaux, facilités ; pas les conversions), le back-office écrit la forme de l'`enum` |
| `minLength`, `maxLength`, `pattern` | texte | contrôles de la lecture (expression régulière étendue POSIX, octet par octet) |
| `x-format` | texte | `adresse-ip` (IPv4 ou IPv6 littérale), `adresse-ip-ou-prefixe` (élément de `trusted_http_proxy` ou de `hub_addresses`) |
| `description` | clé | aide courte en français simple |
| `x-groupe` | clé | identifiant d'un groupe de `x-groupes` |
| `x-onglets` | racine | onglets du back-office, dans l'ordre : `{id, titre, description, sous_onglets}` ; `sous_onglets` est une liste `{id, titre, description}`, dans l'ordre. `description` est la phrase qui dit à quoi sert l'onglet ou le sous-onglet (`conception-secours.md` § 9.1). Onglets : réseau, accès, bases et flux, journaux, administration, événements |
| `x-onglet`, `x-sous-onglet` | clé | où le back-office range la clé : identifiant d'un onglet de `x-onglets` et d'un de ses sous-onglets. Toujours présents. Une section et ses clés vont dans le même sous-onglet. `x-groupe` reste (ancien classement à un seul niveau) |
| `x-recommande`, `x-raison` | clé | choix recommandé, à marquer « recommandé » dans le back-office : `x-recommande` est la valeur conseillée (du type de la clé, dans ses bornes et ses valeurs permises), `x-raison` la raison en une phrase. Toujours ensemble ; absents quand aucun choix n'est recommandé pour tous les exploitants (une liste n'en a pas, sauf `raw_mountpoints` et `ppp_rtk_mountpoints` : `x-recommande` y est la liste vide `[]` ; pour `ppp_rtk_mountpoints`, la raison dit d'y écrire chaque point de montage PPP-RTK du caster). Le bouton « Prendre les choix recommandés » d'un onglet écrit ces valeurs, **sauf sur une liste de noms déjà remplie** (`raw_mountpoints`, `ppp_rtk_mountpoints`) : le back-office ne doit jamais la remplacer par `[]`, car vider `ppp_rtk_mountpoints` rendrait ses points de montage PPP-RTK de nouveau candidats à NEAR et au VBS, et vider `raw_mountpoints` ferait de nouveau découper leurs flux (règle à tenir par le hub ; le caster, lui, ne peut pas la vérifier). Aujourd'hui : `log_level`, les durées et plafonds de conservation (182 jours, 1 024 Mio), `ban_failures`, `admin_header_auth`, `metrics`, `raw_mountpoints` et `ppp_rtk_mountpoints` (vides) ; pas `blocklist_drop_on_reload` (recommandé pour les casters pilotés par le hub seulement : ligne suivante) |
| `x-recommande-hub`, `x-raison-hub` | clé | même forme et mêmes règles que `x-recommande` et `x-raison`, mais pour les **casters pilotés par le hub** seulement : le back-office du hub les marque « recommandé » et son bouton les écrit ; un lecteur qui les ignore ne voit aucune recommandation (sens de `x-recommande` inchangé, `x-version-format` reste 1). Aujourd'hui : `blocklist_drop_on_reload` à `true` (« allumé, recommandé », décision du propriétaire du 06/12/2026). **À écrire avec `hub_addresses`** (adresses du hub, `auth.md` § 4.3) : le back-office ne marque ce choix « recommandé » que si `hub_addresses` est rempli, ou l'écrit en même temps (règle de `x-regles`) ; sans elle, la connexion du hub peut être coupée |
| `x-application` | clé | `rechargement` : prise en compte au rechargement (SIGHUP), pour les nouvelles connexions s'il y a lieu ; `redemarrage` : au redémarrage seulement (`log`, `access_log`, `events_*`, `listen.queue_size` : une écoute gardée garde sa file) ; `sans_effet` : lue et vérifiée, fonction pas encore servie (`proxy`, `syslog`, `graylog`) |
| `x-unite` | clé | `s`, `ms`, `jours`, `octets`, `Mio`, `m`, `km`, `degrés`, `connexions`, `caractères`, `échecs`, `événements`, `essais` ; absent : sans unité |
| `x-secret` | clé | `valeur` : la valeur est un secret (avec `writeOnly: true`) ; `chemin` : la valeur nomme un fichier de secrets. Le back-office n'affiche jamais une telle valeur en clair |
| `x-non-fixe` | clé | défaut pas encore fixé par ce caster : entiers lus `CONFIG_NON_FIXE` (`ntripsrv_default_write_timeout` : 60 s en service, réglages de `graylog`) et textes « non fixé » de ce contrat (`log`, `access_log`, `graylog.uri`, `graylog.drainfile`, `graylog.authorization`, liste `TEXTES_NON_FIXES` de `schema.c`). `trusted_http_ip_header` n'en est pas : absent, aucun en-tête n'est cru (comportement fixé). Un essai relie ces marques aux « non fixé » de la colonne « Défaut » des tables ci-dessus |

**Ce que le schéma ne remplace pas.** Les règles entre clés (`x-regles`) et les contrôles du
contenu des fichiers nommés (sourcetable, `*.auth`…) restent jugés par le caster : avant de
demander le rechargement, le back-office fait vérifier le fichier candidat par
`caster -c CANDIDAT --check` (code 0 : valide), puis le met en place. Le rechargement garde
l'ancienne configuration si la nouvelle est refusée.

**Un seul point de vérité.** Genre, bornes, obligation et défaut de chaque clé ne sont écrits
qu'une fois, dans les tables de lecture de `src/config/config.c` (`CHAMPS_*`, fonctions
`defauts_*`) : le schéma est **produit** depuis elles (`config_decrire_cle`). Ce que la lecture
ne sait pas (groupe, unité, aide, secret, moment d'application, motif d'un texte contrôlé
ailleurs) est dans une seule table, `REGLAGES` de `src/config/schema.c`. Choix : produire le
schéma depuis le code plutôt que tenir un fichier écrit à la main et le comparer, parce qu'un
défaut ou une borne ne peut alors pas diverger, même pas le temps d'une PR ; la copie versionnée
existe pour qu'une PR montre, dans son diff, ce que le back-office verra changer. `make test`
échoue (`tests/test_schema.c`, `tests/binaire.sh`) si :

- une clé lue par `config.c` n'a pas sa ligne dans `REGLAGES`, ou une ligne de `REGLAGES` ne
  correspond plus à aucune clé ;
- la copie `caster-yaml.schema.json` diffère de `caster --schema` (corriger par `make schema`) ;
- un défaut, une borne, une valeur permise, un motif ou une clé exigée du schéma ne se vérifie
  pas sur la lecture elle-même : chaque défaut écrit tel quel est accepté ; chaque borne est
  acceptée et un cran au-delà est refusé pour la borne ; chaque valeur permise est acceptée et une
  autre refusée ; chaque motif est comparé à la lecture sur chaque caractère imprimable et aux
  longueurs limites ; chaque clé exigée, absente, fait refuser le document ; `x-casse-libre` est
  vérifié sur la valeur en casse inversée ;
- une clé dont le nom contient `password`, `passwd`, `token`, `auth` (donc `authorization`),
  `key` ou `secret` n'est pas marquée `x-secret`, sauf un booléen (`admin_header_auth` dit où
  lire les identifiants, il n'en porte pas) : une future `clickhouse_password` non marquée fait
  échouer `make test` ;
- `x-non-fixe` et la mention « non fixé » de la colonne « Défaut » des tables de ce contrat ne
  disent pas la même chose ;
- une clé n'a pas d'onglet et de sous-onglet connus, un sous-onglet n'a aucune clé, un onglet ou
  un sous-onglet n'a pas de titre ou de phrase ;
- une valeur recommandée n'a pas sa raison (ou l'inverse), n'est pas du type de la clé, sort de
  ses bornes ou de ses valeurs permises, ou n'est pas acceptée par la lecture ;
- deux règles de `x-regles` ont le même texte ou la même liste de clés, ou une règle attachée à
  une clé d'une section nomme une autre clé de cette section sans y être attachée.

Les clés réservées aux essais (préfixe `essai_`, binaires d'essai seulement) ne sont jamais dans
le schéma.

**Toute PR qui ajoute, retire ou change une clé de `caster.yaml` met aussi à jour le schéma** :
une ligne dans `REGLAGES` (`src/config/schema.c`), un groupe dans `GROUPES` s'il en faut un
nouveau (avec son sous-onglet ; `RANGEMENTS` pour ranger une clé ailleurs, `RECOMMANDES` pour un
choix recommandé), une règle dans `REGLES` si la clé dépend d'une autre, puis `make schema` et la copie
versionnée dans le même commit. L'essai l'impose : sans cela, `make test` échoue. Cela vaut pour
les PR ouvertes au 04/12/2026, dont les clés n'étaient pas encore sur `main` :
`history_*`, `events_gelf` (PR 62), `relay` (PR 69), `admin_*` (PR 65), `clickhouse_*`
(PR 63) et TLS (PR 72, `listen.tls_min_version` compris) ont leur ligne depuis le train 2 ;
`relay` est une section décrite comme `listen`.

## Ligne de commande

Étape 2 : `caster -c FICHIER [--check] [--yaml-seul]`, `--help`, `--version` ; depuis le
04/12/2026, `caster --schema` (§ Schéma des réglages). Le caster lit
caster.yaml **puis les fichiers qu'il nomme** (sourcetable, source.auth, host.auth, blocklist,
filtres des proxys ; chemins relatifs au dossier de caster.yaml, comme l'ancien caster) ; `--yaml-seul`
ne lit que caster.yaml. Sortie 0 si tout est valide (résumé sans secret, ou une ligne avec
`--check`), 1 sinon (`FICHIER:LIGNE: erreur : …` ou `FICHIER:LIGNE:COLONNE: erreur : …`, où
FICHIER est le fichier fautif), 2 pour une mauvaise utilisation. Seuls des fichiers ordinaires
sont lus : une FIFO, un dossier ou un périphérique nommé est refusé sans attente. Les avertissements des fichiers
(ligne ignorée…) s'écrivent `FICHIER: avertissement : ligne N : …`. Les options `-d` (démon) et
`-t N` (fils) de l'ancien caster ne sont pas encore reprises.
