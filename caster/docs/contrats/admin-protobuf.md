# Contrat : API d'administration en Protobuf (`POST /adm/api/pb/v1`)

État : étape 7, lot « api-protobuf » (04/12/2026). Mise en œuvre de
[`../extensions/modules-externes.md`](../extensions/modules-externes.md) § 3, **réduite aux trois
idées de pilotage** : révision de configuration, quarantaine, arrêt d'urgence. Les opérations de
l'API JSON (`net`, `rtcm`, `sourcetables`, `reload`, `drop`) restent en JSON seulement pour
l'instant ; l'API JSON ([`admin-api.md`](admin-api.md)) ne change pas d'un octet.

Fichiers : message [`../../proto/caster_admin.proto`](../../proto/caster_admin.proto) ; code
`src/api/` (état, lecture et écriture des messages), `src/ntrip/api_pb.c` (requête HTTP,
opérations) ; code généré `src/api/genere/` (§ 3.4) ; essais `tests/test_api_pb.c`,
`tests/admin_pb.py`, `fuzz/fuzz_api_pb.c`.

Les choix laissés au propriétaire par la note ont été tranchés le 04/12/2026 (§ 9).

Ajout du lot 9.3 de [`../conception-secours.md`](../conception-secours.md) (05/12/2026) : la
**révision donnée par le hub** (§ 6.1). Elle ne s'allume que requête par requête (champ
`revision_hub`) : sans ce champ, les requêtes, les réponses, le fichier d'état et les journaux
sont ceux d'avant, à l'octet près.

## 1. Allumage

| Clé de `caster.yaml` | Type | Défaut | Sens |
|---|---|---|---|
| `protobuf_api` | booléen | `false` | allume l'API |
| `protobuf_api_state_file` | chemin (relatif au dossier de `caster.yaml`) | aucun | fichier d'état (§ 5) ; **obligatoire** avec `protobuf_api: true`, **refusée** sans elle |

- **Éteinte par défaut.** Éteinte, `POST /adm/api/pb/v1` suit exactement l'ancien chemin (une
  source NTRIP 2 sur le point de montage `adm/api/pb/v1`, refusée) : même réponse, même journal,
  aucune ligne `Protobuf API`. Les essais le vérifient.
- **Lues au démarrage seulement.** Changées au rechargement : `WARNING protobuf_api keys changed:
  restart the caster to apply them`, les valeurs du démarrage sont gardées (un fichier d'état ne
  change pas de chemin en cours de route).
