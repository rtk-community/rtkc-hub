# Vigie : carte de densité des Statistiques plus rapide

Suite de [rendu-partiel.md](rendu-partiel.md) (§ 4, « Statistiques sur une base remplie ») : la page
Statistiques sort en 0,9 s, mais la carte de densité (`GET /api/v1/rovers/stats?part=heatmap`) prend
encore 6 à 7 s sur une base de 30 jours (60 000 sessions, 1,5 million de positions GGA).

Ce document est **le protocole, écrit et commité seul avant la mesure** (§ 4 ter d'AGENTS.md, en
version simple : on mesure un temps de réponse, pas des données GNSS). Les résultats sont ajoutés
plus bas, dans un second commit, sans toucher au protocole.

## 1. Où part le temps, ce qui change

La carte compte, par case de 0,1°, les sessions distinctes qui y ont au moins un point GGA. Même
récrite (calcul flottant sûr, `rovers_carte_sql.h`), la requête relit **chaque point** des sessions de
la fenêtre, calcule sa case, puis élimine les doublons (session, case) par un tri : sur 1,5 million de
points, c'est presque tout le temps ; la mise en JSON (quelques milliers de cases) et le C ne coûtent
rien à côté. Un index ne suffit pas : essayé, un index sur `(session_id, round(lat::numeric, 1),
round(lon::numeric, 1))` est plus lent (PostgreSQL relit la table pour chaque point).

Changement : une table **`gga_cases`** (migration 0181), une ligne par (session, case) qui a au moins
un point, avec le nombre de points. La case est calculée **par la base**, à l'écriture du point, avec
l'expression même du hub Rust (`round(lat::numeric, 1)`, `round(lon::numeric, 1)`) ; des déclencheurs
sur `gga_points` la tiennent à jour quel que soit le programme qui écrit (ajout, purge horaire,
effacement d'un appareil, modification, vidage), et la migration la remplit avec les points déjà là.
La carte compte alors ces lignes (des dizaines de milliers) au lieu des points (des millions) : même
résultat, au bit près. La carte limitée à `hours` (accueil) garde l'ancien calcul (il lui faut l'heure
de chaque point).

RGPD : `gga_cases` ne garde rien de plus précis ni plus longtemps que `gga_points` : une case de 0,1°
(comme les positions arrondies des sessions closes) et un nombre de points ; la ligne part dans la
même transaction que le dernier point de sa session dans sa case (purge horaire à la durée des
traces des rovers, réglage « Traces des rovers » de Vigie ou `ROVER_TRACK_HOURS`, aucune trace par
défaut ; coupure du réglage ; effacement d'un appareil).

## 2. Base de mesure

Générée par un script commité : `tools/base_densite.sql` (lancé par `tools/base_densite.py`), base
PostgreSQL jetable (`tools/base_jetable.sh`, la version la plus récente installée : 19, celle de
`docker-compose.yml`), 127.0.0.1 seulement :

- 20 bases fictives en France, 60 000 sessions de rovers sur 30 jours (une sur sept par un point de
  montage virtuel), 25 positions par session toutes les 10 s : **1,5 million de positions** ;
- la moitié des sessions immobile, l'autre roulant (jusqu'à environ 30 m par pas), départ à au plus
  ±1° de sa base ; graine fixe (même base à chaque fois) ; points écrits dans l'ordre du temps.

Ce n'est **pas** la base remplie à la main de rendu-partiel.md (son contenu n'a pas été gardé) : les
temps « avant » ne seront pas les 6 à 7 s de ce diagnostic. **À dire honnêtement** : avant ce gel, un
essai exploratoire sur une base de même forme a donné environ 1,4 s pour la requête de la carte
d'avant et 0,1 s pour la requête sur `gga_cases` (temps de PostgreSQL seul, hors hub) ; les seuils
ci-dessous sont donc posés en connaissant ces ordres de grandeur. La cible de 500 ms a été donnée
avant tout essai.

## 3. Ce qu'on mesure

