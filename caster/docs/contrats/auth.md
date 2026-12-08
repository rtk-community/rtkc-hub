# Contrat : identifiants et blocage (`source.auth`, `host.auth`, `blocklist`)

État : étape 2 (contrats), 27/11/2026 ; étape 4 (accès), 28/11/2026 : points inconnus du quota
observés (sonde p24, § 4.1), contrôle des rovers et bannissement en extension (§ 3.2, § 6).
Lecture : `src/acces/auth.c`, `src/acces/shacrypt.c`, `src/acces/blocklist.c` ; essais :
`tests/test_auth.c`, `tests/test_blocklist.c`. Méthode et
notation des preuves (banc NN, sonde pN) : voir `sourcetable.md` en tête.

## 1. `source.auth` et `host.auth` : format

Même format pour les deux fichiers, une entrée par ligne :

```
CLÉ:utilisateur:mot_de_passe
```

- `source.auth` : CLÉ = point de montage d'une source, ou `*` (joker), ou le compte
  d'administration (§ 4). `host.auth` : CLÉ = hôte amont (mode proxy), utilisé quand ce caster
  se connecte à un amont (sonde p11 : `127.0.0.1:hu:hp-hote` envoyé en `Authorization: Basic`).
- Ligne vide : ignorée. Ligne commençant par `#` **en colonne 1** : commentaire. Un `#` après des
  espaces n'est pas un commentaire (« Invalid line 1 … (1 field(s), expected 3) », p7b).
- **Exactement trois champs** séparés par `:` : un mot de passe ne peut donc pas contenir `:`.
  Deux, un ou quatre champs : l'ancien caster **refuse tout le fichier** (il ne démarre pas ; au
  rechargement il se retrouve sans identifiants valides, § 3.4).
- Rien n'est retiré des champs : espaces, tabulations, `#` font partie du mot de passe ; seul le
  `\r` final d'une fin de ligne `\r\n` est retiré.
- Champs vides admis par l'ancien caster : utilisateur vide (`M::pw`), mot de passe vide (`M:u:`) ; une
  source s'authentifie alors avec ce vide (p7b). Ici : admis, avec un avertissement « mot de passe
  vide ». Clé vide : refusée ici (non observée sur l'ancien caster).
- Doublon de clé : **la première ligne décide**, même si l'utilisateur diffère (`M:u1:p1` puis
  `M:u2:p2` : u2/p2 refusé, p7b).
- Dernière ligne sans fin de ligne : lue. Ligne de 5 000 octets : lue par l'ancien caster (ici : 8 192
  au plus).

Extraits (p7b ; `POST` NTRIP 2 avec `Authorization: Basic`) :

```
=== espaces 'M:u: avec espace \n'
   POST user='u' pw=' avec espace ' -> HTTP/1.1 200 OK
   POST user='u' pw='avec espace' -> HTTP/1.1 401 Unauthorized
=== commentaire après 'M:u:pw # c\n'
   POST user='u' pw='pw' -> HTTP/1.1 401 Unauthorized
   POST user='u' pw='pw # c' -> HTTP/1.1 200 OK
=== deux-points dans le mot de passe 'M:u:pa:ss\n' : arrêté code 1 ;
   Invalid line 2 in source.auth (3 field(s), expected 3) | Can't read or parse source.auth
```

