# Résistance du caster aux abus venus du réseau

Essais extérieurs (mission du 05/12/2026), relevés du 06/12/2026. Le caster est construit depuis
`main` (dernier changement du code : `4b24487`) et employé comme une boîte noire sur
`127.0.0.1`. Rien n'a été lu ni changé dans `src/`. Aucune attaque n'est sortie de la machine
d'essai.

Ce fichier est écrit par `python3 essais/exterieurs/resistance.py` : le § 1 vient de
`resistance.entete.md`, les tableaux des § 2 à 6 viennent de `resultats/resistance.json`.

## 1. À retenir

- **Aucun abus ne passe.** Sur les dix abus essayés, le caster ne s'est jamais arrêté, les
  rovers honnêtes ont toujours reçu leurs corrections (jamais plus d'une seconde entre deux
  lots), et sa mémoire est restée bornée (une quarantaine de Mo au plus, avec 12 000 connexions
  ouvertes d'un coup ; 7 Mo au repos). Les chiffres exacts de ce relevé sont au § 2.
- **Fuzz par le réseau : 6 000 requêtes abîmées, une par connexion, aucun plantage**, aucune
  fuite visible (mémoire stable : chiffres au § 2).
- **TLS** : les connexions TLS muettes, les poignées de main abandonnées au milieu et les
  connexions chiffrées qui n'envoient jamais de requête sont toutes fermées à 61 s. 2 000
  poignées de main à la suite coûtent environ 0,5 ms de processeur chacune, sans gêner les
  rovers.
  Mesure faite à la main le 05/12, hors de ce script : après 32 000 poignées de main, la
  mémoire a pris 1,2 Mo puis ne bouge plus (pas de fuite vue).
- **Mots de passe en rafale** : après 5 mots de passe faux, l'adresse est bannie ; le caster ne
  répond plus et ne calcule plus rien pour elle (0,02 s de processeur pour 60 essais), même
  avec le bon mot de passe, comme le dit son contrat.
- **Une remarque, pas une panne** : 12 formes de requêtes mal formées sur 21 sont bien refusées
  (400 ou 431), mais **ne laissent aucune ligne**, ni au journal général (seulement « New
  connection »), ni au journal d'accès. C'est ce que dit le contrat `docs/contrats/journaux.md`
  (« Rien n'est écrit pour une erreur 400/… »), repris du caster en service. L'exploitant ne
  voit donc pas cet abus dans ses journaux. Amélioration proposée à la session caster :
  issue rtk-community/caster#86, avec le scénario qui le reproduit.

### Points d'attention (ni pannes, ni défauts)

- **Le journal grossit avec l'abus.** Chaque connexion écrit une ligne « New connection », et
  une seconde (« Connection closed ») quand c'est le client qui ferme : 12 000 connexions d'un
  coup font 1,5 Mo de journal. Une source dont
  les trames sont abîmées écrit une ligne « RTCM: bad checksum! » par trame (environ 830 lignes
  en 30 s dans l'essai). Rien ne limite ce débit : sur un caster exposé à Internet, il faut une
  rotation des journaux (ou un niveau de journal plus haut).
- **Connexions muettes** : le caster les accepte toutes (12 000 en moins d'une seconde, 3 ko
  chacune) et les
  ferme au bout de 60 s (délai de lecture). Le plafond `max_clients` vaut par défaut la limite
  de fichiers du processus : c'est elle, donc le réglage du système, qui borne ce nombre.
- **Source qui inonde** (90 Mo/s) : le caster y passe la plus grande part d'un cœur (chiffre
  dans le tableau ; il n'a qu'un fil d'exécution), sans gêner les autres rovers ; le rover de cette source est
  écarté (« dropping due to backlog »). Aucune limite de débit par source n'a été vue.
- **Mémoire après un pic** : la mémoire prise pendant un pic de connexions n'est pas rendue au
  système quand elles partent, mais elle est réemployée. Mesure faite à la main le 05/12, hors
  de ce script : trois pics de 900 connexions TLS de suite donnent 23,0 puis 23,1 puis 23,1 Mo
  (environ 16 ko par connexion TLS tenue ; 3 ko en clair).
- **Trames RTCM abîmées** : elles sont relayées telles quelles aux rovers de ce point de
  montage (c'est le contrat : le caster ne corrige pas un flux). Un rover sérieux les rejette
  par leur CRC.

### Méthode

- Chaque abus est joué contre **un caster neuf**, avec deux bases honnêtes (`BASE1`, `BASE2`)
  et **deux rovers témoins** qui reçoivent un lot par seconde et vérifient le CRC de chaque
  trame. Trois vérifications par abus : (1) les témoins restent servis ; (2) la mémoire du
  caster (lue dans `/proc` toutes les 0,2 s) reste sous 200 Mo (20 Mo de plus qu'au départ
  pour le fuzz) ; (3) une ligne propre à l'abus apparaît au journal. La vérification (3) n'est
  pas faite pour le fuzz (ses formes de lignes sont au § 6) ; pour les requêtes mal formées
  elle est faite forme par forme (§ 3). S'y ajoutent des vérifications propres à chaque abus
  (connexions fermées, réponses attendues, effet de chaque GGA).
- Verdicts : **OK** ; **OK, avec remarque** (le service tient, un point est à améliorer) ;
  **DÉFAUT** (une des trois vérifications manque, ou le caster s'arrête).
- Réglages par défaut du caster, sauf pour les requêtes mal formées et le fuzz
  (`ban_failures: 0`, pour que le bannissement ne cache pas les réponses).

### Limites

- Sauf l'abus « TLS », tout est en clair : les requêtes mal formées et le fuzz ne sont pas
  rejoués à l'intérieur d'une connexion chiffrée.
- Une seule adresse d'attaque (`127.0.0.1`) : le bannissement et les quotas par adresse ne
  sont pas essayés avec beaucoup d'adresses.
- L'API d'administration n'est essayée que par quelques requêtes du fuzz, sans compte.
- Le fuzz par le réseau envoie une requête par connexion ; le fuzz du code lui-même
  (libFuzzer) est fait par la session caster dans la CI.

## 2. Un abus par ligne

« Rovers servis » : les deux rovers témoins honnêtes ont reçu leur lot chaque seconde pendant tout l'abus (plus long silence toléré : 3.5 s), sans une trame abîmée. « Mémoire » : mémoire résidente du caster avant l'abus → au plus haut pendant l'abus.

| Abus | Attendu | Observé | Rovers servis | Mémoire | Ligne au journal | Verdict |
|---|---|---|---|---|---|---|
| Slowloris (en-têtes au goutte-à-goutte) | fermées au délai total d'une requête (60 s par défaut), même si un octet arrive encore | 500 connexions lentes sur 500 fermées par le caster, entre 60 et 60 s après leur ouverture | oui (silence max 1,0 s) | 7,2 → 8,7 Mo | oui, par exemple `ADRESSE ID ntripsrv read timeout` (500 ligne(s) de ce genre) | **OK** |
| TLS : connexions muettes, poignées de main abandonnées ou en rafale | une connexion TLS qui n'aboutit pas à une requête est fermée au délai de lecture (60 s) ; une rafale de poignées de main ne prive pas les rovers servis | muettes : 300 sur 300 fermées par le caster, entre 61 et 61 s ; poignée de main coupée : 300 sur 300 fermées par le caster, entre 61 et 61 s ; poignée de main faite puis silence : 300 sur 300 fermées par le caster, entre 61 et 61 s ; puis 2000 poignées de main complètes en 1.2 s (1657 par seconde, 0.4 ms de processeur du caster chacune) | oui (silence max 1,0 s) | 8,1 → 41,1 Mo | oui, par exemple `ADRESSE ID ntripsrv read timeout` (900 ligne(s) de ce genre) | **OK** |
| Rovers qui ne lisent pas | chaque rover qui ne lit pas est écarté quand sa file dépasse `backlog_evbuffer`, puis sa connexion est fermée ; mémoire par rover bornée | 300 rovers muets ; 4.3 Mo envoyés par la base en 25 s ; connexions de rovers muets encore tenues par le caster : 0 à la fin de la rafale ; 0 après 30 s ; 0 après 60 s ; 0 après 90 s | oui (silence max 1,0 s) | 7,3 → 13,5 Mo | oui, par exemple `ADRESSE ID dropping due to backlog len 16416 (max 16384) on output for ABUS1` (301 ligne(s) de ce genre) | **OK** |
| Milliers de connexions d'un coup | connexions muettes acceptées sans gêner les rovers servis (leur fermeture au délai de lecture est vérifiée par l'abus Slowloris ; le plafond `max_clients` n'est pas atteint ici) | 12000 connexions ouvertes en 0.2 s (0 refusées à l'ouverture, 0 déjà fermées par le caster après 20 s) ; un rover honnête arrivé pendant ce temps : servi en 0.00 s | oui (silence max 1,0 s) | 7,3 → 41,6 Mo | oui, par exemple `ADRESSE ID New connection` (12001 ligne(s) de ce genre) | **OK** |
| Mots de passe en rafale | après 5 mots de passe faux en une minute, l'adresse est bannie 60 s : plus aucune réponse ni calcul d'empreinte ; les rovers déjà servis restent servis | 60 essais à la suite en 28 s : 55 × `aucune réponse (connexion gardée muette)` ; 3 × `HTTP/1.1 401 Unauthorized` ; 2 × `ERROR - Bad Password` (processeur du caster : 0.02 s) ; pendant le bannissement, le bon mot de passe depuis la même adresse : aucune réponse (connexion gardée muette) ; puis 300 mots de passe faux d'un coup sur des connexions ouvertes d'avance : 299 × `fermée sans réponse` ; 1 × `aucune réponse (connexion gardée muette)` (processeur : 0.00 s) | oui (silence max 1,0 s) | 7,3 → 7,3 Mo | oui, par exemple `ADRESSE ID banned for 60 seconds after 5 failed authentications` (1 ligne(s) de ce genre) | **OK** |
| Requêtes mal formées, trop longues, binaires | chaque requête reçoit une erreur nette (400, 401, 404, 413, 431, 501), est servie si elle est en fait valide, ou est fermée au délai de lecture ; jamais un plantage ni une connexion qui reste (le contrat ne promet pas de ligne au journal pour un refus) | 21 formes × 20 envois : 17 refusées par une erreur 4xx ou 5xx, 3 servies (requête valide pour le caster : liste, ou source au bon mot de passe), 1 sans réponse ; 2 forme(s) gardent la connexion ouverte (fermées par le caster après 60, 60 s) ; 12 forme(s) refusées sans aucune ligne, ni au journal général (seulement « New connection »), ni au journal d'accès | oui (silence max 1,0 s) | 7,2 → 7,2 Mo | **aucune** pour 12 formes sur 21 (§ 3) | **OK, avec remarque (refus sans ligne au journal)** |
| Trames RTCM corrompues par une source | les octets sont relayés tels quels aux rovers de ce point de montage (contrat : le caster ne corrige pas un flux) ; les autres points de montage ne voient rien ; le journal le dit sans s'emballer | 0.7 Mo de trames abîmées envoyés en 30 s ; le rover de ce point de montage a reçu 0.7 Mo | oui (silence max 1,0 s) | 7,2 → 7,2 Mo | oui, par exemple `ADRESSE ID RTCM: bad checksum!` (831 ligne(s) de ce genre) | **OK** |
| Source qui inonde le caster | le caster ne garde pas en mémoire ce qu'il ne peut pas relayer ; les autres points de montage restent servis | 1834 Mo envoyés par la source en 20 s (92 Mo/s) ; son rover a reçu 0 Mo, puis a été coupé par le caster ; processeur du caster : 80 % d'un cœur en moyenne sur l'essai | oui (silence max 1,0 s) | 7,2 → 7,2 Mo | oui, par exemple `ADRESSE ID dropping due to backlog len 16416 (max 16384) on output for ABUS1` (1 ligne(s) de ce genre) | **OK** |
| GGA fausse ou extrême (NEAR) | GGA fausse : ignorée sans un mot, ou connexion fermée si la ligne est trop longue ; GGA extrême mais valide : une base est choisie ; une rafale ne fait ni écrire une ligne par GGA (moins de 2 000 lignes de journal pour tout l'essai) | 19 formes essayées ; rafale : environ 5420040 GGA valides envoyées en 15 s par 20 rovers qui sautent de Paris à Lyon | oui (silence max 1,0 s) | 7,2 → 7,6 Mo | oui, par exemple `ADRESSE ID client line exceeds 512 bytes` (90 ligne(s) de ce genre) | **OK** |
| Fuzz par le réseau (une requête par connexion) | aucun plantage, aucune fuite ; chaque connexion reçoit une réponse ou est fermée | 6000 requêtes mutées (graine 20261205, 15 graines valides) en 37 s ; 2111 × 400 ; 1250 × aucune réponse en 0,6 s ; 693 × 401 ; 540 × 501 ; 448 × 200 ; 400 × ICY 200 ; 213 × 404 ; 129 × ERROR - Bad Password ; 97 × SOURCETABLE 200 ; 56 × 431 ; 34 × ERROR - Mount Point Taken or Invalid ; 28 × 409 ; 1 × 413 | oui (silence max 1,0 s) | 7,2 → 7,4 Mo | non vérifié pour cet abus (formes au § 6) | **OK** |

## 3. Requêtes mal formées : forme par forme

Chaque forme est envoyée 20 fois, une par connexion. « Journal » : lignes du journal général en plus de « New connection ». « Accès » : nombre de lignes au journal d'accès pour les 20 envois.

| Forme | Octets | Réponse du caster | Journal | Accès |
|---|---|---|---|---|
| ligne de requête de 1 Mo | 1000018 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| en-tête de 1 Mo | 1000028 | 20 × `HTTP/1.1 431 Request Header Fields Too Large` | **aucune ligne** | 0 |
| 50 000 en-têtes | 400023 | 20 × `HTTP/1.1 431 Request Header Fields Too Large` | **aucune ligne** | 0 |
| 1 Mo sans fin de ligne | 1050000 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| binaire au hasard (64 ko) | 65536 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| octets nuls | 4100 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| méthode inconnue | 24 | 20 × `HTTP/1.1 501 Not Implemented` | **aucune ligne** | 20 |
| ligne vide puis requête | 27 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| Content-Length énorme | 62 | 20 × `HTTP/1.1 413 Content Too Large` | `Content-Length N: exceeds max configured value N` | 0 |
| Content-Length négatif | 44 | 20 × `HTTP/1.1 413 Content Too Large` | `Content-Length -N: exceeds max configured value N` | 0 |
| Authorization de 100 ko | 100046 | 20 × `HTTP/1.1 431 Request Header Fields Too Large` | **aucune ligne** | 0 |
| chemin avec ../ | 55 | 20 × `SOURCETABLE 200 OK` | **aucune ligne** | 20 |
| chemin %00 et espaces | 30 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| poignée de main TLS sur le port en clair | 512 | 20 × `(rien) (connexion laissée ouverte)` ; fermée par le caster après 60 s | `Connection closed (EOF)` | 0 |
| requête HTTP/2 | 24 | 20 × `HTTP/1.1 501 Not Implemented` | **aucune ligne** | 20 |
| SOURCE sans mot de passe | 10 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| SOURCE avec mot de passe de 100 ko | 100018 | 20 × `HTTP/1.1 400 Bad Request` | **aucune ligne** | 0 |
| chunked à taille invalide | 122 | 20 × `HTTP/1.1 200 OK` | `livesource ABUSN created RUNNING` ; `failed chunk_len: "zzzz"` ; `Unregistered livesource ABUSN type DIRECT` | 20 |
| chunked à taille géante | 142 | 20 × `HTTP/1.1 200 OK (connexion laissée ouverte)` ; fermée par le caster après 60 s | `livesource ABUSN created RUNNING` ; `resending N bytes` ; `Connection closed (EOF)` ; `Unregistered livesource ABUSN type DIRECT` | 20 |
| administration sans compte | 32 | 20 × `HTTP/1.1 401 Unauthorized` | **aucune ligne** | 20 |
| fins de ligne \n seules, 10 000 lignes | 50021 | 20 × `HTTP/1.1 431 Request Header Fields Too Large` | **aucune ligne** | 0 |

## 4. GGA fausses ou extrêmes : forme par forme

Chaque GGA est envoyée trois fois à un rover connecté sur `NEAR`.

| GGA | Effet | Journal |
|---|---|---|
| somme de contrôle fausse | ignorée (aucune base choisie) | rien |
| latitude 91° | ignorée (aucune base choisie) | rien |
| longitude 181° | ignorée (aucune base choisie) | rien |
| minutes 99 | ignorée (aucune base choisie) | rien |
| latitude nan | ignorée (aucune base choisie) | rien |
| champs vides | ignorée (aucune base choisie) | rien |
| nombres de 300 chiffres | connexion fermée par le caster | `client line exceeds N bytes` |
| exposants | ignorée (aucune base choisie) | rien |
| signes | ignorée (aucune base choisie) | rien |
| pôle Nord | une base est servie (station 1) | `dist_table from (N.N, N.N) (null):N, closest bases BASEN dist N.N, BASEN dist N.N` ; `Switching virtual source from (null) to BASEN` ; `subscription done to BASEN` |
| pôle Sud, méridien 180° | une base est servie (station 2) | `dist_table from (-N.N, -N.N) (null):N, closest bases BASEN dist N.N, BASEN dist N.N` ; `Switching virtual source from (null) to BASEN` ; `subscription done to BASEN` |
| antipodes de la France | une base est servie (station 1) | `dist_table from (-N.N, -N.N) (null):N, closest bases BASEN dist N.N, BASEN dist N.N` ; `Switching virtual source from (null) to BASEN` ; `subscription done to BASEN` |
| altitude 1e9 | une base est servie (station 2) | `dist_table from (N.N, N.N) (null):N, closest bases BASEN dist N.N, BASEN dist N.N` ; `Switching virtual source from (null) to BASEN` ; `subscription done to BASEN` |
| qualité 0 | ignorée (aucune base choisie) | rien |
| qualité 99 | ignorée (aucune base choisie) | rien |
| octets nuls dans la ligne | ignorée (aucune base choisie) | rien |
| binaire | ignorée (aucune base choisie) | rien |
| ligne de 100 ko sans fin | connexion fermée par le caster | `client line exceeds N bytes` |
| autre phrase NMEA | ignorée (aucune base choisie) | rien |

## 5. Fuzz par le réseau : réponses du caster

6000 requêtes, chacune tirée d'une des 15 requêtes valides puis abîmée (octets changés, morceaux coupés, répétés, mots du protocole insérés). Une requête par connexion, 32 connexions à la fois. « Aucune réponse en 0,6 s » : requête incomplète (le caster attend la suite, puis ferme au délai de lecture) ou source acceptée qui n'envoie rien.

| Réponse | Nombre |
|---|---|
| `400` | 2111 |
| `aucune réponse en 0,6 s` | 1250 |
| `401` | 693 |
| `501` | 540 |
| `200` | 448 |
| `ICY 200` | 400 |
| `404` | 213 |
| `ERROR - Bad Password` | 129 |
| `SOURCETABLE 200` | 97 |
| `431` | 56 |
| `ERROR - Mount Point Taken or Invalid` | 34 |
| `409` | 28 |
| `413` | 1 |

## 6. Ce que le journal a écrit, abus par abus

Formes de lignes du journal général (heure, adresse et nombres retirés), les plus fréquentes d'abord.

- **Slowloris (en-têtes au goutte-à-goutte)** (1004 lignes, 62 ko en 86 s) : `ADRESSE ID New connection` × 500 ; `ADRESSE ID ntripsrv read timeout` × 500 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 4
- **TLS : connexions muettes, poignées de main abandonnées ou en rafale** (5804 lignes, 375 ko en 87 s) : `ADRESSE ID New connection` × 2900 ; `ADRESSE ID Connection closed (EOF)` × 2000 ; `ADRESSE ID TLS handshake failed: timeout` × 600 ; `ADRESSE ID ntripsrv read timeout` × 300 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 4
- **Rovers qui ne lisent pas** (924 lignes, 73 ko en 124 s) : `ADRESSE ID New connection` × 301 ; `ADRESSE ID subscription done to ABUSN` × 300 ; `ADRESSE ID dropping due to backlog len N (max N) on output for ABUSN` × 300 ; `RTCM: N packets sent, current one to N subscribers for ABUSN` × 13 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 6 ; `ADRESSE ID livesource ABUSN created RUNNING` × 1 ; `RTCM: N backlogged clients dropped from ABUSN` × 1 ; `ADRESSE ID Connection closed (EOF)` × 1
- **Milliers de connexions d'un coup** (24003 lignes, 1550 ko en 27 s) : `ADRESSE ID New connection` × 12001 ; `ADRESSE ID Connection closed (EOF)` × 12001 ; `ADRESSE ID subscription done to BASEN` × 1
- **Mots de passe en rafale** (11 lignes, 0 ko en 37 s) : `ADRESSE ID New connection` × 5 ; `ADRESSE ID rover authentication failed for BASEN` × 3 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 2 ; `ADRESSE ID banned for N seconds after N failed authentications` × 1
- **Requêtes mal formées, trop longues, binaires** (639 lignes, 42 ko en 194 s) : `ADRESSE ID New connection` × 422 ; `ADRESSE ID livesource ABUSN created RUNNING` × 41 ; `ADRESSE ID Unregistered livesource ABUSN type DIRECT` × 41 ; `ADRESSE ID Connection closed (EOF)` × 40 ; `ADRESSE ID resending N bytes` × 21 ; `ADRESSE ID Content-Length N: exceeds max configured value N` × 20 ; `ADRESSE ID Content-Length -N: exceeds max configured value N` × 20 ; `ADRESSE ID failed chunk_len: "zzzz"` × 20
- **Trames RTCM corrompues par une source** (1399 lignes, 86 ko en 37 s) : `ADRESSE ID RTCM: bad checksum!` × 831 ; `ADRESSE ID resending N bytes` × 545 ; `RTCM: N packets sent, current one to N subscribers for ABUSN` × 14 ; `ADRESSE ID New connection` × 2 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 2 ; `ADRESSE ID livesource ABUSN created RUNNING` × 1 ; `ADRESSE ID subscription done to ABUSN` × 1 ; `ADRESSE ID Connection closed (EOF)` × 1
- **Source qui inonde le caster** (37 lignes, 3 ko en 28 s) : `RTCM: N packets sent, current one to N subscribers for ABUSN` × 29 ; `ADRESSE ID New connection` × 2 ; `ADRESSE ID livesource ABUSN created RUNNING` × 1 ; `ADRESSE ID subscription done to ABUSN` × 1 ; `ADRESSE ID dropping due to backlog len N (max N) on output for ABUSN` × 1 ; `RTCM: N backlogged clients dropped from ABUSN` × 1 ; `ADRESSE ID Connection closed (EOF)` × 1 ; `ADRESSE ID Unregistered livesource ABUSN type DIRECT` × 1
- **GGA fausse ou extrême (NEAR)** (214 lignes, 18 ko en 76 s) : `ADRESSE ID subscription done to BASEN` × 44 ; `ADRESSE ID dist_table from (N.N, N.N) (null):N, closest bases BASEN dist N.N, BASEN dist N.N` × 42 ; `ADRESSE ID New connection` × 39 ; `ADRESSE ID Connection closed (EOF)` × 37 ; `ADRESSE ID Switching virtual source from (null) to BASEN` × 24 ; `ADRESSE ID Switching virtual source from BASEN to BASEN` × 20 ; `RTCM: N packets sent, current one to N subscribers for BASEN` × 4 ; `ADRESSE ID client line exceeds N bytes` × 2
- **Fuzz par le réseau (une requête par connexion)** (8698 lignes, 548 ko en 43 s) : `ADRESSE ID New connection` × 6000 ; `ADRESSE ID Connection closed (EOF)` × 1984 ; `ADRESSE ID subscription done to BASEN` × 284 ; `ADRESSE ID Can't decode Authorization` × 179 ; `ADRESSE ID livesource ABUSN created RUNNING` × 80 ; `ADRESSE ID Unregistered livesource ABUSN type DIRECT` × 80 ; `ADRESSE ID resending N bytes` × 50 ; `ADRESSE ID client line exceeds N bytes` × 18
