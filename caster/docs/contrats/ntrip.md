# Contrat : protocole NTRIP (rovers, sources, erreurs, VBS)

État : étape 3 (cœur NTRIP), 27/11/2026 ; étape 6 (NEAR), 02/12/2026. Les § 1 à 5 sont servis
par ce caster (`src/http/`, `src/ntrip/`, `src/rtcm/`, `src/net/`, `src/near/`) et vérifiés au
banc (01, 02, 03, 07, 08, 10, 11 : 0 écart). Écarts voulus de
l'étape 3 : § 8. Journaux : [`journaux.md`](journaux.md). Méthode et notation des preuves (banc NN, sonde pN) : voir `sourcetable.md` en tête.
Valeurs par défaut des délais : `defauts.md`.

## 1. Version du protocole

L'ancien caster choisit la forme de la réponse ainsi (banc 01, 02 ; sonde p1) :

- **NTRIP 1** : un `User-Agent` **contenant** `ntrip` (casse indifférente, n'importe où :
  `NTRIP x`, `NTRIPClient`, `xNTRIP`, `curl ntrip`, `Ntrip` ; pas `NTRI` ni un en-tête
  `X-User-Agent`, p19) **et** aucun en-tête `Ntrip-Version: Ntrip/2.0` — quelle que soit la
  version HTTP de la ligne de requête (1.0 ou 1.1). Plusieurs `User-Agent` : un seul qui contient
  `ntrip` suffit, dans n'importe quel ordre (p19).
- **NTRIP 2** : un en-tête `Ntrip-Version` valant `Ntrip/2.0` (blancs de tête et de fin retirés,
  casse indifférente : `ntrip/2.0`, `NTRIP/2.0`, `\t Ntrip/2.0 ` ; pas `Ntrip/2.0x`) ; un
  `Ntrip-Version: Ntrip/1.0` ultérieur ne l'annule pas (p19).
- **HTTP simple** : ni l'un ni l'autre ; réponses de la forme NTRIP 2, avec `text/plain` pour la
  sourcetable.

Toutes les réponses HTTP portent `Server: NTRIP RTK Community Server 0.8.1`, `Date:` et
`Ntrip-Version: Ntrip/2.0`, y compris en NTRIP 1 quand la réponse est HTTP. **Ici** (écart voulu,
décision du propriétaire du 28/11/2026) : `Server: NTRIP rtk-community-caster/0.1.0`, le nom
propre de ce caster et sa version (une seule constante, `src/commun/version.h`) ; le reste de
la réponse est inchangé. Au banc, cet en-tête est le seul écart sur 01, 02, 04, 07, 08, 09
(`banc/ecarts-voulus.txt`, `banc/README.md`). La connexion est
toujours fermée après une réponse sans flux (`Connection: close`, même si le client demande
`keep-alive`, banc 01 c6). Fins de ligne `\n` seules acceptées (p1).

### 1.1 Lecture de la requête (sondes p1, p9, p19)

- Ligne de requête : coupée au premier octet nul ; mots séparés par **une** espace ou **une**
  tabulation, un mot vide compte. Un mot (`GET`, `SOURCE`, ligne vide) : 400 ; deux mots :
  protocole `HTTP/0.9` ; plus de trois (`GET  /  HTTP/1.1`, `GET / HTTP/1.1 extra`, espace
  finale, `SOURCE  pw  /M`) : 400, sans journal d'accès. Le troisième mot n'est pas vérifié
  (`GET / FOO`, `HTTP/9.9` : servis). Une ligne vide avant la requête : 400. Un `\r` seul au
  milieu reste dans la ligne (`GET / HTTP/1.1\r\rUser-Agent…` : 400).
- Méthodes (casse comprise) : `GET`, `POST`, `SOURCE` ; toute autre (`get`, `HEAD`, `PUT`,
  `DELETE`, `CONNECT`, `BREW`) : 501, après le journal d'accès.
- `GET` ou `POST` dont le chemin ne commence pas par `/` (`GET BASE1`, `GET http://h/BASE1`,
  `POST BASE1`) : 400, après le journal d'accès ; les paramètres (`?x=1`) sont ignorés.
- En-tête : nom jusqu'au premier `:` (casse indifférente, rien retiré : `User-Agent :` n'est
  pas `User-Agent`), valeur sans les blancs de tête et de fin. Admis sans effet : ligne de
  continuation (` X: y`), valeur vide (`X:`), nom vide (`: x`). Sans `:` : 400.
- `Content-Length` lu comme `atoi` sur 32 bits (`abc` : 0, accepté) ; sur un `GET` le corps est
  ignoré. `Transfer-Encoding` autre que `chunked` (`gzip`) : ignoré.

## 2. Rovers (`GET /MOUNT`)

### 2.1 Réponses

| Cas | Réponse | Preuve |
|---|---|---|
| NTRIP 1, base vivante | `ICY 200 OK\r\n\r\n` puis le flux | banc 02 c1 |
| NTRIP 2 ou HTTP simple, base vivante | en-têtes ci-dessous puis le flux, **sans** `Transfer-Encoding: chunked` ni `Content-Length` | banc 02 c2, c3 ; banc 05 c1 |
| point de montage virtuel (champ 12 ≠ 0, `NEAR`) | même réponse **immédiatement**, avant toute GGA ; le flux commence quand une base est choisie | banc 03 ; p15 |
| point de montage inconnu ou sans source | NTRIP 1 : la sourcetable ; sinon `HTTP/1.1 404 Not Found` | banc 01 c4, c5 ; banc 04 c2 |
| `GET /BASE1?x=1` | comme `/BASE1` | p1 |
| `GET BASE1` (sans `/`) | `400 Bad Request` | p1 |
| `Authorization` présent ou non, juste ou faux | **aucun effet** (pas de contrôle des rovers, `auth.md` § 3.2) ; ici de même sans `rover_auth_file` ; avec : compte, droit et plafond vérifiés avant le flux (extension, [`../extensions/acces.md`](../extensions/acces.md)) | banc 04 c1 ; p1 |
| point de montage virtuel sans GGA (NTRIP 1 ou 2) | `ICY 200 OK` ou en-têtes, puis rien ; fermé à `idle_max_delay` (« last_send: 4 seconds ago, max 3 ») | p19 |

En-têtes d'un flux NTRIP 2 (banc 02 c2) :

```
<<< HTTP/1.1 200 OK\r\n
<<< Server: NTRIP RTK Community Server 0.8.1\r\n
<<< Date: Fri, 27 Nov 2026 20:02:44 GMT\r\n
<<< Ntrip-Version: Ntrip/2.0\r\n
<<< Connection: close\r\n
<<< Content-Type: gnss/data\r\n
<<< Cache-Control: no-store, no-cache, max-age=0\r\n
<<< Pragma: no-cache\r\n
<<< \r\n
```

### 2.2 Flux

