<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Preuves en boîte noire : critères et seuils gelés (mission 26)

État : **gelé le 08/12/2026, avant toute mesure.** Ce fichier est posé par un commit « gel : »
qui ne contient aucun essai. Les essais (`tests/preuves/*.py`) sont écrits après, d'après ce
fichier et les contrats (`docs/contrats/`, `docs/extensions/`). Un critère ou un seuil ne se
change plus pour passer au vert : s'il faut en changer un, c'est un nouveau commit « gel : », avec
la raison, visible dans l'historique.

Sept points que le banc de comparaison ne couvrait pas (`banc/README.md`, fin du § Scénarios) :
TLS, proxy amont, synchronisation, GELF, conversion RTCM, quotas, IPv6.

## 0. Règles communes

- **Boîte noire** : l'essai ne connaît du caster que sa ligne de commande, ses fichiers de
  réglages, le réseau et ce qu'il écrit (journaux, sortie, fichiers). Aucun essai ne lit `src/`.
- **Données fabriquées** : trames RTCM faites par l'essai (graine fixe), comptes et mots de passe
  visiblement factices, certificats auto-signés faits à la volée (jamais dans Git).
- **Réseau** : 127.0.0.1 et `::1` seulement. Aucune connexion vers l'extérieur.
- **Vert** : tous les critères du point passent sur le caster du dépôt (`build/test/caster`), et
  le caster s'arrête par SIGTERM avec le code 0.
- **Rouge** : pour chaque défaut provoqué de la liste du point, un caster construit avec ce seul
  défaut (une ligne de `src/` changée dans une copie, jamais dans le dépôt) doit faire échouer
  l'essai du point, **sur le critère nommé**. Un défaut que l'essai ne voit pas est un échec de
  la preuve, pas du caster. Les défauts sont décrits ici par leur effet ; la ligne changée est
  dans `tests/preuves/rouge.py`.
- **Égalité de flux** : « identique » veut dire même longueur et même SHA-256. Aucune tolérance.
- **Délais** : chaque attente a une borne écrite ici, en secondes ; elles sont multipliées par un
  même facteur sous un lanceur lent (valgrind : 10), jamais changées une à une.
- **Secrets** : chaque mot de passe, jeton ou clé privée de l'essai est cherché dans tous les
  journaux et dans la sortie du caster ; 0 occurrence admise.
- **Connexion tenue** (précision du 08/12/2026, relecture indépendante ; plus stricte, aucun
  seuil ne baisse) : quand un critère compte des connexions « servies » ouvertes ensemble
  (Q1, Q3 à Q5, Q7, Q13, I6), chacune doit rester ouverte **et** recevoir la sourcetable quand la
  demande y est envoyée ; chaque connexion de trop doit être fermée sans un octet.
- **Essai interrompu** : une erreur de l'essai lui-même (exception) compte comme un échec du
  critère en cours, et le bilan est toujours écrit.
- **Sauts** : un essai n'est jamais sauté dans la CI. En local seulement, l'essai IPv6 dit
  « NON JOUÉ » et sort avec le code 77 quand la machine n'a pas d'IPv6 ; avec `CI` dans
  l'environnement, la même absence est un échec.

## 1. TLS (écoutes)

Contrat : `docs/contrats/caster-yaml.md` § TLS des écoutes.

