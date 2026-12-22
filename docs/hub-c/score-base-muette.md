# Score de qualité d'une base muette (hub C)

Défaut vu sur une vraie installation : deux bases affichées « muette » (plus aucune donnée reçue
depuis longtemps) gardaient un score de qualité de 83 et de 100. Une base muette ne doit pas
afficher un bon score.

## 1. État des lieux (avant le correctif)

### Où le score est calculé et stocké

- **Calcul** : `mh-qc` (`src/qc_main.c`, `src/qc.c`) analyse le flux de chaque base suivie par
  fenêtres de 10 secondes et calcule un score sur 100 (barème : disponibilité, latence, messages,
  satellites, bandes, position).
- **Stockage** : `bases.health_score`, avec `bases.last_qc_at` (heure du calcul), par la requête
  `SQL_QC_BASE_HEALTH` (reprise du Rust, `src/sql_rust.h`) ; chaque fenêtre est aussi gardée dans
  `stream_qc.score`. `bases.last_seen_at` est la dernière donnée : tenue par `mh-poller` tant que
  la source est sur le caster (toutes les 5 s), et par `mh-qc` quand une trame arrive.
- **Cause du défaut** : quand une base se tait, `mh-qc` coupe la connexion après quelques fenêtres
  vides puis ne peut plus se reconnecter ; plus rien n'écrit `health_score`, qui garde **le dernier
  chiffre** (83, 100) indéfiniment. Aucune route ne regardait son âge.

### Où le score est rendu (API)

| Route | Champ | Avant |
| --- | --- | --- |
| `GET /api/v1/monitoring` (Signal des bases) | `health_score` | dernier chiffre, quel que soit l'âge |
| `GET /api/v1/bases`, `GET /api/v1/bases/{mp}` | `health_score` | dernier chiffre |
| `GET /api/v1/rovers/map` (carte, points de base) | `score` | dernier chiffre |
| `GET /api/v1/agent/brief` (agents IA) | `health_score` | dernier chiffre (avec `last_seen_age_s`) |
| `GET /api/v1/overview` | `qc_score_avg` | moyenne des scores calculés depuis 5 min, y compris une base reliée mais muette (fenêtres vides) |
| `GET /api/v1/stats/bases/{mp}` | `qc_avg` | moyenne de `stream_qc` sur 30 jours (historique) |
| `GET /metrics` | `rtkc_hub_base_health_score` | scores calculés depuis 5 min |
| `GET /api/v1/benches/{nom}` | `members[].health_score` | dernier chiffre |

### Où le score est affiché (Vigie)

- **Signal des bases** (`vigie/signal.js`) : colonne « Score » ; le verdict y dit déjà « muette »
  quand la dernière minute analysée a 5 minutes ou plus. **C'est là que « muette » et « 83 »
  étaient côte à côte.**
- **Fiche d'une base** (`vigie/base.js`) : en tête « Muette depuis … » (d'après le caster,
  `/api/v1/bases-live`), et la tuile « Qualité du flux, score moyen 30 jours ».
- **Modération des bases** (`vigie/bases-moderation.js`) : colonne « Score santé » du détail.
- **Carte des rovers** (`vigie/rovers-carte.js`) : infobulle des bases « · score N ».
- **Accueil** (`vigie/accueil.js`) : tuile « Contrôle qualité, score moyen, 5 dernières minutes »
  (`qc_score_avg`).