- Les octets de la source sont relayés **tels quels**, trames RTCM ou non : du texte reçu avant
  une trame est relayé (banc 08 : `texte avant la trame\r\n` arrive au client) ; une trame au CRC
  faux est relayée aussi (banc 08 : trame de zéros coupée en deux envois, relayée, journal
  « RTCM: bad checksum! »).
- Regroupement en paquets (p20) : un paquet qui commence par `0xD3` est une trame, de longueur
  donnée par les 10 bits de poids faible des octets 2-3 (les 6 bits réservés ne sont pas
  vérifiés : `D3 FC 05` est une trame de 5 octets), relayée **entière** (une trame coupée
  attend sa fin : rien n'est relayé de sa première moitié), CRC faux compris ; tout ce qui
  précède le prochain `0xD3` est relayé **aussitôt** (« resending N bytes »), même seul
  (`abc`, `xyz` puis fin de la source). Longueurs 0 et 1 023 admises. Un `0xD3` au milieu d'un
  texte commence une trame qui avale les octets suivants (`ab D3 00 05 cd` + trame : `ab`, une
  trame de 11 octets au CRC faux, puis 10 octets hors trame).
- Quand la source part (fermeture, RST, délai de lecture), ses clients sont fermés (banc 02, 08) ;
  un client qui coupe (RST) n'affecte pas les autres (banc 08). Une deuxième source sur un point
  de montage vivant est refusée (`ERROR - Mount Point Taken or Invalid`, 409) : la première
  reste (p15, p19) ; il n'y a pas de remplacement.
- Un rover n'a **pas de délai de lecture** (`ntripsrv_default_read_timeout` ne le coupe pas,
  p19) : seuls `idle_max_delay`, la file et la fin de sa source le ferment.
- Client qui ne reçoit plus rien depuis `idle_max_delay` secondes : fermé (« last_send: 8 seconds
  ago, max 7, dropping » avec 7 s, p6c ; banc 03, 05 : 3 s).
- Client trop lent : fermé dès que plus de `backlog_evbuffer` octets attendent dans le caster
  (« dropping due to backlog len 17102 (max 16384) », p6a-p6e) : la file est mesurée après
  l'ajout de chaque paquet (17 paquets de 1 006 octets), le rover est coupé sans vider sa file.
  Ici, de même : mémoire par rover bornée à `backlog_evbuffer` + un paquet, plus le tampon du
  noyau (`backlog_socket`).

### 2.3 GGA

- Envoyée par le rover dans le flux montant, une ligne NMEA par `\r\n`. Pour un point de montage
  virtuel elle choisit la base (banc 03) ; pour une base nommée la position est seulement notée
  (API `/net`, champs `position`, `gga`, p15).
- En-tête `Ntrip-GGA: $GPGGA,…` (NTRIP 2) : **pris en compte comme une première GGA** ; la base
  la plus proche est choisie dès la requête (p15 : `NEAR` avec Ntrip-GGA à Paris, `BASE1` servie,
  `/net` : `virtual_mountpoint: BASE1`, `gga.count: 1`).
- GGA à somme fausse, latitude `nan`, ligne vide : ignorées, aucune base choisie (banc 03 r4).
- Ligne de plus de 512 octets sans fin : **`HTTP/1.1 400 Bad Request` écrit au milieu du flux**
  (après `ICY 200 OK`), puis fermeture ; journal « client line exceeds 512 bytes » (banc 03 r5).
  Ici de même depuis l'étape 6 : l'étape 3 fermait sans rien écrire (écart que le propriétaire
  n'avait pas décidé ; il est retiré pour que le banc 03 soit identique, et la question lui est
  posée dans la PR de l'étape 6).

#### Choix de la base la plus proche (étape 6 : `src/near/`, `src/ntrip/near.c`)

Tout point de montage virtuel suit les règles ci-dessous, `NEAR4` compris : NEAR4 est un point
de montage virtuel comme NEAR (GGA dans le flux ou en-tête `Ntrip-GGA`, mêmes calculs, même
hystérésis), dont le flux est converti en MSM4 par un `rtcm_filter` (`apply: NEAR4`, `conversion:
msm7_4`) : [`rtcm-filtre.md`](rtcm-filtre.md), banc 12.

- **GGA lue** : le lecteur commun `src/commun/gga.c` (le même que les totaux, `evenements.md`
  § 4.7) : somme juste, `ddmm.m…`/`dddmm.m…`, minutes < 60, 8 décimales au plus, bornes ±90° et
  ±180° ; qualité **1 à 8** admise pour NEAR (0, « pas de position », ignorée ; l'ancien caster n'a été
  vu qu'avec 1 et 4). Une GGA refusée est ignorée sans un mot.
- **Position** : degrés + minutes / 60 en simple précision, comme l'ancien caster l'écrit
  (`dist_table from (50.619999, 3.050000)` pour 50,62° et 3,05°).
- **Candidates** : bases **vivantes** dont la ligne STR existe, réelle (champ 12 = 0), sans
  `no-near` (champ 19), sans `SSR` dans le format (champ 4, casse indifférente : règle choisie
  ici, l'ancien caster écarte `RTCM3 SSR`, banc 03), avec une position lisible (latitude dans ±90°).
  **Position d'une base : celle de la sourcetable** (sonde p13 : bases sans 1005, choix fait ;
  les 1005 du banc donnent la même position). À distance égale, la première par ordre des octets
  du point de montage.
- **PPP-RTK** (extension, décision du propriétaire du 07/12/2026, **éteinte par défaut**) : une
  base dont le point de montage est écrit dans `ppp_rtk_mountpoints` (`caster-yaml.md`) n'est
  **jamais** candidate, quelle que soit sa ligne STR (format sans « SSR » compris) : ni NEAR ni le
  VBS ne la servent, et elle ne compte pas pour la distance qui décide du VBS (§ 6). Un rover
  la reçoit seulement en la demandant par son nom. Regardé juste après l'arrêt d'urgence, avant
  la ligne STR (`/virtuels` : exclusion `ppp_rtk`). Au rechargement qui l'ajoute à la liste, les
  rovers NEAR et VBS qui la recevaient en sont détachés aussitôt, sans attendre leur GGA suivante,
  et un nouveau choix est fait depuis leur dernière position : `PPP1 is in ppp_rtk_mountpoints: N
  NEAR or VBS rover(s) detached, new choice made`, puis pour chaque rover la ligne de son nouveau
  choix (`Switching virtual source from PPP1 to …`, raison `base_ecartee` ; pour un rover VBS
  dont la nouvelle base la plus proche est dans la fenêtre, la ligne du VBS). Sans autre
  candidate, le rover reste sans base, comme à la fin d'une base (§ 2.3 ci-dessus). Les rovers
  qui l'ont demandée par son nom la gardent. Un point de montage
  `vbs_mountpoint` ne peut pas être dans la liste (refus à la lecture). Essais :
  `tests/service.py` (instance « ppp-rtk »), `tests/virtuels.py`, `tests/test_config.c`,
  `tests/test_schema.c`, `tests/test_virtuels.c`.
- **Distance** : haversine sur une sphère de **6 371 000 m**, positions et résultat en simple
  précision, trigonométrie en double. **Mesure qui la fonde** : les 22 distances écrites par
  l'ancien caster au banc (03 : 9, 10 : 3, 11 : 2) et aux sondes (p3 : 2, p13 : 8) sont retrouvées au
  centième de mètre près (`%.2f`), toutes (`tests/test_near.c`, `essai_distances_actuel`) ; le
  même calcul entièrement en double précision n'en retrouve aucune (écarts jusqu'à 0,34 m), en
  double sur des positions en simple précision 7 sur 12 (banc) ; un rayon de 6 371 008,8 m
  s'écarte jusqu'à 0,76 m, 6 378 137 m jusqu'à 623 m. Aux antipodes, cette formule en simple précision perd jusqu'à
  quelques kilomètres, sans effet sur un choix de base ; le terme `h` y est borné à [0, 1] (son
  arrondi pouvait dépasser 1 et donner une distance NaN : écart sans effet sur les distances du banc).
- **Calcul** : à la première GGA valide (en-tête `Ntrip-GGA` compris) ; tant qu'aucune base n'est
  servie, à la GGA valide qui arrive **1 s au moins** après le calcul précédent (écart voulu,
  relecture des PR 34 et 35 : l'ancien caster calcule, ici calculait, à chaque GGA, et un client qui
  envoie ses GGA en rafale sans base à servir faisait écrire une ligne `dist_table` par GGA) ; ensuite **10 s au moins** après le calcul précédent **et** un
  déplacement de **plus de 10 m** depuis lui (banc 03, 11), ou des candidates qui ont changé
  depuis (une base arrivée ou partie, un rechargement : écart voulu, relecture de la PR 34 ; sans
  cela, un rover immobile basculé sur une base lointaine pendant une coupure de la plus proche y
  restait après son retour). Chaque calcul écrit `dist_table` (`journaux.md`), sauf celui dû
  seulement à des candidates qui ont changé (rover immobile, base courante encore candidate) qui
  nomme les mêmes deux bases que le précédent (écart voulu, même relecture : sans cela, chaque
  arrivée ou départ de base et chaque rechargement faisait écrire une ligne par rover NEAR, jusqu'à
  1 000 lignes par seconde pour 10 000 rovers). Banc 03 et 11 inchangés (leurs recalculs suivent
  un déplacement) ; essai : instance « near-journal » de `tests/service.py`.
- **Règle** : sans base servie, la plus proche ; sinon une autre base n'est prise que si elle
  est plus proche de **plus de** `hysteresis_m` (500 par défaut, 0 vaut absent : p13, 298,78 m
  gardée, 802 m changée) ; une base courante qui n'est plus candidate (`no-near` posé, ligne STR
  retirée au rechargement) est quittée malgré l'hystérésis (banc 11).
