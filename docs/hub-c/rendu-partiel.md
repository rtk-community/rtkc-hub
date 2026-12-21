# Vigie : rendu partiel et ouverture des Statistiques

Plaintes du propriétaire (21/12/2026) :

- « chargement des pages il y a du mieux mais c'est encore beaucoup trop long, et j'ai toujours un
  rafraîchissement de la page entière alors que ça sert à rien et si doit y avoir un rafraîchissement
  c'est uniquement pour certaines zones ou graphiques et pas aussi régulière » ;
- « l'ouverture de la page statistiques est toujours horriblement longue ».

Ce document est **le protocole, écrit et commité seul avant la première mesure** (règle du § 4 ter
d'AGENTS.md, en version simple : on mesure la tenue de l'interface, pas des données GNSS). Les
résultats sont ajoutés plus bas, dans un second commit, sans toucher au protocole.

## 1. Ce qu'on mesure

Hub C **optimisé** (`build/mh-backoffice`), base PostgreSQL jetable, 127.0.0.1 seulement, mode
démonstration allumé, Chromium (Playwright) en 1440 × 900, langue française, compte administrateur.
Deux tailles du jeu fictif (`MH_MODE_DEMO_TAILLE=bases,rovers`) :

- **12/20** : la taille normale ;
- **2500/20000** : un grand réseau.

Pages, une fois chacune par taille :

| Page | Adresse |
| --- | --- |
| Accueil | `accueil.html` |
| Bases | `bases.html` |
| Fiche d'une base | `base.html#DEMO03` |
| Rovers | `rovers.html` |
| Carte des rovers | `rovers-carte.html` |
| Sessions | `sessions.html` |
| Statistiques | `statistiques.html` |
| Réseau › Caster | `caster.html` |
| Flux | `flux.html` |
| VBS | `vbs.html` |
| Système | `serveur.html` |

### 1.1 Ouverture (une page après l'autre, rien d'autre ouvert)

1. **premier affichage utile** : du début de la navigation jusqu'à ce que le titre de la page
   (`main h1`) soit dans la page ;
2. **temps total** : du début de la navigation jusqu'au réseau calme (`networkidle`) et deux images
   dessinées.

### 1.2 Trois minutes ouverte

Chaque page reste ouverte **3 minutes** (180 s), dans son propre onglet affiché (les onglets des 11
pages sont ouverts en même temps, chacun dans son contexte : ce qu'on compte ne dépend pas de la
vitesse de la machine). Au début : la page est défilée de 300 px vers le bas (ou au plus bas si elle
est plus courte), les volets fermés (`<details>`) du contenu sont ouverts (les 3 premiers), et le
focus est mis sur le premier lien ou bouton du contenu. À 150 s : si la page a un champ texte ou
nombre dans son contenu, on y tape « 42 » sans enregistrer, puis le focus revient au lien ou bouton.
On compte, pendant les 180 s, avec un `MutationObserver` sur le bloc affiché :

3. **redessins complets du contenu** : nombre de fois où `<main>` est remplacé, ou bien tous ses enfants
   le sont en même temps ;
4. **nœuds DOM remplacés** : éléments retirés de la page (chaque élément retiré compte pour lui et
   tous ses descendants), hors horloge de l'en-tête ;
5. **sauts de défilement** : relevés toutes les 500 ms, nombre de fois où la position de la page a
   changé sans qu'on la touche ;
6. **perte du focus** : 1 si l'élément qui avait le focus ne l'a plus à la fin (ou n'est plus dans la
   page), 0 sinon ;
7. **saisie perdue** : 1 si le texte tapé à 150 s n'est plus dans le champ à 180 s, 0 sinon (« — » si
   la page n'a pas de champ) ;
8. **volets refermés** : nombre de volets ouverts au début qui sont fermés (ou ne sont plus dans la
   page) à la fin.

Outils : `tools/banc_rendu_partiel.py` et `scripts/banc-vigie-rendu-partiel.cjs` (même façon de
lancer le hub que `tools/banc_demo_charge.py`). Commande :

```
make banc-rendu-partiel TAILLES="12,20 2500,20000"
```

## 2. Seuils, gelés avant la mesure

Après les changements, à chaque taille et pour chaque page :

| Critère | Seuil |
| --- | --- |
| Redessins complets du contenu en 3 min | **0** |
| Sauts de défilement | **0** |
| Perte du focus | **0** |
| Saisie perdue | **0** |
| Volets refermés | **0** |
| Nœuds remplacés en 3 min | au plus le quart du nombre « avant » (ou ≤ 200 si « avant » était 0) |
| Premier affichage utile | ≤ 1,5 s (≤ 2 s pour les Statistiques à 2500/20000) |
| Temps total | ≤ 3 s, et pas plus lent que « avant » de plus de 10 % |
| Statistiques : temps total à 2500/20000 | au plus la moitié du temps « avant » |