(le message de l'ancien caster annonce « 3 field(s) » pour une ligne qui en a 4 : défaut de son message.)

## 2. Mots de passe en empreinte crypt(3)

L'ancien caster lit un mot de passe comme une **empreinte** quand il commence par `$` et contient au
moins deux autres `$` (commentaire de `sample-config/source.auth`, vérifié : `$abc` et `$a$b`
sont des clairs, `$a$b$c` une empreinte qui ne correspond à rien, p7b). Il les vérifie avec la
libcrypt du système :

| Forme | Exemple (factice) | Actuel (p7b) | Ici |
|---|---|---|---|
| `$6$` SHA-512 | `$6$sel6$c39BJ…JYadJ8.` (pw-6) | acceptée | **acceptée** (`src/acces/shacrypt.c`) |
| `$6$rounds=N$` | `$6$rounds=5000$selr$IMAHG…` | acceptée | acceptée, N de 1 000 à **100 000** |
| `$5$` SHA-256 | `$5$sel5$unXd9…Mf3` (pw-5) | acceptée | **acceptée** |
| `$y$` yescrypt | `$y$j9T$PKvK4…BhlxTB` (pw-y) | acceptée | **acceptée** par libxcrypt (accord du 28/11/2026), coût N ≤ 2^14, r ≤ 32 |
| `$2b$` bcrypt | `$2b$05$abcd…lq` (pw-b) | acceptée | **acceptée** par libxcrypt, coût 04 à 11 |
| `$2a$`, `$2y$` (variantes bcrypt) | | non essayée | refusée au chargement |
| `$1$` MD5 | `$1$abcdefgh$gTBB…` | acceptée | refusée au chargement |
| DES (13 caractères, sans `$`) | `abStFOg0yD5LU` | **lue comme un clair** | idem |
| `$6$` tronquée | `$6$sel6$c39BJCehn3` | ne correspond à rien | refusée au chargement |

**Formes réellement en usage** : `$6$` seulement. Le hub écrit `$6$` avec 5 000 tours
(`crates/hub/src/castercfg.rs`, `auth_secret`) ; le banc en a une (`BASE2`, banc 04 :
`$6$bancsel$…`, acceptée avec le bon mot de passe, 401 avec un mauvais). Aucun fichier d'essai
amont n'en a. SHA-crypt (`$5$`, `$6$`) est écrit ici (libxcrypt, admise depuis le 28/11/2026, ne
sert qu'à `$y$` et `$2b$`, plus bas) d'après la description publique de l'algorithme, avec les condensés de
libcrypto (OpenSSL), et vérifié sur le vecteur de cette description, sur des empreintes produites
par `openssl passwd` et par la libcrypt du système, et sur l'empreinte du banc
(`tests/test_auth.c`), y compris le vecteur « rounds too low » de cette description (sortie
canonique `$5$rounds=1000$roundstoolow$yfvw…`) et `rounds=1400`. Comparaison en temps constant.
Une forme refusée au chargement l'est avec la ligne et la règle en cause, jamais le contenu
(« empreinte $6$ refusée : tours hors de 1000 à 100000 »).

Règles de lecture, vérifiées contre la libcrypt du système (libxcrypt, par `perl crypt()`) :

| Point | libxcrypt (donc l'ancien caster) | Ici |
|---|---|---|
| `rounds=` sous 1 000 (`rounds=10`, `rounds=999`) | refus (`*0`) ; la sortie canonique d'un réglage trop bas porte `rounds=1000` | refus au chargement (une telle empreinte ne correspond à rien) |
| `rounds=` avec un zéro en tête (`rounds=01000`) | refus (`*0`) | refus au chargement |
| `rounds=` au-dessus de 100 000 | admis jusqu'à 999 999 999 | **refus au chargement** (écart voulu, ci-dessous) |
| sel de plus de 16 caractères | coupé à 16 (la sortie n'a que 16 caractères) | refus (une empreinte stockée n'en a jamais plus) |
| mot de passe de plus de 511 octets | refus (`*0` à 512 octets : CRYPT_MAX_PASSPHRASE_SIZE = 512 avec le nul final) | refus sans calcul (même limite ; 511 octets : même empreinte que libxcrypt) |

**Écart voulu, coût d'une tentative borné.** Chaque connexion de source qui présente un mot de
passe déclenche un calcul ; son coût croît avec les tours (fixés par le fichier) et la longueur
du mot de passe (choisie par le client). Mesures sur la machine d'essai (un cœur, OpenSSL 3.0) :

| Empreinte | Mot de passe | Temps par tentative |
|---|---|---|
| `$6$`, 5 000 tours (celle du hub) | 16 octets | 2,2 ms |
| `$6$`, 5 000 tours | 511 octets | 8,9 ms |
| `$6$`, 100 000 tours (borne) | 16 octets | 43 ms |
| `$5$`, 100 000 tours | 511 octets | 93 ms |
| `$6$`, 100 000 tours | 511 octets (pire cas) | 177 ms |

D'où la borne de 100 000 tours (l'ancien caster irait jusqu'à 999 999 999, soit près d'une demi-heure
par tentative au pire) ; le bannissement progressif (étape 4, § 6) limite le nombre de
tentatives : mesuré (`tests/boucle.py`), une boucle de mots de passe faux coûte 0,05 % d'un cœur
avec lui, 95 % sans lui (`../extensions/acces.md` § 6). Chaque règle de lecture est couverte par un essai qui échoue si on la retire
(mutations vérifiées : tours min, tours max, zéro en tête, nombre de chiffres, sel vide, sel de
plus de 16, longueur du condensé, alphabet, longueur du mot de passe).

**yescrypt et bcrypt par libxcrypt** (décision du propriétaire du 28/11/2026). `$y$` et `$2b$`
sont lus ici (forme, alphabet, coût) puis vérifiés par `crypt_rn` de libxcrypt
(`src/acces/xcrypt.c`), avec la même interface que SHA-crypt : comparaison en temps constant
(`CRYPTO_memcmp`), mot de passe, sortie et zone de travail de libxcrypt effacés, au plus 511
octets, octet nul refusé. Bornes de coût, mesurées sur la machine d'essai (mot de passe de 16
octets) :