- **Base courante devenue inadmissible, sans remplaçante** (depuis le 25/12/2026 ; avant, le rover
  la gardait) : l'envoi s'arrête, la connexion reste ouverte (`Leaving virtual source A: no base
  allowed for this rover, waiting` ; `/virtual` : `served_by: "none"`, `last_reason:
  "base_ecartee"`, sans bascule de plus). `idle_max_delay` ferme ensuite la connexion comme pour
  tout rover à qui rien n'est envoyé. Le service reprend seul dès qu'une base est admise : au
  rechargement qui la rend, ou à la GGA suivante si c'est une source qui arrive.
- **Délai après un rechargement** : un rover qui envoie ses GGA quitte la base à son calcul suivant
  (ci-dessus, banc 11) ; les autres au plus tard **13 s** après le rechargement, même sans aucune
  GGA, depuis leur dernière position. Avec `near_respect_rights`, tous aussitôt. Les rovers dont la
  base reste admise ne sont ni coupés ni déplacés.
- **Droits des comptes** (extension, clé `near_respect_rights`, **absente ou `false` : rien ne
  change** ; `true` dans la configuration livrée par le hub) : avec `rover_auth_file`, un rover n'a
  comme candidates que les bases qu'il pourrait demander par leur nom : celles ouvertes à tous
  (ligne `public`), et celles de son compte (nommées, par un groupe, ou `*` : toutes). Vaut pour
  tout point de montage virtuel et pour le repli du VBS ; la fenêtre du VBS (§ 6), elle, se juge
  sur toutes les candidates (aucune n'est servie par là). `no-near`, `ppp_rtk_mountpoints` et les
  autres exclusions restent prioritaires, pour un compte `*` aussi. Le droit au seul point
  de montage `NEAR` ne donne donc plus aucune base réservée. Un rover entré sur un point de montage
  **public** n'est pas identifié, même s'il envoie un compte (`acces.md` § 2.1) : il a les bases
  ouvertes à tous. La règle d'accès WebAssembly n'est consultée que pour le point de montage
  demandé, pas pour chaque base. Essais : instances « near-droits » et « near-retrait » de
  `tests/virtuels.py`, `essai_index_partiels` de `tests/test_near.c`, `fuzz_near`.
- **Abonnement** : `Switching virtual source from (null) to BASE1`, `subscription done to BASE1`,
  puis la **dernière trame 1005 ou 1006** (CRC juste) reçue de cette base est envoyée au rover
  avant son flux (banc 03 r1, r2, r3 et 11 : la 1005 envoyée par la base avant l'arrivée du
  rover lui parvient en premier ; un rover d'une base nommée ne la reçoit pas, banc 02).
- **Événements** : `rover.connect` au premier choix, avec le point de montage demandé (`NEAR`),
  `rover.bascule` à chaque changement (`evenements.md` § 4.3) ; ni la base, ni la position.
- **Administration** : base servie, distance (0,1 km), heure du dernier choix, bascules et
  dernière raison de chaque rover virtuel, candidates et exclusions des bases : lues par le hub sur
  `GET /adm/api/v1/virtual` (`admin-api.md` § 6, éteint par défaut), jamais la position.
- **Charge** : index des candidates en arbre k-d (vecteurs unitaires : pôles et méridien 180°
  sans cas à part), refait à la première recherche qui suit l'arrivée ou le départ d'une base ou
  un rechargement. Mesure locale (`make charge-near`, x86, un cœur) avec 1 000 bases et 10 000
  rovers à une GGA par seconde : lecture d'une GGA 0,47 µs ; recherche 1,95 µs par l'index contre
  64,5 µs par le parcours de toute la table (33 fois moins) ; construction de l'index 106 µs ;
  si chaque GGA déclenchait un calcul, 1,9 % d'un cœur (64,5 % sans index) ; avec la règle de
  calcul, 59 966 recherches pour 600 000 GGA, **0,19 % d'un cœur**. Index et parcours rendent
  les mêmes bases (600 000 GGA ; 20 000 positions de plus aux pôles et au méridien 180° dans
  `tests/test_near.c`, et le fuzz `fuzz_near`).
- **Ici, non observé chez l'ancien caster** : quand la source de la base d'un rover NEAR part, le rover
  **n'est pas coupé** ; une autre base lui est choisie depuis sa dernière position (journal
  `Switching virtual source from BASE1 to BASE2`, `rover.bascule` `base_ecartee`) ; sans autre
  base, il attend sa GGA suivante et `idle_max_delay` le ferme comme avant. Une base courante qui
  n'est plus candidate est quittée au calcul suivant même si le rover n'a pas bougé (10 s au
  moins après le précédent) ; l'ancien caster n'a été vu la quitter qu'après un déplacement (banc 11).

## 3. Sources

| Forme | Requête | Réponse acceptée | Preuve |
|---|---|---|---|
| NTRIP 1 | `SOURCE motdepasse /MOUNT\r\n` (+ en-têtes facultatifs, `Source-Agent`) | `ICY 200 OK\r\n\r\n` | banc 02 s1 |
| NTRIP 1 sans `/` | `SOURCE motdepasse MOUNT` | acceptée (`ICY 200 OK`) | p15 |
| NTRIP 1 avec version | `SOURCE motdepasse /MOUNT HTTP/1.0` | `400 Bad Request` | p15 |
| NTRIP 1 incomplète | `SOURCE /BASE1`, `SOURCE` | `400 Bad Request` (journal d'accès : `SOURCE *** HTTP/0.9`) | p1 ; banc 07 e12 |
| NTRIP 2 | `POST /MOUNT HTTP/1.1` + `Authorization: Basic` (+ `Ntrip-Version`, facultatif : p15) | `HTTP/1.1 200 OK` + `Connection: close`, `Cache-Control`, `Pragma` | banc 02 s2 |
| NTRIP 2 chunked | idem + `Transfer-Encoding: chunked` | idem ; fin du flux par `0\r\n\r\n` puis fermeture | banc 02 s3 |
| `POST … HTTP/1.0` | | acceptée | p15 |

Refus : voir `auth.md` § 3.1 (`ERROR - Bad Password`, `ERROR - Mount Point Taken or Invalid`,
401, 409). Source muette pendant `source_read_timeout` s : fermée (« ntripsrv read timeout »,
banc 08 avec 15 s), ses clients ensuite.

Compléments (p19, p23) :

- `POST` : sans `Authorization`, ou identifiants faux : 401 ; `Authorization` non décodable
  (base64 invalide ou sans `=` de remplissage, sans `:`, schéma autre que `Basic`, casse du
  schéma indifférente) : « Can't decode Authorization », 401 ; plusieurs `Authorization` : **le
  dernier** compte ; point de montage dans `source.auth` mais pas dans la sourcetable (sans
  joker) : **404** ; vivant : 409 ; `POST /` : 401.
- `SOURCE` : point de montage sans entrée dans `source.auth` (virtuel `NEAR` compris, `/` seul) :
  `ERROR - Bad Password`.
- `Transfer-Encoding: chunked` est décodé aussi après `SOURCE` (NTRIP 1, p23).
- Décodage chunked (p21) : ligne de taille terminée par `\r\n` exactement (avec des `\n` seuls,
  rien n'avance) ; taille lue comme `strtoul(…, 16)` (extension `;x=y`, zéros en tête, `0x`,
  espace finale admis ; `-10` ou plus de 16 chiffres : morceau sans fin, tout est relayé) ; sans
  chiffre (`zz`) : « failed chunk_len », fin de la source ; deux octets après les données sont
  la fin du morceau : autres que `\r\n` (« Wrong chunk trailer 0x58 0x58 »), la lecture
  continue ; morceau `0` puis deux octets quelconques : fin de la source, sans « Connection
  closed ».

## 4. Requêtes invalides (banc 07 ; sondes p1, p9)

| Requête | Réponse |
|---|---|
| ligne vide, `GET` seul, `En-tete sans deux-points`, tampon de 1 200 `X` sans fin de ligne, `GET BASE1` | `HTTP/1.1 400 Bad Request` |
| méthode inconnue (`BREW`), `HEAD`, `OPTIONS`, `PUT` | `HTTP/1.1 501 Not Implemented` |
| ligne d'en-tête plus longue que `http_header_max_size` | `HTTP/1.1 431 Request Header Fields Too Large` |
| ligne de requête plus longue que `http_header_max_size` | `HTTP/1.1 400 Bad Request` |
| `Content-Length` > `http_content_length_max`, ou négatif, ou plus grand qu'un entier 32 bits (journal : `Content-Length -727379968` pour 10¹²) — sur `GET` comme sur `POST`, **avant** l'authentification | `HTTP/1.1 413 Content Too Large` |
| `GET /../../etc/passwd` | `404 Not Found` |
| `GET / HTTP/9.9`, `GET /\0BASE1` | `200 OK` (sourcetable) |
| poignée de main TLS sur une écoute en clair | rien, fermeture au délai de lecture |
| requête en clair sur une écoute TLS (étape 9) | rien, fermeture aussitôt (`TLS handshake failed: http request`, `caster-yaml.md` § TLS des écoutes) |
| connexion muette | rien, fermeture au délai de lecture (`ntripsrv_default_read_timeout`) |

Toutes ces réponses : `Server`, `Date`, `Ntrip-Version: Ntrip/2.0`, `Connection: close`, sans
corps. Limites mesurées (p9) : une **ligne** (requête ou en-tête) de `http_header_max_size`
octets est acceptée, une de plus est refusée (512 : en-tête `X: ` + 509 octets accepté, 510
refusé ; défaut 8 192), dès que la ligne dépasse, sans attendre sa fin (banc 07 e6). **Le
nombre d'en-têtes n'est pas borné** chez l'ancien caster : 4 000 en-têtes de 56 octets sont acceptés
(p9). **Borné ici à 100** (écart voulu, objectif 2 « en-têtes répétés ») : le 101ᵉ donne `431
Request Header Fields Too Large`.

## 5. Écoute derrière un frontal (banc 07)

- `proxy_protocol: true` : chaque connexion doit commencer par une ligne PROXY v1 ; sans elle :
  `400 Bad Request`, journal « PROXY line expected on this listener » ; ligne invalide
  (`PROXY TCP4 pas-une-adresse …`) : 400.
- Ligne valide : l'adresse annoncée remplace celle du pair (journal d'accès `192.0.2.10:0`).
- `PROXY UNKNOWN` : l'adresse du pair est gardée, `X-Forwarded-For` est **ignoré** sur cette
  écoute (journal `127.0.0.1:…`).
- Sur une écoute normale, `X-Forwarded-For` venant d'un `trusted_http_proxy` remplace l'adresse
  (x5 : 127.0.0.9 annoncé, bloqué par la blocklist, fermé sans réponse).

Compléments (p22) :

- `X-Forwarded-For` (nom de `trusted_http_ip_header`, casse indifférente) : le **dernier**
  élément de la liste est pris (`10.0.0.1, 127.0.0.9` : 127.0.0.9) ; illisible : 400 ; venant
  d'un pair hors `trusted_http_proxy` : ignoré. Il est ignoré sur une écoute `proxy_protocol`.
  **Plusieurs en-têtes : le dernier est cru** (écart voulu, décision du propriétaire du
  02/12/2026) : un frontal qui *ajoute* son en-tête (HAProxy `option forwardfor`) le met après
  ceux que le client a pu écrire lui-même ; croire le premier laissait le client choisir son
  adresse (échapper au blocage, faire bannir quelqu'un d'autre). L'adresse est remplacée à la fin
  des en-têtes ; chaque en-tête est contrôlé à sa lecture (illisible : 400, même après un
  en-tête valide, et sans que celui-ci soit appliqué). D'un pair hors `trusted_http_proxy`, tous
  les en-têtes sont ignorés, même illisibles. Conséquence : une ligne de journal écrite **pendant
  les en-têtes** (`Content-Length 201: exceeds max configured value`, par exemple) porte encore
  l'adresse du pair, le mandataire, et non l'adresse annoncée (tableau du § 8).
- Le quota est recompté sur l'adresse annoncée (« 192.0.2.5:0 16 over quota (2 connections,
  max 1) » : la connexion précédente de la même adresse annoncée compte).
