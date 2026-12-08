# Hub en C — 3. Estimation, preuve de faisabilité, ordre de conversion

Suite de [inventaire.md](inventaire.md) et [architecture.md](architecture.md).

## En bref

| | Jours de travail d'agent |
|---|---:|
| **Hub essentiel en C** (étapes 0 à 4 : bases, flux, caster, comptes, alertes, API des stations) | **≈ 67** (fourchette 19 à 80) |
| Fonctions utiles hors moteur GNSS (étape 5) | ≈ 54 |
| Moteur GNSS : PPP, RTK, levé, PPK, SSR (étape 6) | ≈ 105 |
| Accessoires : IA, simulateurs, serveur MCP (étape 7) | ≈ 17 |
| **Tout le hub** | **≈ 243** |

Un **jour de travail d'agent** est une journée de séance d'un agent comme celui qui écrit ceci :
écrire le code C, le compiler, le comparer à l'oracle Rust jusqu'à zéro écart, le fuzzer, ouvrir
la PR et corriger après relecture. Le temps de relecture du propriétaire et d’un agent (terminal),
les décisions et les essais sur le vrai matériel **ne sont pas comptés**. Avec un agent à la fois
et les relectures, le hub essentiel demande **3 à 4 mois de calendrier** ; deux agents en
parallèle une fois le socle écrit, environ 2 mois.

Le coordinateur avait annoncé « des mois » pour tout convertir : **c'est confirmé**, et même plus
(≈ 1 an d'agent pour tout). Mais le hub **essentiel** n'en demande qu'un peu plus d'un quart,
parce qu'il n'a pas besoin du moteur GNSS.

## 1. La preuve de faisabilité : `mh_auth`

### Module choisi et pourquoi

**Les mots de passe et les jetons de connexion** (`crates/hub/src/auth.rs`, plus
`api::station::parse_token` et `api::password::token_hash`) :

- il est **indispensable** (classe I, étape 1) : sans lui, personne ne se connecte ;
- il est **autonome** : fonctions pures, testables sans base de données ni réseau ;
- il est **représentatif des risques du C** : il lit des données hostiles venues du réseau
  (en-tête `Authorization`, cookie, `?token=`), il emploie les deux bibliothèques
  cryptographiques du futur hub (OpenSSL, libargon2), du JSON (jansson) et du base64 ;
- son comportement réel ne tient pas dans `auth.rs` (≈ 160 lignes de logique) : il est surtout
  dans les **bibliothèques Rust** qu'il appelle (jsonwebtoken, serde_json, password-hash, argon2,
  base64ct). C'est exactement la difficulté d'une conversion : reproduire ce qui ne se voit pas.

Fonctions converties : `hash_password`, `verify_password`, `random_token`, `Role`,
`issue_token`, `issue_session_token`, `check_token`, `is_private_ip`, `station::parse_token`,
`password::token_hash`. Non converti : la partie qui dépend du serveur HTTP et de la base
(`AuthUser::from_request_parts`, `session_current`, `tls_admin_guard`) — elle viendra avec le
socle (étape 0) et sera comparée au niveau 2 (requêtes HTTP).

### Ce qui est livré (`c/rtkc-hub/`)

| Fichier | Contenu | Lignes |
|---|---|---:|
| `include/mh_auth.h` | interface C | 89 |
| `src/auth.c` | conversion | ≈ 940 |
| `src/b64.c`, `src/b64.h` | base64 stricte (deux alphabets) | 122 |
| `src/mh_common.h` | interdiction de `strcpy`, `sprintf`… | 11 |
| `tests/test_auth.c` | 93 vérifications (dont les essais Rust de `auth.rs` et `station.rs` réécrits) | ≈ 255 |
| `fuzz/fuzz_jwt.c`, `fuzz_phc.c`, `fuzz_misc.c` | trois cibles libFuzzer, avec propriétés (aller-retour) | ≈ 135 |
| `tools/mh_auth_cli.c` | programme C qui parle le protocole de l'oracle | ≈ 245 |
| `oracle/` | oracle Rust : appelle le **vrai** code de `crates/hub` | 127 |
| `tools/compare.py` | générateur de cas et comparaison | ≈ 550 |
| `Makefile` | `make`, `make check`, `make fuzz`, `make compare`, `make oracle` | 82 |

Commandes (Debian/Ubuntu : `libargon2-dev libjansson-dev libssl-dev clang`) :

```
cd c/rtkc-hub
make check                        # essais sous AddressSanitizer + UndefinedBehaviorSanitizer
make fuzz FUZZ_SECONDS=180        # fuzzing libFuzzer, corpus dans fuzz/corpus/
make oracle                       # construit l'oracle Rust (cargo, espace de travail séparé)
make compare ORACLE=…/release/hub-auth-oracle
```