| Réglage | Temps | Ici |
|---|---|---|
| `$2b$05$` (sonde p7b, `htpasswd -B`) | 2,0 ms | admis |
| `$2b$10$` | 54 ms | admis |
| `$2b$11$` | 118 ms | admis (borne) |
| `$2b$12$` (défaut de certains outils) | 230 ms | **refusé** : plus que le pire cas SHA-crypt admis (177 ms) |
| `$y$j9T$` (défaut de libxcrypt, 16 Mio) | 16 ms | admis |
| `$y$jBT$` (N = 2^14, 64 Mio) | 72 ms | admis (borne) |
| `$y$jCT$` (N = 2^15, 128 Mio) | 134 ms | **refusé** (mémoire) |

Une tentative ne coûte donc jamais plus qu'avec SHA-crypt (pire cas admis : `$6$` à 100 000
tours, mot de passe de 511 octets, 177 ms) ; le bannissement progressif borne le nombre de
tentatives par adresse, pas le nombre d'adresses : une rafale d'échecs venus de 40 adresses à la
fois bloque le caster 4,6 s à la borne bcrypt (2,2 s à la borne SHA avec un mot de passe court ;
`tests/rafale.py`). **Décision du propriétaire du 28/11/2026 : garder ainsi** (ni budget global
de calcul, ni bornes plus basses).

Points à connaître :

- **`$2b$12$` est refusé** : c'est le réglage par défaut de plusieurs outils (par exemple la
  bibliothèque Python `bcrypt`). Un `source.auth` ou un fichier de comptes qui contient une
  empreinte `$2b$12$` (ou plus) **empêche le caster de démarrer** (au rechargement : l'ancien
  fichier est gardé). Il faut la refaire avec un coût de 11 au plus (`mkpasswd -m bcrypt -R 10`).
- **bcrypt n'utilise que les 72 premiers octets** du mot de passe : deux mots de passe qui ne
  diffèrent qu'après le 72ᵉ octet sont acceptés tous les deux (propre à bcrypt ; yescrypt et
  SHA-crypt utilisent tout le mot de passe).
- **Empreinte lue mais inutilisable** : une empreinte `$2b$` ou `$y$` bien formée dont le dernier
  caractère porte des bits non nuls là où le codage n'en attend pas, ou un sel `$y$` que
  libxcrypt ne sait pas décoder, est acceptée au chargement mais **ne correspond à aucun mot de
  passe** (refus à chaque essai). Ce caster ne l'essaie pas au chargement : un calcul d'essai
  coûte 31 µs par empreinte (1,7 s pour 58 000 comptes, relecture de la PR 7), et l'échec est
  fermé. `crypt_checksalt` de libxcrypt ne le détecte pas non plus. Pour yescrypt, le
  chargement ne refuse donc que deux réglages : un coût au-delà de la borne (tableau plus haut)
  et un N de rang 0. Le caractère qui suit `$y$j` code N ; `.` y vaut 0 (`$y$j.T$…`), un réglage
  que libxcrypt ne sait pas calculer.

`$1$` (MD5), `$2a$`, `$2y$`, DES et les autres formes de libxcrypt
restent refusés au chargement (« empreinte d'un type non pris en charge (seuls $5$, $6$, $2b$ et
$y$ le sont) ») : un `source.auth` qui en contient empêche ce caster de démarrer, là où l'ancien caster
démarre (aucun fichier connu n'en utilise).

## 3. Comportement observé

### 3.1 Sources

Règle de l'ancien caster (banc 02, 04 ; sondes p3, p7b) :

1. l'entrée dont la CLÉ est le point de montage, si elle existe, **décide seule** : utilisateur
   (casse comprise) et mot de passe ; en NTRIP 1 (`SOURCE motdepasse /MOUNT`) il n'y a pas
   d'utilisateur, seul le mot de passe compte ;
2. sinon l'entrée `*` : **mot de passe seul**, l'utilisateur n'est pas vérifié (p7b : `*:j:pwj`
   accepte `x`/`pwj`) ;