- Ligne PROXY : `PROXY ` exact (`proxy …` : « PROXY line expected », 400) ; d'un pair hors
  `trusted_http_proxy` : « PROXY line from a peer outside trusted_http_proxy, dropping »,
  fermée sans réponse ; `TCP6` admis ; trop peu de mots : 400 ; ports non lus (`abc` admis,
  journal `:0`).

## 6. Aiguillage VBS (banc 10 ; sonde p14)

Configuration du banc : `vbs_mountpoint: VBS`, fenêtre 13-60 km, caster VBS simulé sur
127.0.0.1:24103. Servi ici depuis l'étape 6 (`src/near/vbs.c`, `src/ntrip/vbs.c`) : banc 10
identique.

1. Le rover demande `/VBS` : réponse `200 OK` immédiate (comme NEAR), **même sans ligne `VBS`
   dans la sourcetable** (banc 10 : la sourcetable n'en a pas ; le point de montage n'y est pas
   listé).
2. À chaque calcul (règle du § 2.3 : première GGA valide, puis 10 s et 10 m), si la base candidate
   la plus proche est dans la fenêtre (26,7 km), le caster ouvre **une** connexion vers le caster
   VBS :

   ```
   <<< (reçu par le caster VBS simulé, banc 10 u1)
   GET /46.000000/4.840000/147.0?c=3.1 HTTP/1.1\r\n
   Host: 127.0.0.1:24103\r\n
   User-Agent: NTRIP RTK Community Client 0.8.1\r\n
   Content-Length: 0\r\n
   Connection: close\r\n
   Ntrip-Version: Ntrip/2.0\r\n
   \r\n
   ```

   Chemin : latitude et longitude en degrés décimaux à 6 décimales (position en simple précision,
   `46.099998` pour 46,1°), puis l'**altitude ellipsoïdale** à une décimale (GGA : altitude 100 m
   + ondulation 47 m = 147.0), puis `?c=<identifiant de connexion du rover>.<essai>` (1 au premier
   essai du rover, puis 2, 3…). Pas d'`Authorization`. Ici, sans altitude lisible dans la GGA :
   `0.0` (non observé).