### Résultats (19 novembre 2026, sur la machine de l'agent)

- **Compilation** : aucun avertissement avec `-Wall -Wextra -Wpedantic -Wconversion
  -Wsign-conversion -Werror`.
- **Essais** : 93 vérifications, 0 échec, sous ASan + UBSan, fuites comprises.
- **Fuzzing** : 3 cibles × 180 s (dernière passe) : 4,1 millions d'exécutions pour les jetons,
  62 millions pour les chaînes PHC, 3,4 millions pour le reste ; 0 plantage, 0 fuite, 0
  comportement indéfini. Le corpus réduit (≈ 1 050 fichiers, 76 Ko) était gardé dans
  `fuzz/corpus/` et rejoué contre l'oracle (depuis le lot 7, il est produit par `make fuzz`, hors de
  Git ; seules les graines de `fuzz/seeds/` sont versionnées).
- **Comparaison avec l'oracle Rust** (`make compare`, graine 1) : **8 555 cas, 8 539
  identiques, 16 « C plus strict », 0 ÉCART**. Les 16 sont tous dans les familles permises
  (architecture.md, section 7), aucune n'étant une forme que le hub émet. 200 jetons émis par le
  Rust et 200 par le C sont **identiques octet par octet** et acceptés par l'autre version ; les
  chaînes argon2 réelles (19 Mio) de chacun sont vérifiées par l'autre ; les 552 entrées du corpus
  de fuzzing donnent la même réponse des deux côtés.

| Famille de cas | Cas | Identiques | C plus strict | Écarts |
|---|---:|---:|---:|---:|
| Jetons JWT (en-têtes, revendications, profondeur, JSON délicat, abîmés, mutations) | 3 268 | 3 252 | 16 | 0 |
| Jetons émis par l'un, lus par l'autre, et comparés octet par octet | 600 | 600 | 0 | 0 |
| Chaînes PHC argon2 (paramètres, sel, sortie, formes, mutations, réelles) | 1 091 | 1 091 | 0 | 0 |
| Corpus du fuzzing rejoué (jetons, PHC) | 552 | 552 | 0 | 0 |
| Adresses privées, jetons de station, empreintes, rôles, jetons aléatoires | 3 044 | 3 044 | 0 | 0 |
| **Total** | **8 555** | **8 539** | **16** | **0** |

- **Écart trouvé et corrigé** pendant la conversion : `"sub": -0` (accepté par le C, refusé par
  le Rust). Comportements cachés reproduits : voir architecture.md, section 6.

### Temps réellement passé (horloge de l'agent)

| Moment | Heure (UTC) |
|---|---|
| Début de la mission (lecture du dépôt, de `auth.rs` et des bibliothèques Rust) | 20:28 |
| Oracle Rust créé (sa compilation : 3 min 34 s, en parallèle) | 20:32 |
| Code C écrit, première comparaison : 1 écart (`-0`) | 20:42 |
| Écart corrigé : 0 ÉCART sur 4 510 cas | 20:44 |
| Essais unitaires, cibles de fuzzing écrites | 20:47 |
| Fuzzing terminé, comparaison complète avec le corpus : 0 ÉCART sur 8 555 cas | 21:03 |

Soit **≈ 15 minutes** pour convertir le module jusqu'à zéro écart, et **≈ 35 minutes** avec
essais, fuzzing et comparaison du corpus, pour ≈ 160 lignes de logique Rust, plus le
comportement de cinq bibliothèques Rust (jsonwebtoken, serde_json, password-hash, argon2,
base64ct) à lire et reproduire. C'est l'horloge d'un agent : elle ne compte ni la relecture
humaine ni les allers-retours d'une PR.

### Ce que la mesure change à l'estimation

Avant la preuve, l'estimation partait de rythmes « a priori » (lignes Rust hors essais converties
et prouvées par jour d'agent) : logique pure 300, routes HTTP + SQL 350, services réseau 250,
calcul GNSS 300, outils 500, et 30 jours de socle.

- **Logique pure : 300 → 600 lignes par jour.** Mesuré : ≈ 160 lignes en moins d'une heure,
  soit plus de 1 500 par jour. Je ne retiens que 600 : le module choisi est le cas favorable
  (fonctions pures, bibliothèques C de référence), et l'expérience du cœur réseau en C (PR #266 :
  huit séries de livraisons, et encore des écarts notables sur 7 des 11 journées réelles)
  montre que la convergence coûte plus que le premier jet.