3. le point de montage doit en plus figurer dans la sourcetable, sauf s'il est accepté par `*`
   (p3 : `NOSTR`, présent dans source.auth mais pas dans la sourcetable : refusé ; `JOKER1`
   accepté par `*`, ni listé ni dans la sourcetable). **Écart voulu** (suite du masquage,
   03/12/2026, **décision du propriétaire du 03/12/2026**) : `*` n'admet qu'un nom de **lettres
   majuscules `A-Z` et chiffres `0-9` seulement** (jeu fixe), de `mountpoint_name_min` à
   `mountpoint_name_max` caractères (`caster.yaml`, **3 et 5 par défaut** : anciennes bases à
   3 caractères, nouvelles à 4 ; relues au rechargement, refusées si incohérentes,
   `caster-yaml.md`) ; avec les défauts, `ABC`, `AB12`, `ABC45` sont admis. Tout autre nom
   (minuscules `abc1`, 2 ou 6 caractères avec les défauts, `@`, `:`, `-`, `%40`, octets UTF-8…) est refusé comme un
   point de montage non admis : `ERROR - Mount Point Taken or Invalid` (NTRIP 1), 404 (NTRIP 2),
   `acces.refus` `montage_pris` **sans** `montage` (le nom refusé, choisi par le client, n'est
   pas publié). Ainsi aucune base vivante ne porte d'identifiants collés dans le chemin
   (`POST /nom:motdepasse@hôte/JX`, `nom:motde` coupé au `?`) ni d'octets à échapper. Règle
   écrite dans une seule fonction (`nom_joker_admis`, `src/ntrip/connexion.c`). Un nom listé
   dans la sourcetable ne passe pas par cette règle : il est admis tel qu'écrit, `:` et octets
   UTF-8 compris (`A:B`). Un nom qui a sa propre ligne dans `source.auth` mais n'est pas dans la
   sourcetable reste refusé, comme avant (point 3 ci-dessus, `NOSTR`) : sa ligne ne l'admet pas,
   et le joker ne s'applique pas à lui.

| Cas | NTRIP 1 (`SOURCE`) | NTRIP 2 (`POST`) | Preuve |
|---|---|---|---|
| bon mot de passe | `ICY 200 OK\r\n\r\n` | `HTTP/1.1 200 OK` (en-têtes ci-dessous) | banc 02 |
| mauvais mot de passe | `ERROR - Bad Password\r\n` puis fermeture | `401 Unauthorized` | banc 04 s1, s4 |
| point de montage absent de source.auth | `ERROR - Bad Password\r\n` | `401` | banc 04 s2 |
| mauvais utilisateur, bon mot de passe | — | `401` | banc 04 s5 |
| sans `Authorization`, base64 invalide, schéma `Digest` | — | `401` (journal : « Can't decode Authorization » pour les deux derniers) | banc 04 s6-s8 |
| dans source.auth mais pas dans la sourcetable | `ERROR - Mount Point Taken or Invalid\r\n` | | p3 |
| point de montage déjà alimenté | `ERROR - Mount Point Taken or Invalid\r\n` | `409 Conflict` | p15, banc 04 s9 |

Réponse `POST` acceptée (banc 02 s2) :

```
<<< HTTP/1.1 200 OK\r\n
<<< Server: NTRIP RTK Community Server 0.8.1\r\n
<<< Date: …\r\n
<<< Ntrip-Version: Ntrip/2.0\r\n
<<< Connection: close\r\n
<<< Cache-Control: no-store, no-cache, max-age=0\r\n
<<< Pragma: no-cache\r\n
<<< \r\n
```

Le journal d'accès masque le mot de passe NTRIP 1 : `127.0.0.1:38946 2 SOURCE *** /BASE1`.

### 3.2 Rovers : **aucun contrôle** (défaut connu)

L'ancien caster **n'authentifie pas les rovers** : un client est servi qu'il envoie ou non
`Authorization`, et quels que soient l'utilisateur et le mot de passe envoyés.

```
(banc 04 c1)  >>> GET /BASE2 HTTP/1.1\r\n…Authorization: Basic cm92ZXI6c2VjcmV0\r\n\r\n   (rover:secret)
              <<< HTTP/1.1 200 OK … Content-Type: gnss/data …
(sonde p1)    >>> GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP x\r\nAuthorization: Basic eDp5\r\n\r\n   (x:y)
              <<< ICY 200 OK\r\n\r\n
(banc 02 c1)  >>> GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP banc\r\n\r\n                    (sans rien)
              <<< ICY 200 OK\r\n\r\n
```

Le nom d'utilisateur annoncé est seulement recopié dans l'API (`/net`, champ `user`, patch 0005).
**Ce caster ferme ce trou en option** (étape 4, objectif 1 de `docs/conception.md`) : avec la
clé `rover_auth_file` (extension, absente de l'ancien caster), chaque rover présente un compte qui a
droit au point de montage demandé, dans la limite de ses sessions, avant le premier octet du
flux ; sinon `401` (ou `403` au plafond de sessions) et rien d'autre. Format, règles et
rechargement : [`../extensions/acces.md`](../extensions/acces.md). **Sans la clé (défaut), les
rovers sont servis comme par l'ancien caster** : le banc (02, 04 c1) reste identique.

### 3.3 Administration

`/adm/api/v1/…` : l'entrée de source.auth dont la **CLÉ** est `admin_user` (« admin » si la clé
est absente de caster.yaml), avec `user` = son **deuxième champ** et `password` = son mot de passe
(p18 : avec `admin_user: boss` et la ligne `boss:autre:pwb`, `user=autre&password=pwb` est accepté,
`user=boss` refusé ; la ligne `X:boss:pwb` ne donne rien). Voir `admin-api.md`.

### 3.4 Rechargement

SIGHUP avec un source.auth invalide : l'ancien caster continue mais **perd tous les identifiants de
source** (p17 : après `M:u\n`, la bonne source `BASE1` reçoit `ERROR - Bad Password`). Défaut de
l'ancien caster, **corrigé ici** (étape 3) : un fichier invalide au rechargement (source.auth, host.auth,
sourcetable, blocklist, chacun séparément) laisse l'ancien en place, avec une ligne « …, keeping
the previous one » au journal (`journaux.md` § 4) ; essai : `tests/service.py`. Une source déjà
connectée reste connectée après un changement de son mot de passe (banc 05).

