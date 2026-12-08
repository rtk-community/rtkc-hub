# Contrat : page des métriques (`GET /adm/api/v1/metrics`)

État : étape 7, premier morceau (02/12/2026). Décision du propriétaire du 01/12/2026
(`docs/outils-retenus.md`) : la page est écrite ici, au format texte de Prometheus, lue par
VictoriaMetrics et montrée par Grafana. Ce document donne **la liste exacte** des séries ; le code
(`src/admin/metriques.c`, `src/ntrip/admin.c`) et les essais (`tests/test_metriques.c`,
`tests/metriques.py`) la suivent. Ce que sert l'ancien caster : [`admin-api.md`](admin-api.md) § 4.

## 1. Allumage, adresse et accès

- **Éteinte par défaut** (règle du propriétaire : une fonction nouvelle est éteinte par défaut).
  Elle s'allume par la clé `metrics: true` de `caster.yaml` (booléen, défaut `false`), relue au
  rechargement (SIGHUP) : l'effet est immédiat.
- Clé absente ou `false` : **rien ne change** ; `GET /adm/api/v1/metrics` reçoit la même réponse
  qu'avant cette PR (`404 Not Found` en HTTP et en NTRIP 2 ; la sourcetable pour un client qui se
  dit NTRIP 1, comme pour tout point de montage inconnu).
- Allumée : servie sur **toute écoute sans `no_adm: true`**, comme l'API d'administration de
  l'ancien caster (`admin-api.md` § 1) ; sur une écoute `no_adm`, `404 Not Found`. Le caster n'a pas
  encore de port d'administration à part (objectif 4 de `docs/conception.md`) : quand il en
  aura un, la page y passera avec le reste de l'API.