- **Socle : 30 → 22 jours.** Les équivalents C de la cryptographie (libargon2, OpenSSL) se
  branchent directement et sont prouvés identiques ; le banc de comparaison (oracle, générateur,
  verdicts) existe déjà et servira de modèle.
- **Routes HTTP + SQL, services réseau, calcul GNSS : inchangés.** La mesure ne les couvre pas ;
  les baisser serait une impression, pas un chiffre. C'est le plus gros poste (≈ 22 600 lignes
  de routes) : **une deuxième preuve sur une route avec base de données** (par exemple la
  connexion et les sessions) le chiffrerait en 2 à 3 jours d'agent.

**Fourchette pour le hub essentiel** : 19 jours si tout allait au rythme mesuré (borne basse,
irréaliste), **67 jours retenus**, 80 jours a priori.

Contrôle de vraisemblance : le hub Rust lui-même (≈ 62 000 lignes ajoutées depuis le 20 octobre,
232 commits sur `crates/hub`) a été écrit en un mois par plusieurs agents. Le convertir avec
preuve ne peut pas coûter beaucoup moins que l'écrire.

## 2. Estimation par étape

Calcul : `c/rtkc-hub/tools/inventaire.py` (lignes hors essais ÷ rythme de leur type).

| Étape | Contenu | Livrable | Lignes Rust hors essais | Jours a priori | Jours retenus |
|---|---|---|---:|---:|---:|
| 0 | Socle C et banc d'équivalence | serveur HTTP/HTTPS + WebSocket, libpq et migrations compatibles sqlx, configuration, journal, banc jumeau (deux hubs, deux bases) | 1 642 | 30 | 22 |
| 1 | Comptes et sécurité | connexion, sessions, double authentification, mot de passe oublié, journal de sécurité | 2 946 | 9 | 7 |
| 2 | Bases, flux, caster | bases, sessions, carte, fichiers du caster, poller, NTRIP, décodage RTCM essentiel | 6 662 | 22 | 19 |
| 3 | Alertes | alertes, surveillance des bases, webhook, Telegram, courriel | 1 324 | 4 | 4 |
| 4 | API des stations | jetons `st1.`, contrats 1 à 15, appairage (contrat 20), HTTPS 8443, WireGuard | 4 894 | 15 | 14 |
| **0–4** | **Hub essentiel** | **le conteneur `backoffice` peut tourner en C** | | **80** | **67** |
| 5 | Utiles hors moteur | QC, rover de contrôle, relais transformateur, rovers (R2 à R12), mises à jour, firmwares, VBS, rapports, recherche… | 19 506 | 60 | 54 |
| 6 | Moteur GNSS | PPP, RTK, levé, PPK, SSR, Ginan (et les 36 000 lignes de `gnss-engine`) | 31 639 | 105 | 105 |
| 7 | Accessoires | IA, comptes IA, MCP, simulateurs, flotte | 6 995 | 17 | 17 |
| **0–7** | **Tout le hub** | | | **263** | **243** |

Pour l'étape 6, il y a mieux que convertir : **RTKLIB / MRTKLIB** (C, BSD-2), déjà étudiées
dans d'autres chantiers du projet, font PPP et RTK ; ou bien garder les services `ppp` et `ssr`
en Rust, puisqu'ils tournent dans leurs propres conteneurs.

## 3. Ordre de conversion

Chaque étape est **livrable seule** : elle remplace un morceau du Rust sans arrêter le reste.

1. **Étape 0 — socle et banc.** Rien ne change pour les utilisateurs ; on sait faire tourner
   les deux hubs côte à côte et comparer leurs réponses et leurs bases.
2. **Étape 1 — comptes.** Les routes de connexion passent en C ; le frontal envoie ces chemins
   au hub C, tout le reste au hub Rust (même base). Premier essai réel possible, sur un hub
   d'essai seulement.
3. **Étapes 2 et 3 — bases, flux, caster, alertes.** Le poller C remplace le poller Rust (on
   coupe celui du Rust par réglage : jamais deux pollers à la fois).
4. **Étape 4 — API des stations.** Avec le banc rejouant `tests/liaison_station.rs` (le vrai
   client de la Station) contre le hub C.
5. **Fin du hub essentiel** : le conteneur `backoffice` est en C ; `qc`, `ppp`, `ssr`… restent en
   Rust tant qu'on n'a pas décidé des étapes 5 à 7.

## 4. Risques