## 4. `blocklist`

Une règle par ligne :

```
ADRESSE[/longueur]   quota
```

- Séparateurs : espaces ou tabulations (`blocklist1` amont : tabulations), espaces en tête
  admis ; `\r\n` admis ; ligne vide et `#` en colonne 1 : ignorées.
- **Exactement deux champs**, sinon tout le fichier est refusé (« Invalid line 1 in blocklist »,
  p8 : un champ, trois champs, commentaire en fin de ligne).
- Adresse IPv4 ou IPv6, longueur 0-32 ou 0-128, absente = adresse seule (/32, /128).
- **quota** = nombre maximal de connexions **simultanées par adresse cliente** correspondant au
  préfixe (p8b : avec `127.0.0.0/24 2`, 127.0.0.5 et 127.0.0.6 ont droit chacune à deux
  connexions) ; `-1` sans limite, `0` bloquée.
- La règle au **préfixe le plus long** s'applique, quel que soit l'ordre des lignes (p8b :
  `127.0.0.0/8 1` + `127.0.0.5 3` dans les deux ordres : .5 a droit à 3, .6 à 1). Même préfixe
  deux fois : la dernière ligne (p8b : `1` puis `3` donne 3).
- Connexion au-delà du quota : **fermée sans un octet de réponse**, à l'ouverture (avant la
  requête) ; journal « over quota (3 connections, max 2), dropping » (p8b ; banc 04 b1, 07 x5).
- Derrière un mandataire de confiance, l'adresse comptée est celle de `X-Forwarded-For` (banc 07
  x5 : 127.0.0.9 annoncé par 127.0.0.1, coupé) ; journal `127.0.0.9:0 20 over quota`.
- L'adresse du caster VBS est exemptée (« vbs: 127.0.0.1 (127.0.0.1) exempted from the
  connection quota », tous les scénarios).
- **Ici** (extension) : les adresses de `hub_addresses` aussi, quand la liste est remplie
  (§ 4.3) ; vide par défaut, comme l'ancien caster.
- **Ici, en IPv6** (écarts voulus, relecture du 02/12/2026 ; l'ancien caster n'a pas pu être observé en
  IPv6) :
  - une adresse IPv4 écrite en IPv6 (`::ffff:a.b.c.d`, annoncée ainsi par une ligne `PROXY TCP6`
    ou un `X-Forwarded-For`, par exemple derrière un frontal qui écoute en double pile) est
    **la même adresse** que `a.b.c.d` : ramenée à l'IPv4 dès qu'elle entre, pour la liste de
    blocage, le quota, le bannissement, les journaux et les événements. Avant, les règles IPv4
    ne s'y appliquaient pas : une adresse bloquée (`quota 0`) était servie. Une règle écrite
    `::ffff:a.b.c.d[/n]` (n ≥ 96) est lue comme la règle IPv4 `a.b.c.d[/n − 96]` ;
  - le quota compte les connexions **par préfixe /64** du client, comme le bannissement (§ 6) :
    compté par adresse entière, un client IPv6 changeait d'adresse dans son /64 et n'avait plus
    de limite. La règle qui s'applique reste celle du préfixe le plus long pour l'adresse du
    client. Conséquence à connaître : des clients qui partagent un /64 partagent ce quota,
    comme des clients IPv4 derrière une même adresse.
  - dans `caster.yaml`, un mandataire de confiance (`trusted_http_proxy`) ou un hôte VBS écrit
    `::ffff:a.b.c.d` est de même lu comme l'adresse IPv4 `a.b.c.d` (`::ffff:a.b.c.d/n`, n ≥ 96 :
    le préfixe IPv4 `a.b.c.d/n − 96`). Avant (relecture de la PR 29), il gardait sa forme IPv6 et
    ne s'appliquait plus à rien, sans un mot : le mandataire n'était plus de confiance, l'hôte VBS
    plus exempté du quota (journal `vbs: ::ffff:127.0.0.5 (127.0.0.5) exempted…`, l'adresse
    entre parenthèses est celle qui est comparée) ;
  - à savoir : une règle IPv6 **plus courte que /96** (`::/0`, `::/8`…), dans la liste de blocage
    comme dans `trusted_http_proxy`, ne couvre **pas** les adresses `::ffff:a.b.c.d` : ce sont
    des adresses IPv4, comparées aux seules règles IPv4. Pour viser toutes les IPv4 : `0.0.0.0/0`
    (ou `::ffff:0.0.0.0/96`, qui est la même règle). Le caster le dit au chargement et à chaque
    rechargement, par un avertissement pour chaque règle de ce genre (celles qui contiennent
    `::ffff:0.0.0.0/96` ; `2001:db8::/32` ne dit rien) : `blocklist line 3: IPv6 prefix shorter
    than /96 does not cover IPv4 addresses (…)` (10 lignes au plus, puis leur nombre) et
    `trusted_http_proxy entry 2: IPv6 prefix shorter than /96 does not cover IPv4 peers (…)`
    (niveau WARNING, décision du 02/12/2026) ;

  Essais : `tests/test_adresse.c` (`essai_normalisation`, `essai_prefixes`), `tests/test_blocklist.c`,
  instances « adresses » et « adresses-ffff » de `tests/service.py`.

