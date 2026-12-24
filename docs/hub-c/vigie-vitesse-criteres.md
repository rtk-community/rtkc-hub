# Vigie : vitesse du changement de page — protocole

Plainte de l'exploitant : le passage d'une page de Vigie à une autre est lent, surtout sur un
Raspberry Pi 4.

Ce document est **le protocole, écrit et commité seul avant la première mesure** (§ 4 ter
d'AGENTS.md, en version simple : on mesure la vitesse de l'interface, pas des données GNSS). Les
seuils ci-dessous sont gelés par ce commit. Les résultats viennent plus bas, dans des commits
suivants, sans toucher au protocole. Une page qui manque un seuil est dite telle quelle, avec la
raison ; un seuil ne change pas après coup.

## 1. Ce qu'on mesure

Hub C **optimisé** (`build/mh-backoffice`), seul (sans relève ni caster : les routes qui lisent le
caster répondent leur erreur habituelle), base PostgreSQL jetable (`tools/base_jetable.sh`, la
version la plus récente installée), **127.0.0.1 seulement**, mode démonstration éteint, compte
administrateur. Chromium headless (Playwright), 1440 × 900, langue française, **sans interception
des requêtes** (Playwright couperait le cache HTTP du navigateur) ; toute adresse autre que
127.0.0.1 est rendue introuvable par le navigateur lui-même.

**Processeur ralenti 4 ×** (émulation `Emulation.setCPUThrottlingRate` de Chromium, posée sur
l'onglet avant la première page et vérifiée à chaque page par une boucle de calibrage lancée après
la mesure) pour approcher un Raspberry Pi 4. Le serveur, lui, n'est pas ralenti (limite dite au § 5).

### 1.1 Pages

Les 21 pages des onglets de Vigie, visitées dans cet ordre, **chacune atteinte par un clic** sur son
lien dans l'en-tête de la page précédente (onglet ou sous-onglet ; un sous-onglet sans lien
cliquable est ouvert par `location.assign`, et c'est noté) :

| # | Page | Fichier | Atteinte depuis |
| ---: | --- | --- | --- |
| 1 | Accueil | `accueil.html` | Système › DNS dynamique (onglet « Accueil ») |
| 2 | Bases | `bases.html` | Accueil (onglet) |
| 3 | Rovers | `rovers.html` | Bases (onglet) |
| 4 | Alertes | `alertes.html` | Rovers (onglet) |
| 5 | Statistiques | `statistiques.html` | Alertes (onglet) |
| 6 | Réseau › Caster | `caster.html` | Statistiques (onglet « Réseau ») |
| 7 | Réseau › Flux de corrections | `flux.html` | sous-onglet |
| 8 | Réseau › Sessions | `sessions.html` | sous-onglet |
| 9 | Réseau › Transformations | `transformations.html` | sous-onglet |
| 10 | Réseau › VBS | `vbs.html` | sous-onglet |
| 11 | Réseau › Calculs GNSS | `ssr.html` | sous-onglet |
| 12 | Système › Serveur | `serveur.html` | Calculs GNSS (onglet « Système ») |
| 13 | Système › Secours | `secours.html` | sous-onglet |
| 14 | Système › Mises à jour | `mises-a-jour.html` | sous-onglet |
| 15 | Système › Casters publics | `casters-publics.html` | sous-onglet |
| 16 | Système › Ressources | `ressources.html` | sous-onglet |
| 17 | Système › Déplacement SSD | `disques.html` | sous-onglet |
| 18 | Système › Textes légaux | `textes-legaux.html` | sous-onglet |
| 19 | Système › Comptes et droits | `comptes.html` | sous-onglet |
| 20 | Système › Données | `systeme-donnees.html` | sous-onglet |
| 21 | Système › DNS dynamique | `dns-repartition.html` | sous-onglet |

Un **tour** = les 21 clics, dans cet ordre (le tour commence sur DNS dynamique, ouverte et complète).
D'abord **un tour de chauffe**, non compté (cache du navigateur rempli comme chez un exploitant qui
navigue déjà), puis **5 tours mesurés**, à la suite, dans le même onglet et la même session. Les
fichiers de Vigie gardent leur règle de cache réelle (revalidation au bout de 5 minutes) : les
revalidations qui tombent pendant les tours font partie de la mesure.