| N° | Critère | Seuil |
|---|---|---|
| T1 | Poignée de main TLS 1.3 et TLS 1.2 réussies ; le certificat présenté est celui du fichier | DER égal octet pour octet |
| T2 | Source NTRIP 2 en TLS, rover NTRIP 2 en TLS et rover NTRIP 1 en TLS : 400 trames fabriquées (types et longueurs variés, 6 à 1 029 octets) | flux reçu identique au flux envoyé, en 10 s au plus |
| T3 | Rover en clair (écoute sans TLS) servi par la même source TLS | flux identique |
| T4 | ClientHello TLS 1.1 et TLS 1.0 | aucun ServerHello, connexion fermée en 5 s au plus |
| T5 | Requête HTTP en clair sur l'écoute TLS | 0 octet de réponse en clair (ni `HTTP/`, ni `ICY`, ni `SOURCETABLE`), fermée en 5 s au plus |
| T6 | TLS 1.2, client qui n'offre que des suites hors de la liste fixée (échange RSA, AES-CBC) | poignée de main refusée |
| T7 | TLS 1.2, client qui offre tout | suite négociée ECDHE + AEAD (une des six du contrat) |
| T8 | `tls_min_version: 1.3` sur une seconde écoute : client TLS 1.2 seul | refusé ; TLS 1.3 admis |
| T9 | Rechargement (SIGHUP) avec un nouveau certificat | présenté aux connexions nouvelles en 5 s au plus ; un rover TLS ouvert avant reste servi (flux identique, avant et après) |
| T10 | Rechargement avec un certificat illisible | l'ancien certificat est encore présenté ; jamais de réponse en clair sur l'écoute |
| T11 | Démarrage avec une clé qui ne va pas avec le certificat | le caster sort avec le code 1, le port n'est pas ouvert |
| T12 | Client TLS au goutte-à-goutte (1 octet par seconde), `ntripsrv_default_read_timeout: 2` | fermé entre 1,5 s et 6 s après la connexion |
| T13 | Secrets | la clé privée (ses lignes Base64) absente des journaux et de la sortie |

Défauts provoqués (rouge) :