- `caster -c caster.yaml --check` l'affiche quand elle est allumée (`API Protobuf : servie sur
  /adm/api/pb/v1 …, état <fichier>`).

## 2. Requête HTTP

Une seule adresse : `POST /adm/api/pb/v1`, HTTP/1.1, une requête par connexion (la connexion est
fermée après la réponse, comme pour l'API JSON). Les contrôles sont faits **dans cet ordre** ; le
premier qui échoue donne la réponse (sans corps, mêmes en-têtes que les autres pages
d'administration, `admin-api.md` § 1) :

| # | Contrôle | Refus |
|---|---|---|
| 1 | écoute sans `no_adm` | 404, journal `administration API refused on this listener` (comme l'API JSON, `admin-api.md` § 1) |
| 2 | client **sur la machine même et direct** : adresse du pair `127.0.0.0/8` ou `::1`, écoute sans `proxy_protocol`, aucune ligne PROXY, et **aucun en-tête de relais** — `X-Forwarded-For`, `Forwarded`, `X-Real-IP` ou l'en-tête de `trusted_http_ip_header` —, que le pair soit un `trusted_http_proxy` ou non | 403 |
| 3 | méthode `POST` | 405 |
| 4 | adresse sans `?` (aucun paramètre, donc jamais de mot de passe dans l'adresse) | 400 |
| 5 | compte `admin_user` (`source.auth`) par l'en-tête `Authorization` seulement : **le contrôle de l'API JSON** (`admin_controler`, `src/ntrip/api.c`, celui de `/adm/net` et des pages `metrics` et `virtual`) — `Basic` toujours, `Bearer <mot de passe du compte>` avec `admin_header_auth: true` (`admin-api.md` § 1.1) ; aucun autre chemin d'authentification | 401 (avec `WWW-Authenticate: Basic realm="/adm"` s'il manque) ; identité lue mais fausse (Basic décodé, Bearer) : comptée pour le bannissement (`acces_echec`), journal `administration authentication failed` ; `Authorization` illisible : 401, non comptée |
| 6 | `Content-Type: application/x-protobuf` exactement (casse libre, sans paramètre) | 415 |
| 7 | un en-tête `Content-Length`, pas de `Transfer-Encoding: chunked` | 411 |
| 8 | `Content-Length` de 0 à **4 096** octets | 413 |
| 9 | corps reçu en entier (4 096 octets admis), avant l'échéance de la requête (la même que pour ses en-têtes, comptée depuis l'ouverture de la connexion ; dépassée : fermée sans réponse, `ntripsrv read timeout`), puis lu (§ 3) | 400 si illisible, trop coûteux à lire (budget), non canonique, sans opération, nom refusé, ou `revision_hub` au-delà de 2⁵³ − 1 (§ 6.1) |

Réponse acceptée : `200 OK`, `Content-Type: application/x-protobuf`, `Content-Length`, corps
`Reponse` (§ 3). Une opération refusée pour une raison d'état (déjà faite, révision périmée…)
répond aussi 200, avec le `statut` qui le dit.

**Sur 127.0.0.1 et ::1 seulement**, écoute en clair **ou en TLS** (`listen.tls`, étape 9,
fusionnée depuis) : la même règle s'applique aux deux ; le TLS des écoutes n'ouvre pas l'API aux
autres machines (décision laissée au propriétaire, § 9). L'API est donc servie aux clients de la
machine même, sur n'importe quelle écoute sans `no_adm` ni `proxy_protocol`. Un client passé par
un mandataire est refusé, que le mandataire soit déclaré (`trusted_http_proxy`) ou non : le
mandataire est peut-être sur la machine, le client ne l'est pas ; un mandataire local non déclaré
(qui ajoute `X-Forwarded-For` sans être cru) ne suffit donc pas à ouvrir l'API. Décision du
propriétaire du 04/12/2026 : ainsi jusqu'au TLS.

Journal : `<préfixe> Protobuf API: <code> (<raison>)` (INFO) pour chaque refus des contrôles 2 à
4 et 6 à 9 ; le contrôle 5 garde les lignes de l'API JSON.

## 3. Messages

### 3.1 Forme

`Requete` porte **une** opération (`oneof`) ; `Reponse` porte le `statut`, la révision actuelle,
`demarrage` (identifiant de ce démarrage du caster, tiré au hasard, de 1 à 2⁶³ − 1) et,
selon l'opération, l'état (`lire_etat`), les rovers coupés (quarantaine, arrêt) ou le résultat du
rechargement (`appliquer_revision`). Quand une révision du hub est en vigueur (§ 6.1), toute
réponse porte aussi `revision_hub` (champ 7) ; sinon ce champ n'est pas écrit. Les numéros de champ et les valeurs des énumérations sont
ceux de `proto/caster_admin.proto` ; tout changement incompatible change de version d'API
(`/adm/api/pb/v2`).

| Opération | Champs | Effet |
|---|---|---|
| `lire_etat` (1) | — | rend `etat` : révision, quarantaines, arrêts d'urgence, journal des révisions (§ 6) |
| `quarantaine` (2) | `montage`, `active` | pose (`active: true`) ou lève une quarantaine (§ 4.1) |
| `arret_urgence` (3) | `montage`, `active` | pose ou lève un arrêt d'urgence (§ 4.2) |
| `appliquer_revision` (4) | `revision_attendue`, `demarrage_attendu`, `revision_hub` (facultatif) | relit la configuration si la révision actuelle et le démarrage sont ceux attendus (§ 6) ; avec `revision_hub`, contrôle d'abord toute la révision et l'adopte ou la refuse en bloc (§ 6.1) |

Champs ajoutés par le lot 9.3 (aucun numéro existant n'a changé ; un champ à 0, à faux ou vide
n'est pas écrit) :

| Message | Champ | Sens |
|---|---|---|
| `AppliquerRevision` | `revision_hub` (3, entier 64 bits) | numéro de la révision du hub à appliquer, de 1 à 2⁵³ − 1 (au-delà : 400, § 6.1) ; absent : comportement d'avant |
| `Reponse` | `revision_hub` (7) | révision du hub en vigueur après l'opération |
| `Reponse` | `fichiers_refuses` (8, liste de textes) | avec `STATUT_REVISION_INCOHERENTE` : fichiers en défaut |
| `Etat` | `revision_hub` (5) | révision du hub en vigueur |
| `Etat` | `modifie_localement` (6, booléen) | la configuration a été rechargée hors du hub depuis cette révision |
| `EntreeRevision` | `revision_hub` (8) | révision du hub en vigueur après ce rechargement |

| `statut` | Sens |
|---|---|
| `STATUT_OK` (1) | fait |
| `STATUT_DEJA_FAIT` (2) | l'état était déjà celui demandé : rien changé, aucun événement |
| `STATUT_REVISION_PERIMEE` (3) | la révision actuelle n'est pas `revision_attendue`, ou le caster a redémarré (`demarrage` n'est pas `demarrage_attendu`) : rien fait |
| `STATUT_RECHARGEMENT_REFUSE` (4) | `caster.yaml` illisible (ou mémoire) : tout gardé, révision inchangée |
| `STATUT_PLEIN` (5) | 1 024 noms déjà dans la liste : rien changé |
| `STATUT_ETAT_NON_ECRIT` (6) | fichier d'état impossible à écrire, ou mémoire : rien changé |
| `STATUT_MONTAGE_VIRTUEL` (7) | quarantaine ou arrêt **posé** sur un point de montage virtuel (ligne STR virtuelle : NEAR, NEAR4… ; ou `vbs_mountpoint`) : il n'a pas de source, rien changé (§ 4) |
| `STATUT_REVISION_INCOHERENTE` (8) | `appliquer_revision` avec `revision_hub` : la révision du hub n'est pas adoptée ; `fichiers_refuses` nomme les fichiers en défaut. Avec `RESULTAT_REFUSE` : refusée en bloc, **rien n'a changé** ; avec un autre résultat : appliquée en partie seulement (§ 6.1) |

**Nom de point de montage** : 1 à 100 octets, chacun de `0x21` à `0x7E`, sauf `/`, `?` et `;`.
Sinon 400. Le nom n'a pas besoin d'être dans la sourcetable ni vivant : une quarantaine peut être
posée avant que la source n'arrive.

### 3.2 Lecture bornée et encodage canonique

- Corps de 4 096 octets au plus (§ 2, contrôle 8), lu **en entier** avant toute lecture.
- `protobuf-c` lit le message avec un **allocateur à budget** : 64 Kio au plus pour tout ce
  qu'il alloue ; au-delà, la lecture échoue (400, journal `message needs too much memory to
  decode`). Un corps de 4 Kio de champs inconnus (gardés un par un par protobuf-c) l'atteint.
- Le message lu est **réécrit** par `protobuf-c` et doit redonner **exactement les mêmes
  octets**. Cela refuse : un champ inconnu (aux deux niveaux), un champ répété ou hors de
  l'ordre des numéros, deux opérations, une valeur par défaut écrite (`active: false` écrit),
  un entier écrit sur trop d'octets, une chaîne coupée par un octet nul. Un message a donc une
  seule écriture, et ce qui est journalisé est ce qui a été compris.

### 3.3 Vecteurs (hexadécimal)

| Message | Octets |
|---|---|
| `lire_etat` | `0a 00` |
| `quarantaine { montage: "BASE1", active: true }` | `12 09 0a 05 42 41 53 45 31 10 01` |
| `arret_urgence { montage: "BASE2", active: true }` | `1a 09 0a 05 42 41 53 45 32 10 01` |
| `arret_urgence { montage: "BASE2" }` (levée) | `1a 07 0a 05 42 41 53 45 32` |
| `appliquer_revision { revision_attendue: 3, demarrage_attendu: 42 }` | `22 04 08 03 10 2a` |
| `appliquer_revision { revision_attendue: 3, demarrage_attendu: 42, revision_hub: 7 }` | `22 06 08 03 10 2a 18 07` |
| `Reponse { statut: OK, revision: 4, rovers_coupes: 2 }` | `08 01 10 04 20 02` |
| `Reponse { statut: MONTAGE_VIRTUEL, revision: 2, demarrage: 300 }` | `08 07 10 02 30 ac 02` |
| `Reponse { statut: OK, revision: 3, resultat: COMPLET, revision_hub: 7 }` | `08 01 10 03 28 01 38 07` |
| `Reponse { statut: REVISION_INCOHERENTE, revision: 2, resultat: REFUSE, revision_hub: 5, fichiers_refuses: ["host.auth", "blocklist"] }` | `08 08 10 02 28 03 38 05 42 09 68 6f 73 74 2e 61 75 74 68 42 09 62 6c 6f 63 6b 6c 69 73 74` |

Refusés (400) : `12 09 0a 05 42 41 53 45 31 10 00` (défaut écrit), `12 09 10 01 0a 05 42 41 53 45 31`
(désordre), `0a 00 48 01` (champ inconnu), `22 02 18 00` (`revision_hub: 0` écrit : un numéro
absent ne s'écrit pas), `22 0d 08 03 10 2a 18 80 80 80 80 80 80 80 10` (`revision_hub: 2⁵³`,
au-delà de la borne, § 6.1), corps vide (sans opération). Ces vecteurs sont vérifiés par
`tests/test_api_pb.c`.

### 3.4 Code généré

`src/api/genere/caster_admin.pb-c.{c,h}` sont **versionnés** (note § 3 : construire le caster ne
demande aucun outil C++). Commande : `make protobuf` (vérifie que `protoc-c --version` dit
`protobuf-c 1.4.1`, puis `protoc-c --c_out=src/api/genere --proto_path=proto
proto/caster_admin.proto`). Ces fichiers sont compilés à part, en C11, avec les mêmes options de
durcissement et de sanitiseurs que la variante qui les lie, hors de `make normes` ; leur en-tête
est inclus en `-isystem`. Bibliothèque : `libprotobuf-c` 1.4.1 (`THIRD_PARTY.md`).

## 4. Opérations

Une quarantaine ou un arrêt **posé** sur un point de montage virtuel (ligne STR virtuelle, ou
`vbs_mountpoint`) est refusé : `STATUT_MONTAGE_VIRTUEL`, journal `Protobuf API: M is a virtual
mountpoint (no source), refused` ; la levée reste admise (`DEJA_FAIT` s'il n'y a rien à lever).

Chaque opération faite : fichier d'état réécrit **d'abord** (§ 5) ; s'il ne peut pas l'être,
rien ne change (`STATUT_ETAT_NON_ECRIT`, ligne ERR). Puis l'effet, une ligne de journal (INFO) et
un événement `admin.action` (§ 7).

### 4.1 Quarantaine

Un point de montage en quarantaine ne peut plus recevoir de source.

- Posée sur une base vivante : sa source est coupée (raison de fin `quarantaine`), ses rovers
  avec elle, comme pour une source partie (les rovers d'un point de montage virtuel vont vers une
  autre base). `rovers_coupes` : rovers coupés (hors virtuels). Journal : `Protobuf API:
  quarantine of M, source <préfixe> dropped`.
- Une source qui se présente ensuite, **avec le bon mot de passe** : refusée comme un point de
  montage pris ou non admis — `ERROR - Mount Point Taken or Invalid` en NTRIP 1, 404 en NTRIP 2.
  Journal : `source refused: M is in quarantine` ; événement `acces.refus` raison `quarantaine`.
  Un mot de passe faux reste un mot de passe faux (le refus n'en dit pas plus).
- Levée : les sources sont de nouveau acceptées.
- **Relais amont** (`relay`, `docs/extensions/relais-amont.md`) : une base servie par un relais
  est une source comme une autre (type `source` dans `/adm/api/v1/net`). Quarantaine posée sur
  son nom local : la connexion à l'amont est coupée (raison `quarantaine`), et le relais ne s'y
  reconnecte plus tant qu'elle dure (journal `relay L: local mountpoint in quarantine, not
  connecting` à chaque essai, toutes les `retry_delay_min` à `retry_delay_max` secondes ;
  revérifié quand l'amont répond). Levée : le relais reprend à son essai suivant. Un arrêt
  d'urgence sur un relais garde la connexion à l'amont, comme pour une source.

« Quarantaine d'une source » : quarantaine **d'un point de montage** (nom), ni adresse ni
compte (décision du 04/12/2026, § 9).

### 4.2 Arrêt d'urgence

Le flux d'une base n'est plus servi aux rovers ; la **source n'est pas coupée** (elle continue
d'envoyer, rien n'est relayé).

- Posé : chaque rover abonné est coupé (raison de fin `arret_urgence`, journal `dropping due to
  emergency stop of M`), sauf les rovers d'un point de montage virtuel, envoyés vers la base
  candidate suivante (`rover.bascule` raison `base_ecartee`). La base n'est plus candidate NEAR,
  n'est plus listée comme vivante dans la sourcetable servie, et un nouveau rover sur ce point
  de montage reçoit **la réponse d'une base absente** (journal : `M is under emergency stop, not
  served`).
- `/adm/api/v1/virtual` (si `virtual_api`) montre la base avec `exclusion: "emergency_stop"`
  (`admin-api.md` § 6.2) ; cette valeur n'apparaît que si un arrêt est posé.
- Posé sur un nom sans source : tient, et s'applique dès que la source arrive.
- Levé : la base est de nouveau servie et candidate.

## 5. Fichier d'état

### 5.1 Forme

Texte ASCII, fins de ligne `\n` (la dernière comprise) :

```
caster-api-etat-1
quarantaine BASE2
arret BASE1
```

En-tête exact ; puis une ligne `quarantaine NOM` par quarantaine, puis une ligne `arret NOM` par
arrêt d'urgence, chacune rangée par nom (ordre des octets) à l'écriture. À la lecture : aucun
autre mot, aucune ligne vide, aucun doublon, noms admis (§ 3.1), 1 024 noms au plus par liste,
taille bornée. Le fichier ne porte aucun secret.

Avec une révision du hub en vigueur (§ 6.1), deux lignes de plus, **juste après l'en-tête et dans
cet ordre** :

```
caster-api-etat-1
revision_hub 41
modifie_localement
quarantaine BASE2
arret BASE1
```

- `revision_hub N` : `N` en décimal, de 1 à 2⁶⁴ − 1, sans zéro de tête ni signe. Deuxième ligne du
  fichier seulement. Le caster n'y écrit jamais plus de 2⁵³ − 1 (l'API refuse au-delà, § 6.1) ;
  un plus grand numéro, écrit à la main, est lu tel quel (l'événement le plafonne à 2⁵³ − 1).
- `modifie_localement` : mot seul, admis seulement en troisième ligne, juste après la ligne
  `revision_hub` ; présent quand la configuration a été rechargée hors du hub depuis.
- Ailleurs, en double, dans l'autre ordre, ou avec un numéro refusé (0, `07`, 2⁶⁴ et plus) : le
  fichier est illisible (§ 5.3).
- Sans révision du hub, aucune des deux lignes n'est écrite : le fichier est, octet pour octet,
  celui d'avant ce lot.

### 5.2 Écriture

À chaque opération faite : texte complet écrit dans `<chemin>.tmp` (créé en `O_EXCL`, droits
0600, reste d'une écriture interrompue supprimé d'abord), `fsync`, `rename` sur le chemin, puis
`fsync` du dossier (raté : WARNING, l'opération est faite).

### 5.3 Lecture au démarrage

- **Absent**, dans un dossier qui existe : état vide (premier démarrage, ou fichier effacé),
  dit en **WARNING** (`Protobuf API: state file F absent, starting with no quarantine and no
  emergency stop`) : un arrêt posé avant serait oublié.
- **Absent, et son dossier aussi** : chemin faux ou disque non monté ; l'état écrit ensuite
  serait perdu, et un état existant ailleurs ignoré. Traité comme un fichier illisible : **le
  caster refuse de démarrer** (raison `fichier absent et dossier D introuvable`).
- Lu en `O_NOFOLLOW` ; il doit être un **fichier ordinaire** appartenant à **l'utilisateur du
  caster**, **sans droit pour le groupe ni les autres** (0600), et lisible (§ 5.1).
- **Illisible** (droits, propriétaire, forme) : **le caster refuse de démarrer** (code 1),
  journal `Protobuf API: state file F unreadable (raison[, line N]), refusing to start` (ERR) et
  sortie d'erreur. **Décision du propriétaire du 04/12/2026** (note § 3 et § 7.2) : un caster
  qui ne sait plus quels flux étaient arrêtés ne sert rien plutôt que de servir un flux suspect.

L'état tient après un rechargement (il n'est pas relu) et après un redémarrage (il est relu).

## 6. Révision de configuration

- La révision est le compteur de rechargements acceptés depuis le démarrage (0 au démarrage),
  celui des événements `config.revision` (`evenements.md` § 4.6). Elle repart de 0 à chaque
  démarrage : c'est le couple (`demarrage`, `revision`) qui nomme une configuration, unique d'un
  démarrage à l'autre. `demarrage` est tiré au hasard au démarrage (OpenSSL `RAND_bytes`) ; il
  n'est écrit nulle part.
- `appliquer_revision { revision_attendue: R, demarrage_attendu: D }` : si le caster a
  redémarré (`D` n'est pas son `demarrage`), ou si la révision actuelle n'est pas `R`,
  `STATUT_REVISION_PERIMEE` (rien fait ; journal `another start of the caster expected, nothing
  done` ou `revision R expected, current is …, nothing done`). Un client lit donc d'abord l'état
  (`lire_etat`), qui donne les deux. Sinon, la configuration est relue **comme par SIGHUP** (mêmes fichiers, mêmes règles,
  même `config.revision`), et la réponse dit `resultat` : `COMPLET`, `PARTIEL` (des fichiers en
  erreur gardés) ou, si `caster.yaml` est illisible, `STATUT_RECHARGEMENT_REFUSE` /
  `RESULTAT_REFUSE`. C'est un **rechargement à contrôle optimiste** : deux exploitants ne
  rechargent pas l'un sur l'autre sans le savoir.
- **Journal des révisions** : en mémoire, les **64** derniers rechargements (SIGHUP, API Protobuf
  et `POST /adm/api/v1/reload` de l'API JSON, refusés compris), du plus ancien au plus récent :
  révision après le rechargement, heure (ms UTC), origine (`SIGNAL`, `API` pour
  `appliquer_revision`, `API_JSON` pour le `reload` de l'API JSON : valeur 3 ajoutée à
  `Origine`, compatible avec les clients qui ne la connaissent pas), résultat, points de montage ajoutés et retirés, fichiers gardés (les huit noms de `fichiers_gardes` de `evenements.md` § 3, `certificat_tls`, `wasm_regle` et `wasm_filtre` compris ; aucun coupé).
  **Aucun contenu de fichier**, ni mot de passe, ni empreinte, ni nom de compte. Perdu au
  redémarrage.
- **Retour à une révision précédente : hors du caster.** Décision du propriétaire du
  04/12/2026 : le back-office du hub écrit les fichiers de configuration. Le caster ne garde ni
  n'écrit aucune copie de ses fichiers ; le hub remet les fichiers d'une révision précédente
  (avec les garde-fous de la note : confirmation, aucun assouplissement d'accès sans elle), puis
  appelle `appliquer_revision`.

### 6.1 Révision donnée par le hub (`revision_hub`)

Lot 9.3 de `conception-secours.md` (§ 3.1). Le hub prépare une **révision complète** : il écrit
sur le disque de la machine du caster `caster.yaml` et les fichiers qu'il nomme (sourcetable,
`source.auth`, `host.auth`, blocklist, comptes des rovers, certificats, modules), puis appelle
`appliquer_revision` avec le **numéro** de cette révision. L'API ne transporte que le numéro ;
la révision, ce sont les fichiers. Deux casters qui reçoivent les mêmes fichiers et le même numéro
montrent le même numéro : c'est ce que le hub compare.

`appliquer_revision { revision_attendue: R, demarrage_attendu: D, revision_hub: N }`, avec `N`
de 1 à **2⁵³ − 1** (9 007 199 254 740 991). Au-delà, la requête est **refusée dès sa lecture** :
400, journal `Protobuf API: 400 (hub revision above 2^53 - 1)` (INFO) ; rien n'est contrôlé ni
changé (décision du propriétaire du 06/12/2026). La borne est celle des entiers d'un événement
(`evenements.md` § 3) et des nombres à virgule (métriques lues par Prometheus, JSON) : le numéro
se lit exact partout. Une requête mal écrite reste « non canonique », même avec un numéro trop
grand.

1. **Contrôles d'avant** : démarrage et révision attendus (sinon `STATUT_REVISION_PERIMEE`).
2. **Contrôle préalable, sans rien changer** : `caster.yaml` est relu ; les certificats de
   **toutes** les écoutes TLS sont relus ; chaque fichier que le rechargement relirait
   (sourcetable, `host.auth`, `source.auth`, blocklist, comptes des rovers) est lu dans un objet
   à part, puis libéré ; chaque module WebAssembly est lu, son empreinte SHA-256 comparée à
   celle de `caster.yaml`, puis il est **vraiment chargé** dans le moteur, à part, et aussitôt
   libéré (le moteur est démarré pour cela s'il ne l'était pas, puis arrêté ; les modules en
   service ne sont pas touchés, aucun compteur ni événement ne bouge). Un module à l'empreinte
   juste mais impossible à charger est donc refusé ici, qu'un module précédent soit en place ou
   non. Ce que le contrôle ne peut pas savoir sans effet : si une écoute s'ouvrira. **Un seul
   défaut** et la révision est **refusée en bloc** : `STATUT_REVISION_INCOHERENTE`,
   `RESULTAT_REFUSE`, `fichiers_refuses` = les fichiers en défaut. Rien n'est changé : ni la
   configuration, ni les fichiers servis, ni `revision`, ni `revision_hub`, ni le fichier d'état.
   Une entrée `REFUSE` au journal des révisions, l'événement `config.revision`
   `rechargement_refuse`, et au journal du caster une ligne ERR par fichier puis une ligne ERR
   pour la révision (§ 8).
3. **Sinon, rechargement normal** (comme par SIGHUP).
   - Tout a été appliqué (`RESULTAT_COMPLET`, toutes les écoutes ouvertes) : la révision du hub
     est **adoptée**. Elle est écrite dans le fichier d'état **avant** d'être servie en mémoire,
     `modifie_localement` repasse à faux, `STATUT_OK`, `revision_hub: N` dans la réponse.
   - Le fichier d'état ne peut pas être écrit : `STATUT_ETAT_NON_ECRIT`. La configuration a été
     rechargée, mais la révision du hub **n'est pas adoptée** (ligne ERR).
   - Un fichier a changé entre le contrôle et le rechargement, un module configuré n'est pas
     chargé (**même s'il n'y avait pas de module précédent à garder**), une écoute ne s'ouvre
     pas, ou les filtres `rtcm_filter` n'ont pas pu être réglés (mémoire) : la révision n'a été
     appliquée qu'**en partie**. Elle n'est pas adoptée : `STATUT_REVISION_INCOHERENTE`,
     `resultat` celui du rechargement (`PARTIEL` si un fichier précédent a été gardé, sinon
     `COMPLET`), `fichiers_refuses` = les fichiers gardés, plus `wasm_regle` ou `wasm_filtre`
     pour un module non chargé sans précédent, plus `caster.yaml` pour une écoute non ouverte ou
     des filtres non réglés (ses clés `listen` ou `rtcm_filter` n'ont pas pu être suivies). Hors
     du hub, ces cas ne changent rien au rechargement : mêmes `fichiers_gardes`, même résultat,
     mêmes événements qu'avant.
   - `caster.yaml` devenu illisible entre le contrôle et le rechargement :
     `STATUT_RECHARGEMENT_REFUSE`, tout est gardé (comme sans `revision_hub`).
4. **Le même numéro renvoyé est accepté** (la configuration est relue, le fichier d'état n'est pas
   réécrit). **Un numéro plus petit aussi** : un retour arrière est une révision décidée par le
   hub ; le contrôle optimiste (point 1) protège déjà d'une requête périmée.

`fichiers_refuses` : les noms de `fichiers_gardes` (`sourcetable`, `source.auth`, `host.auth`,
`blocklist`, `rover_auth`, `certificat_tls`, `wasm_regle`, `wasm_filtre`), plus `caster.yaml` ;
neuf au plus, chacun une seule fois. Quand `caster.yaml` est illisible, il est seul dans la
liste (les autres fichiers ne peuvent pas être contrôlés sans lui).

**Rechargement hors du hub.** Quand une révision du hub est en vigueur et qu'un rechargement
accepté ne l'adopte pas — SIGHUP, `POST /adm/api/v1/reload`, `appliquer_revision` sans
`revision_hub`, ou une révision du hub appliquée en partie —, la configuration servie n'est plus
sûrement celle du hub : `modifie_localement` passe à vrai (écrit dans le fichier d'état), avec une
ligne WARNING, **une seule fois** par passage à vrai. La prochaine révision du hub adoptée le
remet à faux. Si le fichier d'état ne peut pas être écrit, le drapeau est levé en mémoire quand
même (ligne ERR). Sans révision du hub en vigueur : rien, pas une ligne ni un octet de plus.
Un rechargement **refusé** (`caster.yaml` illisible) ne change rien : le drapeau ne bouge pas.

**À savoir (limites connues).**

- **Clés lues au démarrage seulement.** `events_*`, `protobuf_api*`, `log`, `access_log` et
  `clickhouse_*` ne sont pas appliquées par un rechargement (une ligne WARNING
  `… keys changed: restart the caster to apply them` le dit, `journaux.md`). Une révision du hub
  qui les change est **adoptée quand même** : le numéro dit que les fichiers de la révision sont
  ceux qui ont été relus, pas que ces clés-là sont en service. Pour elles, le hub doit redémarrer
  le caster. De même, les clés `proxy` (et leur `filter_file`) sont sans effet à cette étape :
  elles ne sont ni contrôlées ni appliquées.
- **Fichier d'état non écrit, puis redémarrage.** Après `STATUT_ETAT_NON_ECRIT`, la configuration
  de la nouvelle révision est servie, mais le fichier d'état porte encore l'ancienne, sans
  `modifie_localement` (le drapeau n'est levé qu'en mémoire). Si le caster redémarre avant que le
  hub ait renvoyé la révision, il annonce l'ancien numéro « non modifié » alors qu'il sert les
  fichiers de la nouvelle. Le hub, qui a reçu `STATUT_ETAT_NON_ECRIT`, doit renvoyer la révision
  jusqu'à `STATUT_OK` et ne pas se fier au numéro montré entre-temps.
- **Retour à une version du caster d'avant ce lot.** Elle ne connaît pas les lignes
  `revision_hub N` et `modifie_localement` : elle refuse de démarrer sur un fichier d'état qui les
  porte (lecture stricte, § 5.3). Pour revenir en arrière : retirer ces deux lignes du fichier
  d'état (les lignes `quarantaine` et `arret` restent), puis démarrer l'ancienne version.

**Où la révision du hub se voit** : `lire_etat` (`Etat.revision_hub`, `Etat.modifie_localement`,
`EntreeRevision.revision_hub`) ; toute réponse (`Reponse.revision_hub`) ; les métriques
`caster_config_revision` et `caster_config_modified_locally` (`metrics.md` § 3.6) ; le champ
`revision_hub` de l'événement `config.revision` (`evenements.md` § 4.6). Elle est gardée dans le
fichier d'état (§ 5.1) et **relue au redémarrage** (ligne INFO, § 8).

Aucune clé nouvelle dans `caster.yaml`.

## 7. Événements

Type `admin.action`, module `api` (`evenements.md` § 4.9) : un par opération **faite**, avec
`connexion`, `montage`, `adresse` (empreinte), `compte` (empreinte de `admin_user`),
`rovers_coupes`, `revision`. Raisons : `quarantaine_posee`, `quarantaine_levee`,
`arret_urgence_pose`, `arret_urgence_leve`, `revision_appliquee`.

Raisons ajoutées aux types existants : `source.down` / `quarantaine`, `rover.disconnect` /
`arret_urgence`, `acces.refus` / `quarantaine`. Dans la page des métriques, elles ont leurs propres
étiquettes (`metrics.md` § 4.2 et § 4.3), la PR 61 étant fusionnée (décision du § 9, point 7).

## 8. Journal

| Cas | Ligne | Niveau |
|---|---|---|
| démarrage | `Protobuf API: N quarantine(s), M emergency stop(s)` | INFO |
| démarrage sans fichier d'état | `Protobuf API: state file F absent, starting with no quarantine and no emergency stop` | WARNING |
| pas de hasard au démarrage | `Protobuf API: no random source, refusing to start` | ERR |
| point de montage virtuel | `<préfixe> Protobuf API: M is a virtual mountpoint (no source), refused` | INFO |
| fichier d'état illisible | `Protobuf API: state file F unreadable (…), refusing to start` | ERR |
| refus HTTP | `<préfixe> Protobuf API: <code> (<raison>)` | INFO |
| quarantaine | `<préfixe> Protobuf API: quarantine of M set` / `lifted` / `, source <préfixe> dropped` | INFO |
| arrêt d'urgence | `<préfixe> Protobuf API: emergency stop of M set (N rover(s) dropped)` / `lifted …` | INFO |
| révision | `<préfixe> Protobuf API: configuration revision R applied` ; `… revision R expected, current is C, nothing done` ; `… another start of the caster expected, nothing done` | INFO |
| fichier non écrit | `<préfixe> Protobuf API: can't write state file F (…), nothing changed` | ERR |
| clés changées au rechargement | `protobuf_api keys changed: restart the caster to apply them` | WARNING |
| révision du hub relue au démarrage (§ 6.1) | `Protobuf API: hub revision N in force` ; avec le drapeau : `… in force (locally modified)` | INFO |
| révision du hub adoptée | `Protobuf API: hub revision N in force` (puis la ligne `configuration revision R applied`) | INFO |
| contrôle préalable : fichier en défaut | `Hub revision check: F refused (line L: raison)` ; `Hub revision check: F refused (out of memory)` ; `Hub revision check: TLS listener IP port P refused (fichier: raison)` ; `Hub revision check: WASM <hook> F refused: raison` | ERR |
| révision du hub refusée en bloc | `<préfixe> Protobuf API: hub revision N refused as a whole (K file(s) in error), nothing changed` | ERR |
| révision du hub appliquée en partie | `<préfixe> Protobuf API: hub revision N applied in part only (K file(s) in error), not adopted` | ERR |
| révision du hub non adoptée (fichier d'état) | `Protobuf API: can't write state file F (…), configuration reloaded, hub revision not adopted` puis `Protobuf API: hub revision N not adopted (state file not written)` ; si une révision M était en vigueur sans drapeau, la seconde ligne finit par `, hub revision M marked as locally modified in memory only` (pas de seconde écriture du fichier) | ERR |
| rechargement hors du hub (SIGHUP, API JSON, `appliquer_revision` sans numéro) | `Protobuf API: configuration reloaded outside the hub, hub revision N marked as locally modified` | WARNING |
| révision du hub N appliquée en partie, une révision M en vigueur sans drapeau | `Protobuf API: hub revision N applied in part only, hub revision M marked as locally modified` | WARNING |
| drapeau `modifie_localement` non écrit au fichier d'état | `Protobuf API: can't write state file F (…), locally modified flag kept in memory only` (sans préfixe) | ERR |
| écoute `no_adm` | `<préfixe> administration API refused on this listener` (ligne de l'API JSON) | INFO |
| relais amont en quarantaine | `relay L: local mountpoint in quarantine, not connecting` ; `<préfixe> relay L: local mountpoint in quarantine, retrying later` | INFO |

Jamais le corps d'une requête, jamais l'en-tête `Authorization`.

## 9. Décisions du propriétaire (04/12/2026) et suites

1. **Droit** : le seul compte `admin_user` pour l'instant ; un droit fort à part viendra dans un
   lot suivant (avec un format nouveau de comptes d'administration).
2. **Fichier d'état illisible** : le caster refuse de démarrer (§ 5.3).
3. **Révisions** : journal de 64 entrées en mémoire ; le back-office du hub écrit les fichiers
   de configuration, et le retour arrière se fait par lui (§ 6).
4. **Noms** gardés : `/adm/api/pb/v1`, `protobuf_api`, `protobuf_api_state_file`.
5. **Quarantaine** par nom de point de montage seulement (pas par adresse ni par compte).
6. **Machine même seulement** jusqu'au TLS (étape 9). Le TLS des écoutes est maintenant dans
   `main` ; l'API reste servie à la machine même seulement, en clair comme en TLS. **À décider
   par le propriétaire** : l'ouvrir aux autres machines sur une écoute TLS (et laquelle).
7. **Métriques** : `quarantaine` et `arret_urgence` ont leurs propres étiquettes (la PR 61 est
   fusionnée) : `caster_disconnects_total{type="source",reason="quarantaine"}`,
   `{type="client",reason="arret_urgence"}`, `caster_access_refusals_total{reason="quarantaine"}`.
8. Opérations de l'API JSON en Protobuf : non faites (pas demandées pour ce lot).
9. **Contrôle d'accès** (fusion de `main`, PR 65) : celui de l'API JSON, seul pour toutes les
   pages d'administration (`admin_controler`) ; l'API Protobuf n'a plus de contrôle à elle.
