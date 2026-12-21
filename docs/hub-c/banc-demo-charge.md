# Banc de charge du mode démonstration (Vigie, hub C)

Demande du propriétaire (21/12/2026) : « un mode démo avec 10 000 bases et 100 000 rovers, voir la
surcharge visuelle et t'adapter en conséquence ».

Ce document est **le protocole, écrit et commité avant la première mesure** (règle du § 4 ter
d'AGENTS.md, en version simple : ce n'est pas une mesure de données GNSS, seulement la tenue de
l'interface). Les résultats sont ajoutés plus bas, dans un second commit, sans toucher au protocole.

## 1. Ce qu'on mesure

Le jeu fictif est agrandi par la variable de développement `MH_MODE_DEMO_TAILLE=bases,rovers`
(lue au démarrage du hub ; aucun bouton dans Vigie). Deux tailles :

- **12/20** : le jeu par défaut (référence) ;
- **10000/100000** : la demande du propriétaire.

Pages (vues), dans cet ordre, une seule fois par taille :

| Vue | Comment on y arrive |
| --- | --- |
| Accueil | `accueil.html` |
| Bases · France | `bases.html` (zone choisie d'office : le pays qui a le plus de bases) |
| Bases · Monde | lien « Monde » du fil |
| Bases · Europe | pastille « Europe » |
| Bases · région | pastille « France », puis la première région proposée |
| Fiche d'une base | `base.html#DEMO03` |
| Rovers › Connectés | `rovers.html` |
| Rovers › Carte | `rovers-carte.html` (zone d'office), puis lien « Europe » du fil |
| Sessions | `sessions.html` |
| Statistiques | `statistiques.html` |

Pour chaque vue :

1. **poids des réponses de l'API** : octets de chaque réponse `/api/…` lue par la vue (corps décodé),
   leur somme et la plus grosse ;
2. **temps serveur** : pour chaque réponse, du départ de la demande au premier octet reçu (minuterie
   de Chromium) ; on note le plus long ;
3. **temps jusqu'à l'affichage** : du début de la navigation (ou du clic) jusqu'à ce que le réseau soit
   calme et que le contenu attendu soit là (Playwright) ;
4. **éléments** : éléments de la page (DOM), éléments SVG de la page, lignes de tableau affichées,
   repères de carte et pastilles ;
5. **capture** d'écran (1440 × 900, deviceScaleFactor 1 ; captures finales à 2) ;
6. **mémoire** : tas JavaScript de la page (Chromium) ; mémoire du hub (VmRSS) après le passage.

Outils : `tools/banc_demo_charge.py` (hub C **optimisé**, `build/mh-backoffice`, base PostgreSQL
jetable, 127.0.0.1 seulement) et `scripts/banc-vigie-demo-charge.cjs` (Chromium). Machine : celle du
banc (4 cœurs, 16 Go), rien d'autre de lourd en même temps. Commande :

```
make banc-demo-charge TAILLES="12,20 10000,100000"
```

## 2. Seuils, gelés avant la mesure

À 10000/100000, après adaptation, chaque vue doit tenir **tous** ces seuils :

| Critère | Seuil |
| --- | --- |
| Temps jusqu'à l'affichage | ≤ 3 s |
| Somme des réponses de l'API d'une vue (hors fonds de carte `/geo/…`) | ≤ 2 Mo |
| Plus grosse réponse de l'API | ≤ 1 Mo |
| Temps serveur de la réponse la plus lente | ≤ 1 s |
| Éléments de la page (DOM) | ≤ 15 000 |
| Éléments SVG d'une carte | ≤ 3 000 |
| Lignes de tableau affichées à la fois | ≤ 200 |
| Comptes affichés (bases, rovers, sessions) | exacts : égaux au total du jeu ou de la zone |

Et pour le jeu lui-même : tiré en ≤ 1 s, mémoire du hub ≤ 300 Mo à 10000/100000.

À 12/20 : aucune régression de fonction (essai `make essai-vigie-ui`, groupe « demo », vert ; les
réponses de l'API sans paramètre nouveau restent identiques).

Une vue qui dépasse un seuil est dite telle quelle dans les résultats, avec la raison ; on ne change
pas un seuil après coup.

## 3. Ce qui n'est pas mesuré

- un vrai réseau de 10 000 bases (ici, tout vient du mode démonstration, calculé en mémoire : le temps
  serveur d'une vraie base de données n'est pas mesuré) ;
- un téléphone (seulement 1440 × 900) ;
- plusieurs lecteurs en même temps.

## 4. Résultats (21/12/2026)

Mesures prises sur la machine du banc (4 cœurs, 16 Go), une seule fois par taille, avec
`make banc-demo-charge TAILLES="12,20 10000,100000"`. Le passage « avant » a été relancé une fois :
le premier comptait mal les octets des très grosses réponses (Chromium n'en garde pas le corps ; le
script prend désormais la taille annoncée par le hub). Les chiffres « avant » ci-dessous sont ceux
du second passage, sur le même code que le premier.

### 4.1 À 10000/100000 : avant et après l'adaptation

| Vue | Affichage (ms) | API (Ko) | Plus grosse (Ko) | Serveur max (ms) | DOM | SVG | Lignes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Accueil | 4763 → **1547** | 6199 → **1058** | 2945 → **961** | 3482 → **343** | 2666 → 2625 | 1727 → 1729 | 60 → **50** |
| Bases · France | 1113 → 1008 | 6103 → **962** | 2945 → **961** | 190 → 124 | 2071 → 2282 | 1346 → 1557 | 14 → 14 |
| Bases · Monde | 276 → 152 | 0 → 0 | — | — | 3165 → **1294** | 2461 → **590** | 14 → 14 |
| Bases · Europe | 177 → 141 | 0 → 0 | — | — | 2561 → **1380** | 1832 → **649** | 14 → 14 |
| Bases · région | 192 → 240 | 0 → 0 | — | — | 921 → 1599 | 225 → 903 | 14 → 14 |
| Fiche d'une base | 1014 → 794 | 4356 → **4** | 2945 → **1** | 171 → 78 | 326 → 326 | 4 → 4 | 0 → 0 |
| Rovers › Connectés | 8140 → **1245** | 95471 → **163** | 53435 → **162** | 2982 → **494** | 102340 → **3835** | 100036 → **1529** | 100 → 100 |
| Rovers › Carte | 9536 → **947** | 116728 → **32** | 53435 → **32** | 3905 → **129** | 147096 → **2875** | 146680 → **2448** | 0 → 0 |
| Rovers › Carte · Europe | 3536 → **387** | 0 → 33 | — → 33 | — → 138 | 196039 → **2730** | 195657 → **2337** | 0 → 0 |
| Sessions | 979 → 709 | 207 → 207 | 205 → 205 | 13 → 11 | 5177 → **1180** | 2 → 2 | 500 → **100** |
| Statistiques | 3611 → **1013** | 21669 → **410** | 21259 → **279** | 1744 → **131** | 68254 → **8277** | 34164 → **1712** | 7892 → **1010** |

Jeu tiré en 46 ms (seuil 1 s). Mémoire du hub après le passage : 1745 Mo avant, **198 Mo** après
(seuil 300 Mo).

**Seuils tenus** à 10000/100000, sauf un, dit tel quel : la colonne « Lignes » des Statistiques
compte 1 010 lignes de tableau dans la page. Elles sont presque toutes dans des volets « Voir les
données » fermés (le trafic heure par heure sur 30 jours : 720 lignes, déjà 782 lignes à 12/20, sans
rapport avec la taille du réseau ; plus les 200 mailles les plus vues et les 50 bases les plus
servies) ; aucune n'est affichée à l'ouverture de la page. Le compteur du banc compte toutes les
lignes, affichées ou non : selon le seuil gelé (« lignes affichées à la fois »), c'est tenu à l'écran,
mais le compteur, lui, dépasse, et on ne change pas le compteur après coup.

Comptes : exacts, vérifiés par l'essai `scripts/test-hub-vigie-grand-reseau.cjs` (groupe
« grand_reseau » de `make essai-vigie-ui`, à 2 500 bases et 20 000 rovers) : totaux, milieux,
types, diffusent et muettes, somme des repères des cartes égale au nombre de bases et aux rovers des
mailles du hub.

### 4.2 À 12/20 : sans régression

| Vue | Affichage avant → après (ms) | API (Ko) | DOM | Lignes |
| --- | ---: | ---: | ---: | ---: |
| Accueil | 1280 → 1246 | 102 → 102 | 2192 → 2192 | 1 → 1 |
| Bases · France | 758 → 778 | 17 → 17 | 650 → 650 | 9 → 9 |
| Fiche d'une base | 785 → 699 | 8 → 4 | 326 → 326 | 0 → 0 |
| Rovers › Connectés | 799 → 775 | 21 → 21 | 833 → 833 | 20 → 20 |
| Rovers › Carte | 794 → 793 | 26 → 26 | 485 → 485 | 0 → 0 |
| Sessions | 692 → 686 | 9 → 9 | 377 → 377 | 20 → 20 |
| Statistiques | 775 → 753 | 130 → 126 | 5511 → 5511 | 782 → 782 |

Les pages restent les mêmes (mêmes éléments) ; la fiche d'une base lit son état pour elle seule
(`?mountpoints=`), les Statistiques ne lisent plus que les bases de `rovers/map` (`?kind=base`).

### 4.3 Ce qui a été adapté

- **Rovers** (Connectés et Carte) : au-delà de 2 000 rovers, Vigie ne lit plus tous les rovers. Le hub
  fait le travail (`GET /api/v1/rovers/browse`) : comptes exacts par milieu, type et zone, filtres et
  tri sur tout le réseau, pages de 100 lignes (« Précédents », « Suivants »), nuage de points borné à
  1 500, et pour la carte des mailles qui deviennent des pastilles ; un zoom relit la partie vue plus
  finement. La zone de chaque rover (pays, région) est calculée par le hub, avec les mêmes fonds que
  Vigie ; les contours sont gardés en tableaux de nombres (même calcul, 3 fois plus rapide).
- **Bases et Accueil** : au-delà de 2 000 bases, une seule lecture compacte (`GET /api/v1/bases-compact`,
  toutes les bases en colonnes, moins de 1 Mo à 10 000 bases) remplace `/bases`, `/bases-live` et
  `/bases-extras`. La carte des bases réunit d'abord les bases par cases (pastilles), plus finement
  dans la partie vue après un zoom ; la base choisie reste toujours seule. L'Accueil liste les 50
  premières bases muettes et renvoie à Bases pour la suite.
- **Fiche d'une base** : `bases-live` et `bases-extras` lus pour elle seule (`?mountpoints=`).
- **Sessions** : pages de 100 lignes. **Statistiques** : mailles de densité regroupées au-delà de
  1 200, tableau des 200 plus vues, bases en repère seulement s'il y en a au plus 300.
- Tout est facultatif côté hub : sans les nouveaux paramètres, les réponses sont inchangées ; sous
  2 000 bases et 2 000 rovers, Vigie garde ses pages d'origine.

### 4.4 Captures

Captures finales (deviceScaleFactor 2) à 10000/100000 : Accueil, Bases (France), Rovers › Carte
(Europe), Rovers › Connectés. Elles ne sont pas commitées (images lourdes) ; elles se refont avec
`make banc-demo-charge TAILLES="10000,100000" BANC_DSF=2 BANC_CAPTURES=dossier`.