```
git worktree add /chemin/avant 69f893c1a        # commit d'avant (branche travail/rendu-partiel)
make -C /chemin/avant/c/rtkc-hub build/mh-backoffice
make banc-densite AVANT=/chemin/avant           # c/rtkc-hub ; résultats dans build/banc-densite
```

`tools/banc_densite.py`, une seule fois :

1. base générée et migrée par le hub **avant** (sans la migration 0181) ;
2. hub **avant** (`mh-backoffice` optimisé du commit 69f893c1a), compte administrateur, puis hub
   **après** (`mh-backoffice` optimisé de cette branche ; à son démarrage, la migration 0181 remplit
   `gga_cases`) ;
3. pour chacun, chaque requête une fois à vide, puis **5 fois mesurée** (médiane, plus court, plus
   long), du client HTTP en 127.0.0.1 :
   - `carte30` : `GET /api/v1/rovers/stats?days=30&part=heatmap` ;
   - `entiere30` : `GET /api/v1/rovers/stats?days=30` (réponse entière, celle du Rust) ;
   - `resume30` : `GET /api/v1/rovers/stats?days=30&part=summary` ;
   - `carte7` : `GET /api/v1/rovers/stats?days=7&part=heatmap` ;
4. **démarrage** du hub (du lancement à la première réponse ; pour « après », migration 0181 comprise) ;
5. **ajout unitaire** d'un point (comme le hub : une requête `INSERT` par point) : 10 000 ajouts moins
   10 000 requêtes vides, par point, médiane de 3 passages (points ajoutés retirés ensuite) ;