- Méthode `GET` seulement ; les paramètres de l'adresse sont ignorés.
- **Accès : le compte d'administration**, le même que l'API (`auth.md` § 3.3 : l'entrée de
  `source.auth` dont la clé est `admin_user`, utilisateur = 2ᵉ champ), mais **par l'en-tête
  `Authorization: Basic` seulement** (ou `Bearer <mot de passe du compte>` avec
  `admin_header_auth: true` : un seul contrôle pour toutes les pages d'administration, celui de
  l'API JSON, `admin-api.md` § 1.1). Le mot de passe dans l'adresse
  (`?user=admin&password=…`, forme de l'ancien caster) n'est **pas** accepté : c'est le défaut que
  l'objectif 4 corrige, et la page n'a pas d'anciens clients à garder (le hub ne la lit pas,
  `admin-api.md` § 3 ; VictoriaMetrics et Prometheus savent envoyer `basic_auth`). Écart voulu
  avec l'ancien caster, à décider par le propriétaire (§ 6).

| Cas | Réponse |
|---|---|
| sans `Authorization` | `401 Unauthorized` + `WWW-Authenticate: Basic realm="/adm"` |
| `Authorization` illisible (pas `Basic`, base64 faux, sans `:`) | `401 Unauthorized` |
| utilisateur ou mot de passe faux, ou pas de compte d'administration dans `source.auth` | `401 Unauthorized` ; compte comme une authentification fausse pour le bannissement (`ban_failures`) |
| adresse bannie | fermée sans réponse (comme toute requête, `docs/extensions/acces.md`) |
| écoute `no_adm` | `404 Not Found` |
| juste | `200 OK` |

**Durée de la réponse** (relecture du 03/12/2026) : elle ne dit pas si le compte
d'administration existe. Le mot de passe est vérifié même si l'utilisateur est faux et, sans
entrée `admin_user` dans `source.auth`, contre une entrée de la forme la plus répandue du fichier
(clair, ou même algorithme et mêmes tours d'empreinte ; résultat ignoré) ; toute la table est
parcourue dans les deux cas (`auth_compte_correct`, `src/acces/auth.c` ; essai `essai_compte` de
`tests/test_auth.c`). Un fichier vide : refus sans calcul (rien à deviner).

Même aiguillage et même contrôle d'accès que l'état des points de montage virtuels
(`GET /adm/api/v1/virtual`, `admin-api.md` § 6, clé `virtual_api`) : un seul module
(`src/ntrip/admin.c`) sert les deux pages ; chacune s'allume par sa propre clé.

Réponse `200` : en-têtes communs (`Server`, `Date`, `Ntrip-Version: Ntrip/2.0`),
`Content-Type: text/plain; version=0.0.4; charset=utf-8` (comme l'ancien caster), `Content-Length`,
`Connection: close`, puis le corps. Fins de ligne `\n` seules.

## 2. Format

Format texte d'exposition de Prometheus 0.0.4 :

- chaque famille commence par `# HELP nom texte` puis `# TYPE nom counter|gauge` ; textes d'aide
  en anglais, sans `\` ni fin de ligne ; toutes les lignes d'une famille se suivent ;
- noms `[a-z_]+`, préfixe `caster_` ; un compteur finit par `_total`, une durée par `_seconds`,
  un volume par `_bytes` (avant `_total`) ;
- valeurs entières écrites en décimal (`0` à `18446744073709551615`) ;
- valeurs d'étiquette : le format échappe `\` en `\\` et `"` en `\"`. Avant cela, le nom est
  rendu en ASCII imprimable : tout octet hors de l'ASCII imprimable (moins de 0x20, 0x7F et
  plus, fin de ligne comprise) devient le texte `\xNN` (deux chiffres hexadécimaux majuscules)
  et une barre `\` du nom devient `\\`. Dans la page, l'octet 0xC3 s'écrit donc `\\xC3`, une
  barre `\\\\`, un guillemet `\"`. La valeur reste de l'UTF-8 valide et deux noms différents
  ne donnent jamais la même valeur (essai `tests/test_metriques.c`) ;
- **chaque série de la liste est toujours écrite**, même à 0 (pas de série qui apparaît et
  disparaît), sauf les séries par point de montage (§ 3.2), présentes tant que la base est
  vivante ;
- aucun horodatage sur les lignes.

**Aucune donnée personnelle** : ni adresse IP, ni nom de compte, ni position, ni base choisie
pour un rover. La seule étiquette tirée de la configuration ou du réseau est le point de montage
d'une base vivante (§ 3.2), comme l'ancien caster : il est publié dans la sourcetable, ou accepté par
l'entrée `*` de `source.auth` (source authentifiée). Les autres étiquettes viennent de listes
fermées écrites ici.

## 3. Séries

### 3.1 Reprises de l'ancien caster (mêmes noms, mêmes étiquettes)

| Série | Type | Sens |
|---|---|---|
| `caster_uptime_seconds` | gauge | secondes entières depuis le démarrage (horloge monotone) |
| `caster_connections{type}` | gauge | connexions ouvertes, par `type` (§ 4.1) : `source`, `client`, `adm`, `vbs`, `other` (toujours les cinq) |

`type="adm"` compte les connexions qui ont reçu une page de métriques et ne sont pas encore
fermées (la requête en cours en fait partie, comme chez l'ancien caster : `adm 1`). `vbs` et `other`
sont des ajouts (l'ancien caster ne les montre pas, `admin-api.md` § 5).

### 3.2 Par point de montage (base vivante), reprises de l'ancien caster

Une ligne par base vivante et par famille, dans l'ordre des octets du nom. Une base qui part
disparaît ; une base qui revient repart de 0 (la source est une nouvelle connexion : Prometheus
le lit comme une remise à zéro de compteur). Les flux du caster VBS (connexions sortantes) n'en
font pas partie.

| Série | Type | Sens |
|---|---|---|
| `caster_clients{mountpoint}` | gauge | rovers abonnés à cette base (rovers d'un point de montage virtuel servis par elle compris) |
| `caster_rtcm_packets_total{mountpoint}` | counter | paquets découpés dans le flux de la source (trames RTCM, CRC faux et octets hors trame compris) |
| `caster_rtcm_bytes_total{mountpoint}` | counter | octets de ces paquets |
| `caster_rtcm_last_packet_age_seconds{mountpoint}` | gauge | secondes entières depuis le dernier paquet ; **absente** tant que la base n'a envoyé aucun paquet |

**Pas repris** : `caster_rtcm_messages_total{mountpoint,type}` (paquets par type de message). Le
compter demande une table par base dans le chemin des données ; à ajouter plus tard si le
propriétaire le veut (§ 6).

### 3.3 Ajouts de ce caster

| Série | Type | Sens |
|---|---|---|
| `caster_info{version}` | gauge | toujours 1 ; `version` : version du caster (`0.1.0`) |
| `caster_start_time_seconds` | gauge | heure du démarrage, secondes Unix |
| `caster_virtual_rovers{served_by}` | gauge | rovers d'un point de montage virtuel (NEAR, VBS), par `served_by` : `base` (abonnés à une base), `vbs` (servis par le caster VBS), `none` (en attente d'une GGA ou d'une base) |
| `caster_vbs_upstream_connections` | gauge | connexions sortantes ouvertes vers un caster VBS |
| `caster_connections_closed_total{type}` | counter | connexions fermées depuis le démarrage, par `type` (`source`, `client`, `adm`, `vbs`, `other`) |
| `caster_disconnects_total{type,reason}` | counter | fins de source (`type="source"`) et de rover (`type="client"`), par raison (§ 4.2) |
| `caster_received_bytes_total{type}` | counter | octets reçus : `source` (flux des sources, avant décodage chunked), `vbs` (réponses des casters VBS) |
| `caster_sent_bytes_total{type}` | counter | octets confiés à l'envoi : `client` (flux vers les rovers), `vbs` (requêtes et GGA vers les casters VBS ; la requête compte à chaque adresse essayée, et ce qui attendait encore quand un essai échoue reste compté) |
| `caster_access_refusals_total{reason}` | counter | refus du contrôle d'accès, par raison (§ 4.3) |
| `caster_http_error_responses_total{code}` | counter | réponses d'erreur HTTP envoyées (requête mal formée, point de montage inconnu, refus d'une source NTRIP 2 ou d'un rover, refus de cette page ou de l'état des virtuels…), par `code` : `400`, `401`, `403`, `404`, `409`, `413`, `431`, `501`, `503`, `other` |
| `caster_bans_total` | counter | bannissements prononcés (`ban_failures`) |
| `caster_ban_tracked_addresses` | gauge | adresses suivies par le bannissement (échecs récents ou bannies), 65 536 au plus |
| `caster_quota_tracked_addresses` | gauge | adresses (IPv6 : préfixes /64) qui ont au moins une connexion ouverte, comptées pour les quotas |
| `caster_max_clients` | gauge | plafond de connexions en service (`max_clients`, ou d'après la limite de descripteurs ; 0 : aucun) |
| `caster_alerts_total{reason}` | counter | cas d'alerte (§ 4.4), comptés un par un, même quand le module des événements est éteint |
| `caster_near_switches_total{reason}` | counter | changements de base d'un rover d'un point de montage virtuel, par raison (§ 4.5) |
| `caster_config_reloads_total` | counter | rechargements acceptés (SIGHUP) |
| `caster_events_enabled` | gauge | 1 si le module des événements est allumé (`events_socket`, `events_gelf` ou `clickhouse_url`), sinon 0 |
| `caster_events_socket_connected` | gauge | 1 si la prise des événements est connectée à `caster-nats` |
| `caster_events_sent_total` | counter | événements écrits sur la prise |
| `caster_events_dropped_total` | counter | événements jetés **pour la prise** (prise absente ou pleine, trop gros, mémoire) ; toujours 0 sans `events_socket` (GELF seul : ses pertes sont dans `caster_gelf_dropped_total`) |
| `caster_gelf_sent_total` | counter | événements envoyés en GELF (`events_gelf`, [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 2) |
| `caster_gelf_dropped_total` | counter | messages GELF jetés (file d'envoi pleine, erreur d'envoi, plus de 8 192 octets, mémoire) |
| `caster_history_lines_total` | counter | lignes écrites dans l'historique des connexions (`history_csv`, même note § 1) ; gardé au rechargement |
| `caster_history_errors_total` | counter | lignes de l'historique perdues (fichier impossible à ouvrir ou à écrire, lien refusé, écriture incomplète retirée, mémoire) |
| `caster_clickhouse_enabled` | gauge | 1 si l'écriture vers ClickHouse est allumée et prête ([`../extensions/clickhouse.md`](../extensions/clickhouse.md) § 5) |
| `caster_clickhouse_up` | gauge | 1 si la dernière requête vers ClickHouse a réussi |
| `caster_clickhouse_queue_events` | gauge | événements en attente d'écriture dans ClickHouse (lot en cours compris) |
| `caster_clickhouse_inserted_total` | counter | événements acceptés par ClickHouse |
| `caster_clickhouse_dropped_total` | counter | événements jetés avant ClickHouse : file pleine (les plus anciens), lot refusé (`400`, `413`), essais épuisés, mémoire |
| `caster_clickhouse_failures_total` | counter | requêtes vers ClickHouse en échec (pas de réponse, délai, réponse autre que 2xx) |
| `caster_clickhouse_abandoned_total` | counter | dont : événements de lots jetés après `clickhouse_max_attempts` essais |
| `caster_clickhouse_partitions_dropped_total` | counter | jours (partitions) supprimés de la table au-delà de `clickhouse_max_mb` |

Les quatre séries `caster_gelf_*` et `caster_history_*` sont **toujours présentes**, à 0 quand
leurs clés sont absentes (comme `caster_events_*` sans `events_socket`) : un ajout de familles,
rien de retiré ni de renommé.

`caster_received_bytes_total` et `caster_sent_bytes_total` additionnent les connexions fermées et
celles encore ouvertes : ils ne reculent jamais. Les octets reçus des rovers (GGA) et ceux des
réponses courtes (sourcetable, erreurs) ne sont pas comptés.

### 3.4 Ajouts du bilan de l'étape 7 (04/12/2026)

Écrits après les séries du § 3.3, dans cet ordre. Rien n'y change les séries précédentes (noms,
étiquettes, valeurs, ordre) : un lecteur qui ne les connaît pas les ignore.

| Série | Type | Sens |
|---|---|---|
| `caster_connections_accepted_total` | counter | connexions acceptées par les écoutes, **avant tout contrôle** : refusées ensuite comprises (adresse bannie, plafond, quota de la blocklist, mémoire). Avec `caster_connections_closed_total`, elle donne le rythme des arrivées et ce qui est refusé avant d'avoir un type |
| `caster_banned_connections_total` | counter | connexions d'une adresse bannie fermées sans réponse : à l'ouverture (gardées un moment puis fermées, `docs/extensions/acces.md`), à l'adresse annoncée par un mandataire de confiance (PROXY, `X-Forwarded-For`), ou à la fin de la requête (adresse bannie après l'ouverture). Une par connexion. Les refus de l'accès (`caster_access_refusals_total`) et le plafond (`caster_alerts_total{reason="max_clients"}`) restent où ils sont |
| `caster_events_dropped_by_reason_total{reason}` | counter | `caster_events_dropped_total` réparti par raison (§ 4.6) ; la somme des six lignes égale toujours ce total |
| `caster_events_socket_queued_bytes` | gauge | octets écrits sur la prise des événements que `caster-nats` n'a pas encore lus (file d'envoi de la prise, **comptée par le noyau** : ses en-têtes de tampon compris, donc plus que la somme des messages) ; 0 si la prise n'est pas connectée. Une valeur qui monte : `caster-nats` ne suit plus, les prochains événements seront jetés (`reason="pleine"`) |
| `caster_relay_refusals_total{reason}` | counter | essais de relais amont refusés par l'amont (`relais.refus`, `evenements.md` § 4.8 ; [`../extensions/relais-amont.md`](../extensions/relais-amont.md)), par raison (§ 4.7) ; toujours les quatre lignes, même sans relais |

La file des événements est celle de la prise : le caster ne garde aucun événement en mémoire
(`evenements.md` § 2). La file bornée de `caster-nats` (`queue_max`) est dans un autre programme :
son état est à son journal (bilan toutes les minutes, `docs/extensions/caster-nats.md` § 4), pas
sur cette page.

`caster_events_socket_queued_bytes` est lu à la demande par `ioctl(SIOCOUTQ)` (Linux, hors POSIX ;
justifié en tête de `src/evt/prise.c`, comme `SO_PEERCRED`). Un échec de l'appel donne 0, rien
d'autre n'en dépend.

### 3.5 Modules WebAssembly (étape 8)

Écrites en dernier, après les séries ClickHouse, dans cet ordre ; toujours toutes les lignes,
à 0 sans module ([`caster-yaml.md`](caster-yaml.md) § Modules WebAssembly,
[`../extensions/modules-externes.md`](../extensions/modules-externes.md) § 4). `hook` : § 4.8.

| Série | Type | Sens |
|---|---|---|
| `caster_wasm_modules{hook,state}` | gauge | modules configurés : `state="actif"` chargés et en service, `state="absent"` configurés mais non chargés (fichier illisible, empreinte fausse, module refusé), `state="mis_de_cote"` chargés mais plus appelés après `wasm_disable_after_errors` erreurs de suite, jusqu'au prochain rechargement ; pour `filtre_rtcm`, un par élément de `wasm_rtcm_filter` |
| `caster_wasm_calls_total{hook}` | counter | appels d'un module (une règle par rover, un filtre par trame) |
| `caster_wasm_errors_total{hook,reason}` | counter | erreurs d'un module, par raison (§ 4.8) ; à chaque erreur le caster garde sa décision ou envoie la trame d'origine. `module_absent` : une par chargement raté (démarrage, rechargement) |
| `caster_wasm_filter_frames_total{result}` | counter | trames vues par un filtre : `inchangee` (rendue telle quelle, ou erreur : la trame d'origine part), `changee` (réécrite), `retiree` (jetée) |

L'alerte `wasm_erreurs` (§ 4.4) et le refus `regle_wasm` (§ 4.3) s'ajoutent aux listes
existantes : une ligne de plus dans `caster_alerts_total` et `caster_access_refusals_total`.

### 3.6 Révision donnée par le hub (étape 9, lot 9.3)

Écrites en dernier, après les séries des modules WebAssembly, dans cet ordre ; **toujours
présentes**, à 0 sans API Protobuf ou tant qu'aucune révision du hub n'a été adoptée
([`admin-protobuf.md`](admin-protobuf.md) § 6.1) : un ajout de familles, rien de retiré ni de
renommé.

| Série | Type | Sens |
|---|---|---|
| `caster_config_revision` | gauge | numéro de la révision donnée par le hub qui est en vigueur ; 0 : aucune. Ce n'est **pas** le compteur de rechargements (`caster_config_reloads_total`) : c'est le numéro choisi par le hub, le même sur deux casters qui ont reçu la même révision ; il tient après un redémarrage |
| `caster_config_modified_locally` | gauge | 1 si la configuration a été rechargée hors du hub (SIGHUP, API JSON…) depuis cette révision, sinon 0 |

Le numéro est écrit en entier. L'API refuse tout numéro au-delà de 2⁵³ − 1
([`admin-protobuf.md`](admin-protobuf.md) § 6.1) : un lecteur qui range les valeurs dans un
nombre à virgule (Prometheus) le garde donc exact. Seul un fichier d'état écrit à la main peut
porter un plus grand numéro (jusqu'à 2⁶⁴ − 1), écrit alors tel quel.

## 4. Valeurs des étiquettes (listes fermées)

### 4.1 `type`

`source` : connexion d'une source acceptée ; `client` : rover qui a reçu son flux ; `adm` : page
de l'administration servie (métriques, ou état des virtuels `/adm/api/v1/virtual`) ; `vbs` : connexion sortante vers un caster VBS ; `other` : tout le reste
(requête en cours de lecture, sourcetable, refus). Un relais amont
([`../extensions/relais-amont.md`](../extensions/relais-amont.md)) est `other` jusqu'au début du
flux, puis `source`.

### 4.2 `reason` de `caster_disconnects_total`

Les raisons de fin du contrat des événements (`evenements.md` § 4.2 et § 4.3), pour chaque type :

- `type="source"` : `fin_lue`, `erreur_connexion`, `delai_lecture`, `chunked_illisible`,
  `memoire`, `arret`, `relais_retire`, `quarantaine`, `adresse_bloquee`, `autre` ;
- `type="client"` : `fin_lue`, `erreur_connexion`, `inactif`, `retard`, `source_partie`,
  `plus_autorise`, `gga_trop_longue`, `memoire`, `arret`, `arret_urgence`, `adresse_bloquee`, `autre`.

`adresse_bloquee` : connexion coupée au rechargement parce que son adresse est bloquée, avec
`blocklist_drop_on_reload` (`auth.md` § 4.2) ; toujours écrite, à 0 sans cette clé.

`quarantaine` et `arret_urgence` : coupures de l'API d'administration en Protobuf
(`admin-protobuf.md` § 4 ; décision du propriétaire du 04/12/2026 : leurs propres étiquettes une
fois la PR 61 fusionnée). Toujours écrites, à 0 sans l'API.

Toute raison hors de la liste compte dans `autre`.

### 4.3 `reason` de `caster_access_refusals_total`

Celles de `acces.refus` (`evenements.md` § 4.4) : `sans_identifiants`,
`authorization_illisible`, `mot_de_passe_faux`, `compte_desactive`, `sans_droit`,
`plafond_sessions`, `montage_pris`, `quota_adresse`, `quarantaine` (API Protobuf, § 4.2),
`regle_wasm` (refus ajouté par la règle d'accès en WebAssembly, § 3.5), et `autre`. Les refus des pages de
l'administration (métriques, § 1, et état des virtuels, `admin-api.md` § 6) n'y sont pas (le
contrat des événements n'a pas de rôle « administration ») : ils comptent dans
`caster_http_error_responses_total` (`401` ; `404` sur une écoute `no_adm` ; `503` si la mémoire
manque pour écrire la page). Ceux de `/adm/api/v1/virtual` y comptent depuis la réunion des deux
pages dans un même module (avant, la page des virtuels, écrite à part, ne les comptait pas) :
seul changement visible de cette réunion.

### 4.4 `reason` de `caster_alerts_total`

Celles de `alerte` (`evenements.md` § 4.6) : `max_clients` (connexions refusées au plafond, chaque
refus compté : clients entrants, et connexions sortantes vers un caster VBS non ouvertes parce que
le plafond est atteint, le rover étant alors servi par la base la plus proche ; le plafond propre
au VBS, 1 024 connexions sortantes, n'y compte pas ; un rover refusé n'est pas réessayé au VBS
pendant `vbs.retry_delay` (60 s par défaut, `ntrip.md` § 6.1), ses recalculs ne comptent donc rien de plus : un refus par tentative d'ouverture), `table_bans_pleine` (une fois par minute au plus, comme sa ligne de journal),
`descripteurs`, `memoire` (manques de mémoire), `cle_changee`, `tls_poignee` (étape 9 : chaque
poignée de main TLS ratée, une par une), `wasm_erreurs` (étape 8 : `wasm_alert_errors` erreurs de
modules WebAssembly en `wasm_alert_window` secondes ; une par fenêtre), `wasm_mis_de_cote` (un module
mis de côté après `wasm_disable_after_errors` erreurs de suite).

### 4.5 `reason` de `caster_near_switches_total`

Celles de `rover.bascule` (`evenements.md` § 4.3) : `base_plus_proche`, `base_ecartee`, `vbs`,
`vbs_repli`, `vbs_sortie` (mission 51 : sortie de la fenêtre du VBS, auparavant comptée en
`base_ecartee`) (et `autre`).

### 4.6 `reason` de `caster_events_dropped_by_reason_total`

Toujours les six, dans cet ordre (contrat de la prise : `evenements.md` § 2) :

- `non_connectee` : prise absente, pas encore connectée (dossier refusé, `caster-nats` arrêté,
  pas encore de tentative) ;
- `pleine` : file de la prise pleine (`EAGAIN`, `ENOBUFS`) ; la prise reste connectée, seul ce
  message est jeté ;
- `erreur` : `caster-nats` parti (`EPIPE`, `ECONNRESET`), autre erreur, ou écriture partielle ; la
  prise est fermée, la tentative suivante a lieu une seconde après ;
- `invalide` : événement refusé à l'écriture (champ hors liste, plus de 2 048 octets) : ne devrait
  pas arriver, les champs sont bornés ;
- `memoire` : mémoire manquante avant l'écriture ;
- `retard` : totaux des rovers d'une période pas encore tous écrits quand la période suivante
  commence (période très courte et beaucoup de cases) : le reste de l'ancienne période est jeté.

### 4.7 `reason` de `caster_relay_refusals_total`

Celles de `relais.refus` (`evenements.md` § 4.8), dans cet ordre : `statut_refuse`,
`montage_inconnu`, `reponse_illisible`, `autre`.

### 4.8 Modules WebAssembly

`hook` : `regle_acces` (règle d'accès des rovers), `filtre_rtcm` (filtre RTCM d'une base).
`reason` de `caster_wasm_errors_total`, dans cet ordre (mêmes noms que les événements `wasm.*`,
`evenements.md`) : `piege` (accès hors de la mémoire du module, division par zéro, pile…),
`plafond_instructions`, `sortie_refusee` (valeur ou trame rendue fausse), `entree_trop_longue`
(compte, point de montage et adresse plus longs que le tampon), `module_absent` (chargement
raté), `memoire` (mémoire du caster épuisée).

## 5. Coût

Rien n'est ajouté par rover ni par octet dans le chemin des données : les octets et paquets par
base sont comptés une fois par paquet (pas par rover), les fins, refus, bannissements, alertes et
bascules une fois par événement ; les connexions acceptées et bannies une fois par connexion, les
événements jetés une fois par événement ; la file de la prise est lue une fois par page (un appel
système). La page est calculée à la demande, en un passage sur les
connexions et les bases. Mesure (`tests/test_metriques.c`, essai « coût », binaire d'essai
`-O1`, machine de développement x86) : **1,2 ms** pour 10 000 rovers et 1 000 bases (page de
214 Kio, 4 076 lignes ; 4 084 échantillons depuis le § 3.4, 4 088 avec les séries GELF et historique du § 3.3). Non mesuré sur Raspberry Pi.

La page est confiée à la connexion sans copie, tampon ramené à sa taille : sa mémoire est
celle du texte, le temps de l'envoi (`admin-api.md` § 6.3, même envoi).

## 6. Décisions laissées au propriétaire

- Mot de passe dans l'adresse (`?user=&password=`) refusé pour cette page (§ 1) : le garder
  refusé, ou l'accepter le temps de la transition comme l'API JSON ?
- Page éteinte par défaut, alors que l'ancien caster la sert toujours (avec le compte
  d'administration) : écart voulu par la règle « nouvelle fonction éteinte ».
- `caster_rtcm_messages_total` (par type de message) pas repris (§ 3.2).