- Les pages **Bases**, **Statistiques** et la carte de l'Accueil n'affichent pas de score. La page
  **Banc** affiche un autre score (comparaison des récepteurs d'un banc), non touché.

### Définition de « muette » déjà utilisée (non changée)

Le hub a deux façons de dire « muette », toutes deux gardées telles quelles :

1. **Signal des bases** : la dernière minute analysée a **5 minutes ou plus**
   (`frais()` de `vigie/signal.js`) — c'est le même seuil que la moyenne du réseau
   (`qc_score_avg`, 5 dernières minutes) et que `/metrics`.
2. **Bases, Accueil, fiche** : la base n'est pas dans les sources vivantes du caster
   (`/api/v1/bases-live`), muette depuis `now() − last_seen_at`.

## 2. Règle (`src/score_base.c`)

Seuil : `MH_SCORE_MUETTE_S` = 300 s (5 minutes, celui de Signal des bases et de la moyenne).

| État (`score_etat`) | Quand | Score rendu |
| --- | --- | --- |
| `muette` | un score existe, et aucune donnée depuis 300 s ou plus (`last_seen_at`), ou jamais | `null` |
| `ancien` | la base diffuse, mais le score n'a pas été recalculé depuis 300 s ou plus (contrôle qualité arrêté) | `null` |
| `actuel` | score présent, donnée et score de moins de 300 s | le nombre |
| `sans_score` | aucun score | `null` (comme avant) |

Pour `muette` et `ancien`, le dernier score connu reste lisible à part : `dernier_score` et
`dernier_score_at` (heure de son calcul). Pour `muette` : `silence_s` (secondes depuis la dernière
donnée, `null` si aucune donnée n'a jamais été reçue) et `derniere_donnee` (même valeur que
`last_seen_at`). Les âges sont calculés avec l'horloge de PostgreSQL, en une requête
(`MH_SCORE_RELEVE_SQL`), à chaque lecture : rien n'est écrit, la base revenue redevient `actuel`
dès que `mh-qc` réécrit son score.

Les champs existants sont tous gardés, de même nom et de même type (`health_score` / `score` :
nombre ou `null`, `null` était déjà possible) ; seuls s'ajoutent `score_etat` et, au besoin, les
champs ci-dessus.

Routes annotées : `/api/v1/monitoring`, `/api/v1/bases`, `/api/v1/bases/{mp}`,
`/api/v1/rovers/map`, `/api/v1/agent/brief`. Le mode démonstration (bases fictives, `src/demo.c`)
suit la même règle : sa base muette (DEMO08) rend `health_score` / `score` null avec les mêmes
champs, et la moyenne fictive de l'Accueil ne la compte plus. Moyenne `qc_score_avg` de `/api/v1/overview` : une
base sans donnée depuis 5 minutes n'y compte plus (même si `mh-qc` écrit encore des fenêtres
vides pour elle). Il n'y a pas de compte de « bonnes bases » dans le hub : rien d'autre à exclure.

## 3. Vigie

`VB.scoreSansObjet` (`vigie/bases-commun.js`) : une base muette, selon le hub (`score_etat`) **ou**
selon la page elle-même (verdict « muette » de Signal des bases, « Muette » du caster sur la fiche),
n'a jamais de nombre comme score. Elle affiche « sans objet », puis « muette depuis 3 h 12 min ·
dernière donnée le 22/12 10:00 », puis, seulement s'il est daté, « dernier score connu 83, au
22/12 10:00 ». En anglais : « not applicable », « silent for … · last data on … », « last known
score 83, on … ». Carte : « muette, score sans objet ».

## 4. Écart avec le hub Rust

Déclaré dans `c/rtkc-hub/banc/ecarts_c.json` (rubrique `scores`), appliqué par le banc
(`ecart_c_scores` de `banc/banc.py`) : sur les routes ci-dessus, les clés ajoutées sont retirées
et le score mis de côté reprend sa place avant la comparaison, dans le corps comme dans le texte
comparé octet pour octet ; tout autre écart reste vu. La moyenne `qc_score_avg` est citée dans la
même déclaration.

## 5. Non touché (à décider)

- `GET /metrics` (`rtkc_hub_base_health_score`) : déjà limité aux scores de moins de 5 minutes,
  mais une base reliée et muette y garde le score de ses fenêtres vides (bas).
- `GET /api/v1/benches/{nom}` (`members[].health_score`) : la page Banc n'affiche pas ce champ.
- `GET /api/v1/stats/bases/{mp}` (`qc_avg`, moyenne sur 30 jours) : historique, non annoté ; la
  fiche d'une base muette ne l'affiche plus en tête.

## 6. Essais

- `make check-score-base valgrind-score-base` : règle juste avant (299 s) et juste après le seuil
  (300 s, 301 s), base jamais vue, base revenue, score ancien, âge négatif, annotation des quatre
  formes de réponse (`tests/test_score_base.c`).
- `make essai-score-base` : hub C (assainisseurs) sur une base jetable ; une base qui diffuse, se
  tait (3 h 12 min) puis revient, sur les cinq routes ; moyenne du réseau ; puis Vigie dans Chromium
  en français et en anglais (`scripts/test-hub-vigie-score-muette.cjs`).
- `make demo-unitaire` : base muette du mode démonstration et moyenne sans elle
  (`tests/test_demo.c`).
- `python3 -I banc/essai_ecarts_c.py` (dans `make banc-controle`) : la déclaration du banc.