### 1.2 Grandeurs, pour chaque clic

1. **Temps jusqu'à la page complète** (grandeur principale) : du clic (heure de l'horloge murale
   juste avant le clic, dans la page de départ) jusqu'au dernier de ces instants : le dernier rendu
   de la coquille (`vigie:rendu`) et la fin de la dernière réponse HTTP, pris dans la fenêtre qui se
   ferme après **1 s de calme** (aucune requête en cours, aucun rendu ; WebSocket exclu), au plus
   30 s après le clic. La page doit alors avoir un contenu (`main` non vide).
2. **Premier rendu avec données** : du clic au premier `vigie:rendu` dont le `main` n'est pas vide
   (donné pour information, sans seuil).
3. **Requêtes au serveur** : nombre de requêtes HTTP parties vers le hub pendant la fenêtre (page,
   scripts, styles, polices, API, fichiers ; réponses 304 comprises ; fichiers pris dans le cache du
   navigateur sans requête non comptés, mais comptés à part).
4. **Octets transférés** : somme des octets reçus du réseau (en-têtes compris, après compression)
   pendant la fenêtre.
5. **Requêtes en série** : longueur de la plus longue chaîne de requêtes dont chacune part après la
   fin de la réponse de la précédente (la page HTML comprise). C'est une borne haute de la profondeur
   d'attente : deux requêtes indépendantes mais lancées l'une après l'autre comptent aussi.
6. **Temps serveur de chaque route** : pour chaque requête, attente entre l'envoi de la requête et
   le début des en-têtes de la réponse (minutage réseau de Chromium, sur 127.0.0.1 : c'est le temps
   du hub). Regroupé par route (chemin et paramètres), sur toutes les requêtes des 5 tours.

Pour chaque page : **médiane et pire cas** sur les 5 tours. Pour chaque route : médiane et pire cas
sur toutes ses requêtes.

## 2. Jeu de données

Base jetable migrée par le hub, puis remplie par un script SQL commité (`tools/base_vigie_vitesse.sql`,
lancé par `tools/banc_vigie_vitesse.py`) ; tout est fictif, graine fixe (même base à chaque fois),
adresses IP de documentation (198.51.100.0/24), rien de réel :