Et sans perte de fonction : `make essai-vigie-ui` complet finit « OK » ; les réponses de l'API sans
paramètre nouveau restent identiques (parité avec le Rust).

Une page qui dépasse un seuil est dite telle quelle dans les résultats, avec la raison ; on ne change
pas un seuil après coup.

## 3. Ce qui n'est pas mesuré

- un vrai réseau (tout vient du mode démonstration, calculé en mémoire) ;
- un téléphone, un navigateur autre que Chromium ;
- le ressenti à l'œil (clignotement) : seulement les nœuds remplacés, qui en sont la cause.

## 4. Résultats (mesurés le 21/12/2026, après le gel)

### Correction de l'outil de mesure après le gel

Le premier passage « avant » a montré des pertes de focus et de saisie qui venaient de l'outil, pas
de Vigie : il marquait le champ, le volet et l'élément qui a le focus par un attribut, que le rendu
partiel retirait (attribut absent du balisage de la page). L'outil suit maintenant ces éléments par
référence JavaScript et relit le texte dans le champ vivant. Les critères et les seuils n'ont pas
changé ; la mesure « avant » a été **refaite entièrement** avec l'outil corrigé (tableau ci-dessous).

### Avant / après

Mesures sur la même machine, partagée avec un autre agent qui lançait ses essais (charge 3 à 5) : les
temps varient de ± 100 ms d'un passage à l'autre. « Après » est mesuré avec le rendu partiel et les
Statistiques chargées par parties, avant l'ajout de `part=summary|heatmap` côté serveur (sans effet en
mode démonstration, qui répond sans lire la base) et avant les trois corrections trouvées par
`make essai-vigie-ui` (§ 5), qui ne touchent que les rendus demandés par un clic.

Format : premier affichage / total (ms) ; redessins complets ; nœuds remplacés en 3 min. Sauts de
défilement, saisie perdue et volets refermés : **0 partout, avant comme après**. Focus perdu : 1 avant
sur fiche base, Rovers, Carte, Sessions, Système ; **0 partout après**.

| Taille | Page | Avant | Après |
| --- | --- | --- | --- |
| 12/20 | Accueil | 863 / 1418 ; 0 ; 13 677 | 719 / 1249 ; 0 ; 20 |
| 12/20 | Bases | 271 / 809 ; 0 ; 30 | 285 / 858 ; 0 ; 0 |
| 12/20 | Fiche base | 340 / 867 ; 6 ; 1 848 | 185 / 719 ; 0 ; 0 |
| 12/20 | Rovers | 351 / 925 ; 15 ; 12 225 | 327 / 859 ; 0 ; 12 |
| 12/20 | Carte | 268 / 804 ; 5 ; 2 335 | 259 / 781 ; 0 ; 0 |
| 12/20 | Sessions | 192 / 779 ; 18 ; 6 480 | 106 / 665 ; 0 ; 0 |
| 12/20 | Statistiques | 446 / 949 ; 0 ; 0 | 288 / 831 ; 0 ; 0 |
| 12/20 | Réseau › Caster | 246 / 786 ; 0 ; 0 | 293 / 859 ; 0 ; 0 |
| 12/20 | Flux | 217 / 799 ; 0 ; 0 | 235 / 796 ; 0 ; 0 |
| 12/20 | VBS | 257 / 813 ; 0 ; 0 | 221 / 746 ; 0 ; 0 |
| 12/20 | Système | 297 / 806 ; 1 ; 367 | 260 / 775 ; 0 ; 0 |
| 2500/20000 | Accueil | 977 / 1537 ; 0 ; 13 940 | 1283 / 1525 ; 0 ; 45 |
| 2500/20000 | Bases | 577 / 1078 ; 0 ; 1 625 | 456 / 973 ; 0 ; 143 |
| 2500/20000 | Fiche base | 343 / 889 ; 6 ; 1 848 | 278 / 817 ; 0 ; 0 |
| 2500/20000 | Rovers | 570 / 1015 ; 15 ; 56 295 | 452 / 988 ; 0 ; 0 |
| 2500/20000 | Carte | 439 / 1003 ; 5 ; 13 137 | 389 / 937 ; 0 ; 1 447 |
| 2500/20000 | Sessions | 356 / 840 ; 18 ; 20 934 | 210 / 757 ; 0 ; 0 |
| 2500/20000 | Statistiques | 593 / 1100 ; 0 ; 0 | 366 / 893 ; 0 ; 0 |
| 2500/20000 | Réseau › Caster | 306 / 855 ; 0 ; 0 | 312 / 860 ; 0 ; 0 |
| 2500/20000 | Flux | 293 / 809 ; 0 ; 0 | 227 / 761 ; 0 ; 0 |
| 2500/20000 | VBS | 163 / 740 ; 0 ; 0 | 211 / 739 ; 0 ; 0 |
| 2500/20000 | Système | 236 / 789 ; 1 ; 367 | 274 / 785 ; 0 ; 0 |

