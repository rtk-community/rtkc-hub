# Historique des connexions (CSV) et événements en GELF

État : étape 7 (`docs/conception.md` § 5), 04/12/2026, **proposé**. Deux fonctions nouvelles,
absentes de l'ancien caster, **éteintes par défaut** : sans leurs clés dans `caster.yaml`, rien ne change
(aucun fichier, aucune socket, aucune ligne de journal de plus ; banc identique). L'ancien caster ne
connaît pas ces clés et refuse de démarrer avec elles (« Unexpected key »).

Code : `src/admin/historique.c` (forme des lignes, fichiers), `src/ntrip/historique.c`
(branchement au service), `src/evt/gelf.c` (message GELF, envoi UDP), `src/ntrip/evenements.c`.
Essais : `tests/test_historique.c`, `tests/test_gelf.c`, `tests/test_config.c`, instance
« historique-gelf » de `tests/service.py` (fichier CSV et datagrammes GELF reçus sur 127.0.0.1).

## 1. Historique des connexions (objectif 8)

Objectif 8 de `docs/conception.md` § 2 : « **Historique de connexions exportable** (CSV :
utilisateur, début, fin, point de montage, volume, base servie). Preuve : écart 0 avec les
journaux. » La note des modules (`modules-externes.md` § 7.1) range ce fichier avec les journaux
bruts du caster (adresse IP en clair, compte) : 3 mois. **Décision du propriétaire du 04/12/2026 :
6 mois, plafond de taille** pour tout (journaux, historique CSV, événements) : d'où les défauts
`history_retention_days: 182` et `history_max_mb: 1024`.

### 1.1 Clés de `caster.yaml` (relues au rechargement)

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `history_csv` | chemin (relatif au dossier de `caster.yaml`) | absente : historique éteint | nom de l'historique |
| `history_retention_days` | entier (jours), 0 à 36 500 | 182 (6 mois) | âge maximal d'une ligne, en jours ; 0 : un seul fichier, jamais effacé par l'âge |
| `history_max_mb` | entier (Mio), 0 à 1 048 576 | 1024 | plafond de taille de l'historique (§ 1.2) ; 0 : pas de plafond |