### 4.1 Points observés à l'étape 4 (sonde p24)

| Point | Actuel (p24) | Ici |
|---|---|---|
| écoute d'administration | **même compte** par adresse que l'écoute principale (127.0.0.5, quota 1 : une connexion sur l'une, la 2ᵉ sur l'autre est coupée, « over quota (2 connections, max 1) ») ; quota 0 coupé aussi sur l'écoute d'administration | identique |
| mandataire de confiance, ligne PROXY | le pair est compté à l'ouverture ; dès la ligne PROXY lue, la connexion compte pour l'adresse annoncée et plus pour le pair (127.0.0.6, quota 1 : deux connexions PROXY simultanées admises ; une 2ᵉ pendant une connexion qui n'a pas encore envoyé sa ligne PROXY : coupée) | identique |
| mandataire de confiance, `X-Forwarded-For` | de même, dès l'en-tête lu (deux connexions simultanées de .6 admises) | identique |
| source et rover d'une même adresse | comptés ensemble (127.0.0.8, quota 1 : le rover pendant la source est coupé) | identique |
| blocklist rechargée avec un quota plus bas | les connexions déjà ouvertes restent (et finissent leur requête) ; une nouvelle est coupée en les comptant (« over quota (4 connections, max 1) ») | identique ; avec `blocklist_drop_on_reload: true`, celles d'une adresse passée à 0 sont coupées (§ 4.2) |
| mots de passe faux répétés | **aucun bannissement** : 20 `SOURCE` faux puis le bon, accepté ; 10 `POST` faux, 401 chaque fois | bannissement (extension, § 6) : au 5ᵉ échec en une minute, l'adresse est bannie |

La sonde p24 rejouée contre ce caster (`CASTER_REF=build/caster`) ne diffère de la référence
que par le bannissement (« banned for 60 seconds after 5 failed authentications », puis les
connexions de 127.0.0.10 restées sans réponse).

Ce que l'ancien caster ignore **sans rien dire** (la ligne n'a aucun effet, p8 et p8b) : adresse
illisible (`pas-une-ip`, `127.1`), longueur trop grande (`/33`), préfixe aux bits d'hôte non nuls
(`127.0.0.5/24` ne s'applique ni à .5 ni à .6), quota illisible (`abc`) ; quota négatif autre que
-1 ou trop grand (`-2`, `99999999999`) : lu « sans limite » ; `1x` : lu 1.

**Écart voulu : ici, chacune de ces lignes refuse tout le fichier** (« ligne N : adresse
illisible : règle refusée », « quota illisible (entier de -1 à 2147483647 attendu) », « quota hors
de -1 à 2147483647 », « longueur de préfixe invalide », « bits d'hôte non nuls après le préfixe »,
« champ trop long » ; jamais la valeur lue). Raison : une règle ignorée laisse l'adresse **sans
limite** ; une blocklist mal écrite ne doit jamais ouvrir ce qu'elle voulait fermer. Au
rechargement, l'ancienne blocklist est gardée (étape 3). Essais : `tests/test_blocklist.c`,
`essai_refus`.

Bornes de ce caster : fichier 4 Mio, ligne 1 024 octets, 100 000 règles.

### 4.2 Coupure au rechargement (`blocklist_drop_on_reload`, extension)

Éteinte par défaut : rien ne change (§ 4.1). **Règle (décision du propriétaire du 06/12/2026)** :
cette coupure ne doit jamais couper l'adresse du hub qui pilote le caster : elle est protégée par
la liste `hub_addresses` (§ 4.3). Le back-office marque la clé « allumé, recommandé » pour les
casters pilotés par le hub (`x-recommande-hub: true`, avec la raison `x-raison-hub`,
`caster-yaml.md`, § Schéma des réglages), à écrire avec `hub_addresses`. Avec `blocklist_drop_on_reload: true`, après
**chaque** rechargement réussi ou partiel (SIGHUP, `reload` de l'API JSON, `appliquer_revision` de
l'API Protobuf, avec ou sans révision du hub), le caster ferme les connexions **entrantes** déjà
ouvertes dont l'adresse cliente a un quota **0** dans la liste de blocage en vigueur (celle qui
vient d'être relue, ou l'ancienne gardée si la nouvelle est fausse) :

- toutes ces connexions, quel que soit leur état : source, rover, requête en cours, connexion
  qui n'a encore rien envoyé, réponse en cours d'envoi ; une source coupée coupe les rovers de sa
  base (`dropping due to closed source`, d'où qu'ils viennent ; ceux d'un point de montage
  virtuel vont vers une autre base), comme une source partie ;
- l'adresse dont on cherche la règle est celle du client (§ 4 : celle annoncée par un mandataire
  de confiance), entière en IPv6, avec la règle du préfixe le plus long : le comptage par /64
  ne joue pas ici, une règle d'une seule adresse IPv6 ne coupe pas ses voisines du /64 ; un hôte VBS exempté du quota n'est jamais coupé ; les connexions **sortantes**
  (VBS, relais amont) ne le sont pas non plus (leur hôte est dans `caster.yaml`) ;