3. Journal (banc 10, p14 pour l'ordre) : la connexion sortante prend le numéro suivant
   (`- 4 Connection: (keepalive) 0`, `- 4 Starting source_fetcher from 127.0.0.1:24103`), le rover
   `Switching virtual source from (null) to vbs:3.1`, `subscription done to vbs:3.1`, `VBS:
   attached at 127.0.0.1:24103, tile 46.0/4.8 (nearest base 26.7 km)` ; puis `127.0.0.1:24103 4
   Connected to 127.0.0.1:24103 for /46.000000/…`.
4. Réponse `200` du VBS : `starting redistribute for vbs:3.1` ; son flux est relayé au rover
   octet pour octet (texte `VBS 0\r\n` compris : `resending 7 bytes`), avec le découpage et la
   borne par rover des sources (§ 2.2) ; les lignes `RTCM: N packets sent…` nomment le flux par
   son chemin sans `/` (`46.000000/4.840000/147.0?c=3.1`). Les GGA **suivantes** du rover sont
   relayées au VBS (la première est dans le chemin) : `$GPGGA,120000.00,4600.0000000,N,…` reçue
   par u1. Ici : seulement les GGA valides (§ 2.3), et seulement tant que moins de 4 096 octets
   attendent l'envoi (un caster VBS qui ne lit plus ne fait pas grossir la mémoire). Réponse
   `Transfer-Encoding: chunked` : décodée (non observé chez l'ancien caster).
5. Le rover part : **la connexion VBS n'est pas fermée** (banc 10 : u1 toujours ouverte 5 s
   après le départ de r1) ; quand le caster VBS ferme : `Server EOF`, `Connection closed,
   duration … ms, bytes received 79 sent 260 left 0.` (octets lus, envoyés, laissés non lus),
   `Unregistered livesource vbs:3.1 type FETCHED`, `Stopping source_fetcher (…) from
   127.0.0.1:24103: not running`. Ici, ce qu'il envoie encore est jeté, et la connexion est
   fermée au plus **30 s** après le départ du rover (durée de l'ancien caster non observée).
6. Base plus proche que `vbs_min_km` (1 km) : base servie directement, pas de VBS (r2).
7. Réponse `404` du VBS : `failed request on /46.099998/…, status_code 404`, connexion fermée
   aussitôt (`bytes received 24 … left 40` : seule la ligne de statut est lue),
   `Unregistered livesource vbs:6.1 type FETCHED`, puis repli sur la base la plus proche :
   `VBS: leaving (upstream refused or failed; nearest base for a while)`, nouveau calcul
   (`dist_table`), `Switching virtual source from vbs:6.1 to BASE2`, `subscription done to
   BASE2` (r3 servi par BASE2, dont la dernière 1005 d'abord, § 2.3).
8. `vbs.port` absent : 2101 (p14) ; `vbs_min_km`/`vbs_max_km` absents : le VBS est essayé à
   26,7 km (fenêtre non bornée, p14) ; ici la fenêtre est obligatoire (`caster-yaml.md`).

L'hôte VBS est exempté du quota par adresse (journal au démarrage).

### 6.1 Ici : choix pour ce qui n'est pas observé (étape 6)

- **Repli** : toute fin de la connexion VBS pendant que le rover y est (statut autre que 200,
  réponse illisible ou en-têtes trop longs, connexion refusée, coupure, délai
  `ntripcli_default_read_timeout` ou `ntripcli_default_write_timeout` : 60 s par défaut, 0 vaut
  60) ramène le rover à la base la plus proche, sans nouvel essai VBS pendant **`vbs.retry_delay`
  secondes** (« for a while » ; durée exacte de l'ancien caster non établie, environ 70 s vue de
  l'extérieur par l'essai de repli du hub). **Réglage** : clé `retry_delay` de l'élément `vbs`
  (`caster-yaml.md`), entier, **60 s par défaut**, de **30 s à 1 h** (3 600 s), relue au
  rechargement ; publiée dans le schéma des réglages (`caster --schema`) sous `vbs.retry_delay`
  pour le back-office (décision du propriétaire du 10/12/2026 ; avant : 5 min fixes). Le délai est
  celui de l'élément `vbs` du point de montage au moment du repli ; un repli en cours garde son
  échéance après un rechargement ; élément retiré : 60 s. Pendant le repli, `/net` donne le temps
  restant dans `vbs.retry_after_s` (`admin-api.md` § 2.1).
- **Nouvel essai à l'échéance** : à la **première GGA valide** reçue après la fin du délai, le
  rover est recalculé sans autre condition (ni 10 s depuis le calcul précédent, ni déplacement) ;
  si la base la plus proche est toujours dans la fenêtre, le VBS est réessayé
  (`?c=<rover>.<essai suivant>`). Un **rover immobile** revient donc au VBS après le délai (avant :
  seulement au recalcul suivant, jamais pour un rover immobile dont la base restait candidate).
  Un rover qui n'envoie plus de GGA n'est pas réessayé : sa position n'est plus suivie. Un
  recalcul ordinaire après l'échéance réessaie aussi le VBS, comme avant. Essai : instance
  « vbs-reessai » de `tests/service.py` (rover immobile, perte du VBS, retour après 30 s, et après
  60 s sans la clé ; jamais avant). Lignes de
  journal en plus : `ntripcli read timeout`,
  `Got an error on connection: …` (une par adresse essayée), `failed request to HÔTE:PORT,
  unreadable response` (l'hôte, pas le chemin : rien de la position du rover dans une ligne qui
  n'est pas de l'ancien caster).
- **Fenêtre** : bornes comprises pour y entrer ; un rover servi par le VBS ne le quitte qu'au-delà
  de la fenêtre élargie de `vbs.hysteresis_m` de chaque côté (500 m par défaut), au calcul
  suivant ; sans base candidate, il y reste. Sans base candidate du tout, pas de VBS (la fenêtre
  demande une distance). À la sortie, une ligne de journal **propre à ce caster** :
  `VBS: leaving (nearest base 12.2 km, out of window)` (distance à la base la plus proche, au
  dixième de kilomètre, jamais la position), puis `Switching virtual source from vbs:… to BASE2`
  et `subscription done to BASE2` ; raison `vbs_sortie` (événement, métrique, `last_reason`).
- **Adresses de `vbs.host`** (relecture des PR 34 et 35) : au démarrage, résolues avant la
  boucle ; au rechargement, une adresse écrite en chiffres tout de suite, un nom par un **fil à
  part** (`getaddrinfo` peut attendre le serveur de noms plusieurs secondes : la boucle, qui sert
  toutes les bases et tous les rovers, ne l'attend jamais ; avant, SIGHUP la gelait deux fois ce
  temps, résolution du VBS et de l'exemption du quota). Pendant la résolution, les adresses
  d'avant du même hôte et du même port servent ; un hôte nouveau n'est pas servi par le VBS avant
  la fin (rover servi par la base la plus proche). Fin : lignes `vbs: HÔTE (IP) exempted from the
  connection quota` ; échec avec des adresses d'avant : `vbs: can't resolve HÔTE, previous
  addresses kept for VBS` (WARNING), gardées ; sans adresses d'avant : les deux lignes `can't
  resolve` du démarrage. Une seule résolution à la fois ; un rechargement pendant elle en lance
  une autre ensuite. **Toutes les adresses** rendues (8 au plus, dans l'ordre) sont essayées
  l'une après l'autre jusqu'à la première qui se connecte (refus ou délai de connexion : la
  suivante ; avant, seule la première l'était) et toutes sont exemptées du quota (une ligne
  chacune ; avant, la première seulement). Essais : instance « vbs-noms » de
  `tests/service.py`, avec un résolveur d'essai chargé devant la libc (`tests/resolveur.c`).
- **Échec sur-le-champ** de la connexion (aucune adresse n'a pu être essayée : descripteurs
  épuisés, famille d'adresse refusée, réseau injoignable…, ou mémoire) : ligne `VBS: can't
  connect to …` (ERR), rover servi par la base la plus proche, et **même repli** (`vbs.retry_delay`) qu'après
  un échec de la connexion (avant : un nouvel essai, et une ligne ERR, à chaque recalcul).
- **Liaison en HTTP clair, sans authentification** : le chemin de la requête (position du rover
  à 6 décimales, altitude) et les GGA relayées passent en clair jusqu'au caster VBS, comme chez
  l'ancien caster (banc 10). À réserver à un caster VBS sur la même machine ou un réseau de confiance ;
  TLS vers le caster VBS : étape 9, décision du propriétaire.
- **Bornes** : connexion non bloquante ; en-têtes de la réponse : ligne de 1 024 octets,
  100 lignes, 16 Kio au plus ; au plus **1 024** connexions sortantes, et aucune quand le plafond
  de connexions (`max_clients`, qui suit la limite de descripteurs) est atteint (une connexion
  sortante y compte) : le rover est servi par la base la plus proche (WARNING, une ligne par
  seconde au plus). Ce refus au plafond `max_clients` compte dans
  `caster_alerts_total{reason="max_clients"}` et l'alerte `max_clients`, comme celui d'un client
  entrant (`metrics.md` § 4.4 ; avant, il n'y comptait pas) ; le plafond de 1 024 n'y compte pas.
  Après un refus (l'un ou l'autre plafond), le rover a le **même repli** (`vbs.retry_delay`) qu'après un
  échec de la connexion : ses recalculs pendant ce temps (déplacement, base qui arrive ou part,
  rechargement) ne retentent pas le VBS et ne comptent aucun refus de plus (relecture de la
  PR 50 : chaque recalcul comptait une alerte).
- **Fin de la connexion sortante quand le rover part** : jamais faite au milieu du travail en
  cours. Le rover peut partir pendant la diffusion d'un paquet de cette connexion (coupé pour
  retard, `backlog_evbuffer`, ou manque de mémoire) : la connexion est fermée par sa minuterie,
  créée dès l'ouverture (mémoire manquante : `out of memory for VBS`, rover servi par la base),
  armée pour le vidage, ou rendue active pour le tour suivant de la boucle si la connexion n'est
  pas établie ou si l'armement échoue (avant : fermée sur-le-champ dans ces deux cas, et la
  diffusion relisait la connexion et sa base libérées). Essai : instance « vbs-minuterie » de
  `tests/service.py` (armement rendu impossible par `tests/minuterie.c`).
- **Octets envoyés au caster VBS** (`caster_sent_bytes_total{type="vbs"}`) : la requête compte à
  chaque adresse essayée, et les GGA mises en file pendant un essai qui échoue restent comptées ;
  le compteur ne recule jamais (avant : ramené à la seule requête à l'essai suivant). La ligne
  `Connection closed, … sent N` ne compte que ce qui est parti par la dernière connexion.
- **`Stopping source_fetcher (0x…)`** : l'ancien caster écrit une adresse mémoire (normalisée au banc) ;
  ici un identifiant opaque de 12 chiffres hexadécimaux (le numéro de la connexion), pour ne rien
  dire de la disposition du processus.
- **`User-Agent: NTRIP RTK Community Client 0.8.1`** : gardé tel quel pour que le banc 10 soit
  identique (le caster VBS le reçoit) ; s'annoncer sous le nom propre de ce caster, comme pour
  `Server:`, serait un écart voulu : décision du propriétaire (question de la PR VBS).
- **Événements** : `rover.connect` au premier choix (VBS compris), `rover.bascule` `vbs` au
  passage au VBS, `vbs_repli` au repli, `vbs_sortie` à la sortie de la fenêtre (`evenements.md`
  § 4.3). Un `vbs_mountpoint` retiré au rechargement n'est pas une sortie de la fenêtre : le
  rover passe à la base la plus proche avec la raison `base_ecartee`, sans la ligne
  `VBS: leaving (…, out of window)`.
- **Cas essayés** (relecture des PR 34 et 35, instances « vbs-cas », « vbs-plafond » et
  « vbs-1024 » de `tests/service.py`) : rover parti avant que la connexion VBS soit établie
  (fermée aussitôt, sans attendre le serveur) ; sortie de la fenêtre (12,8 km de la base : le
  rover reste au VBS, dans l'hystérésis ; 12,2 km : il passe à la base, sa dernière 1005 d'abord,
  et la connexion VBS reste ouverte jusqu'à la fin du serveur, ce qu'il envoie encore étant
  jeté) ; plafond `max_clients` atteint et 1 024 connexions sortantes (le 1 025ᵉ rover servi par
  la base, une ligne WARNING par seconde au plus, une place rendue sert de nouveau).
- **`vbs_mountpoint` retiré au rechargement** pendant qu'un rover y est servi : il reste servi par
  le caster VBS jusqu'à son calcul suivant (10 s au moins après le précédent, les candidates
  ayant changé), puis passe à la base la plus proche comme un rover NEAR (instance « vbs-cas »).

## 7. Inconnu ou non établi

- `ntripsrv_default_write_timeout` : non mesuré (le plafond `backlog_evbuffer` coupe avant).
- Durée exacte du repli NEAR après un 404 VBS (« for a while » ; réglable ici, `vbs.retry_delay`) ; hystérésis propre au VBS ;
  durée pendant laquelle l'ancien caster garde la connexion VBS d'un rover parti (choix ici : § 6.1).
- Sourcetable en TLS, sources en TLS : non observés. IPv6 : seule la forme des journaux est
  connue (p22, ligne PROXY TCP6) ; la machine d'essai n'a pas d'IPv6, les écoutes IPv6 de ce
  caster (`IPV6_V6ONLY`, pour que `::` et `0.0.0.0` coexistent) ne sont pas essayées.
- `Transfer-Encoding: chunked` vers un rover NTRIP 2 : l'ancien caster ne l'emploie pas ; la norme
  NTRIP 2.0 le recommande. Choix de l'étape 3 : comme l'ancien caster (flux brut), tant que le banc
  compare.
- Une source qui envoie la fin `0\r\n\r\n` dans la même lecture que des données : l'ancien caster jette
  ces données (p21 « fin '0' puis en-têtes de fin » : rien n'arrive au rover) ; ce caster les
  relaie (§ 8).

### 7.1 Flux opaques (non RTCM) et flux brut

Le découpeur RTCM traite tout octet `0xD3` comme un début de trame (comme l'ancien caster, banc 08 et
p20) : sur un flux qui n'est pas du RTCM (flux SSR-X du labo : trames « SX » de 3 342 octets par
seconde), un `0xD3` au hasard retient jusqu'à 1 029 octets jusqu'à ce que la suite arrive. Les
octets restent intacts et dans l'ordre (essai `tests/service.py`), mais leur retard grandit :
mesuré à une trame par seconde, la fin de chaque trame (163 à 745 octets dans l'essai) attend la
trame suivante, soit environ **1 s de retard** ; si la source se tait, ces octets attendent
indéfiniment.

**Flux brut** (décision du propriétaire du 28/11/2026, extension, **éteint par défaut**) : les
points de montage écrits dans `raw_mountpoints` (`caster-yaml.md`) sont relayés tels qu'ils
arrivent, sans découpage RTCM. Le chemin RTCM des autres bases ne change pas.

- Chaque lecture de la source (avec un transport `chunked`, chaque morceau décodé) part aussitôt
  vers les rovers, octets intacts et dans l'ordre. Rien n'est retenu.
- Rien n'est lu dans le flux : pas de ligne « resending » ni « bad checksum », pas de comptage par
  type (`/rtcm`), pas de position de base gardée (un rover NEAR servi par cette base ne reçoit pas
  de 1005 d'abord), pas de filtre WebAssembly. `rtcm_filter` ou `wasm_rtcm_filter` sur un point
  de montage brut est refusé à la lecture (règle de `x-regles`). Un rover filtré qui reçoit
  pourtant un flux brut reçoit ce flux tel quel, sans filtre (sinon il ne recevrait rien et serait
  coupé pour inactivité) : rover venu par un point de montage NEAR filtré que NEAR envoie sur une
  base brute, ou rover filtré avant un rechargement qui a retiré le filtre de sa base et l'a
  rendue brute (le filtre d'un rover est fixé à sa connexion).
- Journal : `<préfixe> raw stream for <base> (raw_mountpoints): bytes relayed as received, not split
  into RTCM frames` au premier envoi de chaque connexion de la source, et dès qu'un rechargement
  rend la base brute ; `<préfixe> <base> removed from raw_mountpoints: stream split into RTCM frames again` quand
  un rechargement la retire.
- Rechargement : la liste s'applique tout de suite à chaque base vivante, sans couper sa source.
  Des octets retenus par le découpeur au moment où la base devient brute partent aussitôt, avant
  tout nouvel envoi, même si la source se tait.
- Relais amont (`relay`) : la liste vaut pour le point de montage local (`local_mountpoint`).
- Une base brute reste candidate au choix NEAR si sa ligne STR le permet (§ 2.3) : pour l'en
  écarter, la marquer `no-near`, ou `SSR` dans le format, ou l'écrire dans `ppp_rtk_mountpoints`
  (§ 2.3).
- Essais : `tests/service.py` (instance « flux-brut »), `tests/test_config.c`,
  `tests/test_schema.c`.

## 8. Étape 3 : écarts voulus et ce qui n'est pas encore servi

Écarts voulus (aucun n'apparaît au banc 01, 02, 07, 08) :

| Point | Actuel | Ici |
|---|---|---|
| en-tête `Server:` | `NTRIP RTK Community Server 0.8.1` | `NTRIP rtk-community-caster/0.1.0` (nom propre, décision du 28/11/2026) |
| nombre d'en-têtes | illimité (p9) | 100 au plus, puis 431 |
| ligne de taille chunked | illimitée (600 octets admis, p21) | 1 024 octets au plus, puis « failed chunk_len » et fin |
| données et fin chunked dans la même lecture | données jetées (p21) | données relayées |
| `failed chunk_len: "…"` | ligne recopiée | échappée et bornée (`journaux.md` § 4) |
| journal d'accès | méthode, chemin, protocole recopiés ; `Source mdp /M` (501) y écrit le mot de passe | octets de contrôle échappés ; 2ᵉ mot masqué pour une méthode « source » en toute casse, une ligne de deux mots ou sans protocole `HTTP/` ; 3ᵉ mot masqué aussi quand il peut être le mot de passe (mots à l'envers, deux mots en `/`, aucun `/`) et n'est pas un point de montage connu ; identifiants d'un chemin masqués ; U+2028, U+2029 et contrôles bidirectionnels échappés ; 3ᵉ mot d'une ligne `SOURCE` masqué aussi quand le 2ᵉ est un point de montage connu ou quand il contient `@` ou `:` ; `%40` et `%3A` traités comme `@` et `:` (`journaux.md` § 2) |
| joker `*` de `source.auth` | admet tout nom (p3) | n'admet qu'un nom de caractères `A-Z`, `0-9`, de `mountpoint_name_min` à `mountpoint_name_max` caractères (3 et 5 par défaut ; décision du propriétaire du 03/12/2026) ; sinon 404 ou `ERROR - Mount Point Taken or Invalid`, `montage_pris` sans le nom (`auth.md` § 3.1) |
| plusieurs `X-Forwarded-For` | le premier appliqué, les suivants ignorés quand l'adresse annoncée n'est pas un mandataire (p22) | **le dernier** est cru (décision du propriétaire du 02/12/2026) |
| lignes de journal écrites pendant les en-têtes, derrière un mandataire qui envoie `X-Forwarded-For` | non observé (p22 dit seulement que le premier en-tête est appliqué) | adresse du **mandataire** (le pair) : l'adresse annoncée n'est appliquée qu'à la fin des en-têtes, quand le dernier est connu. Une ligne comme `127.0.0.1:41234 7 Content-Length 201: exceeds max configured value` désigne donc la connexion du mandataire ; le journal d'accès, écrit à la fin des en-têtes, porte l'adresse annoncée. Relecture de la PR 37 |
| secrets reçus (ligne `SOURCE`, `Authorization`) | — | effacés de la mémoire avant d'être rendus (tampons de libevent compris) ; essai : `tests/service.py` lit la mémoire du caster |
| inactivité d'un rover | — | mesurée sur une horloge monotone (insensible aux changements d'heure) |
| SIGHUP, SIGTERM ou SIGINT pendant le démarrage | non mesuré | attend que le caster soit prêt, puis recharge (SIGHUP) ou arrête proprement, code 0 (SIGTERM, SIGINT) ; jamais tué par le signal. `--check`, `--resume` et `--yaml-seul` ne servent pas : un signal les arrête tout de suite. Essais (`tests/service.py`) : SIGHUP, SIGTERM et SIGINT au démarrage du service ; SIGTERM et SIGINT sur `--check`, SIGTERM sur `--resume` ; `--yaml-seul` (même chemin, trop rapide pour être interrompu à coup sûr) n'est pas essayé |
| SIGHUP avec un fichier invalide | source.auth invalide : plus aucune source acceptée (p17) | l'ancien fichier est gardé, pour chaque fichier séparément (`auth.md` § 3.4) |
| délais à 0 | 0 vaut 60 pour `source_read_timeout` (mesuré) ; autres non mesurés | 0 (ou plus de 86 400) vaut 60 pour les quatre délais |
| adresse IPv4 annoncée en IPv6 (`PROXY TCP6 ::ffff:a.b.c.d`, `X-Forwarded-For: ::ffff:a.b.c.d`) | non observé | ramenée à `a.b.c.d` (journal `a.b.c.d:0`) : même liste de blocage, même quota, même bannissement que l'IPv4 (`auth.md` § 4) |
| quota de connexions d'un client IPv6 | non observé | compté par préfixe /64, comme le bannissement (`auth.md` § 4) |
| mandataire de confiance ou hôte VBS écrit `::ffff:a.b.c.d` dans `caster.yaml` | non observé | lu comme l'IPv4 `a.b.c.d` (avant la relecture de la PR 29 : sans effet, sans un mot) ; un préfixe IPv6 de moins de /96 ne couvre pas les IPv4, avertissement au chargement (`auth.md` § 4) |
| `IPV6_V6ONLY` refusé par le système sur une écoute IPv6 | non observé | dit au journal (`Listener … can't set IPV6_V6ONLY: …`, avertissement) ; l'écoute reste ouverte, les adresses `::ffff:a.b.c.d` qu'elle recevrait sont ramenées à l'IPv4 |
| fin d'une réponse | — | une réponse non lue est abandonnée après `ntripsrv_default_write_timeout` (non mesuré chez l'ancien caster) |
| requête envoyée au goutte-à-goutte (un octet de temps en temps, jamais de fin) | non mesuré : le délai de lecture repart à chaque octet reçu (cas de ce caster avant le 02/12/2026 : connexion gardée sans fin) | la requête entière (ligne PROXY, ligne de requête, en-têtes) doit arriver en `ntripsrv_default_read_timeout` secondes depuis l'ouverture ; sinon fermée comme une connexion muette (« ntripsrv read timeout »). Une requête finie avant ce délai est servie, quel que soit son découpage |
| sourcetable demandée par des clients qui ne la lisent pas (« amplification de sourcetable », objectif 2 de `docs/conception.md`) | non mesuré | le corps de la sourcetable est construit une fois par état (base arrivée ou partie, fichier rechargé) et **partagé** entre les réponses en cours : un client qui ne lit pas ne coûte que sa connexion (3,3 Kio mesurés, au lieu d'une copie de la table chacun : 165 Kio pour une table de 1 000 points de montage, soit 322 Mio pour 2 000 clients). Les octets servis sont les mêmes |
| réponse lue au goutte-à-goutte | non mesuré | la réponse entière (sourcetable, erreur, fin de file d'un rover coupé) doit être partie en `ntripsrv_default_write_timeout` secondes ; sinon abandonnée, sans journal. Essais : instance « lentes » de `tests/service.py` |

Pas encore servi (une ligne sur la sortie d'erreur au démarrage) : API
d'administration (`/adm/…` : 404, ou la sourcetable en NTRIP 1 ; l'ancien caster répond 401 ou du
JSON : étape 7), proxys amont, syslog, Graylog,
filtres RTCM (étapes 6 et 10).