Au rechargement, un chemin, une durée ou un plafond changés ferment le fichier et prennent le nouveau réglage ;
la clé retirée éteint l'historique (`History: stopped`). Les sessions déjà ouvertes quand
l'historique est allumé par un rechargement n'ont pas de ligne (leur début n'a pas été noté).

### 1.2 Fichiers

- `history_retention_days` > 0 : **un fichier par jour local**, nommé d'après la clé :
  `connexions.csv` donne `connexions.AAAA-MM-JJ.csv` (le jour avant l'extension, pour qu'un
  tableur l'ouvre encore) ; un nom qui ne finit pas par `.csv` donne `nom.AAAA-MM-JJ`. Le fichier
  `history_csv` lui-même n'est jamais écrit. Une ligne va dans le fichier du jour de **la fin**
  de sa session.
- `history_retention_days: 0` : un seul fichier, au nom de la clé, jamais renommé ni effacé (pour
  un exploitant qui le confie à `logrotate`).
- Fichier créé en `0640`, en ajout (`O_APPEND`), chaque ligne d'un seul `write(2)` ; la première
  ligne d'un fichier vide est l'en-tête. **Jamais à travers un lien** (`O_NOFOLLOW`) : un lien
  symbolique posé au nom du fichier fait refuser l'écriture (ligne perdue, comptée). Une écriture
  incomplète (disque plein) est retirée (`ftruncate` à la taille d'avant) : jamais une demi-ligne.
- `history_csv` vide ou finissant par `/` : refusée au chargement (`« history_csv » : hors format`). Ouvert dès le démarrage (une erreur se voit tout de
  suite), puis gardé ouvert ; changé dans la minute qui suit minuit, ou à la première ligne du
  jour.
- **Effacement** (RGPD, décision du propriétaire du 29/11/2026) : au démarrage, au rechargement
  qui change le réglage, puis une fois par jour (dans la minute qui suit minuit), dans le dossier
  du fichier, les fichiers **ordinaires** nommés exactement comme ci-dessus (date de chiffres)
  dont la date est avant aujourd'hui moins (`history_retention_days` − 2) jours sont effacés. Rien
  d'autre n'est touché (liens symboliques, dossiers, autres noms). Aucune ligne ne dépasse ainsi
  `history_retention_days` jours (décision du propriétaire du 05/12/2026 ; avec 182 : dernier jour
  gardé aujourd'hui moins 180, une ligne vit au plus 181 jours et une minute), comme les journaux
  (`journaux.md` § 6 et § 6.1). Le fichier d'aujourd'hui n'est jamais effacé : 1 garde comme 2.
- **Garde contre une horloge fausse** (relecture de la PR 62) : si aucun fichier daté (ordinaire)
  n'est daté d'aujourd'hui − 2 jours ou après, rien n'est effacé, avec la ligne WARNING `History:
  no file dated within the last 2 days, clock may be wrong: old files not removed` (une horloge
  sautée en avant d'un an effacerait sinon tout l'historique). Effet connu, accepté : au premier
  démarrage avec seulement de vieux fichiers, l'effacement a lieu un jour plus tard (le fichier du
  jour existe alors). Lignes `History: N file(s) older than D days
  removed` (INFO) et `History: N old file(s) could not be removed` (WARNING).
- **Plafond de taille** (décision du propriétaire du 04/12/2026 : 6 mois, plafond de taille) :
  après chaque effacement par l'âge (démarrage, rechargement qui change le réglage, minuit), si la
  taille des fichiers datés (ordinaires, mêmes noms exacts) plus celle du fichier courant dépasse
  `history_max_mb` Mio, les fichiers datés **les plus vieux d'abord** sont effacés jusqu'à passer
  dessous. Jamais le fichier courant (celui du jour, ou le fichier unique avec
  `history_retention_days: 0`, qui compte pourtant) : s'il dépasse seul le plafond, il reste.
  Ce plafond ne dépend pas de la garde d'horloge (il s'applique même quand elle refuse
  l'effacement par l'âge). Une ligne INFO `History: N oldest file(s) removed, total size above M
  MiB` ; un refus d'effacer : `History: N file(s) over the size cap could not be removed`
  (WARNING). Entre deux minuits, le fichier du jour peut faire passer le total au-dessus du
  plafond : il est rattrapé au minuit suivant.

### 1.3 Une ligne par session finie

Une session est un **rover servi** (réponse `200` ou `ICY 200 OK` à un `GET` de flux, point de
montage nommé ou virtuel), une **source acceptée** (ligne `livesource … created`) ou un **flux
relayé** depuis un caster amont ([`relais-amont.md`](relais-amont.md), ligne `relay L: streaming
from …`). Pas de ligne pour une requête refusée (elle est au journal d'accès), une sourcetable,
une page de l'administration, une connexion sortante VBS, un essai de relais refusé par l'amont.

La ligne est écrite à la fin : rover, à la fermeture de sa connexion (le même instant que
`rover.disconnect`) ; source et relais, au départ de sa base (ligne `Unregistered livesource …`,
comme `source.down`). À l'arrêt du caster (SIGTERM), une ligne par session encore ouverte, raison
`arret`.

Colonnes, dans cet ordre (RFC 4180, fin de ligne `\n`, UTF-8) :

| Colonne | Contenu |
|---|---|
| `debut`, `fin` | heure locale ISO 8601 à la milliseconde avec son décalage : `2026-12-04T11:00:00.123+01:00` |
| `duree_ms` | durée, horloge monotone (insensible à un changement d'heure ; peut différer de `fin` − `debut` si l'horloge a été réglée) |
| `role` | `rover`, `source`, ou `relais` (base servie par un relais amont ; ajouté le 05/12/2026 : un lecteur qui ne connaît que `rover` et `source` doit traiter une autre valeur comme une source) |
| `connexion` | numéro de la connexion, le même que dans les journaux et les événements |
| `montage` | rover : point de montage **demandé** (`NEAR` pour un virtuel) ; source : point de montage alimenté ; relais : nom local (`local_mountpoint`) |
| `base_servie` | rover : dernière base servie (`BASE2` après une bascule, `vbs:3.1` par le VBS) ; vide si aucune ; source : vide ; relais : point de montage demandé à l'amont (`mountpoint`) |
| `utilisateur` | rover : compte accepté (seulement avec `rover_auth_file`) ; source : nom de l'en-tête `Authorization` (NTRIP 2), vide en NTRIP 1 (mot de passe seul) ; relais : vide (le compte est celui de ce caster chez l'amont, jamais écrit) |
| `adresse_ip` | adresse du client sans port (celle de la ligne PROXY ou de `X-Forwarded-For` quand elles s'appliquent), IPv4 vue en IPv6 écrite en IPv4 ; relais : adresse de l'amont |
| `octets_recus` | rover : octets reçus de lui après sa requête (GGA) ; source et relais : octets reçus du flux (avant le décodage chunked ; relais : sans la réponse de l'amont) |
| `octets_envoyes` | rover : octets confiés à l'envoi (ceux d'une file jetée pour retard compris, comme `rover.disconnect`) ; source et relais : 0 |
| `reason_code` | raison de la fin, liste fermée de `evenements.md` § 4.2 (source et relais, dont `relais_retire`) et § 4.3 (rover) |

**Échappement.** Chaque texte passe d'abord par l'échappement des journaux (`journaux.md` § 2 :
octets de contrôle, `"`, `\`, DEL, octets non UTF-8, commandes C1, U+2028, U+2029, contrôles
bidirectionnels écrits `\xNN`) : la valeur est celle du journal, octet pour octet. Puis, en CSV :
un champ qui contient `,`, `"`, `\r` ou `\n` est mis entre guillemets, `"` doublé ; un champ qui
commence par `=`, `+`, `-`, `@`, une tabulation ou `\r` (une **formule** pour un tableur) est mis
entre guillemets et précédé d'une apostrophe (`-alice` → `"'-alice"`). Un texte est coupé à 511
octets après échappement ; une ligne fait 8 192 octets au plus.

Exemple :

```
debut,fin,duree_ms,role,connexion,montage,base_servie,utilisateur,adresse_ip,octets_recus,octets_envoyes,reason_code
2026-12-04T11:00:00.001+01:00,2026-12-04T11:01:01.002+01:00,61001,rover,42,NEAR,BASE1,alice,192.0.2.10,150,123456,fin_lue
```

**Écart 0 avec les journaux** (preuve de l'objectif 8) : les numéros de connexion des lignes
`rover` sont ceux des lignes `subscription done to …` du journal général, ceux des lignes
`source` ceux des lignes `livesource … created`, ceux des lignes `relais` ceux des lignes
`relay L: streaming from …` ; la raison est celle de l'événement de fin de la
même connexion. Vérifié par l'instance « historique-gelf » de `tests/service.py` (sessions,
numéros, octets reçus et envoyés comptés par le client d'essai, raisons comparées aux événements
reçus en GELF) ; lignes `relais` : instance « relais-faux » de `tests/amont.py` (connexion et
octets reçus égaux à ceux de `source.down`, raisons `delai_lecture` et `relais_retire`).

### 1.4 Ce qui n'arrête jamais le service

Fichier qui ne s'ouvre pas, disque plein, mémoire : la ligne est **perdue et comptée**
(`caster_history_errors_total`), une ligne WARNING au plus par minute (`History: N line(s) lost
(raison)`) ; le fichier est rouvert à la ligne suivante. Au démarrage, un fichier impossible à
ouvrir donne `History: can't open the file (raison), lines lost until it can be written`
(WARNING) et le caster démarre. Lignes écrites : `caster_history_lines_total`. L'écriture est
locale et en ajout, comme celle des journaux ; un disque très lent ralentit la boucle comme il
ralentit déjà le journal.

### 1.5 Avec les journaux (PR 60, `log_retention_days`)

La PR 60 (fusionnée le 04/12/2026) fait tourner `log` et `access_log` chaque jour et efface
les fichiers datés pour qu'aucune ligne ne dépasse `log_retention_days` jours (182 par défaut),
puis les plus anciens au-delà de `log_max_mb` (1 024 Mio). L'historique
suit la même décision du propriétaire (04/12/2026 : 6 mois, effacement des plus anciens si trop
lourd) avec ses deux clés à lui, mêmes défauts et mêmes bornes, réglables comme les autres depuis
`caster.yaml` (relu au rechargement). Mêmes règles : même borne (aucune ligne au-delà de la durée réglée), fichiers ordinaires aux
noms exacts seulement, plus anciens d'abord, fichier courant jamais effacé, rien effacé par l'âge
si l'horloge semble fausse.

Le code de `journal_purger` et `journal_plafonner` n'est **pas réutilisé** tel quel : ces
fonctions ne travaillent que sur les journaux ouverts par `src/journal/journal.c` (chemins gardés
dans ce module) et sur des noms sans extension (`nom.AAAA-MM-JJ`), alors que l'historique est daté
dès sa création et garde son extension (`nom.AAAA-MM-JJ.csv` : rien à renommer à minuit). En faire
une fonction commune (dossier, préfixe, suffixe donnés) est une **suite** possible, qui touche
`src/journal/journal.c` et ses essais : laissée hors de cette PR. Deux clés ou une seule
(`log_retention_days` comme défaut de `history_retention_days`) : **décision du propriétaire**.

## 2. Événements en GELF (UDP)

### 2.1 Ce qui est envoyé, et pourquoi pas le journal général

Les **événements du cœur** (`evenements.md`), un message GELF 1.1 par événement, le même
événement que sur la prise de `caster-nats`. Le journal général n'est pas envoyé : il faudrait un
branchement dans `src/journal/journal.c` (une sortie de plus dans `journal_ecrire`) : **suite**
possible, à décider. Les événements ont un
avantage pour un serveur extérieur : adresse IP et compte y sont déjà des empreintes HMAC
(`evenements.md` § 5.2, règle 7 de la note des modules), jamais en clair ; aucune position de
rover. Une ligne du journal général, elle, porte l'adresse en clair et, pour NEAR, la position.

La clé `graylog` de l'ancien caster (GELF sur HTTP, file sur disque) reste lue sans effet (`caster-yaml.md`) :
cette sortie-ci est autre (UDP, événements), avec une autre clé.

### 2.2 Clé de `caster.yaml` (lue au démarrage seulement)

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `events_gelf` | `a.b.c.d:port` ou `[IPv6]:port` (adresse **littérale**, port 1 à 65 535) | absente : éteinte | destination des datagrammes GELF |

- Demande `events_key_file` et `events_name` (clés des empreintes, nom du caster) ;
  `events_socket` devient facultative : avec `events_gelf` seule, le caster construit ses
  événements sans prise vers `caster-nats` ; aucune perte n'est alors comptée pour une prise qui
  n'existe pas (`caster_events_dropped_total` reste à 0 : il ne compte que les pertes de la prise). Avec les deux, chaque événement part des deux côtés.
- Pas de nom d'hôte : aucune résolution, donc rien qui attende un serveur de noms (refusé au
  chargement : `« events_gelf » : adresse IP littérale et port attendus`).
- Comme les autres clés `events_*`, changée au rechargement elle est gardée telle qu'au
  démarrage, avec la ligne `events_* keys changed: restart the caster to apply them`.

### 2.3 Message

Objet JSON compact, ASCII seul (tout autre caractère en `\uXXXX`), construit par jansson :

| Champ | Valeur |
|---|---|
| `version` | `"1.1"` |
| `host` | `events_name` |
| `short_message` | `"<type> <reason_code>"` (`"rover.disconnect fin_lue"`) |
| `timestamp` | heure Unix de l'envoi, en secondes, à la milliseconde (`1764849600.123`) |
| `level` | syslog : 4 (WARNING) pour `alerte`, 5 (NOTICE) pour `acces.refus` et `acces.ban`, 6 (INFO) sinon |
| `_<champ>` | chaque champ de l'événement, dans son ordre, préfixé de `_` (`_type`, `_seq`, `_connexion`, `_adresse`, `_preuve`…) ; booléen : 0 ou 1 ; liste (`fichiers_gardes`) : textes joints par `,` |

`_id` est réservé par GELF : aucun événement n'a de champ `id`. `_preuve` est celle du message de
la prise (`evenements.md` § 5.3) ; elle ne se vérifie pas sur le message GELF, dont les octets
sont autres.

### 2.4 Envoi et bornes

- Un datagramme UDP par message, **sans compression ni découpage** (GELF « chunked »), socket non
  bloquante, ouverte au démarrage. Aucune attente : file d'envoi pleine (`EAGAIN`), destination
  injoignable, erreur : le message est **jeté et compté** (`caster_gelf_dropped_total`), jamais
  gardé ni réessayé. UDP ne dit pas si le serveur a reçu : un serveur arrêté ne se voit pas ici.
- **Taille** : 8 192 octets au plus par datagramme (`GELF_TAILLE_MAX`). Un événement fait 2 048
  octets au plus (`evenements.md` § 2) ; le message GELF ajoute ses cinq champs et un `_` par
  champ, soit moins de 2 600 octets : la borne n'est jamais atteinte en service. **Au-delà**, le
  message serait jeté et compté, jamais coupé (un JSON coupé serait illisible) ; l'essai
  `essai_taille` le vérifie avec un événement fabriqué de 9 000 octets.
- Messages envoyés : `caster_gelf_sent_total`. Lignes de journal : `Events: GELF output to
  127.0.0.1:12201 (UDP)` (INFO, au démarrage) ; `Events: GELF output disabled (raison)` (ERR,
  socket impossible : avec `events_socket`, la prise sert encore ; sans elle, les événements sont
  éteints). Rien par message.
- **Une panne GELF n'arrête jamais le service NTRIP** (note des modules, § 1 règle 4) : aucune
  erreur d'envoi ne remonte au service.

### 2.5 Données personnelles

Ni adresse IP ni compte en clair (empreintes HMAC), aucune position (règle 7 de la note des
modules). Le serveur GELF garde ce qu'il reçoit selon le réglage de l'exploitant ; 6 mois y sont
recommandés, comme pour les événements dans ClickHouse (`modules-externes.md` § 7.1). Le transport
UDP n'est pas chiffré : à n'envoyer que sur un réseau de confiance (même machine, réseau privé).

## 3. Inconnu ou à décider

- Envoi du journal général en GELF (§ 2.1).
- `history_retention_days` et `log_retention_days` : une clé ou deux ; code d'effacement commun avec les journaux (§ 1.5).
- GELF par TCP ou HTTP (la clé `graylog` de l'ancien caster) : non fait ; UDP seul ici.