6. **purge** des points de plus de 25 jours (environ 250 000 points, 5 jours), annulée (`ROLLBACK`) ;
7. réponses `carte30`, `entiere30`, `resume30` comparées **octet pour octet** entre avant et après
   (fenêtre de 30 jours : la plus vieille session a 29 j 23 h, aucune n'en sort pendant le banc ;
   `carte7` n'est pas comparée, des sessions passent la limite des 7 jours pendant le banc).

L'outil a été essayé avant le gel sur une petite base (1 000 sessions) pour vérifier qu'il tourne ;
ces chiffres ne sont pas des résultats.

## 4. Seuils, gelés avant la mesure

| Critère | Seuil |
| --- | --- |
| `carte30` après, médiane | **≤ 500 ms**, et au plus le quart de l'avant |
| `carte30`, `entiere30`, `resume30` | réponses **identiques octet pour octet** avant / après |
| `entiere30` après, médiane | au plus la moitié de l'avant |
| `resume30` après, médiane | pas plus lent que l'avant de plus de 20 % + 20 ms |
| `carte7` après, médiane | pas plus lente que l'avant de plus de 20 % + 20 ms |
| Démarrage après (migration 0181 sur 1,5 million de points) | ≤ 60 s |
| Ajout unitaire : surcoût (après − avant) | ≤ 0,5 ms par point |
| Purge de 5 jours (annulée), après | ≤ 10 s |

Et sans perte de fonction : `make essai-densite` (ancien calcul sur les points contre `gga_cases`, et
requête du Rust contre celle du hub C, au bit près, après migration d'une base remplie, purges,
effacements, modifications, écritures concurrentes, vidage), `make essai-rovers-carte`,
`make rovers-carte-check` et `make rovers-carte-valgrind` finissent sans échec.

Un critère dépassé est dit tel quel dans les résultats, avec la raison ; on ne change pas un seuil
après coup.

## 5. Ce qui n'est pas mesuré

- la vraie base d'un hub en service, d'autres répartitions des positions (des sessions qui
  traversent beaucoup de cases rendraient `gga_cases` plus grosse) ;
- un autre PostgreSQL que la version 19 ;
- la page dans un navigateur (seulement la requête de la carte, que la page attend) ;
- les temps sont bruités : machine partagée avec d'autres agents.

## 6. Résultats (mesurés le 21/12/2026, après le gel, une seule fois)

`make banc-densite`, base générée de 1 500 000 positions (62 499 lignes dans `gga_cases`), PostgreSQL
19, machine partagée (charge 1,3 à 1,6 pendant le banc). Avant : commit 69f893c1a ; après : commit
cefffffdd (même code que celui de ce document).

| Mesure | Avant | Après |
| --- | --- | --- |
| `carte30` : `…?days=30&part=heatmap` (médiane ; min–max, ms) | 758,2 ; 687,3–877,2 | **86,9** ; 83,3–110,9 |
| `entiere30` : `…?days=30` (ms) | 1 161,3 ; 993,5–1 222,7 | 385,5 ; 351,6–398,7 |
| `resume30` : `…?days=30&part=summary` (ms) | 265,5 ; 223,8–346,5 | 273,8 ; 217,2–296,5 |
| `carte7` : `…?days=7&part=heatmap` (ms) | 232,9 ; 228,1–292,4 | 56,7 ; 39,9–69,0 |
| Démarrage du hub (s) | 0,123 | 2,835 (migration 0181 comprise) |
| Ajout unitaire d'un point (ms ; 3 passages) | 0,030 (0,045 ; 0,030 ; 0,030) | 0,069 (0,069 ; 0,055 ; 0,096) |
| Purge de 5 jours de points, annulée (s) | 0,253 | 0,765 |

Réponses `carte30` (154 455 octets), `entiere30` (158 335 octets) et `resume30` (3 924 octets) :
**identiques octet pour octet** avant / après.

### Seuils

| Critère | Seuil | Mesuré | |
| --- | --- | --- | --- |
| `carte30` après | ≤ 500 ms et ≤ 189,6 ms (quart d'avant) | 86,9 ms | **tenu** |
| Réponses identiques | octet pour octet | 3 sur 3 | **tenu** |
| `entiere30` après | ≤ 580,7 ms (moitié d'avant) | 385,5 ms | **tenu** |
| `resume30` après | ≤ 338,6 ms | 273,8 ms | **tenu** |
| `carte7` après | ≤ 299,5 ms | 56,7 ms | **tenu** |
| Démarrage après | ≤ 60 s | 2,8 s | **tenu** |
| Surcoût d'un ajout | ≤ 0,5 ms | 0,040 ms | **tenu** |
| Purge de 5 jours, après | ≤ 10 s | 0,77 s | **tenu** |

Essais, sur le même code : `make essai-densite` (117 vérifications, 0 échec), `make
essai-rovers-carte` (41 vérifications, 0 échec), `make rovers-carte-check` (49 vérifications) et `make
rovers-carte-valgrind` (0 erreur).

### Lecture

- La carte de densité à 30 jours passe de 0,76 s à 0,09 s (8,7 fois plus vite) ; la réponse entière
  (celle du Rust) de 1,16 s à 0,39 s. Le résumé ne change pas (il ne lit pas la carte).
- Sur cette base générée, l'« avant » est de 0,76 s, **pas les 6 à 7 s** mesurées dans rendu-partiel.md
  sur une base remplie à la main dont le contenu n'a pas été gardé : on ne sait pas dire, sans elle, à
  quel temps la carte tombe sur cette base-là. Le coût restant ne dépend plus du nombre de points mais
  du nombre de (session, case) : 62 499 ici (une à deux cases par session).
- Prix payé à l'écriture : environ 0,04 ms de plus par point ajouté (le hub écrit environ 35 points
  par seconde à 3 millions par jour), une purge environ 3 fois plus longue (0,77 s pour 5 jours de
  points ; la purge horaire n'en retire qu'une heure) et une migration de 2,7 s pour 1,5 million de
  points (écritures de `gga_points` arrêtées pendant ce temps).

## 7. Ce qui n'est pas vérifié

- la vraie base d'un hub en service, ni la base de 6 à 7 s de rendu-partiel.md ;
- `make verif-hub-complet` et le banc contre les références figées du Rust n'ont pas été relancés : la
  table `gga_cases`, absente de ces références, y est déclarée écart voulu (`banc/ecarts_c.json`,
  vérifié par `banc/essai_ecarts_c.py`) ;
- un hub Rust écrivant dans la même base : les déclencheurs ne dépendent pas du programme, mais ce
  n'est essayé qu'avec des requêtes SQL directes (essai-densite) et le hub C ;
- les temps sont bruités (machine partagée) ; une seule épreuve, comme le veut le protocole.