- ordre : les rovers d'abord, puis le reste (un rover de l'adresse bloquée abonné à une source
  bloquée elle aussi a donc la raison `adresse_bloquee`) ; une connexion déjà en train de se
  fermer pour une autre raison (fin de sa source, par exemple) garde cette raison-là ;
- coût : un seul calcul de quota par connexion (mesure du 06/12/2026 : 100 000 règles, 300
  connexions dont 150 coupées, 0,15 s, relecture des règles comprise) ;
- une adresse à quota **plus bas mais non nul** n'est pas touchée : ses connexions restent,
  comme l'ancien caster (choisir lesquelles couper serait arbitraire) ;
- la coupure a lieu au tour suivant de la boucle, juste après le rechargement : la connexion de
  l'API qui l'a demandé n'est jamais fermée pendant le traitement de sa requête (si elle vient
  elle-même d'une adresse bloquée, elle est coupée ensuite, sa réponse partie ou non) ; rien
  n'est plus envoyé au client coupé ; une adresse de `hub_addresses` n'est jamais coupée (§ 4.3).

Journal (INFO) : `<préfixe> address blocked by the blocklist after reload, dropping` par
connexion, puis `blocklist: N connection(s) of blocked addresses dropped after reload`.
Événements : `source.down` et `rover.disconnect` avec `reason_code` `adresse_bloquee`
(`evenements.md` § 4.2, § 4.3) ; métriques `caster_disconnects_total{reason="adresse_bloquee"}`
(`metrics.md` § 4.2). Raison : une révision renvoyée par le hub doit fermer aussi les sessions
ouvertes d'une adresse bloquée pendant une coupure (`conception-secours.md` § 4.4).
Essais : instances « admin-pb-adresses-bloquées » et « admin-pb-blocage-suite » de
`tests/admin_pb.py` (la seconde : rover d'un point de montage virtuel NEAR ; adresses annoncées
par un mandataire de confiance en IPv6, dont la voisine du même /64 sans règle n'est pas coupée,
et en `::ffff:a.b.c.d`, coupée comme `a.b.c.d` ; hôte VBS exempté, jamais coupé ; révision
appliquée par l'API depuis une adresse qu'elle bloque : adoptée, et sa connexion coupée).

### 4.3 Adresses du hub (`hub_addresses`, extension)

Liste d'adresses IP ou de préfixes `a.b.c.d/n` (même forme que `trusted_http_proxy`), **vide par
défaut** : rien ne change. Relue à chaque rechargement. **Règle (décisions du propriétaire du
06/12/2026)** : la liste de blocage ne s'applique pas aux adresses de cette liste (adresse
cliente, celle du quota, § 4), comme pour un hôte VBS exempté.

