# Contrat : sourcetable (`sourcetable.dat`, service, filtre, proxys amont)

État : étape 2 (contrats), 27/11/2026. Lecture : `src/table/sourcetable.c` et
`src/table/filtre.c` ; essais : `tests/test_sourcetable.c`, `tests/test_filtre.c`.

**Comment les faits ont été établis.** Uniquement en boîte noire : fichiers de données
(jeux d'essai et exemple de l'ancien caster, banc, déploiement) et caster de référence
(l'ancien caster, version amont et correctifs du projet, construit sans en lire les sources) lancé sur
127.0.0.1. Deux sources d'observation, citées à chaque fait :

- **banc NN** : transcription du scénario `banc/scenarios/NN-*.scn` (calibrage référence contre
  référence du 27/11/2026, 11 scénarios, 0 écart) ; `make banc REF=…` la refait ;
- **sonde pN** : script de sonde `banc/sondes/pN.py` (requêtes brutes, réponses imprimées) ;
  `CASTER_REF=… python3 -I banc/sondes/pN.py` le rejoue (voir `banc/sondes/README.md`) ; p6a à
  p6e sont la sonde p6 lancée avec des réglages différents (`defauts.md`). Sortie brute de
  chaque sonde contre la référence : `banc/sondes/transcriptions/pN.txt` (vérifiable sans le
  binaire de référence).

Dans les extraits, `\r\n` est écrit tel quel ; `>>>` est envoyé au caster, `<<<` est reçu.

## 1. Format du fichier

Une ligne par entrée ; fin de ligne `\n` ou `\r\n` (le `\r` est retiré) ; la dernière ligne peut
ne pas avoir de fin.

| Ligne | Traitement par l'ancien caster | Ici | Preuve |
|---|---|---|---|
| vide | ignorée | idem | sonde p2b « commentaires CRLF, blancs » |
| commence par `#` (colonne 1) | ignorée | idem | p2b ; fichiers d'essai amont |
| faite d'espaces ou de tabulations | **servie telle quelle** (`   \r\n`, `\t\r\n`) | idem, avec un avertissement | p2b |
| commence par `STR;` | entrée de point de montage (§ 2) | idem | tous |
| toute autre (`CAS;`, `NET;`, `FOO;…`, `str;…` en minuscules, `  STR;…` précédé d'espaces, `ENDSOURCETABLE`) | **en-tête servi tel quel**, dans l'ordre du fichier, avant les STR | idem ; `ENDSOURCETABLE` donne un avertissement | p2b, p17 |
| contient un octet nul | fichier refusé (la ligne est coupée à l'octet nul, puis refusée) | refusé (« caractère de contrôle ») | p2b « octet nul » |
| contient un `\r` au milieu | servie telle quelle | **refusée** (écart voulu : caractère de contrôle) | p17 |

Extrait (p2b, fichier `# x\r\n\r\n   \n\t\n` après le CAS) :

```
<<< CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/\r\n
<<<    \r\n
<<< \t\r\n
<<< STR;NEAR;n;RTCM 3.3;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\r\n
<<< ENDSOURCETABLE\r\n
```

### 1.1 Lignes STR

Exactement **19 champs** séparés par `;` (la norme NTRIP 2.0) ; un `;` final suivi d'un champ 19
vide compte. Numérotation depuis 1 (1 = `STR`) :

| Champ | Nom (NTRIP 2.0) | Lu par ce caster | Règle |
|---|---|---|---|
| 2 | point de montage | oui | non vide ici (l'ancien caster accepte un champ vide, p2b « mountpoint vide », et des espaces, p17) ; casse comprise ; unique dans le fichier |
| 4 | format | oui (gardé) | texte libre ; « SSR » sert à l'ancien caster pour écarter une base du choix NEAR (banc 03 : SSR1, format `RTCM3 SSR`, écarté) — règle exacte non établie ; ici (étape 6) : format qui contient `SSR`, casse indifférente (`ntrip.md` § 2.3) |
| 10, 11 | latitude, longitude | oui | nombre décimal ; aucune borne (l'ancien caster accepte 100 et 400, p2b) |
| 12 | NMEA | oui | entier ; **0 : base réelle ; toute autre valeur (1, 2, -1 observés) : point de montage virtuel** (NEAR) |
| 19 | divers | oui | contient `no-near` : la base n'est jamais choisie comme la plus proche (banc 03, 11 ; marque posée par le hub, `crates/hub/src/castercfg.rs`) |
| autres | | non | texte libre, servi tel quel |

Ce qui fait refuser **tout le fichier** par l'ancien caster (il ne démarre pas, code 1 ; au
rechargement il garde l'ancienne table) : nombre de champs différent de 19 (4, 10, 11, 12, 18 et
25 essayés), latitude vide, latitude non numérique (`abc`), point de montage en double, octet nul
(p2b, p17). Journal de l'ancien caster :

```
Can't parse sourcetable line or out of memory: STR;COURT;c;RTCM 3
Can't parse line 3 in sourcetable
Can't add sourcetable line (duplicate key): STR;D;second;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;
```

(l'ancien caster recopie la ligne dans son journal ; ce caster ne recopie jamais le contenu d'un fichier
lu, seulement la ligne et la nature de la faute.)

Ce que l'ancien caster fait **en silence** et que ce caster refuse (écarts voulus, une ligne mal formée
est une erreur nommée) :

| Valeur | Actuel (p17) | Ici |
|---|---|---|
| latitude `48.85x` | ligne STR **ignorée sans message** | erreur « latitude (champ 10) : nombre décimal attendu » |
| latitude `nan`, `48,85` | ligne gardée | erreur |
| champ 12 `x` ou vide | ligne **ignorée sans message** | erreur « champ 12 (NMEA) : nombre entier attendu » |
| champ 12 `1x` | ligne gardée (lue 1) | erreur |
| point de montage vide | ligne gardée | erreur |

Ce que l'ancien caster accepte et ce caster aussi : champ 12 négatif, champs 6/13/18 non numériques,
ligne de 3 000 octets, position hors bornes, `1e1` (p17).

Bornes de ce caster : fichier 8 Mio, ligne 16 384 octets, 100 000 lignes STR, 1 000 lignes
d'en-tête.

## 2. Ce que le caster sert (`GET /`)

### 2.1 Contenu

- Les **en-têtes** du fichier (§ 1), dans l'ordre, puis les lignes STR **triées par point de
  montage, dans l'ordre des octets** (`A10` < `A9` < `B1` < `V1` < `_U` < `b2`, sonde p3), puis
  `ENDSOURCETABLE\r\n`. Chaque ligne est servie telle qu'écrite, terminée par `\r\n`.
- **Seules les bases vivantes** (une source connectée) et les **points de montage virtuels**
  (champ 12 ≠ 0) sont listés. Banc 01 (aucune source) : seule `NEAR` est servie ; banc 02 (trois
  sources) : `BASE1 BASE2 BASE3 NEAR`.
- Une source acceptée par l'entrée joker `*` de `source.auth` sur un point de montage absent de
  la sourcetable **n'est pas listée**, mais un client peut s'y abonner (p3 : `JOKER1`).
- Fichier vide : `ENDSOURCETABLE\r\n` seul, `Content-Length: 16` (p17).
- `Content-Length` compte tout le corps, `ENDSOURCETABLE\r\n` compris (banc 01 : 293 octets =
  277 + 16).

Extrait (banc 01, `c1`, aucune source connectée) :

```
>>> GET / HTTP/1.0\r\nUser-Agent: NTRIP banc\r\n\r\n
<<< SOURCETABLE 200 OK\r\n
<<< Server: NTRIP RTK Community Server 0.8.1\r\n
<<< Date: Fri, 27 Nov 2026 20:02:41 GMT\r\n
<<< Ntrip-Version: Ntrip/2.0\r\n
<<< Content-Length: 293\r\n
<<< Content-Type: text/plain\r\n
<<< Connection: close\r\n
<<< \r\n
<<< CAS;banc.invalid;2101;Banc;Banc;0;FRA;48.85;2.35;0.0.0.0;0;http://banc.invalid/\r\n
<<< NET;BANC;Banc;B;N;http://banc.invalid;http://banc.invalid;banc@banc.invalid;none\r\n
<<< STR;NEAR;Base la plus proche;RTCM 3.3;1004(1),1005(10),1077(1);2;GPS;BANC;FRA;46.00;2.00;1;0;Banc;none;B;N;9600;\r\n
<<< ENDSOURCETABLE\r\n
<<< [EOF]
```

### 2.2 Ligne d'état et en-têtes selon le client

| Requête | Ligne d'état | `Content-Type` | Preuve |
|---|---|---|---|
| `User-Agent` contenant `ntrip` (casse indifférente, n'importe où : `ntrip x`, `NTRIPClient`, `xNTRIP`, p19), sans `Ntrip-Version: Ntrip/2.0`, HTTP/1.0 ou 1.1 | `SOURCETABLE 200 OK` | `text/plain` | banc 01 c1, c5 ; p1, p19 |
| `Ntrip-Version: Ntrip/2.0` (avec ou sans `User-Agent: NTRIP…`) | `HTTP/1.1 200 OK` | `gnss/sourcetable` | banc 01 c2, c6 ; p1 |
| ni l'un ni l'autre (navigateur, `curl`, `Ntrip-Version: Ntrip/1.0`) | `HTTP/1.1 200 OK` | `text/plain` | banc 01 c3 ; p1 |
| `GET /?x=1` (paramètres) | comme `GET /` | | p1 |
| fins de ligne `\n` seules | acceptées | | p1 « LF seuls » |
| `GET / HTTP/9.9`, `GET /\0BASE1 HTTP/1.1` | `HTTP/1.1 200 OK`, sourcetable (journal d'accès : `HTTP/0.9` pour la seconde) | | banc 07 e3, e9 |

En-têtes toujours présents, dans cet ordre (ici, `Server:` porte le nom de ce caster :
`ntrip.md` § 1) : `Server: NTRIP RTK Community Server 0.8.1`, `Date:`,
`Ntrip-Version: Ntrip/2.0` (**même dans une réponse `SOURCETABLE 200 OK`**), `Content-Length`,
`Content-Type`, `Connection: close`. La connexion est **toujours fermée** après la sourcetable,
même avec `Connection: keep-alive` implicite en HTTP/1.1 (banc 01 c6 : la deuxième requête sur la
même connexion n'obtient rien, le journal d'accès ne la voit pas).

### 2.3 Point de montage inconnu

- Client NTRIP 1 (`User-Agent` contenant `ntrip`, sans `Ntrip-Version: Ntrip/2.0`) : **la sourcetable**
  (`SOURCETABLE 200 OK`), comme le veut NTRIP 1 (banc 01 c5 ; p1).
- Tout autre client : `HTTP/1.1 404 Not Found`, sans corps (banc 01 c4 ; p1 « GET /INCONNU
  HTTP/1.0 sans UA »).
- Casse comprise : `/base1` donne 404 quand `BASE1` est vivante (p1).
- Point de montage connu mais sans source : 404 (banc 04 c2).

## 3. Proxys amont (`proxy:`) et fusion

Observé avec un caster amont simulé (sonde p11) et avec une seconde instance de la référence
comme amont (sonde p12).

- Au démarrage puis toutes les `table_refresh_delay` secondes (5 s mesurées : requêtes à 0, 5,
  10 s), le caster demande la sourcetable amont **en NTRIP 2, sans identifiants** (host.auth
  n'est pas envoyé pour la sourcetable) :

  ```
  <<< (reçu par l'amont simulé, p11)
  GET / HTTP/1.1\r\n
  Host: 127.0.0.1:25790\r\n
  User-Agent: NTRIP RTK Community Client 0.8.1\r\n
  Content-Length: 0\r\n
  Connection: close\r\n
  Ntrip-Version: Ntrip/2.0\r\n
  \r\n
  ```
- De la table amont, **seules les lignes STR** sont gardées (CAS et NET amont retirés). Elles sont
  **toutes** listées (vivantes ou non : l'amont les a déjà filtrées), virtuelles comprises
  (`NEARUP`, champ 12 = 1).
- **Fusion** : une seule liste triée ; en cas de point de montage présent localement et en amont,
  **la ligne locale gagne** (`BASE1` local « Paris » servi, la ligne amont « doublon amont »
  écartée).
- Un client sur un point de montage amont déclenche une connexion « à la demande » vers l'amont
  (`GET /AM1 HTTP/1.1`, mêmes en-têtes que ci-dessus plus `Authorization: Basic` tiré de
  `host.auth` pour cet hôte, ou du filtre, § 4) ; quand l'amont ferme, le client est fermé.
- Un client sur un point de montage **virtuel amont** (`NEARUP`) reçoit `200 OK` puis rien (p11).
- API `/adm/api/v1/sourcetables` : une table par origine (`LOCAL` priorité 90, amont priorité 20,
  `pullable: true`, `fetch_time`) : voir `admin-api.md`.

## 4. Filtre `sourcetable-filter.json`

Fichier JSON nommé par `proxy[].filter_file`, appliqué à la table de **cet** amont.

```json
{ "description": "texte libre, ignoré",
  "sources": {
    "*":      { "action": "drop" },
    "AM1":    { "user": "fu", "password": "fp", "action": "keep" },
    "AM2":    { "action": "keep" } } }
```

| Règle | Observé | Preuve |
|---|---|---|
| point de montage nommé : sa règle ; sinon `*` ; sinon gardé | `{"BASE2": drop}` sans `*` : BASE2 retirée, BASE1 gardée ; `{"*": keep, "BASE2": drop}` : BASE2 retirée | p12 |
| `action` : `keep` garde, `drop` retire, **toute autre chaîne retire** (`zap`) ; absente : garde | | p12 |
| `user` + `password` : envoyés à l'amont pour ce point de montage, **à la place** de host.auth | AM1 : `Authorization: Basic ZnU6ZnAtZmlsdHJl` (fu:fp-filtre) ; AM2 sans identifiants dans le filtre : `aHU6aHAtaG90ZQ==` (host.auth) | p11 |
| `sources` absent, `{}`, clés inconnues | aucune règle ; rien de refusé | p12 |
| JSON invalide | **le caster ne démarre pas** (`Can't load Json from filtre.json`, code 1) | p12 |

Ici (écarts voulus, formes non observées sur l'ancien caster) : racine non objet, `sources` non objet,
entrée non objet, `action`/`user`/`password` non chaîne, nom vide, clé en double, chaîne de plus
de 1 024 octets : refus nommé. Une action inconnue est lue comme `drop` avec un avertissement.
Les mots de passe du filtre sont des secrets : effacés à la libération (jansson est branché sur
un allocateur qui efface chaque bloc rendu), jamais dans un message ; les messages d'erreur JSON
ne donnent que ligne et colonne (le texte de jansson cite le contenu). Bornes : 1 Mio, 10 000
règles.

## 5. Inconnu ou non établi

- Règle exacte qui fait d'une base un flux SSR écarté de NEAR (format contenant « SSR » ? types
  RTCM reçus 1057-1068 ?) : le banc 03 ne distingue pas. Choix de l'étape 6 : le format (champ 4)
  contient `SSR`, casse indifférente ; les types reçus ne comptent pas.
- `no-near` : observé avec la valeur exacte `no-near` en fin de champ 19 (banc 03, 11) ; ce caster
  le cherche n'importe où dans le champ 19, sans tenir compte de la casse (règle du hub).
- Comportement de l'ancien caster quand l'amont est injoignable au démarrage, ou renvoie une table
  invalide : non observé.
- IPv6 : non observé (la machine d'essai n'a pas d'IPv6).
