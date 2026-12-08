<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Mission 29 : paramétrage du caster (extrait)

État : constat du 08/12/2026, lecture seule, aucun code modifié. Extrait de la note de la mission 29
qui ne concerne que ce dépôt ; le reste de la note est dans le dépôt privé du projet.

Règle du propriétaire : tout est paramétrable dans le back-office (onglet, aide, choix recommandé
marqué avec sa raison) ; conservation de 182 jours au plus, à borne stricte.

Le caster se règle par `caster.yaml` ; son schéma (`src/config/schema.c`) donne pour chaque clé un
groupe, une aide, une unité, le moment d'effet et, pour 13 clés, un choix recommandé avec sa raison
(tableau `RECOMMANDES`, `schema.c:195-230`). Il ne lit aucune variable d'environnement en
production (une seule, `CASTER_REPRISE_ESSAI`, pour l'outil de reprise : `caster_reprise.c:634`).

## 1. Ce qui est relevé

### 1.1 Ce qui est déjà conforme

Délais (`ntripsrv_*_timeout`, `source_read_timeout`, `idle_max_delay`), tampons, blocage
(`ban_failures` 5, `ban_window`, `ban_duration` 60 s, `ban_max_duration` 3 600 s :
`config.c:1360-1362`), `max_clients`, tailles ClickHouse, journaux et historique (`log_*`,
`history_*`), ports d'écoute (`listen.port` 2101 par défaut, `vbs.port`, `proxy.port`), tout cela
est une clé de `caster.yaml` avec groupe et aide dans `schema.c`. **Rien à signaler** sur ces
clés, sauf le point suivant.

### 1.2 Écart avec la règle des 182 jours (à décider)

| Fichier:ligne | Valeur | Constat | Proposition |
|---|---|---|---|
| `src/config/config.c:1265` (`log_retention_days`), idem `history_retention_days` et `clickhouse_ttl_days` (`lot.h:27` `CH_TTL_MAX_JOURS 36500`, `historique.h:25` `HISTORIQUE_RETENTION_MAX 36500`) | défaut 182 (`config.c:1366-1368`, `lot.h:26`) ; borne haute **36 500 j** ; **0 = jamais effacé** | Le défaut est bon, mais rien n'empêche un exploitant de garder les données 100 ans ou pour toujours. **La présence d'adresses IP dans le journal et dans l'historique CSV n'est PAS vérifiée ligne par ligne** (je n'ai pas lu ce que chaque ligne écrit) ; **l'écart avec la règle des 182 jours en dépend.** Sans adresse ni identifiant, il n'y a pas d'écart pour `log_*` et `history_*` ; `clickhouse_ttl_days` reste à juger selon ce que la table stocke (non vérifié non plus). | Si une adresse est écrite : borne haute **182** et `0` refusé pour ces clés. Ce serait un écart avec l'ancien caster à écrire comme écart voulu dans `defauts.md` § 3. À vérifier d'abord (lecture de `src/journal/` et `src/admin/historique.c`), puis décision du propriétaire. |

### 1.3 Valeurs codées en dur qui pourraient devenir des clés

Toutes en `enum` ou `#define`, donc **non réglables aujourd'hui**. Les tailles de tampons,
nombres de cases de tables, limites de lecture de fichiers (`YAML_*`, `COMPTES_*`, `SOURCETABLE_*`,
`AMONT_*_MAX`, etc.) sont des garde-fous contre les entrées hostiles : **à laisser**, non listés.

| # | Fichier:ligne | Valeur | Ce que ça commande | Avis | Clé / onglet proposé | Valeur recommandée et raison |
|---|---|---|---|---|---|---|
| 1 | `src/acces/bannissement.h:23` `BAN_OUBLI_S` | 86 400 s | Une adresse sans échec depuis 24 h est oubliée (fin du comptage d'un identifiant réseau). | Réglable avec bornes (1 h à 182 j) | `ban_forget_after`, groupe « acces » | **24 h** : assez long pour freiner un robot lent, court pour ne pas garder une adresse. |
| 2 | `src/evt/evt.h:28` `EVT_AGE_CLE_JOURS` | 182 j | Âge de la clé d'empreinte des événements au-delà duquel le caster signale qu'il faut en changer (contrat § 5.4). | Fixe mais affiché | groupe « evenements » (affichage) | **182** : c'est la règle des 6 mois ; la changer casserait la promesse du contrat. |
| 3 | `src/ntrip/vbs.c:43` `VBS_REPLI_MS` | 300 000 ms (5 min) | Durée sans VBS après un échec du caster VBS. Le commentaire dit « durée de l'actuel inconnue ». | **Fait** (10/12/2026) : clé `vbs.retry_delay`, groupe « near_vbs » | `vbs.retry_delay` | **60 s**, de 30 s à 1 h : décision du propriétaire du 10/12/2026, avec nouvel essai à l'échéance (`ntrip.md` § 6.1). |
| 4 | `src/ntrip/vbs.c:41` `VBS_SORTANTES_MAX` | 1 024 | Connexions sortantes VBS ouvertes au plus. | Réglable | `vbs.max_outgoing` | **1 024** ; borne par la limite de descripteurs. |
| 5 | `src/ntrip/vbs.c:44` `VBS_VIDAGE_S` | 30 s | Délai pour qu'un serveur VBS finisse après le départ du rover. | À laisser | — | — |
| 6 | `src/near/near.h:27-29` `NEAR_RECALCUL_MS`, `NEAR_RECALCUL_SANS_BASE_MS`, `NEAR_DEPLACEMENT_M` | 10 000 ms, 1 000 ms, 10 m | Fréquence de recalcul de la base la plus proche et déplacement minimal d'un rover. Réglés pour coller au banc (« banc 03, 11 »). | Réglable avec prudence | `near_recompute_s`, `near_min_move_m`, groupe « ntrip » | **10 s / 10 m** : valeurs de l'ancien caster mesurées au banc ; baisser = plus de calcul sur un Raspberry Pi. |
| 7 | `src/near/near.h:30` `NEAR_HYSTERESIS_M` | 500 | Valeur de repli de `hysteresis_m` (0 ou absent). | Déjà une clé (`hysteresis_m`) | — | 500, mesuré (`defauts.md` § 1). |
| 8 | `src/journal/refus.h:18-19` `REFUS_CASES`, `REFUS_PERIODE_S` | 64 adresses, 60 s | Antibruit du journal des refus : une ligne par adresse et par minute. | Réglable | `refusal_log_period`, groupe « journaux » | **60 s** : évite qu'un client en boucle remplisse le journal. |
| 9 | `src/ntrip/acces.c:35` `PURGE_TOURS` | 60 s | Rythme de la purge des bannissements échus. | À laisser | — | — |
| 10 | `src/stats/clickhouse.h:27-28` `CH_ATTENTE_MIN_MS`, `CH_ATTENTE_MAX_MS` | 500 ms, 30 000 ms | Attente avant de renvoyer un lot en échec, doublée jusqu'à 30 s. | Réglable (bornes) | `clickhouse_retry_min_ms`, `clickhouse_retry_max_ms`, groupe « nats » | **500 ms / 30 s** : valeurs actuelles ; plus court = harcèlement d'une base en panne. |
| 11 | `src/stats/clickhouse.h:31` `CH_MENAGE_S` | 3 600 s | Contrôle de la taille de la table (purge au plafond `clickhouse_max_mb`). | Réglable | `clickhouse_check_period` | **3 600 s** : une fois par heure suffit pour un plafond en Mio. |
| 12 | `src/stats/lot.h:25` `CH_LOT_OCTETS_MAX` | 8 Mio | Taille maximale d'un INSERT ClickHouse. | À laisser | — | — |
| 13 | `src/nats/caster_nats.c:56-65` | 200 ms, 60 s, 1 000 msg, **2 000 ms** de connexion, 1 000 ms de reconnexion, 1 000 ms d'écriture, **2 000 ms** de ping, 2 pings sans réponse | Délais du programme `caster-nats` (relais des événements vers NATS). | Réglable (délais de connexion, ping, reconnexion) | groupe « nats » : `nats_connect_ms`, `nats_ping_ms`, `nats_reconnect_ms` | **Valeurs actuelles** ; sur un lien lent (4G), 2 s de connexion peuvent être trop courts : à régler, non mesuré. |
| 14 | `src/nats/relais.h:20-21` `RELAIS_FILE_DEFAUT`, `RELAIS_FILE_MAX` | 10 000, 100 000 | File d'attente des événements avant NATS. | **Déjà une clé** (`queue_max` du fichier du relais, `relais.c:119`) | — | 10 000 (≈ 6 Mo). |
| 15 | `src/evt/totaux.h:25` `TOTAUX_MIN` | 5 rovers | Plancher d'anonymat des totaux de rovers publiés (une case de moins de 5 n'est jamais publiée). | **Fixe mais affiché** | affichage seul | **5** : règle de vie privée ; ne jamais permettre de descendre. |
| 16 | `src/ntrip/api.c:45-46`, `src/api/pb.h:18`, `src/ntrip/interne.h:44` | 60 s, 4 096 o, 4 096 o, **512 o** de ligne montante (« client line exceeds 512 bytes ») | Délai de l'API après reload, tailles de corps, taille d'une ligne GGA. | À laisser | — | — |

Ports codés en dur dans le caster : **2101** comme défaut de `listen.port`, `vbs.port` et
`proxy.port` (`config.c:643, 729, 777`) et **8123** comme défaut ClickHouse (`lot.h:24`). Ce sont
des défauts de clés, pas des valeurs figées : **conforme**.

## 2. Ce qui n'est pas vérifié

- Les 300 constantes numériques de `src/` ont été triées à la main ; une constante non nommée,
  utilisée dans une expression, a pu m'échapper.
- Aucune valeur recommandée n'est mesurée : ce sont les valeurs actuelles, ou un avis nommé.
- La présence d'adresses IP dans le journal et l'historique CSV (voir § 1.2).