| Risque | Gravité | Ce qui le réduit |
|---|---|---|
| **Sécurité mémoire** : débordement, utilisation après libération, dans un serveur exposé à internet | élevée | règles d'écriture, arène par requête, ASan/UBSan sur tous les essais, fuzzing de chaque entrée réseau dès le premier jour, analyse statique ; le fuzzing du caster C a déjà trouvé des défauts réels (PR #210) |
| **Dérive entre les deux versions** : le hub change très vite (`api/station.rs` : 29 commits en un mois ; `api/core.rs` : 19) | **très élevée** | règle de la « double PR » et comparaison en CI ; surtout, **ne pas convertir un module qui bouge encore** |
| **Double entretien** : tant que les deux existent, chaque modification d'un module converti coûte environ 1,5 à 2 fois plus | élevée | convertir tard, par blocs entiers, et supprimer le Rust d'un bloc dès que le C le remplace |
| **Comportements cachés** des bibliothèques Rust (serde, jsonwebtoken…) | moyenne | l'oracle les trouve (6 dans le seul module d'essai) ; sans oracle, ils passeraient inaperçus |
| **Estimation des routes HTTP non mesurée** | moyenne | deuxième preuve sur une route avec base de données avant de s'engager |
| Écarts numériques du moteur GNSS | moyenne | étape 6 hors du hub essentiel ; RTKLIB ou garder le Rust |
| Licences | faible | toutes compatibles avec l'AGPL-3.0 du projet ; seule libxcrypt est LGPL (lien dynamique, déjà exigée par le caster) |

## 5. Recommandation

**Ne pas convertir tout le hub, et ne pas commencer maintenant.**

1. **Tout convertir** (≈ 243 jours d'agent, dont 105 pour un moteur GNSS que RTKLIB fournit déjà
   en C) ne se justifie pas.
2. **Le hub essentiel** (≈ 67 jours) est faisable, avec la méthode prouvée ici. Mais le hub
   change encore chaque jour : le convertir maintenant, c'est entretenir deux hubs qui divergent.
   À faire **quand un projet réel le demande**, et après la stabilisation du lot 4.
3. **Maintenant, la vraie porte de sortie, ce sont les contrats publics** : l'API des stations
   (`docs/contrat-api/`, OpenAPI), celle des rovers (`docs/contrat-api-rover/`), les migrations
   SQL (le schéma de la base) et les formats des fichiers du caster. Un projet qui refuse le Rust
   peut réécrire un hub compatible à partir d'eux ; les garder complets, à jour et vérifiés
   coûte peu et rend la conversion possible à tout moment.
4. Garder ce banc (`c/rtkc-hub/`) comme modèle, et si le propriétaire veut un chiffre plus
   sûr, faire **une deuxième preuve** sur une route avec base de données (2 à 3 jours d'agent).

## 6. Décisions pour le propriétaire

1. **Suite** : arrêter ici (phase 1 rangée, contrats publics entretenus) — *recommandé* — ou
   lancer la phase 2 (socle C et banc jumeau, ≈ 22 jours d'agent) ?
2. **Deuxième preuve** sur une route avec base de données (connexion et sessions), pour chiffrer
   les routes HTTP : oui ou non ?
3. **Périmètre** si on convertit un jour : hub essentiel seul (*recommandé*), ou aussi les
   fonctions utiles ; pour le moteur GNSS : RTKLIB/MRTKLIB, ou garder les services Rust.
4. **Règle « C plus strict »** : accepter que le C refuse quelques formes que le Rust accepte
   mais que le hub n'émet jamais (liste dans architecture.md, section 7) ?
5. **Fusion de cette PR** : elle n'ajoute que de la documentation et un dossier `c/` hors de la
   CI (rien n'est compilé par les Actions, aucun code Rust modifié).

## 7. Mesure réelle : étape 0 et début de l'étape 1 (20 novembre 2026)

| | Estimé (ci-dessus) | Mesuré (horloge de l'agent) |
|---|---:|---:|
| Étape 0 : serveur, PostgreSQL, migrations, routeur, garde, banc, sûreté | 22 jours | ≈ 40 min |
| Étape 1 : 15 routes de comptes prouvées équivalentes (sur ≈ 20) | 7 jours | ≈ 30 min |

À lire avec prudence : le socle n'est pas fini (WebSocket, AC du hub `tls.rs`, premier démarrage,
tâches de fond, `reports.rs`), le banc ne couvre encore que la branche « caster absent », et les
routes de comptes sont parmi les plus simples (peu de SQL, pas de calcul). Ce qui a coûté : les
comportements cachés d'axum, hyper et serde (allow sur les 405, corps JSON en liste, colonnes des
messages d'erreur), trouvés **tous** par le banc et non par la relecture. La recommandation de
garder l'estimation de 67 jours pour le hub essentiel tient tant que les étapes 2 à 4 (poller,
NTRIP, API des stations) n'ont pas été mesurées.
