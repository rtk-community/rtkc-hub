# Contrat : événements du cœur (prise locale, puis NATS)

État : étape 5, 01/12/2026, **proposé** (format nouveau, absent de l'ancien caster) ; mis en œuvre par
`src/evt/` et `src/ntrip/evenements.c` (essais : `tests/test_evt.c`, `tests/evenements.py`,
`fuzz/fuzz_evt.c`). Ce contrat fixe ce
que le caster écrit sur sa prise d'événements, et donc ce que `caster-nats` publie vers NATS.
Règles de fond : [`../extensions/modules-externes.md`](../extensions/modules-externes.md) § 1
(règles communes, surtout la règle 7 sur les données personnelles), § 2 (NATS) et § 7.1
(durées). `caster-nats` : [`../extensions/caster-nats.md`](../extensions/caster-nats.md).

**Compatibilité.** Sans la clé `events_socket` dans `caster.yaml`, le module est éteint : aucune
prise, aucun fichier de clé, aucune ligne de journal de plus, et le banc reste identique (§ 1,
règle 1 de la note). L'ancien caster ne connaît pas ces clés et refuse de démarrer avec elles.

## 1. Clés de `caster.yaml`

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `events_socket` | chemin | absente : pas de prise (module éteint sans `events_gelf` ni `clickhouse_url`) | prise Unix où le caster écrit ses événements ; relatif au dossier de `caster.yaml` |
| `events_gelf` | `a.b.c.d:port` ou `[IPv6]:port` | absente : pas de GELF | chaque événement envoyé aussi en GELF 1.1 sur UDP : [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 2 |
| `events_key_file` | chemin | **obligatoire** avec `events_socket`, `events_gelf` ou `clickhouse_url` | fichier des clés d'empreinte (§ 5) ; relatif au dossier de `caster.yaml` |
| `events_name` | 1 à 32 caractères `a-z`, `0-9`, `_`, `-` | **obligatoire** avec `events_socket`, `events_gelf` ou `clickhouse_url` | nom du caster dans les événements et les sujets NATS (`caster.<nom>.…`) |
| `events_totals_period` | entier (s), 3 600 à 86 400 | 3 600 | durée d'une période des totaux de rovers (§ 4.7) ; sans effet sans `events_socket` |

- `events_key_file` ou `events_name` sans `events_socket`, `events_gelf` ni `clickhouse_url` :
  erreur de configuration (un réglage qui ne servirait à rien ne doit pas passer inaperçu). Avec
  `events_gelf` seule, les événements sont construits et envoyés en GELF, sans prise (lignes et
  métriques de la prise absentes ou à 0).
- Les mêmes événements peuvent aussi être écrits dans ClickHouse (`clickhouse_url`, avec ou sans
  la prise) : [`../extensions/clickhouse.md`](../extensions/clickhouse.md). Sans `events_socket`,
  aucune prise n'est ouverte et l'événement `config.revision` `prise_connectee` n'existe pas.
- Ces cinq clés sont lues **au démarrage seulement**. Changées au rechargement (SIGHUP), elles
  sont gardées telles qu'au démarrage, avec une ligne WARNING
  `events_* keys changed: restart the caster to apply them`.

## 2. La prise

- **Type** : prise Unix `SOCK_SEQPACKET` : un événement = un message, jamais coupé ni collé à un
  autre. Le caster est le **client** : `caster-nats` crée la prise et écoute ; le caster s'y
  connecte.
- **Dossier** : celui de `events_socket` doit appartenir à l'utilisateur effectif du caster et
  n'avoir aucun droit pour le groupe ni les autres (0700). Sinon, le caster ne se connecte pas
  (WARNING, § 7) : seul un programme qui tourne sous le même utilisateur peut créer la prise.
- **Programme d'en face** : après la connexion, le caster lit `SO_PEERCRED` (Linux seulement :
  hors POSIX, justifié en tête de `src/evt/prise.c`) ; si l'utilisateur
  d'en face n'est pas le sien, il ferme la prise (WARNING, § 7) et réessaie plus tard.
- **Écriture** : non bloquante (prise en `O_NONBLOCK`, `send` avec `MSG_NOSIGNAL`), un appel par
  événement. Prise absente, pas encore connectée, pleine (`EAGAIN`) ou en erreur : **l'événement
  est jeté et compté**, jamais gardé ni réessayé. Le service NTRIP n'attend jamais la prise.
- **Reconnexion** : au plus une tentative par seconde, par une minuterie de la boucle (jamais
  dans le chemin d'une connexion NTRIP). Connexion refusée, fichier absent, `EPIPE` ou
  `ECONNRESET` : la prise est fermée, la tentative suivante a lieu une seconde après.
- **Sens unique** : le caster ne lit rien sur la prise ; `caster-nats` n'y écrit rien.
- **Taille** : 2 048 octets au plus par événement. Les champs sont bornés (§ 3) pour que cette
  taille ne soit jamais atteinte ; un événement qui la dépasserait serait jeté et compté.

## 3. Forme commune

Un objet JSON compact (RFC 8259) sur une ligne, sans fin de ligne, **champs toujours dans l'ordre
ci-dessous** (communs, puis ceux du type, puis `cle` et `preuve` en dernier). Un champ sans valeur
est **absent**, jamais `null`.

| Champ | Type | Sens |
|---|---|---|
| `v` | entier | version du format : `1` |
| `type` | texte | `source.up`, `source.down`, `rover.connect`, `rover.disconnect`, `rover.bascule`, `acces.refus`, `acces.ban`, `acces.unban`, `config.revision`, `alerte`, `rovers.totaux`, `relais.refus`, `admin.action`, `wasm.regle`, `wasm.filtre` |
| `caster` | texte | `events_name` |
| `instance` | 16 chiffres hexadécimaux | tirés au hasard au démarrage : distingue deux vies du caster |
| `seq` | entier ≥ 1 | numéro de l'événement dans cette instance, +1 à chaque événement **construit**, qu'il soit écrit ou jeté : un trou dans `seq` montre des événements jetés |
| `heure` | texte | heure UTC de l'événement, `AAAA-MM-JJTHH:MM:SS.mmmZ` |
| `source_module` | texte | partie du cœur qui a décidé : `ntrip`, `acces`, `config`, `evt`, `api` (API d'administration en Protobuf, § 4.9), `wasm` (modules WebAssembly, § 4.10) |
| `reason_code` | texte | raison, dans la liste fermée du type (§ 4) |
| … | | champs propres au type (§ 4) |
| `cle` | 8 chiffres | date de création `AAAAMMJJ` de la clé qui a servi aux empreintes et à la preuve (§ 5) |
| `preuve` | 64 chiffres hexadécimaux | empreinte de preuve de l'événement (§ 5.3) |

Champs propres aux types, tous bornés. **Ordre unique** : dans tout événement, les champs
propres présents sont écrits dans l'ordre de ce tableau, de haut en bas (`octets_recus` avant
`octets_envoyes`, `duree_s` avant `echecs`, `montages_ajoutes` avant `montages_retires`, `nombre` avant `statut`, `crochet` avant `cause`, `cause` avant `revision_hub`), quel
que soit l'ordre où le § 4 les nomme ; la preuve (§ 5.3) porte sur ces octets exacts.

| Champ | Type | Sens |
|---|---|---|
| `connexion` | entier | numéro de la connexion, le même que dans les journaux (`journaux.md` § 1) : relie un événement à ses lignes de journal, sur la machine seulement |
| `role` | texte | `rover` ou `source` |
| `montage` | texte | point de montage, 128 octets au plus (coupé au-delà) |
| `protocole` | texte | `ntrip1` (`SOURCE`, ou `GET` sans `Ntrip-Version: Ntrip/2.0`) ou `ntrip2` |
| `chunked` | booléen | source en `Transfer-Encoding: chunked` |
| `adresse` | 64 hex | empreinte HMAC de l'adresse IP du client (§ 5.2) ; jamais l'adresse en clair |
| `compte` | 64 hex | empreinte HMAC du nom de compte (§ 5.2) ; absent quand aucun nom n'a été donné ou lu |
| `duree_ms` | entier | durée de la session, horloge monotone |
| `octets_recus`, `octets_envoyes` | entier | volume de la session : octets lus de la source (avant le décodage chunked) ; octets confiés à l'envoi vers le rover (ceux d'une file jetée pour retard compris) |
| `rovers_coupes` | entier | rovers fermés parce que leur source est partie ; `admin.action` : rovers fermés par l'opération (§ 4.9) |
| `duree_s`, `echecs` | entier | durée d'un bannissement, échecs qui l'ont causé |
| `fin` | texte | heure UTC de fin d'un bannissement, même forme que `heure` |
| `revision` | entier | rechargements acceptés depuis le démarrage (0 au démarrage) |
| `jetes` | entier | événements jetés depuis la dernière connexion réussie de la prise |
| `fichiers_gardes` | liste de textes | fichiers relus en erreur et gardés tels qu'avant : `sourcetable`, `source.auth`, `host.auth`, `blocklist`, `rover_auth`, `certificat_tls` (chaîne ou clé d'une écoute TLS, étape 9 : un seul `certificat_tls` pour toutes les écoutes), `wasm_regle` (module de la règle d'accès, étape 8), `wasm_filtre` (un ou plusieurs modules de filtre RTCM : un seul `wasm_filtre`) ; 8 au plus |
| `montages_ajoutes`, `montages_retires` | entier | points de montage ajoutés ou retirés de `sourcetable.dat` |
| `periode` | texte | début (UTC, même forme que `heure`) de la période des totaux (§ 4.7) |
| `resolution` | entier | `2` : case de 0,01° ; `1` : case de 0,1° (§ 4.7) |
| `lat`, `lon` | texte | coin sud-ouest de la case, en degrés décimaux, `resolution` chiffres après le point (`48.85`, `-0.01`, `-33.9`) (§ 4.7) |
| `nombre` | entier | `alerte` : cas de cette raison depuis l'alerte précédente de même raison, celle-ci comprise (§ 4.6) ; `rovers.totaux` : rovers distincts de la case, 5 au moins (§ 4.7) ; `wasm.*` : erreurs de même module et même raison depuis l'événement précédent, celle-ci comprise (§ 4.10) |
| `statut` | entier | `relais.refus` : statut HTTP rendu par le caster amont (100 à 999, autre que 200) (§ 4.8) |
| `crochet` | texte | `alerte` `wasm_erreurs` et `wasm_mis_de_cote` : module de l'erreur qui la lève, `regle_acces` ou `filtre_rtcm` (§ 4.6) |
| `cause` | texte | `alerte` `wasm_erreurs` et `wasm_mis_de_cote` : raison de cette erreur, de la liste du § 4.10 (`piege`, `plafond_instructions`…) |
| `revision_hub` | entier | `config.revision` : numéro de la révision donnée par le hub qui est en vigueur (`admin-protobuf.md` § 6.1) ; absent sans révision du hub. L'API refuse tout numéro au-delà de 2⁵³ − 1 ; seul un fichier d'état écrit à la main peut en porter un plus grand, écrit alors 2⁵³ − 1 (borne des entiers d'un événement) |

**Texte** : tout octet hors de `0x20`-`0x7E`, ainsi que `"` et `\`, est écrit `\u00XX` (valeur de
l'octet) : le JSON reste en ASCII, toujours valide, et un client ne peut pas y glisser de quoi
tromper un lecteur. Nombres : entiers décimaux de 0 à 2⁵³ − 1.

## 4. Les événements

Grain : **un événement par décision**, comme les lignes du journal ; jamais plus fin (pas un
événement par paquet RTCM ni par GGA). Aucun événement ne porte de position d'un rover, de GGA, de mot de
passe, d'empreinte de mot de passe ni d'en-tête `Authorization` ; seul `rovers.totaux` (§ 4.7)
porte des cases, comptées sur 5 rovers au moins.

### 4.1 `source.up` — `ntrip`

Source acceptée (ligne `livesource … created RUNNING`). `reason_code` : `source_acceptee`, ou
`relais_connecte` pour un relais amont dont le flux commence
([`../extensions/relais-amont.md`](../extensions/relais-amont.md) ; `adresse` : celle de l'amont ;
`protocole` et `chunked` : ceux de la réponse de l'amont ; jamais de `compte`).
Champs : `connexion`, `montage`, `protocole`, `chunked`, `adresse`, `compte` (nom de l'en-tête
`Authorization` en NTRIP 2 ; absent en NTRIP 1, qui n'a qu'un mot de passe).

### 4.2 `source.down` — `ntrip`

Source partie (ligne `Unregistered livesource …`). Champs : `connexion`, `montage`, `adresse`,
`compte`, `duree_ms`, `octets_recus`, `rovers_coupes`.

| `reason_code` | Cas (ligne du journal) |
|---|---|
| `fin_lue` | `Connection closed (EOF)` |
| `erreur_connexion` | `Got an error on connection: …` |
| `delai_lecture` | `ntripsrv read timeout` (`source_read_timeout`) |
| `chunked_illisible` | `failed chunk_len: …` |
| `memoire` | `out of memory` |
| `arret` | arrêt du caster (SIGTERM) |
| `relais_retire` | relais amont retiré ou changé au rechargement (`relay L: removed or changed by the configuration`) |
| `coupure_admin` | coupée par `POST /adm/api/v1/drop` (aucune ligne au journal, comme l'ancien caster ; `admin-api.md` § 2.5) |
| `quarantaine` | point de montage mis en quarantaine par l'API Protobuf (`admin-protobuf.md` § 4.1) : `Protobuf API: quarantine of …, source … dropped` |
| `adresse_bloquee` | adresse bloquée par la liste de blocage rechargée, avec `blocklist_drop_on_reload` (`auth.md` § 4.2) : `address blocked by the blocklist after reload, dropping` |
| `autre` | toute autre fin (ne devrait pas arriver ; un essai vérifie qu'aucun cas connu n'y tombe) |

Un relais amont qui perd son amont prend les raisons des sources : `fin_lue` (`upstream closed
the connection`, fin du flux chunked), `delai_lecture` (`upstream silent for N s`),
`erreur_connexion`, `chunked_illisible`, `memoire`, `arret`.

### 4.3 `rover.connect` et `rover.disconnect` — `ntrip`

`rover.connect` : rover abonné à une base (ligne `subscription done to …`),
`reason_code` `rover_abonne`. Champs : `connexion`, `montage`, `protocole`, `adresse`, `compte`
(seulement avec `rover_auth_file`, nom du compte accepté).
Un rover sur un point de montage virtuel (`NEAR`) n'a pas d'événement avant le choix d'une
base : son `rover.connect` est écrit au premier choix (ligne `Switching virtual source from
(null) to …`), avec `montage` = le point de montage **demandé** (`NEAR`), jamais la base
choisie ; son `rover.disconnect` aussi.

`rover.disconnect` : fin d'un rover qui a eu son `rover.connect`, et seulement lui. Champs :
`connexion`, `montage`, `adresse`, `compte`, `duree_ms`, `octets_envoyes`.

| `reason_code` | Cas (ligne du journal) |
|---|---|
| `fin_lue` | `Connection closed (EOF)` |
| `erreur_connexion` | `Got an error on connection: …` |
| `inactif` | `last_send: … dropping` (`idle_max_delay`) |
| `retard` | `dropping due to backlog len …` (`backlog_evbuffer`) |
| `source_partie` | `dropping due to closed source` |
| `plus_autorise` | `rover session no longer allowed after reload, dropping` |
| `gga_trop_longue` | `client line exceeds 512 bytes` |
| `memoire` | `out of memory …` |
| `arret` | arrêt du caster |
| `coupure_admin` | coupé par `POST /adm/api/v1/drop` (aucune ligne au journal ; `admin-api.md` § 2.5) |
| `adresse_bloquee` | adresse bloquée par la liste de blocage rechargée, avec `blocklist_drop_on_reload` (`auth.md` § 4.2) : `address blocked by the blocklist after reload, dropping` (un rover d'une autre adresse sur la base coupée : `source_partie`) |
| `arret_urgence` | arrêt d'urgence de sa base par l'API Protobuf (`admin-protobuf.md` § 4.2) : `dropping due to emergency stop of …` ; un rover d'un point de montage virtuel n'est pas coupé, il bascule (`base_ecartee`) |
| `autre` | toute autre fin (même règle qu'au § 4.2) |

**Aucune position** : ni la GGA, ni la base choisie par la position, ni une distance.

`rover.bascule` (étape 6, **ajout** : la note des modules ne prévoit pas de sujet pour le
changement de base) : un rover d'un point de montage virtuel, qui a eu son `rover.connect`, passe
d'une base à une autre (ligne `Switching virtual source from BASE1 to BASE2`). Champs :
`connexion`, `montage` (le point de montage demandé, `NEAR`), `adresse`, `compte`. **Ni l'ancienne
ni la nouvelle base, ni position, ni distance** : la base choisie par la position situe le rover
à quelques dizaines de kilomètres (note des modules, § 1, règle 7) ; l'événement ne dit que
« ce rover a changé de base, et pourquoi ».

| `reason_code` | Cas |
|---|---|
| `base_plus_proche` | une autre base est plus proche de plus de `hysteresis_m` (`ntrip.md` § 2.3) |
| `base_ecartee` | la base servie n'est plus candidate : sa source est partie, ou elle est marquée `no-near` ou retirée de la sourcetable au rechargement, ou le rover n'y a plus droit (`near_respect_rights`). Sans autre base, l'événement ne part qu'à la reprise |
| `vbs` | passage au caster VBS (point de montage `vbs_mountpoint`, base la plus proche dans la fenêtre : `ntrip.md` § 6) |
| `vbs_repli` | le caster VBS a refusé, échoué ou coupé : repli sur la base la plus proche |
| `vbs_sortie` | le rover servi par le VBS a quitté la fenêtre : la base la plus proche est sortie de `vbs_min_km`-`vbs_max_km` élargie de `vbs.hysteresis_m` (`ntrip.md` § 6) ; il passe à cette base. Auparavant, ce cas recevait `base_ecartee` |

### 4.4 `acces.refus` — `acces`

Connexion refusée par le contrôle d'accès. **Ajout** aux sujets de la note des modules (§ 2) :
l'étape 5 demande des événements de refus, et aucun des sujets proposés ne leur convient. Champs :
`connexion`, `role`, `montage` (s'il y en a un ; pour un refus **avant toute authentification**
— `sans_identifiants`, `authorization_illisible`, `mot_de_passe_faux` — seulement s'il est connu
du caster : dans la sourcetable, dans `source.auth` ou vivant. Un mot inconnu à cette place n'est
pas publié : ce peut être un mot de passe mal placé, par exemple `SOURCE /MOUNT motdepasse`,
mots à l'envers, ou un texte choisi par un inconnu ; relecture du 02/12/2026 ; après
authentification aussi, un point de montage inconnu qui contient `@` ou `:` n'est jamais
publié : ce sont des identifiants collés dans le chemin, `/nom:motdepasse@hôte/BASE`, ou leur
début coupé au `?` d'un mot de passe, `/nom:motde?passe@hôte/BASE` donnant `nom:motde` ; de même
`%40` et `%3A` ; suite du masquage, 03/12/2026 ; si l'adresse demandée contient un `@` ou
`%40`, avant ou après le `?`, le point de montage n'est jamais publié, **connu ou non**, relecture
de la PR 48 ; pour `montage_pris`, un nom inconnu du caster
n'est jamais publié : c'est un nom que le joker n'admet pas, choisi par le client, `auth.md`
§ 3.1), `adresse`, `compte` (nom du compte quand il est
connu et sûr : compte trouvé dans le fichier, ou source NTRIP 2 au mot de passe juste ; **jamais**
pour `mot_de_passe_faux`, où le nom tapé pourrait être un mot de passe mis au mauvais endroit,
comme au journal).

| `reason_code` | `role` | Cas |
|---|---|---|
| `sans_identifiants` | rover, source | `rover without credentials for …` ; source NTRIP 2 sans `Authorization` (401, aucune ligne de journal) |
| `authorization_illisible` | rover, source | `Can't decode Authorization` |
| `mot_de_passe_faux` | rover, source | `rover authentication failed for …` ; source : `ERROR - Bad Password` ou 401 en NTRIP 2 (aucune ligne de journal, comme l'ancien caster) ; jamais de `compte` |
| `compte_desactive` | rover | `rover account … is disabled, refused` |
| `sans_droit` | rover | `rover account … has no right on …, refused` |
| `plafond_sessions` | rover | `rover account …: session limit reached (…), refused` |
| `montage_pris` | source | point de montage pris ou non admis : `ERROR - Mount Point Taken or Invalid` (NTRIP 1), 409 ou 404 (NTRIP 2, avec `compte`) |
| `quota_adresse` | — | `over quota (…), dropping` (quota de la blocklist) ; `role` absent |
| `quarantaine` | source | point de montage en quarantaine (API Protobuf, `admin-protobuf.md` § 4.1) : `source refused: … is in quarantine` ; `montage` toujours publié (nom choisi par l'administrateur), `compte` en NTRIP 2 |
| `regle_wasm` | rover | refus ajouté par la règle d'accès en WebAssembly (étape 8, § 4.10) à un rover que le caster aurait servi (403) : `rover refused by the access rule module for M` |

Pas d'événement pour : une connexion d'une adresse bannie (gardée 10 s : `acces.ban` suffit,
comme au journal), le plafond global (alerte agrégée, § 4.6), une requête mal formée (400, 413,
431, 501, ligne PROXY refusée : bruit sans décision d'accès ; compteurs à l'étape 7).

### 4.5 `acces.ban` et `acces.unban` — `acces`

`acces.ban` : adresse bannie (ligne `banned for N seconds after M failed authentications`),
`reason_code` `echecs_repetes`. Champs : `adresse`, `duree_s`, `echecs`, `fin`.

`acces.unban` : fin d'un bannissement. Champs : `adresse`.

| `reason_code` | Cas |
|---|---|
| `fin_duree` | durée écoulée ; émis entre 0 et 10 s après `fin` (passage de la minuterie du module), ou juste avant un nouveau `acces.ban` de la même clé de bannissement (la même adresse ; en IPv6, une adresse du même /64) si celui-ci vient plus tôt |
| `reglage` | rechargement avec `ban_failures: 0`, qui oublie tous les bannissements : un `acces.unban` par adresse bannie |

Si la même adresse est bannie de nouveau avant la fin publiée du bannissement précédent (la
table des bannissements l'avait oubliée sous pression), la fin du précédent n'est pas publiée
avant son heure : le nouveau `acces.ban` le prolonge, et un seul `acces.unban` clôt les deux, à
la plus tardive des deux fins (un bannissement plus court, après un rechargement, n'avance pas la
fin de l'ancien). Une autre adresse du même /64 (IPv6 : le bannissement porte sur le /64) bannie
dans ce cas garde son propre `acces.ban` et son `acces.unban` ; le bannissement précédent du /64
n'est clos qu'avec elle, à la plus tardive des fins (avant la relecture de la PR 29, comparés par
adresse, sa fin était publiée pendant que le /64 restait banni, ou après le bannissement suivant).

Les bannissements sont en mémoire : après un redémarrage, ils ont disparu sans `acces.unban` (le
changement d'`instance` le dit). Le caster garde au plus 65 536 fins à publier (la taille de sa
table des bannissements) ; au-delà, ou si la mémoire manque, la fin d'un bannissement n'est pas
publiée.

### 4.6 `config.revision` — `config`, et `alerte`

`config.revision` — `config` (`evt` pour `prise_connectee`, qui vient du module lui-même).
Champs : `revision`, puis selon le cas :

| `reason_code` | Cas | Champs de plus |
|---|---|---|
| `prise_connectee` | **premier message après chaque connexion de la prise** : état présent, pour un lecteur qui arrive | `jetes` |
| `rechargement` | rechargement accepté, tous les fichiers relus | `montages_ajoutes`, `montages_retires` |
| `rechargement_partiel` | rechargement accepté, mais un ou plusieurs fichiers en erreur gardés tels qu'avant | `fichiers_gardes`, `montages_ajoutes`, `montages_retires` |
| `rechargement_refuse` | `caster.yaml` illisible, ou mémoire épuisée au rechargement : tout est gardé (`revision` inchangée) ; aussi une révision du hub refusée en bloc (`admin-protobuf.md` § 6.1) | — |

Avant le § 3 de la note des modules (API Protobuf, étape 7), `revision` n'est que ce compteur.

**Révision donnée par le hub** (étape 9, lot 9.3 ; `admin-protobuf.md` § 6.1). Quand une révision
du hub est en vigueur, `prise_connectee`, `rechargement` et `rechargement_partiel` portent en plus
`revision_hub` : son numéro (après ce rechargement). Le champ est **absent** tant qu'aucune
révision du hub n'est en vigueur (les événements sont alors ceux d'avant, à l'octet près), et
toujours absent de `rechargement_refuse`. Un rechargement qui adopte la révision `N` du hub
publie donc `rechargement` avec `revision_hub: N` ; un rechargement venu d'ailleurs (SIGHUP)
garde `revision_hub` (la révision reste en vigueur, « modifiée localement » : cela se lit dans
l'API et les métriques, pas dans l'événement).

`alerte` — `ntrip`, `acces`, `evt` ou `wasm`. Au plus **une par seconde et par `reason_code`** ;
`nombre` compte les cas depuis l'alerte précédente de même raison (ceux d'une seconde déjà
signalée sont reportés sur la suivante).

| `reason_code` | `source_module` | Cas (ligne du journal) |
|---|---|---|
| `max_clients` | `acces` | `too many connections (max N), M connection(s) dropped` ; `nombre` = M ; aussi une connexion sortante vers un caster VBS non ouverte au plafond (`VBS: too many upstream connections … or connections (max N), nearest base served`) |
| `table_bans_pleine` | `acces` | `ban table full …` |
| `descripteurs` | `ntrip` | `Error on listener …: Too many open files` |
| `memoire` | `ntrip` | toute ligne `out of memory` |
| `cle_changee` | `evt` | clé d'empreinte changée (§ 5.4) ; `cle` porte **déjà** la nouvelle clé |
| `tls_poignee` | `ntrip` | poignée de main TLS ratée sur une écoute TLS (étape 9 : `… TLS handshake failed: …`, `caster-yaml.md` § TLS des écoutes) ; agrégée comme les autres : un client en clair ou un balayeur de ports ne fait pas un événement par connexion. Ni adresse ni raison d'OpenSSL dans l'événement (le journal les a) |
| `wasm_erreurs` | `wasm` | `wasm_alert_errors` erreurs de modules WebAssembly (règle et filtres ensemble) en moins de `wasm_alert_window` secondes : `WASM: N module errors in less than W s` ; une par fenêtre (§ 4.10). Champs `crochet` et `cause` : la dernière de ces erreurs, celle qui lève l'alerte |
| `wasm_mis_de_cote` | `wasm` | un module WebAssembly mis de côté après `wasm_disable_after_errors` erreurs de suite (§ 4.10) : `WASM: <hook>[ on M] set aside after N errors in a row (last: R) until the next reload, …` ; `crochet` et `cause` : le module et la raison de sa dernière erreur |

### 4.7 `rovers.totaux` — `evt`

Combien de rovers ont travaillé dans chaque case, par période (note des modules § 1, règle 7).
`reason_code` : `totaux_periode`. Champs : `periode`, `resolution`, `lat`, `lon`, `nombre`.
Aucun `connexion`, `adresse`, `compte` ni `montage` : rien ne relie une case à un rover.

- **Période** : `events_totals_period` secondes (3 600 par défaut : l'heure ; une heure au moins,
  un jour au plus), alignées sur l'horloge UTC (une période commence quand l'heure UTC, en
  secondes depuis 1970, est un multiple de la durée). `periode` en est le début. La clé
  `essai_events_totals_period` (10 à 3 599 s) n'existe que dans les binaires d'essai (compilés
  avec `CASTER_ESSAIS`) ; le binaire de production la refuse comme toute clé inconnue, et
  `make test` vérifie qu'elle n'y est pas.
- **Fin de période** : vue par la minuterie du caster (au plus 1 s après la frontière), qui
  calcule les cases hors du chemin de lecture des rovers. Entre la frontière et ce calcul, les
  GGA reçues ne sont pas comptées (un rover compte à sa GGA suivante). Une période ne finit que
  **vers l'avant** : si l'horloge recule (NTP), rien ne finit, les GGA comptent dans la période
  en cours, et une période déjà publiée ne l'est jamais une seconde fois.
- **Ce qui compte** : chaque phrase GGA reçue d'un rover (en-tête `Ntrip-GGA` ou ligne envoyée
  pendant la session), lue strictement : somme de contrôle juste, qualité de solution de **1 à
  5** (6 estimée, 7 saisie à la main et 8 simulateur sont ignorées), latitude `ddmm.m…` et
  longitude `dddmm.m…` (minutes < 60, 8 décimales au plus) dans leurs bornes. Une GGA fausse est
  ignorée sans un mot (ni journal ni alerte). La position ne sert qu'à trouver la case : elle
  n'est jamais gardée ni écrite.
- **Case de 0,01°** : coin sud-ouest = position arrondie vers le bas au centième de degré, au
  sud et à l'ouest aussi (−0,001° tombe dans la case `-0.01`). Calcul exact en entiers
  (cent-millionièmes de minute) : une position au bord tombe toujours dans la bonne case.
- **Un rover = une identité** : son **compte** quand il s'est authentifié par le fichier des
  comptes (`rover_auth_file`) ; sinon son **adresse** (IPv4 entière ; IPv6 par **/48**, car un
  abonné reçoit souvent un /56 ou un /48 entier ; après PROXY ou `X-Forwarded-For` de confiance).
  L'identité reste en mémoire le temps de la période ; elle n'est jamais publiée.
- **Une seule case par identité et par période** : celle de sa **dernière** GGA valide de la
  période. Plusieurs GGA, plusieurs connexions ou plusieurs adresses d'un même compte ne font
  jamais plus d'un rover, ni un rover dans plusieurs cases. Plusieurs rovers d'une même identité
  (même compte, même box) comptent pour un : le total peut être plus bas que la réalité, jamais
  plus haut.
- **Règle de publication**, pour chaque case de 0,1° (« mère ») :
  1. si **toutes** ses cases de 0,01° où une identité a été vue en ont **5 au moins**, ces cases
     sont publiées (`resolution` 2) ;
  2. sinon, la mère est publiée **seule** (`resolution` 1, `nombre` = somme de ses petites
     cases) si elle en a 5 au moins ;
  3. sinon, rien.

  Aucune case publiée n'a donc moins de 5 rovers, et une mère n'est jamais publiée la même
  période que ses propres petites cases (pas de soustraction qui ferait réapparaître une petite
  case).
- **Menace écrite : fausses GGA.** Un rover déclare lui-même sa position. Sans la règle « une
  identité, une case », un compte avec 5 adresses pourrait envoyer des GGA sur les 100 petites
  cases d'une mère : toutes atteindraient 5, et « `nombre` − 5 » donnerait le nombre exact de
  vrais rovers de chaque case de 0,01°. **Parade** : l'identité est le compte, et elle ne compte
  que dans une case ; l'attaque n'ajoute qu'un rover, dans une seule case (essai
  `tests/evenements.py`, « attaque des totaux », et `tests/test_totaux.c`, `essai_attaque`).
  **Reste** : qui dispose de *k* identités (comptes, ou adresses sans compte) ajoute au plus *k*
  rovers par période, chacun dans une seule case ; avec 4 identités placées dans une case, une
  case publiée à 5 montre qu'un vrai rover y était. Les comptes et le refus des connexions sans
  compte (`rover_auth_file`) sont la parade de l'exploitant.
- **Deux périodes de suite** : quand une mère publiée seule une heure est publiée par ses petites
  cases l'heure suivante (ou l'inverse), comparer les deux peut resserrer la position d'un rover
  qui n'a pas bougé. La règle ne l'empêche pas ; un lecteur des totaux ne doit pas les publier
  plus finement qu'il ne les reçoit.
- **Écriture** : une case par événement, au plus **100 par seconde** (le reste suit aux
  secondes d'après ; au plus une case pour 5 identités, soit 209 715 cases et environ 35 min au
  pire) ; si la période suivante finit avant que tout soit écrit, ce qui reste est jeté et compté
  comme un événement jeté (§ 2). Période sans case à publier : aucun événement.
- **Bornes** : au plus 1 048 576 identités par période ; une identité déjà vue change de case
  sans prendre de place (un rover qui alterne entre deux cases ne remplit rien). Au-delà, les
  identités nouvelles ne sont pas gardées et la fin de période écrit la ligne WARNING
  `Events: rover totals incomplete for this period (N entries not kept)`. Mémoire au pire :
  32 Mio pour la table pendant la période, plus 16 Mio pendant le calcul (la table est ensuite
  rendue, et les cases ramenées à celles publiées, 3,2 Mio au plus) : **48 Mio** à la pointe.
  Le tri du calcul se fait une fois par période, dans la boucle du caster (durée pour un million
  d'identités non mesurée). Mémoire épuisée au calcul : ligne ERR
  `Events: out of memory, rover totals of this period dropped`, et rien n'est publié pour cette
  période (jamais une période à moitié).
- Les totaux sont en mémoire : la période en cours à l'arrêt ou au redémarrage du caster est
  perdue (le changement d'`instance` le dit).

### 4.8 `relais.refus` — `ntrip`

Un relais amont ([`../extensions/relais-amont.md`](../extensions/relais-amont.md)) a reçu de
l'amont autre chose qu'un flux : aucune base locale n'est créée, un nouvel essai suit. Un
événement par essai refusé (un essai au plus par `retry_delay_min` seconde). Champs :
`connexion`, `montage` (nom **local** du relais), `adresse` (empreinte de l'adresse de l'amont),
`echecs` (essais sans flux de suite, celui-ci compris : 1 au premier refus), `statut` (avec
`statut_refuse` seulement). Jamais de compte ni d'identifiants.

| `reason_code` | Cas (ligne du journal, WARNING) |
|---|---|
| `statut_refuse` | statut autre que 200 : 401, 403, 404, redirection `3xx`… (`relay L: upstream refused /M, status N`) |
| `montage_inconnu` | l'amont a rendu sa sourcetable (`relay L: /M unknown upstream (sourcetable returned)`) |
| `reponse_illisible` | statut ou en-têtes illisibles, ou trop longs (`relay L: unreadable response from H:P`) |

Une connexion impossible, un amont muet ou parti ne sont pas des refus : le premier n'a pas
d'événement (journal seulement), les autres finissent la base comme une source (§ 4.2).

### 4.9 `admin.action` — `api`

Opération de l'API d'administration en Protobuf (`admin-protobuf.md`), **ajout** de cette étape :
un événement par opération **faite** (rien pour un refus HTTP, une opération déjà faite, une
révision périmée ou un rechargement refusé). Champs : `connexion`, `montage` (quarantaine et
arrêt d'urgence), `adresse` (le client, toujours la machine même), `compte` (empreinte de
`admin_user`), `rovers_coupes` (quarantaine et arrêt d'urgence), `revision` (`revision_appliquee`).

| `reason_code` | Cas (ligne du journal) |
|---|---|
| `quarantaine_posee` | `Protobuf API: quarantine of M set` ou `…, source … dropped` |
| `quarantaine_levee` | `Protobuf API: quarantine of M lifted` |
| `arret_urgence_pose` | `Protobuf API: emergency stop of M set (N rover(s) dropped)` |
| `arret_urgence_leve` | `Protobuf API: emergency stop of M lifted (0 rover(s) dropped)` |
| `revision_appliquee` | `Protobuf API: configuration revision R applied`, émis après le `config.revision` de ce rechargement |

### 4.10 `wasm.regle` et `wasm.filtre` — `wasm`

Erreur d'un module WebAssembly (étape 8, [`caster-yaml.md`](caster-yaml.md) § Modules
WebAssembly, [`../extensions/modules-externes.md`](../extensions/modules-externes.md) § 4) :
`wasm.regle` pour la règle d'accès des rovers, `wasm.filtre` pour un filtre RTCM. Une erreur ne
coûte que l'avis du module : le caster garde sa décision ou envoie la trame d'origine, le service
continue. Au plus **un événement par seconde et par (type, `reason_code`)** (un filtre voit
chaque trame) ; `nombre` compte les erreurs depuis l'événement précédent de même type et même
raison, celle-ci comprise. Champs : `connexion` (le rover pour la règle, la base pour un filtre ;
absent pour `module_absent`), `montage` (demandé par le rover, ou base du filtre ; `apply` du
filtre pour `module_absent`), `nombre`.
Jamais de compte, d'adresse ni d'octets du module.

| `reason_code` | Cas (ligne du journal, WARNING, une par seconde au plus et par module) |
|---|---|
| `piege` | le module s'est arrêté sur une faute (accès hors de sa mémoire, division par zéro, pile pleine…) |
| `plafond_instructions` | plafond d'instructions de l'appel atteint |
| `sortie_refusee` | valeur rendue hors de la liste, ou trame rendue fausse (longueur, bits réservés, CRC-24Q) |
| `entree_trop_longue` | compte, point de montage et adresse plus longs que le tampon d'échange (règle) |
| `module_absent` | module illisible, à l'empreinte fausse ou refusé au chargement (démarrage ou rechargement) : `WASM: can't load …` (ERR, à chaque chargement raté) |
| `memoire` | mémoire du caster épuisée (instance du module impossible à refaire) |
| `mis_de_cote` | pas une erreur de plus : le module a fait `wasm_disable_after_errors` erreurs de suite (20 par défaut ; un appel réussi remet le compte à zéro) et n'est plus appelé jusqu'au prochain rechargement, le cœur décide seul. Jamais regroupé (une fois par module et par rechargement au plus) ; `nombre` : erreurs de suite ; `montage` : base du filtre (absent pour la règle) ; avec l'alerte `wasm_mis_de_cote` (§ 4.6) |

Ligne : `WASM: <hook> error[ on M]: <raison>, core decision kept` (règle) ou `…, original frame
sent` (filtre), suivie de `(N more not logged)` quand des lignes ont été tues. Mise de côté :
`WASM: <hook>[ on M] set aside after N errors in a row (last: R) until the next reload, core
decides alone` (règle) ou `…, original frames sent` (filtre), WARNING.


## 5. Empreintes et preuve

### 5.1 Fichier des clés (`events_key_file`)

Une seule ligne, **fin de ligne `\n` obligatoire**, rien après : exactement 152 octets (le
caster l'écrit lui-même ; toute autre forme, `\r\n` compris, est refusée) :

```
caster-evt-1 AAAAMMJJ <64 hex : clé des pseudonymes> <64 hex : clé de preuve>
```

- Les deux clés sont **indépendantes** (32 octets chacune, tirés par `RAND_bytes` d'OpenSSL) :
  la clé de preuve peut être confiée à qui vérifie les événements (§ 5.3) sans lui donner de quoi
  retrouver une adresse ou un compte ; la clé des pseudonymes **ne quitte jamais le caster**.
- **Absent au démarrage** : le caster le crée (date du jour UTC), d'un coup : fichier temporaire
  dans le même dossier, droits 0600 dès sa création (`O_CREAT | O_EXCL`), `fsync`, `rename`,
  `fsync` du dossier. Ligne INFO `Events: key file created`.
- **Lu au démarrage** : il doit appartenir à l'utilisateur effectif du caster, n'avoir aucun
  droit pour le groupe ni les autres, faire moins de 256 octets et suivre exactement la forme
  ci-dessus. Sinon : ligne ERR `Events: key file refused (raison), events disabled`, sans jamais recopier son
  contenu, et **le module reste éteint** jusqu'au prochain démarrage (la règle 4 de la note : le
  service NTRIP continue). Pas de prise, donc rien n'est publié : jamais d'événement sans
  empreinte.
- En mémoire, les clés sont effacées par `OPENSSL_cleanse` dès qu'elles ne servent plus (arrêt,
  changement de clé, échec de lecture), ainsi que tout tampon qui les a contenues.

### 5.2 Empreinte d'une adresse ou d'un compte

`HMAC-SHA-256(clé des pseudonymes, étiquette || 0x00 || valeur)`, écrite en 64 chiffres
hexadécimaux minuscules.

- Adresse : étiquette `adresse`, valeur = l'adresse du client telle que le caster la retient
  (celle de la ligne PROXY ou de `X-Forwarded-For` de confiance quand elles s'appliquent), en
  texte : IPv4 pointée (`192.0.2.10`), IPv6 forme courte en minuscules (RFC 5952,
  `2001:db8::1`), une IPv4 vue en IPv6 (`::ffff:192.0.2.10`) écrite en IPv4. Sans port.
- Compte : étiquette `compte`, valeur = le nom tel que lu (octets exacts). Le même nom donne la
  même empreinte en rover et en source.
- Pourquoi une clé : une empreinte simple (SHA-256 seul) se retrouverait en essayant toutes les
  adresses IPv4 en quelques minutes. Avec la clé, il faut la clé.
- C'est une **pseudonymisation**, pas un anonymat : l'empreinte reste une donnée personnelle
  (RGPD), conservée 6 mois au plus (note, § 7.1). Le propriétaire n'a pas décidé de publier en
  clair (note, § 7.2) : l'empreinte est la seule forme prévue ici.

### 5.3 Empreinte de preuve

`preuve` = `HMAC-SHA-256(clé de preuve, octets du message depuis « { » jusqu'à la fin de la
valeur de cle, guillemet fermant compris)`, c'est-à-dire tout le message sauf la fin
`,"preuve":"…"}`.

Ce qu'elle prouve, pour qui a la clé de preuve : l'événement a été écrit par le caster et n'a pas
été changé en route (par `caster-nats`, le serveur NATS ou un abonné) ; avec `instance` et
`seq`, qu'aucun événement n'a été inséré, et lesquels manquent. Ce qu'elle ne prouve pas : que
le caster lui-même n'a pas menti, ni l'heure exacte (horloge de la machine).

Vérifier un événement à la main (la clé de preuve est le 4ᵉ champ du fichier) :

```sh
corps=$(printf '%s' "$EVT" | sed 's/,"preuve":"[0-9a-f]*"}$//')
printf '%s' "$corps" | openssl dgst -sha256 -mac HMAC -macopt hexkey:$CLE_PREUVE
```

### 5.4 Changement de clé tous les 6 mois

- Au démarrage (juste après la première tentative de connexion de la prise, pour que l'alerte
  puisse partir) puis toutes les heures, le caster compare la date de la clé à la date UTC du
  jour : à **182 jours** ou plus, il écrit un nouveau fichier (deux nouvelles clés, date du
  jour) de la même façon qu'au § 5.1, remplace l'ancien par `rename`, efface les anciennes clés
  de sa mémoire, puis émet `alerte` / `cle_changee`. Ligne INFO `Events: key changed`.
- Une date dans le futur (horloge reculée) ne déclenche rien ; une écriture qui échoue garde
  l'ancienne clé (ligne ERR `Events: can't change the key (raison), keeping the current one`)
  et le caster réessaie l'heure suivante.
- Après le changement, la même adresse a une autre empreinte : les événements d'avant ne se
  relient plus à ceux d'après, ni à une personne une fois l'ancienne clé effacée.
- **Limite honnête** : `rename` retire l'ancien fichier du dossier, mais le système de fichiers
  ou le disque (SSD, copie à l'écriture, sauvegardes) peut garder ses octets un temps. Le
  caster ne peut pas le garantir ; l'exploitant met ce fichier hors des sauvegardes.

## 6. Exemple et vecteurs d'essai

Avec des clés **factices** : pseudonymes `11` × 32 octets, preuve `22` × 32 octets (fichier
`caster-evt-1 20261201 1111…11 2222…22`) :

| Entrée | Empreinte |
|---|---|
| adresse `192.0.2.10` | `7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521` |
| adresse `2001:db8::1` | `c170b4e56f03f1040a670ca8d856e3dc0541bf20f6120a574c3a6c153154dd75` |
| compte `alice` | `74e3e2b66c5afc1e25acd7623561b738233bf21c1c7df9102deb0240ed32acd3` |

Événement complet (sujet NATS `caster.essai.rover.connect`) :

```json
{"v":1,"type":"rover.connect","caster":"essai","instance":"0123456789abcdef","seq":42,"heure":"2026-12-01T10:00:00.123Z","source_module":"ntrip","reason_code":"rover_abonne","connexion":7,"montage":"BASE1","protocole":"ntrip2","adresse":"7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521","compte":"74e3e2b66c5afc1e25acd7623561b738233bf21c1c7df9102deb0240ed32acd3","cle":"20261201","preuve":"a2013d471d48a1bcbcf5793441fb8440543c7eabd904d142a7bd66bdb241453a"}
```

Pour les refaire (Python 3, bibliothèque standard ; octets construits un à un, **jamais** par
une chaîne `"adresse\0192…"`, où `\0` suivi de chiffres est lu comme un échappement octal :
c'est l'erreur qu'avait la première version de ce tableau, relevée en relecture) :

```python
import hmac, hashlib
kp, kq = bytes([0x11]) * 32, bytes([0x22]) * 32
emp = lambda etiq, val: hmac.new(kp, etiq + bytes([0]) + val, hashlib.sha256).hexdigest()
print(emp(b"adresse", b"192.0.2.10"), emp(b"adresse", b"2001:db8::1"), emp(b"compte", b"alice"))
evt = open("evenement.json", "rb").read().rstrip(b"\n")     # l'exemple ci-dessus
corps = evt[: evt.rindex(b',"preuve":"')]
print(hmac.new(kq, corps, hashlib.sha256).hexdigest())
```

Ces valeurs seront vérifiées par les essais unitaires de `src/evt/`.

## 7. Journal (lignes nouvelles, seulement avec `events_socket` ou `events_gelf`)

Lignes de la sortie GELF : [`../extensions/historique-gelf.md`](../extensions/historique-gelf.md)
§ 2.4. Les lignes de la prise ci-dessous n'existent qu'avec `events_socket`.

| Événement | Ligne | Niveau |
|---|---|---|
| fichier des clés créé | `Events: key file created` | INFO |
| fichier des clés écrit, mais `fsync` de son dossier raté (le fichier et les clés sont bons ; seul le renommage pourrait ne pas survivre à une coupure de courant) | `Events: key file written, but dossier non synchronisé : raison` | WARNING |
| fichier des clés refusé | `Events: key file refused (raison), events disabled` | ERR |
| fichier des clés impossible à créer | `Events: key file can't be created (raison), events disabled` | ERR |
| chemin de la prise vide ou trop long (107 octets au plus) | `Events: socket path empty or longer than 107 bytes, events disabled` | ERR |
| mémoire ou hasard indisponibles au démarrage | `Events: out of memory, events disabled` ; `Events: no random source, events disabled` | ERR |
| clé changée | `Events: key changed` | INFO |
| changement de clé raté | `Events: can't change the key (raison), keeping the current one` | ERR |
| prise connectée | `Events: connected to <chemin>` | INFO |
| prise perdue ou introuvable | `Events: socket <chemin> unavailable (raison), events dropped until it comes back` (une fois par perte, pas à chaque essai) | WARNING |
| dossier aux mauvais droits | `Events: directory of <chemin> must belong to the caster user with mode 0700` (une fois par minute au plus) | WARNING |
| mauvais programme en face | `Events: peer of <chemin> runs as uid N, not ours, closed` (une fois par minute au plus) | WARNING |
| clés `events_*` changées au rechargement | `events_* keys changed: restart the caster to apply them` | WARNING |

## 8. Sujets NATS

`caster-nats` publie chaque message **tel quel** (octets inchangés, preuve comprise) sur le sujet
`caster.<caster>.<type>`, `caster` et `type` lus dans le message. Il refuse (et compte) un message
dont le JSON est illisible, dont `caster` n'est pas le nom attendu par sa propre configuration,
ou dont `type` n'est pas dans la liste du § 3. Il refuse aussi un message de plus de 2 048
octets, ou dont les clés JSON sont en double. Ce qui ne peut pas partir attend dans une file
bornée (`queue_max`) ; pleine, le plus ancien est jeté et compté (le contrat de `caster-nats` :
[`../extensions/caster-nats.md`](../extensions/caster-nats.md)).

Sujets possibles :

```
caster.<nom>.source.up        caster.<nom>.source.down
caster.<nom>.rover.connect    caster.<nom>.rover.disconnect caster.<nom>.rover.bascule
caster.<nom>.acces.refus      caster.<nom>.acces.ban        caster.<nom>.acces.unban
caster.<nom>.config.revision  caster.<nom>.alerte
caster.<nom>.rovers.totaux    caster.<nom>.relais.refus     caster.<nom>.admin.action
caster.<nom>.wasm.regle       caster.<nom>.wasm.filtre
```

## 9. Inconnu ou à décider

- Interprétation de « empreinte de preuve » (`docs/conception.md` § 5, étape 5) : ce contrat en
  fait une signature HMAC de chaque événement avec une clé à part (§ 5.3). À confirmer par le
  propriétaire.
- Durée de 182 jours et vérification toutes les heures : lecture de « tous les 6 mois » (note
  § 7.1).
- Publication en clair des comptes et adresses : non décidée (note § 7.2) ; rien n'est prévu ici
  pour la permettre.
