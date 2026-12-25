# Contrat : journaux (`access_log`, `log`)

État : étape 3 (cœur NTRIP), 27/11/2026. Écrit d'après les journaux de l'ancien caster au banc (01, 02,
04, 05, 07, 08) et aux sondes (p1, p6, p15, p17, p19 à p23) ; méthode et notation des preuves :
voir `sourcetable.md` en tête. Le banc compare `access.log` tel quel et `caster.log` trié
(heures et ports éphémères normalisés) : chaque ligne ci-dessous est donc vérifiée au banc ou
par une sonde. Code : `src/journal/journal.c` ; textes dans `src/ntrip/`.

## 1. Forme commune

- Chaque ligne commence par l'heure **locale** `AAAA-MM-JJ HH:MM:SS.mmm` et une espace.
- Une ligne liée à une connexion porte ensuite `ADRESSE:PORT ID ` : adresse du client (celle de
  la ligne PROXY ou de `X-Forwarded-For` quand elles s'appliquent, alors avec le port `0`),
  numéro de la connexion (1 pour la première acceptée, y compris celles refusées par le quota ;
  la connexion de sonde du banc est la n° 1). IPv6 : `2001:db8::1.0` (adresse, point, port :
  sonde p22, ligne PROXY TCP6).
- Ici : chaque ligne est écrite d'un seul `write(2)` en ajout (`O_APPEND`), 2 048 octets au plus
  (tronquée au-delà). Un journal non nommé dans `caster.yaml` : le journal général va sur la
  sortie d'erreur, le journal d'accès nulle part (l'ancien caster exige les deux clés, `defauts.md`).
- **Aucun mot de passe, aucun `Authorization`, à aucun niveau** (objectif 4). L'ancien caster en écrit
  au niveau DEBUG d'après son exemple de configuration ; ce caster n'écrit rien de plus en DEBUG
  à cette étape, et le mot de passe NTRIP 1 est masqué dans le journal d'accès comme chez
  l'ancien caster.

## 2. Journal d'accès

Une ligne par requête **dont les en-têtes sont lus en entier** (fin des en-têtes atteinte sans
erreur), avant la réponse :

```
<heure> 127.0.0.1:38946 2 GET /BASE1 HTTP/1.0
<heure> 127.0.0.1:38946 3 SOURCE *** /BASE1
<heure> 192.0.2.10:0 16 GET / HTTP/1.0
```

- `MÉTHODE CHEMIN PROTOCOLE`, la méthode telle quelle (`get`, `BREW` compris : p19) ; le chemin
  **sans les paramètres** (`GET /BASE1?x=1` écrit `GET /BASE1`, p19) ; protocole `HTTP/0.9` pour
  une ligne de deux mots (`GET /`, `SOURCE /BASE1` : p1, banc 07 e9).
- `SOURCE motdepasse /BASE1` s'écrit `SOURCE *** /BASE1` (le 3ᵉ mot tel quel : `SOURCE *** BASE3`
  sans barre, p15 ; `SOURCE *** HTTP/0.9` pour `SOURCE /BASE1`, p1).
- Pas de ligne pour : ligne de requête refusée (vide, un mot, plus de trois mots, trop longue),
  en-tête refusé (sans `:`, trop long, trop nombreux, `Content-Length` refusé, `X-Forwarded-For`
  illisible), quota dépassé, ligne PROXY absente ou invalide (banc 07). Ces refus de requête
  laissent depuis le 06/12/2026 une ligne au **journal général** (§ 3.1) ; le journal d'accès
  ne change pas.
- Une requête ensuite refusée **est** écrite : `GET BASE1 HTTP/1.1` (400), `BREW /pot` (501),
  `GET http://h/BASE1 HTTP/1.1` (400), `POST /BASE1` (401, 404, 409).
- Ici (écarts voulus, invisibles au banc) : la méthode, le chemin et le protocole sont écrits
  avec leurs octets de contrôle (`\r` seul compris), `\`, `"` et DEL échappés en `\xNN` ; le
  2ᵉ mot est remplacé par `***` pour toute méthode autre que `GET` et `POST` qui pourrait être
  un `SOURCE` mal écrit : `source` en toute casse (`Source mdp /M` → `Source *** /M`, 501),
  ligne de deux mots (`SORUCE mdp` → `SORUCE *** HTTP/0.9`, 501), ou 3ᵉ mot qui ne commence pas
  par `HTTP/`. `BREW /pot HTTP/1.1` reste écrit tel quel. **Mots à l'envers** (relecture du
  02/12/2026) : quand le 2ᵉ mot d'une telle ligne a la forme d'un point de montage (il commence
  par `/`) et pas le 3ᵉ (`SOURCE /BASE1 motdepasse`, erreur courante), le mot de passe est le
  3ᵉ mot : il est masqué lui aussi (`SOURCE *** ***` ; l'ancien caster l'écrit tel quel). Une ligne à
  l'endroit garde son point de montage (`SOURCE *** /BASE1`, `SOURCE *** BASE3`). Limite connue,
  du côté sûr : une ligne à l'endroit dont le mot de passe commence par `/` et dont le point de
  montage est écrit sans `/` (`SOURCE /motdepasse BASE3`) est prise pour une ligne à l'envers :
  les deux mots sont masqués, le point de montage n'est alors pas au journal d'accès (il reste
  au journal général si la source est acceptée).
  Deux autres formes masquent aussi le 3ᵉ mot (relecture de la PR 31), **sauf s'il est un point
  de montage connu du caster** (sourcetable, `source.auth`, base vivante) : les deux mots
  commencent par `/` (`SOURCE /BASE1 /motdepasse` → `SOURCE *** ***`), ou aucun des deux
  (`SOURCE BASE1 motdepasse` → `SOURCE *** ***`). `SOURCE motdepasse BASE3` (point de montage
  connu, sans `/`, p15) reste `SOURCE *** BASE3` ; écrit sans `/` et inconnu du caster, il est
  masqué (l'ancien caster l'écrit) : **écart voulu, validé par le propriétaire le 02/12/2026** (masquer
  les mots de passe mal placés). Une ligne à l'endroit avec `/` garde son point de montage même
  inconnu (`SOURCE *** /INCONNU`, banc 04).
  **Identifiants dans le chemin** : `GET http://nom:motdepasse@hôte/BASE1` (URL complète), ou
  `GET /nom:motdepasse@hôte:2101/BASE1` (une adresse complète collée dans le champ du point de
  montage d'un rover) : tout ce qui précède le dernier `@` (cherché dans toute l'adresse, paramètres compris : un mot de passe qui contient `?` ne laisse rien de lui) est remplacé par `***`
  (`GET http://***@hôte/BASE1`, `GET /***@hôte:2101/BASE1`) ; l'ancien caster l'écrit tel quel. Seul un
  vrai `schéma://` **en tête** est gardé (une lettre, puis lettres, chiffres, `+`, `-`, `.`) : un
  `://` plus loin fait partie des identifiants (`GET /alice:pa://ss@hôte/B` → `GET /***@hôte/B` ;
  avant la relecture de la PR 31, `/alice:pa://` restait écrit). Même
  masquage au journal général quand le contrôle des rovers juge la demande (« rover without
  credentials for ***@hôte:2101/BASE1 », mot de passe faux, sans droit), et un point de montage
  inconnu qui contient `@` n'est jamais publié dans `acces.refus`.
  **Suite du masquage (03/12/2026)** : (1) un mot de passe qui contient `?`
  (`GET /alice:motde?passe@hôte/BASE`) coupe le point de montage au `?` : `alice:motde`, sans
  `@`. Au journal général (contrôle des rovers), un point de montage **inconnu du caster qui
  contient `:`** est écrit `***` en entier (« rover account alice has no right on ***,
  refused ») ; il n'est pas publié dans `acces.refus` (`evenements.md` § 4.4). Un nom de point
  de montage peut contenir `:` dans la sourcetable (rien ne l'interdit), jamais comme clé de
  `source.auth` (le `:` y sépare les champs, `auth.md` § 1) : un nom **connu** reste écrit tel
  quel. Le journal d'accès masquait déjà tout le chemin dans ce cas. (2) Ligne `SOURCE` : le 3ᵉ
  mot est masqué aussi, s'il n'est pas un point de montage connu, quand le 2ᵉ en est un et que
  le 3ᵉ n'est pas un nom que le joker admettrait (`SOURCE BASE1 /motdepasse` → `SOURCE *** ***` ;
  `SOURCE BASE1 /JX1` reste `SOURCE *** /JX1`, car `BASE1` peut être le mot de passe du joker :
  relecture de la PR 48 ; limite : un mot de passe en majuscules et chiffres de 3 à 5 caractères
  placé à l'envers derrière un nom connu reste écrit), ou quand il contient `@`, `:`, `%40` ou
  `%3A`, **quel que soit son préfixe** (`SOURCE mdp /nom:motdepasse@hôte/BASE`,
  `SOURCE mdp /nom:motdepasse`, `SOURCE mdp HTTP/nom:motdepasse@hôte/BASE` → `SOURCE *** ***` ;
  avant la relecture de la PR 48, le préfixe `HTTP/` le laissait écrit) ; un
  nom connu qui contient `:` (`A:B` dans la sourcetable) reste écrit (`SOURCE *** /A:B`, et
  « rover account eve accepted for A:B ») ; le banc ne change pas
  (`SOURCE *** /INCONNU` : le 2ᵉ mot n'y est pas un point de montage). (3) Le joker `*` de
  `source.auth` n'admet plus qu'un nom de caractères `A-Z`, `0-9`, de 3 à 5 par défaut (décision du
  propriétaire du 03/12/2026, `auth.md` § 3.1) : aucune base vivante créée par le joker ne porte
  d'identifiants ni d'octets à échapper. (Le paragraphe suivant sur les noms de points de montage
  d'une source échappés reste vrai pour les noms de la sourcetable.) (4) Relecture de la
  PR 48 : `@` et `:` **encodés** (`%40`, `%3A` en toute casse ; le caster ne décode pas les
  `%XX` d'un chemin) sont traités comme écrits tels quels, partout : journal d'accès
  (`GET /alice%3Amotdepasse%40hôte/BASE1` → `GET /***%40hôte/BASE1`), journal général et
  `acces.refus` (`/alice%3Amotde?passe@hôte/BASE1` → `***`), 3ᵉ mot d'une ligne `SOURCE`, joker.
  Les points de montage VBS (`vbs_mountpoint`) ne peuvent pas contenir `:` (lettres, chiffres,
  `_ - .`, `caster-yaml.md`) : jamais masqués à tort par cette règle. (5) Relecture de la
  PR 48 : **si l'adresse demandée contient un `@`** (ou `%40`), avant ou après le `?` (3ᵉ mot
  pour `SOURCE`), le point de montage qui en est tiré n'est **jamais écrit en clair ni publié
  dans `acces.refus`, connu ou non** : le dernier `@` est dans le nom (`/nom:mdp@hôte/BASE`) →
  `***@hôte/BASE` ; il est après le `?` → `***` entier (`/alice:début@secret?suite@hôte/BASE`
  donnait `***@secret` ; `/alice:secret?suite@hôte/BASE`, avec `alice:secret` dans la
  sourcetable, donnait `alice:secret`, en clair et publié). Un rover servi sur un tel nom connu
  porte le nom de sa base dans les lignes de service (`subscription done to …`) et
  `rover.connect` : c'est un nom écrit dans la sourcetable par l'exploitant. De même côté
  source : `POST /BASE1?x@hôte` (nom connu) est refusé ou accepté selon ses identifiants ; s'il
  est accepté, la base porte son nom connu (`livesource BASE1 created`, `source.up`), seuls les
  refus ne publient pas le nom. `%25` (un `%` encodé, qui peut cacher `%40` ou `%3A` encodés
  deux fois : `/alice%253Asecret%2540hôte/BASE1`) est traité comme `%40` : marque
  d'identifiants, aux deux journaux et dans les événements (relecture de la PR 48).
  Vérifié sans changement le 03/12/2026 : faux schéma (`/alice:pa://ss@hôte/B`) au journal
  général aussi (masqué jusqu'au dernier `@`, essai dans `tests/service.py`) ; U+2028, U+2029 et
  contrôles bidirectionnels échappés au journal général comme au journal d'accès (relu : même
  fonction `journal_echapper`), et écrits
  `\u00XX` octet par octet dans les événements (`evenements.md` § 3).
  Un chemin `/nom:motdepasse` (sans `@` ni `?`, `:` écrit ou `%3A` en toute casse) dont le nom
  est inconnu du caster est écrit `GET /***` au journal d'accès (`PUT /***`, `HEAD /***`… pour les
  autres méthodes, refusées en `501`), comme `***` au journal général :
  les deux journaux suivent la même règle (décision du 03/12/2026, relecture de la PR 48). Un
  nom connu qui contient `:` (`A:B`, listé dans la sourcetable) reste écrit en clair.
  Limites connues : `/no?m:motdepasse@hôte` coupe avant le `:` : `no` (début du nom seul) reste
  écrit au journal général. Les points de montage sont comparés **casse comprise** (comme l'ancien caster) :
  `SOURCE base1 /motdepasse` (2ᵉ mot qui n'est pas `BASE1`) écrit encore son 3ᵉ mot. Pour
  décider du masquage du 3ᵉ mot, le 2ᵉ mot d'une ligne `SOURCE` (le mot de passe, dans la forme
  normale) est comparé aux points de montage connus : il n'est jamais écrit ni gardé ; s'il
  vaut par hasard un nom connu, le seul effet est de masquer un 3ᵉ mot inconnu.
  **Octets de commande** : en plus des octets de contrôle, sont écrits `\xNN` les commandes C1
  (U+0080 à U+009F, seules ou en UTF-8 : `0x9B` vaut « ESC [ » pour certains terminaux, qui
  exécuteraient ce qu'un client a écrit dans le journal) et tout octet de 0x80 ou plus hors d'un
  caractère UTF-8 valide ; de même (relecture de la PR 31) les séparateurs de ligne et de
  paragraphe Unicode U+2028 et U+2029 (une nouvelle ligne pour certains lecteurs) et les
  contrôles bidirectionnels U+061C, U+200E, U+200F, U+202A à U+202E et U+2066 à U+2069 (ils
  retournent l'ordre d'affichage : la ligne lue n'est plus celle qui est écrite), échappés octet
  par octet (`\xe2\x80\xae` pour U+202E). Un autre caractère UTF-8 valide (nom accentué) reste
  écrit tel quel, jamais coupé. Les noms de
  points de montage d'une source (choisis par le client avec le joker) sont échappés de même
  dans le journal général.

## 3. Journal général : lignes observées

Niveau INFO sauf mention. Les lignes de démarrage et d'arrêt sont aussi celles de l'ancien caster :

| Événement | Ligne | Preuve |
|---|---|---|
| démarrage | `Reloading sourcetable.dat`, `Reloading host.auth and source.auth`, `Reloading blocklist`, puis `Opening listener 127.0.0.1:24100` par écoute ; les noms sont ceux de `caster.yaml`, tels qu'écrits (`Reloading ./d/st.dat`, `Reloading ./host.auth and source.auth` ; `blocklist` reste écrit tel quel) | banc 01, 12 ; mesure du 02/12/2026 |
| hôte VBS exempté du quota | `vbs: 127.0.0.1 (127.0.0.1) exempted from the connection quota` (nom, puis adresse résolue) | banc 01 |
| SIGTERM | `Caught SIGTERM signal; exiting.`, `Stopping caster`, `Closing listener …` par écoute | banc 01 |
| SIGHUP | `Reloading configuration`, `Reusing listener …` (écoute gardée), puis les trois `Reloading …`, `Removing sourcetable.dat`, `LOCAL:0 Added source BASE4`, `LOCAL:0 Removed source BASE3` (points de montage ajoutés et retirés), ligne `vbs:` | banc 05 |
| `caster.yaml` invalide au rechargement | `Can't parse configuration from <chemin>` (tout est gardé) | banc 05 |
| connexion acceptée | `… New connection` | tous |
| quota dépassé | `… over quota (1 connections, max 0), dropping` (sans `New connection` si c'est à l'ouverture ; après, avec l'adresse annoncée, si c'est par `X-Forwarded-For` ou PROXY) | banc 04, 07 ; p22 |
| fin lue d'un client (avant la requête, source, rover) | `… Connection closed (EOF)` ; rien pour une connexion que le caster ferme lui-même après sa réponse | banc 01, 02 |
| RST ou erreur | `… Got an error on connection: Connection reset by peer` | banc 08 |
| délai de lecture (requête jamais finie, connexion muette, source muette) | `… ntripsrv read timeout` | banc 07, 08 |
| source acceptée | `… livesource BASE1 created RUNNING` | banc 02 |
| source partie | `… dropping due to closed source` (chaque rover), puis `… Unregistered livesource BASE1 type DIRECT` | banc 02 ; p20 |
| rover abonné | `… subscription done to BASE1` (pas pour un point de montage virtuel sans base) | banc 02 ; p19 |
| rover filtré (`rtcm_filter`) : MSM7 non convertible | `… Unable to convert MSM7 packet to MSM4` (`MSM3` pour `msm7_3`), une ligne par rover filtré ([`rtcm-filtre.md`](rtcm-filtre.md) § 4) | banc 12 |
| point de montage virtuel : calcul du choix (première GGA valide, puis recalcul : ntrip.md § 2.3 ; sans base, une fois par seconde au plus ; recalcul dû seulement à des candidates changées : écrite seulement si elle nomme d'autres bases) | `… dist_table from (50.619999, 3.050000) (null):0, closest bases BASE1 dist 203140.25, BASE2 dist 556413.81` : position du rover (simple précision, `%f`), `(null):0` tel quel, puis les deux bases candidates les plus proches et leur distance en mètres (`%.2f`) ; une seule : `…, - dist -1.00` ; aucune : `- dist -1.00, - dist -1.00` | banc 03, 10, 11 ; p3, p13 |
| VBS : connexion sortante (numéro suivant) | `- 4 Connection: (keepalive) 0`, `- 4 Starting source_fetcher from 127.0.0.1:24103`, puis `127.0.0.1:24103 4 Connected to 127.0.0.1:24103 for /46.000000/4.840000/147.0?c=3.1` | banc 10 |
| VBS : rover servi | `… Switching virtual source from (null) to vbs:3.1`, `… subscription done to vbs:3.1`, `… VBS: attached at 127.0.0.1:24103, tile 46.0/4.8 (nearest base 26.7 km)` | banc 10 ; p14 |
| VBS : réponse 200, flux | `127.0.0.1:24103 4 starting redistribute for vbs:3.1`, `… resending 7 bytes`, `RTCM: 1 packets sent, current one to 1 subscribers for 46.000000/4.840000/147.0?c=3.1` | banc 10 |
| VBS : refus | `127.0.0.1:24103 7 failed request on /46.099998/4.840000/147.0?c=6.1, status_code 404` | banc 10 |
| VBS : fin de la connexion | `… Server EOF` (le caster VBS a fermé), `… Connection closed, duration 812 ms, bytes received 79 sent 260 left 0.`, `… Unregistered livesource vbs:3.1 type FETCHED`, `Stopping source_fetcher (0x…) from 127.0.0.1:24103: not running` | banc 10 |
| VBS : repli du rover | `… VBS: leaving (upstream refused or failed; nearest base for a while)`, puis `dist_table`, `Switching virtual source from vbs:6.1 to BASE2`, `subscription done to BASE2` | banc 10 ; p14 |
| VBS : sortie de la fenêtre (ligne propre à ce caster ; raison `vbs_sortie`) | `dist_table`, puis `… VBS: leaving (nearest base 12.2 km, out of window)` (distance à la base la plus proche, au dixième de kilomètre ; aucune position), `Switching virtual source from vbs:3.1 to BASE2`, `subscription done to BASE2` | `tests/service.py` (« vbs-cas »), `tests/virtuels.py` |
| point de montage virtuel : base choisie ou changée | `… Switching virtual source from (null) to BASE1` (première), `… from BASE1 to BASE2` (changement), puis `… subscription done to BASE2` ; rien quand la base est gardée | banc 03, 11 ; p13 |
| rover inactif | `… last_send: 4 seconds ago, max 3, dropping` | banc 08 ; p19 |
| rover trop lent | `… dropping due to backlog len 17102 (max 16384) on output for BASE1`, puis `RTCM: 1 backlogged clients dropped from BASE1` | p6 |
| paquets relayés | `RTCM: 1 packets sent, current one to 1 subscribers for BASE1` au 1ᵉʳ paquet de la base puis tous les 100, **seulement s'il y a au moins un abonné** (le paquet compte même sans abonné) | banc 08 ; p20 |
| trame au CRC faux (relayée) | `… RTCM: bad checksum!` | banc 08 ; p20 |
| octets hors trame (relayés) | `… resending 22 bytes` | banc 08 ; p20 |
| base en flux brut (`raw_mountpoints`, extension, `ntrip.md` § 7.1) : au premier envoi, ou quand un rechargement la rend brute | `… raw stream for SSRX (raw_mountpoints): bytes relayed as received, not split into RTCM frames` | INFO ; ici |
| base retirée de `raw_mountpoints` par un rechargement | `… SSRX removed from raw_mountpoints: stream split into RTCM frames again` | INFO ; ici |
| point de montage virtuel : la base servie n'est plus admise pour ce rover et aucune autre ne l'est (`ntrip.md` § 2.3) | `dist_table` (si elle nomme d'autres bases que la précédente, ou si le rover a bougé), puis `… Leaving virtual source BASE1: no base allowed for this rover, waiting` ; ensuite rien tant qu'il attend, puis `Switching virtual source from (null) to …` à la reprise | propre à ce caster |
| rechargement qui ajoute une base à `ppp_rtk_mountpoints` (extension, `ntrip.md` § 2.3) alors que des rovers NEAR ou VBS la reçoivent | `PPP1 is in ppp_rtk_mountpoints: 2 NEAR or VBS rover(s) detached, new choice made`, puis la ligne du nouveau choix de chaque rover (`… Switching virtual source from PPP1 to BASE2`, ou celle du VBS ; aucune s'il n'y a plus de candidate) | INFO ; ici |
| `Content-Length` refusé | `… Content-Length 999999: exceeds max configured value 200` (valeur lue en entier 32 bits) | banc 07 ; p9 |
| `Authorization` non décodable (base64 invalide, autre schéma que Basic, sans `:`) | `… Can't decode Authorization` | banc 04 ; p23 |
| écoute PROXY sans ligne PROXY | `… PROXY line expected on this listener` | banc 07 |
| ligne PROXY d'un pair hors `trusted_http_proxy` | `… PROXY line from a peer outside trusted_http_proxy, dropping` (fermée sans réponse) | p22 |
| chunked : taille illisible | `… failed chunk_len: "zz"` (fin de la source) | p21 |
| chunked : fin de morceau autre que CRLF | `… Wrong chunk trailer 0x58 0x58` (la lecture continue) | p21 |

Rien n'est écrit pour une erreur 401/404/409/501, `ERROR - Bad Password` ou `ERROR -
Mount Point Taken or Invalid` (p19), ni pour une erreur 400 d'une requête déjà écrite au journal
d'accès. L'ancien caster n'écrit rien non plus pour une requête refusée **avant** le journal d'accès
(400, 431) ; ce caster écrit alors une ligne, limitée en nombre : § 3.1 (écart voulu). L'ordre des lignes d'un même instant n'est pas comparé
par le banc (journal trié) ; ce caster suit celui de l'ancien caster quand il est connu (p20 : rovers
coupés avant la ligne `Unregistered`).

### 3.1 Requête refusée avant le journal d'accès : `bad request` (écart voulu)

Décision du propriétaire du 06/12/2026 (issue 86, trouvée par les essais extérieurs) : une
requête mal formée était refusée sans laisser aucune ligne, ni au journal général ni au journal
d'accès. L'exploitant ne voyait ni un abus, ni pourquoi un vrai client était refusé. L'ancien caster
n'écrit rien ; ici, une ligne de niveau INFO :

```
127.0.0.1:59260 1 bad request (400): invalid request line
```

- **Raisons** (texte fixe, en anglais comme les autres lignes) :

| Raison | Code | Quand |
|---|---|---|
| `empty request line` | 400 | première ligne vide |
| `invalid request line` | 400 | un mot, plus de trois mots, ligne illisible |
| `request line too long` | 400 | ligne de requête de plus de `http_header_max_size` octets |
| `invalid header` | 400 | en-tête sans `:` |
| `header line too long` | 431 | en-tête de plus de `http_header_max_size` octets |
| `too many headers` | 431 | plus de 100 en-têtes |
| `invalid forwarded address` | 400 | en-tête d'adresse (`trusted_http_ip_header`) illisible, venu d'un mandataire de confiance |
| `invalid PROXY line` | 400 | ligne PROXY mal formée |
| `PROXY line too long` | 400 | ligne PROXY de plus de `http_header_max_size` octets |

  Un manque de mémoire pendant la lecture de la ligne de requête ou d'un en-tête donne aussi
  `invalid request line` ou `invalid header` (400) : la ligne ne les distingue pas.
- **Aucun octet reçu n'est recopié** : la requête peut être binaire, ou contenir un mot de passe.
- **Adresse de la ligne** : celle du client TCP, ou celle de la ligne PROXY une fois lue.
  Derrière un mandataire HTTP de confiance (`trusted_http_ip_header`), l'adresse du client n'est
  prise qu'à la fin des en-têtes : un refus survenu avant (en-tête illisible, trop d'en-têtes,
  adresse transmise illisible) est écrit et compté **sous l'adresse du mandataire**. Tous les
  clients derrière ce mandataire partagent donc une seule ligne par minute ; le compteur
  `caster_http_error_responses_total` les compte tous.
- **Au plus une ligne par adresse et par minute** (60 s), pour qu'une rafale ne remplisse pas le
  disque. L'adresse est comptée comme pour le quota de connexions : IPv4 telle quelle, IPv6
  réduite à son préfixe /64. Les refus suivants de la même adresse, dans la minute, sont
  comptés ; la ligne suivante de cette adresse l'annonce :
  `… bad request (400): invalid header (41 more not logged)`. Si cette adresse ne revient
  pas, ses refus tus restent comptés dans sa case : ils sont annoncés comme « from other
  addresses » quand la case est reprise par une autre adresse, et jamais si elle n'est pas
  reprise. La minute se mesure sur l'horloge monotone : un réglage de l'heure du système ne
  la rouvre pas.
- **Au plus 64 adresses suivies à la fois.** Au-delà, dans la même minute, les refus d'autres
  adresses sont comptés sans ligne ; la prochaine ligne écrite l'annonce :
  `… (17 more from other addresses not logged)`. Le journal reçoit donc au plus 64 lignes de
  ce genre par minute, quel que soit le nombre d'adresses. Ces deux bornes ne sont pas
  réglables. Les compteurs sont en mémoire : ils repartent de zéro au redémarrage.
- **Pas de seconde ligne** pour un refus déjà dit : `Content-Length … exceeds max configured
  value`, `PROXY line expected on this listener`, `client line exceeds 512 bytes`, et toute
  requête déjà écrite au journal d'accès (`GET BASE1 HTTP/1.1`, 400 ; `BREW /pot`, 501).
- La page des métriques compte déjà ces refus un par un, sans limite
  (`caster_http_error_responses_total`) : la ligne de journal dit la raison, le compteur dit
  le nombre.
- **Banc de comparaison** : ces lignes sont retirées par une règle de
  `banc/ecarts-voulus.txt` ; sans `ECARTS=1`, le banc les montre.

## 4. Écarts voulus

| Point | Actuel | Ici | Raison |
|---|---|---|---|
| `failed chunk_len: "…"` | la ligne reçue recopiée telle quelle | octets non imprimables échappés (`\x..`), 60 caractères au plus | une ligne de journal ne doit pas pouvoir être forgée par un client |
| rechargement d'un fichier invalide | `Can't parse sourcetable line or out of memory: <ligne recopiée>`, `Can't read or parse source.auth` (et la table est perdue) | `Can't parse line N in sourcetable, keeping the previous one (raison)`, `Can't read or parse source.auth, keeping the previous one (line N: raison)`, idem blocklist ; jamais le contenu | l'ancien fichier est gardé (auth.md § 3.4) ; un fichier d'identifiants ne doit jamais être recopié dans un journal |
| requête refusée avant le journal d'accès (400, 431) | aucune ligne | `… bad request (400): invalid request line`, au plus une par adresse et par minute (§ 3.1) | l'exploitant voit l'abus, ou la raison du refus d'un vrai client (décision du propriétaire du 06/12/2026) |
| `caster.yaml` invalide au rechargement | une ligne | la même, et la raison (ligne, nature de la faute) sur la sortie d'erreur | aide au diagnostic sans rien recopier du fichier |

## 4 bis. Lignes des extensions (absentes de l'ancien caster)

Écrites seulement quand une extension agit ([`../extensions/acces.md`](../extensions/acces.md)) :
sans `rover_auth_file`, sans adresse qui se trompe 5 fois en une minute et sous le plafond
global, le journal est celui de l'ancien caster (banc identique).

| Événement | Ligne | Niveau |
|---|---|---|
| démarrage, rechargement avec `rover_auth_file` | `Reloading rover accounts` (après `Reloading blocklist`) | INFO |
| fichier des comptes invalide au rechargement | `Can't read or parse rover accounts, keeping the previous ones (line N: raison)` | ERR |
| rover refusé | `… rover without credentials for BASE1, refused` ; `… rover authentication failed for BASE1` (nom jamais écrit) ; `… rover account carole is disabled, refused` ; `… rover account alice has no right on BASE2, refused` ; `… rover account alice: session limit reached (1), refused` | INFO |
| rover accepté | `… rover account alice accepted for BASE1` | INFO |
| session fermée au rechargement | `… rover session no longer allowed after reload, dropping` | INFO |
| connexion d'une adresse bloquée, au rechargement (`blocklist_drop_on_reload`, `auth.md` § 4.2) | `… address blocked by the blocklist after reload, dropping` (une par connexion), puis `blocklist: N connection(s) of blocked addresses dropped after reload` | INFO |
| connexion d'une adresse du hub bloquée, au rechargement (`hub_addresses`, `auth.md` § 4.3) | `… hub address (hub_addresses) blocked by the blocklist after reload, connection kept` (une par connexion gardée), puis `blocklist: N connection(s) of the hub kept although its address is blocked (hub_addresses: the blocklist is not applied to it)` | WARNING |
| nouvelle connexion d'une adresse du hub au-delà du quota de la liste de blocage (`hub_addresses`, `auth.md` § 4.3) | `<adresse> <n°> hub address (hub_addresses) over the blocklist quota (N connections, max Q), accepted` (derrière un mandataire de confiance : `<préfixe> hub address …`) | WARNING |
| adresse du hub limitée par la liste de blocage (démarrage, rechargement ; `auth.md` § 4.3) | `blocklist: hub address <élément> (hub_addresses) is limited by the blocklist (max Q), the blocklist is not applied to it` | WARNING |
| coupure allumée sans adresse du hub (démarrage, rechargement ; `auth.md` § 4.3) | `blocklist_drop_on_reload is on without hub_addresses: a blocklist entry covering the hub address would also drop the hub connection (docs/contrats/auth.md 4.3)` | WARNING |
| élément illisible ou préfixe IPv6 court de `hub_addresses` | `hub_addresses entry N ignored (unreadable prefix)`, `hub_addresses entry N: IPv6 prefix shorter than /96 does not cover IPv4 peers (::ffff:a.b.c.d is compared as IPv4: add the IPv4 addresses of the hub)` | WARNING |
| bannissement | `… banned for 60 seconds after 5 failed authentications` (une ligne par bannissement, aucune par connexion refusée) | WARNING |
| table des bannissements pleine (65 536 adresses toutes bannies) | `ban table full (65536 addresses): failure not tracked` | WARNING |
| `max_clients` au-delà de la limite de descripteurs | `max_clients (N) above the file descriptor limit (M usable): connections may fail` | WARNING |
| plafond global | `too many connections (max 4), 3 connection(s) dropped` (une par seconde au plus) | WARNING |
| plus de descripteurs | `Error on listener …: Too many open files` puis `Listener … paused for 1 second` | ERR |
| écoute TLS ouverte (étape 9) | `Opening listener 127.0.0.1:2102 (TLS)` (au lieu de `Opening listener 127.0.0.1:2102`) | INFO |
| écoute TLS impossible à ouvrir (certificat devenu illisible entre la vérification et l'ouverture) | `Can't open TLS listener IP port N: CHEMIN: raison` | ERR |
| rechargement d'une écoute TLS | `Listener ADRESSE:PORT: TLS certificate reloaded` ; `Listener …: TLS certificate loaded` (TLS allumé) ; `Listener …: TLS turned off` | INFO |
| certificat illisible au rechargement | `Can't reload TLS certificate of listener … (CHEMIN: raison), keeping the previous one` ; `Can't turn TLS on for listener … (CHEMIN: raison)` | ERR |
| poignée de main TLS ratée | `… TLS handshake failed: raison` (`http request`, `unsupported protocol`, `timeout`…) | INFO |
| coupure TCP pendant la poignée de main TLS (ni alerte ni compte) | `… Connection reset during TLS handshake` | INFO |
| écoute passée à TLS sans certificat lisible au rechargement : rechargement refusé en entier | `Can't reload configuration: TLS listener ADRESSE port PORT: CHEMIN: raison, keeping the previous one` | ERR |
| clé privée TLS lisible par le groupe ou les autres (démarrage, rechargement) | `TLS private key of listener ADRESSE port PORT is readable by group or others (mode 644)` | WARNING |
| poignée de main TLS finie | `… TLS established (TLSv1.3, TLS_AES_256_GCM_SHA384)` | DEBUG |

Noms de comptes et points de montage échappés comme les autres valeurs venues d'un client.

Événements (étape 5, seulement avec `events_socket`, `events_gelf` ou `clickhouse_url`) : lignes
`Events: …` du contrat [`evenements.md`](evenements.md) § 7 ; sans ces clés, aucune. ClickHouse
(étape 7, seulement avec `clickhouse_url`) : lignes `ClickHouse: …` de
[`../extensions/clickhouse.md`](../extensions/clickhouse.md) § 5.

Historique des connexions en CSV (étape 7, seulement avec `history_csv`) : lignes `History: …`
(démarrage, fichiers effacés, lignes perdues) de
[`../extensions/historique-gelf.md`](../extensions/historique-gelf.md) § 1. Ce fichier n'est pas un
journal de plus au sens de ce contrat (une ligne CSV par session finie, pas une ligne horodatée
par événement ; rôles `rover`, `source` et `relais`) ; ses textes sont échappés comme ici (§ 2), puis selon CSV ; il a sa propre durée
de conservation (`history_retention_days`, 182 jours par défaut, et plafond `history_max_mb`, 1024 Mio par défaut :
décision du propriétaire du 04/12/2026 : 6 mois, plafond de taille).

Révision donnée par le hub (étape 9, lot 9.3 ; seulement avec `protobuf_api` **et** une requête
`appliquer_revision` qui porte `revision_hub`, ou une révision du hub déjà en vigueur :
[`admin-protobuf.md`](admin-protobuf.md) § 6.1 et § 8) ; sinon, aucune :

| Événement | Ligne | Niveau |
|---|---|---|
| révision du hub adoptée, ou relue au démarrage | `Protobuf API: hub revision 41 in force` ; au démarrage, avec le drapeau : `Protobuf API: hub revision 41 in force (locally modified)` | INFO |
| contrôle préalable : un fichier en défaut | `Hub revision check: host.auth refused (line 1: raison)` ; `Hub revision check: sourcetable refused (out of memory)` ; `Hub revision check: TLS listener 127.0.0.1 port 2102 refused (tls/chaine.pem: raison)` ; `Hub revision check: WASM regle_acces regle.wasm refused: raison` | ERR |
| révision refusée en bloc (rien n'a changé) | `… Protobuf API: hub revision 42 refused as a whole (1 file(s) in error), nothing changed` | ERR |
| révision appliquée en partie, non adoptée | `… Protobuf API: hub revision 42 applied in part only (1 file(s) in error), not adopted` | ERR |
| révision non adoptée : fichier d'état non écrit | `Protobuf API: can't write state file F (raison), configuration reloaded, hub revision not adopted` puis `Protobuf API: hub revision 42 not adopted (state file not written)` ; si la révision 41 était en vigueur sans drapeau, la seconde ligne finit par `, hub revision 41 marked as locally modified in memory only` | ERR |
| rechargement hors du hub (SIGHUP, API JSON, `appliquer_revision` sans numéro), une révision du hub en vigueur (une fois) | `Protobuf API: configuration reloaded outside the hub, hub revision 41 marked as locally modified` | WARNING |
| révision du hub 42 appliquée en partie, la révision 41 en vigueur (une fois) | `Protobuf API: hub revision 42 applied in part only, hub revision 41 marked as locally modified` | WARNING |
| drapeau `modifie_localement` non écrit au fichier d'état (levé en mémoire) | `Protobuf API: can't write state file F (raison), locally modified flag kept in memory only` | ERR |

Les lignes `Hub revision check` portent le nom du fichier tel que le contrat le nomme
(`fichiers_refuses`), le numéro de ligne et la raison donnée par le lecteur du fichier (les mêmes
textes que les lignes `Can't read or parse … (line N: raison)` d'un rechargement) : jamais le
contenu de la ligne, jamais un mot de passe.

Modules WebAssembly (étape 8, seulement avec `wasm_access_rule_file` ou `wasm_rtcm_filter` :
[`caster-yaml.md`](caster-yaml.md) § Modules WebAssembly) ; sans ces clés, aucune :

| Événement | Ligne | Niveau |
|---|---|---|
| module chargé (démarrage, rechargement) | `WASM: regle_acces regle.wasm loaded (812 bytes, 1000000 instructions, 4 pages)` ; `WASM: filtre_rtcm filtre.wasm for BASE1 loaded (…)` | INFO |
| module illisible, à l'empreinte fausse ou refusé | `WASM: can't load filtre_rtcm filtre.wasm for BASE1: raison` | ERR |
| au rechargement, le précédent gardé | `WASM: previous regle_acces kept` ; `WASM: previous filtre_rtcm for BASE1 kept` | WARNING |
| plus aucun module au rechargement | `WASM: no module configured any more` | INFO |
| moteur ou mémoire indisponible | `WASM: can't start the WebAssembly engine` ; `WASM: can't load modules: out of memory` | ERR |
| rover refusé par la règle | `… rover refused by the access rule module for BASE1` | INFO |
| erreur d'un module (une ligne par seconde au plus et par point d'accroche) | `WASM: regle_acces error on BASE1: plafond_instructions, core decision kept` ; `WASM: filtre_rtcm error on BASE1: sortie_refusee, original frame sent (12 more not logged)` | WARNING |
| erreurs répétées (alerte `wasm_erreurs`) | `WASM: 10 module errors in less than 60 s` | WARNING |
| module mis de côté (alerte `wasm_mis_de_cote`) | `WASM: regle_acces set aside after 20 errors in a row (last: piege) until the next reload, core decides alone` ; `WASM: filtre_rtcm on BASE1 set aside after 20 errors in a row (last: plafond_instructions) until the next reload, original frames sent` | WARNING |

## 4 ter. Position des rovers dans le journal

La ligne `dist_table` (§ 3) écrit la position du rover (avec les lignes VBS ci-dessous), en INFO,
à chaque calcul du choix de base d'un point de montage virtuel (première GGA valide ; sans base
servie, au plus une fois par seconde ; ensuite au plus une fois toutes les 10 s, après un
déplacement de plus de 10 m ou une base courante écartée, ou après un changement des candidates
s'il change les deux bases nommées : `ntrip.md` § 2.3) : c'est la ligne de l'ancien caster, gardée telle
quelle pour que le banc compare (03, 10, 11). Volume borné (écart voulu, relecture des PR 34 et
35) : au plus une ligne par seconde et par rover sans base, au lieu d'une par GGA. Aucune autre
ligne, aucun événement (`evenements.md` § 4.3) ne porte de GGA, de position ni de distance ;
une base nommée ne fait écrire aucune position. L'état des points de montage virtuels servi au
hub (`admin-api.md` § 6, éteint par défaut) donne la distance à la base servie, arrondie à
0,1 km, jamais la position. Les fichiers de journaux sont effacés après 6
mois ou au-delà d'un plafond de taille (étape 7, décision du propriétaire du 04/12/2026 ; § 6). **Décision du propriétaire du
03/12/2026 : position gardée**, telle quelle, au journal général (cette ligne et les quatre lignes
VBS ci-dessous) ; pas de niveau DEBUG, pas d'arrondi. La changer resterait un écart voulu au banc.

**VBS, autres lignes avec une position** (relecture des PR 34 et 35 ; à lire avec ce qui
précède) : un rover servi par le caster VBS fait écrire sa position dans quatre autres lignes
INFO, toutes de l'ancien caster et comparées au banc 10 : `VBS: attached at …, tile 46.0/4.8 (…)` (au
dixième de degré), `Connected to … for /46.000000/4.840000/147.0?c=3.1`, `failed request on
/46.099998/…, status_code 404` (chemin de la requête : 6 décimales et altitude) et `RTCM: N
packets sent, … for 46.000000/4.840000/147.0?c=3.1` (nom du flux). Gardées telles quelles pour
que le banc 10 reste identique ; mêmes règles que `dist_table` (niveau INFO, effacement après 6
mois : § 6 et § 6.1). Les retirer ou les arrondir serait un écart voulu au banc 10, avec un nouvel
enregistrement de la référence ; gardées (décision du propriétaire du 03/12/2026, ci-dessus).
La ligne `failed request …, unreadable response`, qui n'est pas de l'ancien caster, nomme l'hôte VBS,
pas le chemin.

## 5. Inconnu ou non établi

- Niveaux des lignes de l'ancien caster (toutes vues au niveau INFO du banc) ; lignes DEBUG et EDEBUG.
- Rotation chez l'ancien caster (réouverture des fichiers) : non observée. Ici : § 6.
- Lignes de l'API d'administration, du proxy amont, de la synchronisation : étapes 7 à 9.
- VBS, ici seulement (non observé chez l'ancien caster) : `… ntripcli read timeout` (ou `write`),
  `… Got an error on connection: …` (connexion refusée, coupée), `… failed request to HÔTE:PORT,
  unreadable response`, `vbs: can't resolve HÔTE, previous addresses kept for VBS` (WARNING,
  rechargement), `VBS: too many upstream connections (max 1024) or connections (max N),
  nearest base served` (WARNING), `vbs: can't resolve HÔTE, VBS disabled for VBS` (WARNING) ;
  l'adresse mémoire de `Stopping source_fetcher (0x…)` est remplacée par le numéro de la
  connexion (`ntrip.md` § 6.1).
- Ligne de l'ancien caster quand la base d'un rover d'un point de montage virtuel part : non observée.
  Ici : le rover n'est pas coupé, un nouveau calcul écrit `dist_table` puis `Switching virtual
  source from BASE1 to BASE2` (ntrip.md § 2.3).

## 6. Rotation et effacement (extension, absente de l'ancien caster)

Décision du propriétaire du 04/12/2026 (RGPD, remplace les 3 mois du 29/11/2026) : les journaux,
l'historique des connexions et les événements sont gardés **6 mois**, et les plus anciens sont
effacés d'office si leur poids devient trop grand. Le RGPD ne fixe pas de durée (« pas plus que
nécessaire ») ; 6 mois est dans la fourchette que la CNIL recommande pour les journaux de
sécurité. Clés `log_retention_days` (0 à 36 500, **182** par défaut) et `log_max_mb` (0 à
1 048 576 Mio, **1 024** par défaut, 0 : sans plafond) de `caster.yaml`, relues au rechargement
(`caster-yaml.md`) ; elles sont faites pour être réglées depuis le back-office du hub.

- **Rotation** : dans la minute qui suit le changement de jour local, chaque journal écrit dans
  un fichier (`log`, `access_log`) est renommé `nom.AAAA-MM-JJ` (le jour qui finit), puis rouvert
  sous son nom. Les lignes de cette minute-là restent dans le fichier de la veille. Un fichier
  `nom.AAAA-MM-JJ` qui existe déjà n'est jamais écrasé : ce journal
  n'est pas renommé et continue dans son fichier. Ligne INFO `Log files rotated, previous day kept
  with suffix .AAAA-MM-JJ` (dans le nouveau fichier) ; en cas d'échec, WARNING `Log rotation
  failed: <raison>` (en français, sans contenu de fichier). Un même fichier pour les deux
  journaux est renommé une fois. Le journal général sur la sortie d'erreur n'est pas concerné,
  ni un chemin qui n'est pas un fichier ordinaire (lien symbolique, `/dev/stdout`, tube) : il
  reste tel quel et n'est jamais effacé. Le renommage passe par un lien dur puis l'effacement de
  l'ancien nom (jamais d'écrasement, même si le nom daté apparaît entre-temps) ; là où les liens
  durs sont refusés (FAT, certains partages), vérification que le nom daté est libre puis
  renommage simple. Seul le passage d'un jour à son lendemain fait tourner les journaux : un saut
  d'horloge (heure reculée, saut en avant, démarrage en 1970 avant la mise à l'heure) est
  seulement noté, et les lignes restent dans le fichier courant jusqu'au prochain vrai minuit.
- **Rattrapage au démarrage** : si le caster ne tournait pas au changement de jour, un journal
  non vide dont la dernière écriture date d'un jour passé est renommé, avant toute ligne du
  démarrage, `nom.AAAA-MM-JJ` sous le jour de cette dernière écriture (les lignes de plusieurs
  jours d'arrêt y sont donc réunies et effacées avec ce jour-là).
- **Effacement** : au démarrage et après chaque rotation, dans le dossier de chaque journal, les
  fichiers **ordinaires** nommés exactement `nom.AAAA-MM-JJ` (chiffres) dont la date est avant
  aujourd'hui moins (`log_retention_days` − 2) jours sont effacés (borne expliquée plus bas et
  au § 6.1 ; avec 1 comme avec 2, seul le journal courant reste). Rien d'autre n'est touché : autres
  noms, liens symboliques (ni le lien ni sa cible), dossiers. Lignes `Log files: N file(s) older
  than D days removed` (INFO) et `Log files: N old file(s) could not be removed` (WARNING).
  Garde contre une horloge en avance (mauvaise mise à l'heure, saut vers une année future) :
  à côté d'un journal où aucun fichier `nom.AAAA-MM-JJ` n'est daté d'avant-hier ou après, rien
  n'est effacé et une ligne WARNING `Log files: no recent dated file, old files kept (clock may be
  wrong)` est écrite ; après un long arrêt, l'effacement reprend donc au plus tard un jour plus
  tard, à la première rotation. Limite connue : cette garde ne tient qu'un jour. Si l'horloge
  reste en avance, la première rotation crée un fichier « récent » à la date fausse et la purge
  suivante efface les vieux fichiers ; seule la ligne WARNING du démarrage le signale. Une
  horloge juste (NTP) reste donc nécessaire.
  Aucune ligne ne dépasse `log_retention_days` jours (décision du propriétaire du 05/12/2026) :
  avec N jours réglés, les fichiers gardés sont ceux datés d'aujourd'hui moins (N − 2) jours ou
  après ; avec 182, le dernier jour gardé est aujourd'hui moins 180 (§ 6.1). Un rechargement qui
  change la clé ne rattrape rien : le nouveau réglage joue à la rotation suivante.
- **Plafond de taille** : après l'effacement par l'âge (au démarrage et à chaque rotation), si
  les journaux courants et leurs fichiers `nom.AAAA-MM-JJ` (ordinaires, noms exacts, les deux
  journaux comptés ensemble) pèsent plus de `log_max_mb` Mio, les fichiers datés les plus anciens
  sont effacés jusqu'à repasser dessous. Le journal courant n'est jamais effacé (il peut donc
  dépasser seul le plafond jusqu'à minuit), ni par le plafond ni par l'âge, même sous un nom
  daté : celui de l'autre journal (`access_log: caster.log.2020-01-01` à côté de
  `log: caster.log`), ou le sien quand la réouverture qui suit une rotation a été refusée
  (plus de descripteur libre, dossier plein ou interdit : les lignes continuent alors dans le
  fichier daté, compté une seule fois). Une réouverture refusée est retentée chaque minute,
  sans autre ligne que le WARNING `Log rotation failed: …` du premier échec, jusqu'à ce qu'elle
  réussisse : ligne INFO `Log files reopened after a failed rotation` (dans le journal rouvert). Le fichier où écrit un journal est reconnu par son
  appareil et son nœud, pas par son nom. Ce plafond ne dépend pas de l'horloge. Lignes `Log
  files: N oldest file(s) removed to stay under M MB` (INFO) et `Log files: N file(s) over the
  size cap could not be removed` (WARNING).
- **Borne exacte** : voir § 6.1 (avec 182, une ligne vit au plus 181 jours et une minute).
- **`log_retention_days: 0`** : ni rotation ni effacement, comme l'ancien caster (pour un exploitant
  qui confie ses journaux à `logrotate` ou à un autre outil).
- Écart voulu au banc : aucun (le banc ne passe pas minuit ; ses dossiers n'ont pas de
  `nom.AAAA-MM-JJ`).
- Essais : `tests/test_journal.c` (rotation, jour déjà là, jour invalide, même fichier, journal
  qui est un lien ; rattrapage : jour de la dernière écriture, jour courant, fichier vide ;
  effacement : fichiers gardés au jour limite, autres noms, lien, dossier, horloge en avance ;
  plafond : plus anciens d'abord, journal courant gardé, autres noms et liens ignorés ; journal
  courant sous un nom daté, réouverture refusée après la rotation), `fuzz/fuzz_journal.c` (noms
  datés, limites et plafond tirés ; échappement du § 2), `tests/test_config.c`
  (clé), instance « inactif » de `tests/service.py` (rattrapage et effacement au démarrage ; borne avec
  182 : aujourd'hui moins 180 gardé, moins 181 et moins 182 effacés). La rotation de minuit elle-même (minuterie) n'est
  pas jouée par les essais : elle appelle `journal_tourner`, essayé ci-dessus.

### 6.1 Durée réelle de conservation, support par support

« 6 mois » est réglé à **182 jours** partout. La règle d'effacement n'est pas la même selon le
support. Ce tableau dit la règle exacte et la borne (vérifiées dans le code le 05/12/2026 ;
signalé par une relecture extérieure). Le même jour, le propriétaire a décidé de garder 182 et de
corriger la purge : pour les journaux et l'historique, l'âge maximal d'une ligne est maintenant
strictement la valeur réglée (avant, une ligne pouvait vivre 183 jours avec 182).

| Support | Règle exacte | Borne avec 182 | Ce qui peut l'allonger |
|---|---|---|---|
| Journaux (`log`, `access_log`), `log_retention_days` | un fichier par jour local ; sont gardés les fichiers datés d'aujourd'hui moins (N − 2) jours ou après, les autres sont effacés. Purge au démarrage et après chaque rotation (dans la minute qui suit minuit). Pourquoi N − 2 : un fichier porte des lignes écrites dès 0 h 00 de son jour, et la purge suivante n'a lieu qu'un jour plus tard | une ligne écrite à 0 h 00 le jour J part à la purge du jour J + 181 : **181 jours** et environ une minute, jamais 182 (N − 1 jours et une minute). Avec N = 1 ou 2 : seul le journal courant reste (le fichier de la veille part dans la minute qui suit sa rotation), une ligne vit un jour et une minute | caster arrêté (la purge attend le démarrage) ; garde contre une horloge en avance (un jour de plus) ; un fichier qui réunit plusieurs jours, daté de sa dernière écriture (§ 6 : rotation refusée ou manquée, rattrapage après un arrêt, passage de `log_retention_days: 0` à N) : ses premières lignes sont plus vieilles que sa date ; effacement refusé par le système (ligne WARNING) ; `log_retention_days: 0` (rien n'est effacé) |
| Historique CSV, `history_retention_days` (`historique-gelf.md` § 1) | même règle. Le fichier d'aujourd'hui, en cours d'écriture, n'est jamais effacé : 1 garde donc comme 2. Purge au démarrage, au rechargement qui change le réglage, puis une fois par jour | **181 jours** et environ une minute, jamais 182. Avec 1 : un jour et une minute | les mêmes ; `history_retention_days: 0` (un seul fichier, jamais effacé par l'âge) |
| Événements dans ClickHouse, `clickhouse_ttl_days` (`clickhouse.md` § 4) | `TTL heure + 182 jours` : la durée compte depuis l'heure de la ligne, pas depuis son jour | la ligne devient effaçable à **182 jours juste** ; ClickHouse l'efface à sa fusion suivante, pas à l'instant | le délai des fusions de ClickHouse (réglage du serveur, hors du caster : **à vérifier** sur le serveur installé) ; durée de vie de la table non corrigée (WARNING, nouvel essai chaque heure) ; `clickhouse_ttl_days: 0` |
| Clé des empreintes d'événements (`evenements.md` § 5.4) | changée quand elle a 182 jours ou plus, contrôle au démarrage puis toutes les heures | **182 jours** et une heure au plus, caster en marche | caster arrêté ; écriture de la nouvelle clé refusée (ligne ERR, nouvel essai chaque heure) |
| Événements envoyés ailleurs : NATS (`caster-nats`), GELF (Graylog), syslog | le caster n'en garde rien : ils vivent dans le **collecteur** | **aucune borne tenue par le caster** | la durée de conservation réglée dans le collecteur (flux NATS, index Graylog) : à régler à 6 mois au plus par l'exploitant |
| Sauvegardes (copies des journaux, de l'historique, de ClickHouse, du dossier de l'ancien caster) | le caster n'efface que ses propres fichiers, jamais une copie | **aucune borne tenue par le caster** | la durée de conservation des sauvegardes s'ajoute à celle du support : à compter dans les 6 mois, ou sortir ces fichiers des sauvegardes |

Les plafonds de taille (`log_max_mb`, `history_max_mb`, `clickhouse_max_mb`) ne font que
raccourcir : ils effacent les plus anciens plus tôt, jamais plus tard.

**Ce que cela veut dire en pratique.** Avec le réglage par défaut (182), une ligne de journal ou
d'historique vit au plus 181 jours et une minute, caster en marche : jamais plus que la valeur
réglée. Le prix : le dernier jour gardé n'a que 180 jours pleins (un fichier d'un jour ne peut pas
être coupé en deux). Limites qui restent : un caster arrêté n'efface rien avant son démarrage ; un journal
qui réunit plusieurs jours (rotation refusée, arrêt de plusieurs jours) est daté de sa dernière
écriture et part avec ce jour-là ;
avec le réglage 1, une ligne vit un jour et une minute ; ClickHouse efface à sa fusion suivante,
pas à l'instant (le caster ne peut pas le garantir) ; les collecteurs et les sauvegardes ne sont
pas réglés par le caster : leur durée est à régler à part.