- **Coupure au rechargement** (§ 4.2) : une connexion du hub n'est jamais coupée, même si la
  liste de blocage bloque son adresse. Une ligne WARNING par connexion gardée :
  `<préfixe> hub address (hub_addresses) blocked by the blocklist after reload, connection kept`,
  puis `blocklist: N connection(s) of the hub kept although its address is blocked
  (hub_addresses: the blocklist is not applied to it)`. « Jamais coupée » s'entend de cette
  coupure-là : un rover du hub abonné à une source coupée (venue d'une autre adresse bloquée)
  part avec elle, comme tout rover d'une source partie.
- **Nouvelle connexion** : acceptée même au-delà du quota de la liste de blocage (quota 0
  compris), avec une ligne WARNING par connexion acceptée ainsi : `<adresse> <n°> hub address
  (hub_addresses) over the blocklist quota (N connections, max Q), accepted` (derrière un
  mandataire de confiance : `<préfixe> hub address …`, sans numéro en plus). Le bannissement
  après des échecs d'authentification, le plafond global et les autres contrôles restent
  appliqués.
- **Alerte au démarrage et à chaque rechargement** : pour chaque élément de `hub_addresses` que
  la liste de blocage limite (règle trouvée pour son adresse, ou pour l'adresse de début d'un
  préfixe), une ligne WARNING : `blocklist: hub address <élément> (hub_addresses) is limited by
  the blocklist (max Q), the blocklist is not applied to it`.
- Toute l'adresse est protégée, quel que soit l'usage de la connexion. L'API Protobuf ne sert
  que la machine elle-même : si le hub y parle par `127.0.0.1` ou `::1`, mettre cette adresse
  dans la liste protège aussi **toutes** les connexions locales (bases, mandataire local sans
  ligne PROXY…), qui échappent alors à la liste de blocage. Lister de préférence l'adresse
  publique du hub quand il passe par un mandataire de confiance.
- Avec `blocklist_drop_on_reload: true` et `protobuf_api: true` (valeur du démarrage, seule en
  service) mais sans `hub_addresses`, une ligne WARNING le dit au démarrage et à chaque
  rechargement (pas par `caster --check`, qui ne fait que contrôler le fichier) :
  `blocklist_drop_on_reload is on without hub_addresses: a blocklist entry covering the hub
  address would also drop the hub connection (docs/contrats/auth.md 4.3)`.
- Comme pour `trusted_http_proxy`, un préfixe IPv6 de moins de /96 ne couvre pas les adresses
  IPv4 (avertissement au chargement).

Essais : `tests/test_config.c` (lecture, refus), `tests/test_schema.c`, instance
« admin-pb-hub-protégé » de `tests/admin_pb.py` (l'adresse du hub bloquée garde son rover et sa
connexion d'administration ouverte, avec les lignes au journal ; l'alerte « limited by the
blocklist » paraît au démarrage et au rechargement ; une nouvelle connexion du hub bloqué est
acceptée et servie, avec sa ligne, en direct comme annoncée par un mandataire de confiance ; une
autre adresse bloquée est coupée, puis refusée, dans les deux cas ; sans `hub_addresses`,
l'alerte paraît et le hub est coupé, puis refusé).

## 5. Inconnu ou non établi

- Comptage des connexions sortantes (proxy amont, VBS) dans le quota : non observé (étapes 5
  et 7).
- Adresses IPv4 vues en IPv6 (`::ffff:a.b.c.d`) et quota en IPv6 chez l'ancien caster : non observés
  (pas d'IPv6 sur la machine d'essai). Ici : § 4 (ramenées à l'IPv4 partout ; quota par /64).
  Les écoutes IPv6 de ce caster sont en `IPV6_V6ONLY` : le noyau ne lui donne jamais une telle
  adresse, elle ne vient que d'un mandataire de confiance.
- `host.auth` : forme d'une CLÉ IPv6 (elle contiendrait des `:`) ; usage pour la synchronisation
  de nœuds : non observés (étape 7).
- Ordre des lignes au rechargement : chez l'ancien caster (p24), « Removing sourcetable.dat » vient
  avant « Reusing listener » ; ici après. Le banc trie le journal général : sans effet au banc.

## 6. Bannissement progressif (extension)

L'ancien caster ne bannit pas (§ 4.1). Ce caster, **par défaut**, bannit une adresse après 5 mots de
passe faux en une minute (source ou rover) : 60 s, doublé à chaque nouveau bannissement jusqu'à
1 h ; l'adresse est celle d'après la ligne PROXY ou le `X-Forwarded-For` d'un mandataire de
confiance, comme le quota. Les connexions d'une adresse bannie sont gardées 10 s sans réponse
puis fermées ; une requête qui arrive sur une connexion ouverte avant le bannissement est fermée
sans réponse et sans contrôle d'identifiants. Règles, réglages et mesures : [`../extensions/acces.md`](../extensions/acces.md)
§ 3. Le banc 04 (4 échecs comptés) n'atteint pas le seuil : identique.