- **50 bases actives** (origine locale, en France, avec position, ligne de sourcetable, récepteur,
  santé, vues il y a moins d'une minute), dont 3 muettes selon la surveillance ;
- **1 500 bases archivées** (même forme, vues pour la dernière fois il y a 30 à 400 jours) ;
- **200 rovers connectés** (sessions ouvertes, 4 par base), avec leur résumé de session et une
  heure de positions GGA (une toutes les 10 s) ;
- **30 jours d'historique** : 30 000 sessions de rovers terminées (25 positions GGA chacune), trafic
  à la minute de chaque base active (30 jours, durée de conservation par défaut), disponibilité par
  quart d'heure, messages RTCM par heure et par type, identifiants de rovers par jour ;
- **500 alertes fermées** sur 30 jours et **8 alertes ouvertes**.

## 3. Avant, après

- **Avant** : `main` au commit de départ de la branche (`acef5ee`), construit et mesuré tel quel.
- **Après** : la branche avec les corrections, **une seule passe**, mêmes conditions (même machine,
  même script, même jeu de données, même nombre de tours).

Résultats bruts (JSON) commités dans `docs/hub-c/vigie-vitesse/` ; tableau avant/après par page
(médiane et pire cas) au § 6 de ce document, ajouté après la mesure.

## 4. Seuils, gelés avant la mesure

Pour chaque page (médianes et pires cas sur les 5 tours) :

| # | Critère | Seuil (après) |
| ---: | --- | --- |
| S1 | Page complète, médiane, pages dont la médiane avant dépasse 1 000 ms | ≤ 70 % de l'avant |
| S2 | Page complète, médiane, autres pages | ≤ avant × 1,10 + 50 ms (pas de recul) |
| S3 | Page complète, somme des médianes des 21 pages | ≤ 75 % de la somme avant |
| S4 | Page complète, médiane, chaque page | ≤ 2 000 ms |
| S5 | Page complète, pire cas, chaque page | ≤ pire cas avant × 1,10 + 50 ms |
| S6 | Requêtes au serveur, médiane | ≤ avant |
| S7 | Octets transférés, médiane | ≤ avant × 1,05 |
| S8 | Requêtes en série, médiane | ≤ avant, et ≤ 4 |

Pour chaque route appelée par ces pages :

| # | Critère | Seuil (après) |
| ---: | --- | --- |
| S9 | Route dont la médiane avant dépasse 100 ms | médiane ≤ 100 ms, ou ≤ la moitié de l'avant |
| S10 | Autres routes | médiane ≤ avant × 1,10 + 5 ms, ou ≤ 20 ms |

Et sans perte de fonction : ce qu'affichent les pages ne change pas ; les essais Vigie existants
(`make essai-vigie-ui`, essais de la coquille) restent verts sans être modifiés (ajouts seulement) ;
les réponses de l'API sans paramètre nouveau restent celles du hub Rust (parité).

## 5. Ce qui n'est pas mesuré

- un vrai Raspberry Pi 4 : le navigateur est ralenti 4 ×, pas le serveur, qui tourne sur la machine
  de mesure (plus rapide qu'un Pi) ; un temps serveur gagné ici l'est au moins autant sur un Pi,
  mais sa valeur n'est pas celle d'un Pi ;
- un vrai réseau (tout est sur 127.0.0.1, sans latence) : une requête en série de moins compte plus
  sur un vrai réseau que dans ces chiffres ;
- la première ouverture à froid (cache vide), la page de connexion, la fiche d'une base et les pages
  hors des onglets ;
- un navigateur autre que Chromium, un téléphone ;
- le ressenti à l'œil.

## 6. Résultats

Mesure « avant » : `docs/hub-c/vigie-vitesse/avant.json` (version `ea0e805` : `acef5ee` plus les
outils du banc, même code du hub). Mesure « après » : `docs/hub-c/vigie-vitesse/apres.json`
(version `1b4d924`), une seule passe. Résumés : `avant.md`, `apres.md` ; comparaison complète (toutes
les routes) : `comparaison.md`, écrite par `tools/banc_vigie_vitesse.py --comparer`.

### 6.1 Pages (médianes et pires cas sur 5 tours, ralenti 4 ×)

| Page | Médiane avant (ms) | Médiane après (ms) | Pire avant (ms) | Pire après (ms) | Requêtes avant → après | Octets avant → après | En série avant → après | Seuils manqués |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Accueil | 764 | 988 | 841 | 1354 | 24 → 23 | 1965867 → 241276 | 5 → 6 | S2, S5, S8 |
| Bases | 819 | 1519 | 968 | 1879 | 15 → 14 | 1881555 → 223938 | 4 → 5 | S2, S5, S8 |
| Rovers | 336 | 716 | 364 | 1085 | 11 → 10 | 105956 → 18933 | 5 → 5 | S2, S5, S8 |
| Alertes | 380 | 743 | 450 | 1040 | 12 → 11 | 1965028 → 236320 | 4 → 4 | S2, S5 |
| Statistiques | 1109 | 1005 | 1380 | 1619 | 18 → 17 | 311678 → 49124 | 4 → 4 | S1, S5 |
| Réseau › Caster | 271 | 347 | 452 | 432 | 15 → 14 | 13341 → 7876 | 8 → 5 | S8 |
| Réseau › Flux | 173 | 311 | 331 | 421 | 10 → 10 | 5705 → 5705 | 5 → 6 | S2, S5, S8 |
| Réseau › Sessions | 254 | 418 | 385 | 766 | 11 → 10 | 129319 → 27859 | 3 → 3 | S2, S5 |
| Réseau › Transformations | 398 | 835 | 611 | 913 | 10 → 9 | 1825729 → 219054 | 3 → 5 | S2, S5, S8 |
| Réseau › VBS | 123 | 331 | 247 | 382 | 11 → 10 | 5255 → 4889 | 5 → 4 | S2, S5 |
| Réseau › Calculs GNSS | 391 | 874 | 547 | 1078 | 12 → 11 | 1827358 → 220682 | 5 → 6 | S2, S5, S8 |
| Système › Serveur | 169 | 350 | 380 | 652 | 17 → 14 | 18258 → 9545 | 5 → 3 | S2, S5 |
| Système › Secours | 111 | 501 | 173 | 560 | 9 → 8 | 5531 → 4375 | 3 → 4 | S2, S5, S8 |
| Système › Mises à jour | 164 | 245 | 306 | 520 | 13 → 12 | 11678 → 6594 | 5 → 5 | S2, S5, S8 |
| Système › Casters publics | 94 | 322 | 196 | 773 | 9 → 8 | 3735 → 3369 | 4 → 4 | S2, S5 |
| Système › Ressources | 176 | 427 | 195 | 508 | 9 → 8 | 10457 → 5373 | 4 → 3 | S2, S5 |
| Système › Déplacement SSD | 133 | 360 | 169 | 386 | 9 → 8 | 10456 → 5372 | 5 → 5 | S2, S5, S8 |
| Système › Textes légaux | 116 | 368 | 296 | 536 | 10 → 9 | 14619 → 6923 | 5 → 4 | S2, S5 |
| Système › Comptes | 340 | 851 | 413 | 972 | 17 → 16 | 1184637 → 146907 | 7 → 6 | S2, S5, S8 |
| Système › Données | 235 | 638 | 388 | 796 | 23 → 21 | 17688 → 12216 | 4 → 5 | S2, S5, S8 |
| Système › DNS dynamique | 125 | 469 | 295 | 587 | 10 → 9 | 7511 → 5347 | 4 → 5 | S2, S5, S8 |

S3 : somme des médianes 6681 ms avant, 12618 ms après (189 %) : manqué.

### 6.2 Routes (attente du serveur ; routes à 50 ms ou plus avant, et seuils manqués)

| Route | Attente médiane avant (ms) | Après (ms) | Pire avant (ms) | Pire après (ms) | Seuil |
| --- | ---: | ---: | ---: | ---: | --- |
| `/api/v1/stats/network?hours=720` | 772.5 | 147.6 | 893.4 | 181.2 | S9 tenu |
| `/api/v1/stats/network/peaks?days=30` | 676.9 | 123.1 | 919.8 | 187.9 | S9 tenu |
| `/api/v1/rovers/stats?days=30&part=summary` | 298.1 | 275.0 | 399.6 | 305.3 | S9 manqué |
| `/api/v1/stats/availability?days=30` | 245.7 | 162.2 | 277.9 | 219.0 | S9 manqué |
| `/api/v1/bases-compact` | 241.2 | 8.6 | 343.7 | 22.0 | S9 tenu |
| `/api/v1/bases?limit=2000` | 155.9 | 281.2 | 221.0 | 352.0 | S9 manqué |
| `/api/v1/stats/rtcm/counts?hours=720` | 131.7 | 103.2 | 185.6 | 117.5 | S9 manqué |
| `/api/v1/stats/rovers/distinct?days=30` | 126.6 | 99.9 | 148.9 | 136.9 | S9 tenu |
| `/api/v1/rovers/stats?hours=1` | 125.0 | 119.0 | 251.2 | 253.0 | S9 manqué |
| `/api/v1/bases?limit=1000` | 106.2 | 187.4 | 165.5 | 250.0 | S9 manqué |
| `/api/v1/stats/network?hours=24` | 105.5 | 25.4 | 122.3 | 31.5 | S9 tenu |
| `/api/v1/stats/network/concurrent?hours=24` | 86.4 | 20.1 | 105.2 | 36.1 | S10 tenu |
| `/api/v1/rovers/stats?days=30&part=heatmap` | 66.2 | 120.2 | 100.8 | 182.9 | S10 manqué |
| `/api/v1/sessions?active=false&limit=100` | 54.5 | 75.1 | 74.4 | 81.5 | S10 manqué |
| `/api/v1/rovers/browse?vue=liste&zone=%2C%2C&tri=0&limit=100&offset=0` | 17.7 | 25.6 | 25.1 | 34.0 | S10 manqué |

### 6.3 Verdict

**Les seuils de temps des pages ne sont pas tenus** : S1 manqué (Statistiques 1 109 → 1 005 ms,
91 % au lieu de 70 %), S2 manqué sur 19 pages, S5 sur 20 pages, S3 manqué (somme des médianes
189 % de l'avant), S8 manqué sur 13 pages. S4 est tenu (toutes les médianes sous 2 000 ms). S6 et S7 sont
tenus sur toutes les pages : une à trois requêtes de moins par page, 5 à 8 fois moins d'octets sur
les pages qui lisent la liste des bases (Accueil 1,97 Mo → 0,24 Mo, Alertes 1,97 Mo → 0,24 Mo,
Comptes 1,18 Mo → 0,15 Mo). S9 est tenu pour les routes corrigées (stats/network?hours=720
772 → 148 ms, peaks 677 → 123 ms, bases-compact 241 → 9 ms, stats/network?hours=24 106 → 25 ms)
et, de justesse, pour rovers/distinct (127 → 100 ms, route non touchée) ; il est manqué pour six
routes non touchées, et S10 pour trois autres (voir 6.2).

### 6.4 Ce que la mesure permet de dire, et ce qu'elle ne permet pas

- **La machine de mesure était nettement plus lente pendant la passe « après »** : la boucle de
  calibrage du navigateur (même calcul, mesuré à chaque clic) prend 291 ms en médiane pendant les
  tours après, contre 178 ms avant (sans ralenti : 96 ms contre 65 ms) ; charge moyenne 11 à 13
  sur 4 cœurs pendant toute la passe. Le temps d'une page est fait surtout de travail du navigateur
  (lecture des scripts, rendu), qui suit ce calibrage : sur les pages légères (Système), l'écart
  avant/après vient d'abord du délai entre la fin du HTML et la première requête de l'API (calcul
  du navigateur), pas des requêtes. Le protocole ne prévoit pas de corriger par le calibrage : les
  seuils sont donc **manqués**, et la mesure ne prouve **ni un gain ni une perte** de temps de page.
- **Diagnostic hors protocole** (pas une mesure du protocole, ne remplace pas la passe « après ») :
  l'ancien hub (`1f5cc63`) et le nouveau (`1b4d924`) lancés côte à côte, même jeu de données,
  4 parcours de chaque alternés (`docs/hub-c/vigie-vitesse/diagnostic-ab/`). Somme des médianes :
  11 028 ms avant, 10 496 ms après (95 %) ; Accueil 1 362 → 1 037 ms, Statistiques 1 622 →
  1 004 ms, Alertes 611 → 452 ms ; des pages légères plus lentes (Système › Données 351 → 529 ms,
  Comptes 413 → 602 ms) avec des écarts du même ordre d'un parcours à l'autre pour une même version
  (Secours : de 97 à 729 ms). Sur cette machine partagée, le bruit est plus grand que l'effet sur
  les pages légères.
- **Ce qui est sûr, sans dépendre de la machine** : octets reçus divisés par 5 à 8 sur les pages qui
  lisent la liste des bases ; une à trois requêtes de moins par page ; le compte n'est plus lu
  avant les données ; attente du serveur divisée par 4 à 5 sur les routes du trafic et par 28
  sur bases-compact. Sur un vrai réseau (Raspberry Pi derrière une box, téléphone), 1,7 Mo de moins à
  chaque ouverture d'Accueil ou d'Alertes compte bien plus qu'en local (§ 5).
- **Coût de la compression** : la liste des bases (1,8 Mo) est compressée par le hub au niveau le
  plus rapide de zlib : 10 à 20 ms de plus sur cette machine (attente de `bases?limit=2000` 205 →
  225 ms dans le diagnostic), davantage sur un Raspberry Pi ; en local, ce coût n'est pas regagné
  par le transfert.
- Routes lentes restantes, non touchées : `rovers/stats` (résumé, 275 ms, requête du Rust gardée
  telle quelle), `stats/availability?days=30` (162 ms, fichier d'un autre chantier),
  `bases?limit=2000` (liste entière avec les 1 500 bases archivées, que les pages filtrent ensuite).

Garde-fou ajouté (sans seuil de temps) : `make essai-vigie-vitesse` (requêtes et octets de chaque
page au plus ceux de `c/rtkc-hub/tests/vigie-vitesse/plafonds.json`, compression, bases-compact).
Depuis l'accord pour la météo, la page Bases est aussi mesurée avec un compte propriétaire de bases
(`pages_proprietaire`) : il fait une requête de plus que l'administrateur, 16 au lieu de 15.