Erreurs de script : 0 dans les quatre passages.

### Seuils

- Redessins complets, sauts, focus, saisie, volets : **tenus** (0 partout).
- Nœuds remplacés : **tenus** (le plus haut : Carte à 2500/20000, 1 447 pour un seuil de 3 284 ; la
  carte des rovers bouge à chaque relecture, elle est redessinée sur place au plus une fois par minute).
- Premier affichage ≤ 1,5 s : **tenu** (le plus lent : Accueil à 2500/20000, 1,28 s).
- Total ≤ 3 s et pas plus de 10 % plus lent : **tenu** (le plus près : Caster à 12/20, + 9 %, dans le
  bruit de la machine).
- **Statistiques, total à 2500/20000 au plus la moitié d'« avant » (≤ 550 ms) : NON TENU** (893 ms).
  Raison : le total compte l'attente de 500 ms sans requête qui clôt chaque mesure, et en mode
  démonstration les Statistiques étaient déjà légères (le hub calcule tout en mémoire). Le seuil reste
  tel quel ; le vrai temps des Statistiques est ailleurs (ci-dessous).

### Statistiques sur une base remplie (diagnostic, hors protocole)

Le mode démonstration ne montre pas la lenteur dont se plaint le propriétaire. Sur une base PostgreSQL
jetable remplie à la main (30 jours de trafic à la minute pour 20 points de montage, 60 000 sessions,
1,5 million de positions GGA), le temps de l'ouverture est presque tout dans une seule requête :
`GET /api/v1/rovers/stats?days=30` prend 7,0 s, dont 6,6 s pour la carte de densité (`heatmap`) ; les
autres requêtes de la page prennent 0,35 s au plus.

Changement : paramètre **facultatif** `part=summary` (tout sauf la carte, `heatmap` à `null`) ou
`part=heatmap` (la carte seule), propre au hub C. Sans `part` (ou avec une autre valeur), la réponse
est la même qu'avant, identique au Rust (`make rovers-carte-check`, `tools/essai_rovers_carte.py` :
résumé + carte = réponse entière, pour 7 jours, 30 jours et un point de montage). Vigie lit le résumé
avec le reste de la page, puis la carte de densité, qui s'affiche quand elle arrive (« Le hub calcule
la densité des positions » en attendant).

Ouverture de la page, 3 essais, même base remplie, navigateur Chromium :

| | Page lisible (chiffres, graphiques) | Carte de densité |
| --- | --- | --- |
| Avant | 7,9 s / 7,6 s / 7,0 s | en même temps |
| Après | 2,0 s / 0,9 s / 0,9 s | 8,5 s / 6,3 s / 6,8 s |

La carte de densité elle-même n'est pas plus rapide (requête SQL inchangée) ; elle n'empêche plus de
lire le reste. Ce diagnostic n'a pas de seuil gelé : c'est une mesure, pas une preuve au sens du § 4 ter.

## 5. Corrections trouvées par l'essai complet

`make essai-vigie-ui` a trouvé quatre régressions du rendu partiel, corrigées :

1. **Accueil, clic sur un groupe de la carte** : le cercle cliqué était gardé et devenait un repère de
   la vue suivante ; le clic, qui remontait encore, déclenchait l'action de ce nouveau repère (vue
   France au lieu d'Europe). Les éléments d'une carte qui sont sur le chemin du clic en cours sont
   maintenant refaits, pas transformés sur place.
2. **Calculs GNSS, choix refusé** : un bouton radio gardé ne revenait pas au choix enregistré. Après un
   rendu demandé (clic, refus, enregistrement), les cases, boutons radio et listes reprennent le choix
   écrit par la page ; le texte tapé reste.
3. **Mon compte** : les mots de passe restaient dans les champs après le changement ; la page les
   efface elle-même.
4. **Réseau › Caster au téléphone** : la réponse à un choix dépassait le bas de l'écran d'un
   sixième de pixel ; elle a maintenant une marge de défilement de 12 px.

## 6. Ce qui n'est pas vérifié

- un vrai réseau, un vrai hub chargé (seulement le mode démonstration et une base remplie à la main) ;
- un téléphone réel, un autre navigateur que Chromium ;
- le banc « après » n'a pas été refait après les corrections du § 5 et `part=summary` (ils ne
  touchent pas les relectures périodiques mesurées ici) ;
- le temps de la carte de densité sur une grosse base (toujours 6 à 7 s) : à rendre plus rapide à part ;
- les temps sont bruités (machine partagée).