- R-TLS-1 : la version minimale admise descend à TLS 1.0 → T4 échoue. **Constat du 08/12/2026
  (premier passage rouge) : ce défaut seul ne se voit pas, et ne peut pas se voir.** Avec lui, un
  vrai client TLS 1.1 (`openssl s_client -tls1_1`, niveau de sécurité 0) reçoit encore l'alerte
  « protocol version » : la liste de suites fixée par le caster ne contient que des suites de
  TLS 1.2, aucune poignée de main TLS 1.0 ou 1.1 ne peut aboutir. Deux verrous tiennent donc T4 ;
  en retirer un seul ne change rien de visible. Le défaut reste dans la liste, attendu
  « SANS EFFET » (si un jour il devient visible, l'outil le dira), et il est remplacé pour la
  preuve rouge de T4 par R-TLS-1b.
- R-TLS-1b (ajouté le 08/12/2026, avant de le mesurer) : les deux verrous retirés ensemble
  (version minimale à TLS 1.0 **et** liste de suites ouverte, niveau de sécurité 0 ; deux lignes
  changées, exception à la règle « une ligne » du § 0) → T4 échoue.
- R-TLS-2 : la liste de suites TLS 1.2 admet tout → T6 échoue.
- R-TLS-3 : le certificat n'est pas relu au rechargement → T9 échoue.
- R-TLS-4 (ajouté le 08/12/2026, avant de le mesurer) : `tls_min_version: 1.3` est ignorée
  (TLS 1.2 admis partout) → T8 échoue.

Précision de T4 (même date, le seuil ne change pas) : l'essai envoie d'abord le même ClientHello
écrit à la main à la version TLS 1.2 et exige un ServerHello (témoin) ; sans ce témoin, un
ClientHello mal formé ferait passer T4 pour une mauvaise raison (vu au premier passage : il
manquait l'extension des algorithmes de signature).

## 2. Proxy amont (relais, clé `relay` ; ancienne clé `proxy`)

Contrat : `docs/extensions/relais-amont.md`, `docs/contrats/caster-yaml.md` § `proxy`. L'amont
est un faux caster écrit dans l'essai, sur 127.0.0.1.

| N° | Critère | Seuil |
|---|---|---|
| P1 | Requête reçue par l'amont, NTRIP 2 : `GET /M HTTP/1.1`, `Ntrip-Version: Ntrip/2.0`, `Authorization: Basic` des identifiants du fichier | égalité exacte de ces trois éléments |
| P2 | Requête reçue par l'amont, NTRIP 1 : `GET /M HTTP/1.0`, sans `Ntrip-Version` | égalité exacte |
| P3 | Amont NTRIP 2 en chunked (morceaux de tailles irrégulières, 1 à 4 000 octets, coupés n'importe où dans les trames), 300 trames fabriquées | le rover du nom local reçoit un flux identique au flux d'avant le chunked |
| P4 | Amont NTRIP 1 (`ICY 200 OK`, flux brut), 300 trames | flux identique |
| P5 | Amont qui répond 401 : aucune base locale ; essais suivants espacés de `retry_delay_min` doublé à chaque échec, plafonné à `retry_delay_max` (1 s puis 2, 4, 4) | chaque écart mesuré chez l'amont entre l'attente attendue − 0,3 s et l'attente attendue + 1,5 s ; un rover du nom local n'est pas servi (ni `200`, ni `ICY 200`) |
| P6 | L'amont coupe : le rover local est coupé ; l'amont revient : un nouveau rover est servi | coupure en 3 s au plus ; reprise en `retry_delay_max` + 3 s au plus |
| P7 | Amont muet après le début du flux, `silence_timeout: 2` | connexion coupée par le caster entre 1,5 s et 6 s après le dernier octet |
| P8 | Fichier d'identifiants en `0644` | le caster refuse de démarrer (code 1) |
| P9 | Relais vers une écoute de ce caster (boucle écrite en clair) | le caster refuse de démarrer (code 1) |
| P10 | Ancienne clé `proxy` (import de sourcetable) : lue sans effet | le caster démarre ; 0 connexion reçue par l'amont nommé en 4 s |
| P11 | Secrets | identifiants du relais (clair et Base64) absents des journaux et de la sortie |

Défauts provoqués (rouge) :

- R-PRX-1 : l'attente n'est plus doublée après un échec → P5 échoue.
- R-PRX-2 : le décodage chunked du flux de l'amont n'est plus fait → P3 échoue.
- R-PRX-3 : le contrôle des droits du fichier d'identifiants est retiré → P8 échoue.

## 3. Synchronisation de nœuds

État connu avant mesure : **la synchronisation n'est pas écrite** (`docs/conception.md` § 5,
étape 9 ; `docs/conception-secours.md` : note de conception, aucun code). L'essai ne peut donc
pas prouver qu'elle marche. Il prouve ce que le caster fait aujourd'hui de ce qui la touche, pour
que l'absence soit nette et sans danger.

| N° | Critère | Seuil |
|---|---|---|
| S1 | `caster.yaml` avec `node` (un pair sur 127.0.0.1, tenu par l'essai) et `syncer_auth` : le caster démarre et sert | sourcetable servie ; un avertissement nomme chaque clé (`node`, `syncer_auth`) sur la sortie ou au journal |
| S2 | Aucune connexion vers le pair | 0 connexion reçue par le pair en 5 s |
| S3 | `POST /adm/api/v1/sync` : sans jeton, avec le jeton de `syncer_auth` (`Authorization: Bearer`, puis `Basic`, puis dans le corps), avec un faux jeton | `401` les cinq fois |
| S4 | Le corps du `POST …/sync` (une sourcetable JSON fabriquée qui nomme `INJECTE`) n'est pas appliqué | `INJECTE` absent de la sourcetable servie ensuite ; les points de montage d'avant y sont |
| S5 | `GET /adm/api/v1/nodes` avec le compte d'administration | corps `{ }` (aucun nœud) |
| S6 | Secrets | jetons (`syncer_auth`, `node.authorization`) absents des journaux et de la sortie |

Défaut provoqué (rouge) :

- R-SYN-1 : la route `sync` répond `200` au lieu de `401` → S3 échoue.

Reste **non prouvé**, écrit d'avance : la synchronisation elle-même (échange entre deux
casters, reprise après coupure), puisqu'elle n'existe pas.

## 4. GELF (événements sur UDP)

Contrat : `docs/extensions/historique-gelf.md` § 2, `docs/contrats/evenements.md`. Le récepteur
est une prise UDP de l'essai sur 127.0.0.1.

Scénario : une source NTRIP 2 (compte nommé) envoie 200 trames à un rover NTRIP 1 et un rover
NTRIP 2 qui a envoyé une GGA fabriquée ; une source au mot de passe faux est refusée ; le second
rover ferme, puis la source, ce qui coupe le premier rover.

| N° | Critère | Seuil |
|---|---|---|
| G1 | Chaque datagramme : JSON valide, ASCII seul, sans compression | 100 % ; taille ≤ 8 192 octets |
| G2 | Champs GELF 1.1 : `version` = `"1.1"`, `host` = `events_name`, `short_message` = `"<_type> <_reason_code>"`, `timestamp` | 100 % ; `timestamp` à moins de 5 s de l'heure de réception |
| G3 | `level` : 5 pour `acces.refus`, 4 pour `alerte`, 6 sinon | 100 % |
| G4 | Événements attendus tous reçus : `source.up` `source_acceptee`, 2 `rover.connect` `rover_abonne`, `acces.refus` `mot_de_passe_faux`, `rover.disconnect` `fin_lue`, `source.down` `fin_lue`, `rover.disconnect` `source_partie` | chacun reçu exactement le nombre de fois dit, en 5 s au plus |
| G5 | Aucune perte : `_seq` des datagrammes reçus | suite sans trou ni double, du premier au dernier |
| G6 | Volumes : `_octets_envoyes` de chaque `rover.disconnect` = octets de flux comptés par le rover de l'essai ; `_octets_recus` de `source.down` = octets envoyés par la source (corps chunked compris) | égalité exacte |
| G7 | Données personnelles : ni adresse IP du client en clair (`127.0.0.7`, adresse de départ choisie par l'essai), ni nom de compte, ni mot de passe, ni un seul champ de la GGA (latitude, longitude) | 0 occurrence dans tous les datagrammes ; `_adresse` et `_compte` : 64 chiffres hexadécimaux |
| G8 | Même instance : `_instance` (16 hex) et `_caster` constants | 100 % |
| G9 | Récepteur fermé (port UDP sans personne) : le service NTRIP continue | flux source → rover identique (200 trames) ; arrêt du caster : code 0 |
| G10 | `events_gelf` avec un nom d'hôte (`localhost:12201`) | le caster refuse de démarrer (code 1) |

Défauts provoqués (rouge) :

- R-GLF-1 : `version` écrit `"1.0"` → G2 échoue.
- R-GLF-2 : le niveau d'un refus d'accès passe à 6 → G3 échoue.
- R-GLF-3 : l'adresse du client est écrite en clair au lieu de son empreinte → G7 échoue.
  **Constat du 08/12/2026 (premier passage rouge) : la preuve devient rouge, mais sur G1, G4, G5
  et G6, pas sur G7.** Le caster a un second verrou : un événement dont le champ `adresse`
  n'est pas une empreinte de 64 chiffres hexadécimaux n'est pas construit du tout ; aucun
  datagramme ne part, donc aucune adresse en clair non plus. Le défaut reste dans la liste,
  attendu rouge sur **G4** (événements manquants), et G7 reçoit sa preuve rouge par R-GLF-3b.
- R-GLF-3b (ajouté le 08/12/2026, avant de le mesurer) : les deux verrous retirés ensemble
  (adresse écrite en clair **et** contrôle de la forme de l'empreinte retiré ; deux lignes
  changées, dans deux fichiers) → G7 échoue.

## 5. Conversion RTCM (MSM7 vers MSM4, `rtcm_filter`)

Contrat : `docs/contrats/rtcm-filtre.md` ; structure des messages : norme RTCM 10403.3 § 3.5.6.
L'essai a son propre fabricant de MSM7 et son propre lecteur de MSM4, écrits d'après la norme ;
il ne reprend ni `src/rtcm/msm.c` ni les vecteurs `tests/donnees/msm7-msm4.txt`.

Jeu fabriqué (graine fixe) : pour chacun des six types convertibles (1077, 1087, 1097, 1107,
1117, 1127), 50 trames aux valeurs tirées au hasard (1 à 12 satellites, 1 à 4 signaux, au plus 64
cellules), plus 12 trames aux bornes de chaque champ (minimum, maximum, valeur « invalide », et
les valeurs voisines) : **372 trames convertibles**.

| N° | Critère | Seuil |
|---|---|---|
| C1 | Chaque trame convertible est reçue par le rover filtré, une fois, dans l'ordre, type = type − 3, CRC-24Q juste, longueur du message = longueur de ses champs arrondie à l'octet, bits de bourrage à zéro | 372 sur 372 |
| C2 | En-tête (station, époque, drapeaux, bits réservés), masques des satellites, des signaux et des cellules ; DF397, DF398, DF420 | recopiés bit pour bit, 372 sur 372 |
| C3 | Pseudo-distance fine : valeur MSM4 = MSM7 ÷ 32 arrondie au plus proche (moitié vers le haut), bornée à ± 16 383 ; « invalide » (−2¹⁹) donne « invalide » (−2¹⁴) ; une valeur valide ne donne jamais « invalide » | toutes les cellules ; écart nul avec la règle |
| C4 | Phase fine : MSM7 ÷ 4, même arrondi, bornée à ± 2 097 151 ; −2²³ donne −2²¹ ; une valeur valide ne donne jamais « invalide » | toutes les cellules |
| C5 | C/N0 : MSM7 ÷ 16, même arrondi, borné de 1 à 63 pour une valeur non nulle ; 0 donne 0 | toutes les cellules |
| C6 | Verrouillage : DF407 → durée minimale (table de la norme) → plus grand indicateur DF402 dont la durée minimale ne la dépasse pas | toutes les cellules |
| C7 | Erreur physique d'une mesure non saturée : pseudo-distance ≤ 2⁻²⁵ ms, phase ≤ 2⁻³⁰ ms, C/N0 ≤ 0,5 dBHz | toutes les cellules |
| C8 | Types de `pass` (1005, 1033, 1230 fabriqués) : reçus tels quels | octets identiques |
| C9 | Jamais reçus par le rover filtré : MSM4, MSM5 et MSM6 de la base (1074, 1075, 1076), un type absent des deux listes (1019), 1137 (NavIC, non convertible), MSM7 au CRC faux, MSM7 raccourci d'un octet, MSM7 à 11 satellites × 6 signaux, octets hors trame | 0 octet de chacun dans le flux reçu |
| C10 | Rover du même instant sur la base nommée, sans filtre | flux identique à celui de la source (tout, MSM7 compris) |
| C11 | Le caster reste en service après les trames fautives | sourcetable servie ; arrêt : code 0 |

Défauts provoqués (rouge) :

- R-RTC-1 : la pseudo-distance fine est tronquée (÷ 32 sans arrondi) → C3 échoue.
- R-RTC-2 : le C/N0 n'est plus borné à 63 (retour à 0 par débordement) → C5 échoue.
- R-RTC-3 : le CRC d'une trame à convertir n'est plus contrôlé → C9 échoue.
- R-RTC-4 : le type de sortie n'est plus diminué de 3 → C1 échoue.

## 6. Quotas (liste de blocage, au-delà de 0 et −1)

Contrat : `docs/contrats/auth.md` § 4. Les clients partent d'adresses de 127.0.0.0/8 choisies
par l'essai ; « servie » : la connexion reçoit la sourcetable ; « refusée » : fermée sans un
octet.

| N° | Critère | Seuil |
|---|---|---|
| Q1 | Quota N pour N = 1, 2, 3 et 5 (une adresse par valeur) : N connexions ouvertes ensemble sont servies, la N + 1ᵉ est refusée | exact, pour les quatre valeurs |
| Q2 | Place rendue : une des N fermée, une nouvelle est servie | en 2 s au plus |
| Q3 | Quota par adresse et non par préfixe : `127.0.1.0/24 2` donne 2 à 127.0.1.5 **et** 2 à 127.0.1.6 en même temps | exact |
| Q4 | Préfixe le plus long, dans les deux ordres de lignes : `127.0.2.0/24 1` et `127.0.2.5 3` → .5 a 3, .6 a 1 | exact, les deux ordres |
| Q5 | Même préfixe deux fois : la dernière ligne l'emporte (`1` puis `3` → 3) | exact |
| Q6 | Source et rover d'une même adresse comptés ensemble (quota 1 : le rover pendant la source est refusé) | exact |
| Q7 | Rafale : 40 connexions lancées ensemble d'une adresse au quota 5, tenues ouvertes | exactement 5 servies, 35 refusées |
| Q8 | Rechargement (SIGHUP) avec un quota plus bas (3 → 1) : les 3 connexions ouvertes restent servies (une source ouverte avant continue d'être relayée) ; une nouvelle est refusée. Puis plus haut (1 → 4) : une 4ᵉ est servie | exact |
| Q9 | Rechargement avec une liste mal écrite (`127.0.3.5 abc`) : l'ancienne liste reste en vigueur | le quota d'avant s'applique encore |
| Q10 | Démarrage avec une liste mal écrite | le caster refuse de démarrer (code 1) |
| Q11 | Derrière un mandataire de confiance, l'adresse comptée est celle de `X-Forwarded-For` (quota 2 pour l'adresse annoncée) | 2 servies, la 3ᵉ refusée |
| Q12 | Journal : `over quota (N + 1 connections, max N), dropping` pour chaque refus de Q1 | une ligne par refus, aux bons nombres |
| Q13 | Une adresse sans règle n'est pas limitée | 30 connexions ouvertes ensemble servies |

Défauts provoqués (rouge) :

- R-QTA-1 : la comparaison au quota admet une connexion de trop → Q1 échoue.
- R-QTA-2 : la place n'est pas rendue à la fermeture → Q2 échoue.
- R-QTA-3 : la première règle qui correspond l'emporte, au lieu du préfixe le plus long → Q4 échoue.

## 7. IPv6

Contrats : `docs/contrats/caster-yaml.md` § `listen`, `docs/contrats/auth.md` § 4,
`docs/extensions/relais-amont.md`, `docs/extensions/historique-gelf.md` § 2.2. Vraies prises IPv6
sur `::1` (les essais d'avant n'employaient l'IPv6 que par une ligne PROXY ou un en-tête).

| N° | Critère | Seuil |
|---|---|---|
| I1 | Écoute `::1` : sourcetable NTRIP 1 et NTRIP 2 | servies |
| I2 | Source et rover par `::1`, 300 trames fabriquées | flux identique |
| I3 | Écoute `::0` (toutes les adresses IPv6) : un client `::1` est servi | servi |
| I4 | Journal d'accès : l'adresse du client IPv6 y est écrite `::1` | au moins une ligne de la requête de I1 |
| I5 | Liste de blocage `::1 0` (seconde instance) : client `::1` refusé sans un octet ; client 127.0.0.1 de l'écoute IPv4 servi | exact |
| I6 | Quota `::1 2` (rechargé) : 2 connexions `::1` servies ensemble, la 3ᵉ refusée | exact |
| I7 | TLS sur une écoute `::1` : poignée de main, sourcetable | servie, certificat du fichier |
| I8 | `events_gelf: "[::1]:PORT"` : événements reçus sur une prise UDP IPv6 | au moins le `source.up` de I2, JSON valide |
| I9 | Relais vers un amont `::1` (faux caster de l'essai, IPv6) : flux relayé au rover local | flux identique (100 trames) |
| I10 | Événements : l'adresse `::1` n'est jamais en clair dans un datagramme | 0 occurrence de `"::1"` |

Défauts provoqués (rouge) :

- R-IP6-1 : une règle IPv6 de la liste de blocage n'est plus comparée aux clients IPv6 → I5 échoue.
- R-IP6-2 : l'écoute IPv6 n'est pas ouverte (erreur ignorée, le caster démarre sans elle) → I1 échoue.
  **Précision du 08/12/2026 (relecture indépendante, avant toute mesure en IPv6)** : il faut
  deux lignes pour ce défaut (l'ouverture de la prise IPv6 échoue **et** l'échec d'une écoute
  n'arrête plus le démarrage) ; avec la première seule, le caster refuse de démarrer (code 1) et
  les vérifications de I1 ne seraient jamais jouées. Exception à la règle « une ligne » du § 0,
  comme R-TLS-1b.

L'essai IPv6 ne peut pas être joué dans une session sans IPv6 : sa preuve verte et rouge vient
alors de la CI seule, et le compte rendu le dit.
