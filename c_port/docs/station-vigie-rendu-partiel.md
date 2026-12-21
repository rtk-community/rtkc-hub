# Vigie de la Station C : rendu partiel

Plainte du propriétaire (21/12/2026), sur la Station d'essai passée à la Station C : la page État
(« Vue d'ensemble » : carte du ciel, force du signal, cartes des récepteurs, position…) se redessine
en entier à chaque relecture, c'est désagréable (clignotement, défilement qui saute…). Même défaut
que celui corrigé dans la Vigie du hub (branche `travail/rendu-partiel`, `docs/hub-c/rendu-partiel.md`),
dont on reprend la méthode.

Ce document est **le protocole, écrit et commité seul avant la première mesure** (règle du § 4 ter
d'AGENTS.md, en version simple : on mesure la tenue de l'interface, pas des données GNSS). Les
résultats sont ajoutés plus bas, dans un second commit, sans toucher au protocole.

## 1. Ce qu'on mesure

La vraie Station C (`build/rtkc-station`, construite par `make station-reseau`), lancée dans un
dossier jetable sur 127.0.0.1 avec **deux faux récepteurs** (`build/faux_recepteur rtcm`, flux RTCM
simulé, chaînes `toit` et `mat`, sortie fichier et caster local par chaîne : la même Station que
`tools/essai_vigie_station.py`). Aucune vraie machine, aucun vrai récepteur, aucune commande vers un
récepteur. Chromium (Playwright) en 1440 × 900, langue française, fuseau Europe/Paris, sans mot de passe.

Pages : celles qui se relisent toutes seules (les pages de réglages ne se relisent pas) :

| Page | Adresse | Relecture |
| --- | --- | --- |
| État › Vue d'ensemble | `accueil.html` | 5 s |
| État › Ciel et signal | `etat-ciel.html` | 5 s |
| État › Position | `etat-position.html` | 10 s |
| État › Liaisons | `etat-liaisons.html` | 5 s |
| État › Journal | `etat-journal.html` | 10 s |
| Flux | `flux.html` | 5 s |
| Flux › détail | `flux-detail.html` | 5 s |
| Diagnostics | `diagnostics.html` | 10 s |
| Système | `systeme.html` | 10 s |
| Système › Récepteurs | `systeme-recepteurs.html` | 10 s |

### 1.1 Ouverture (une page après l'autre, rien d'autre ouvert)

1. **premier affichage utile** : du début de la navigation jusqu'à ce qu'un titre (`h1` ou `h2`) soit
   dans le contenu (`main`) ;
2. **temps total** : du début de la navigation jusqu'au réseau calme (`networkidle`) et deux images
   dessinées.

### 1.2 Trois minutes ouverte

Chaque page reste ouverte **3 minutes** (180 s), chacune dans son propre contexte, toutes en même temps.
Au début : la page est défilée de 300 px vers le bas (ou au plus bas si elle est plus courte), les volets
fermés (`<details>`) du contenu sont ouverts (les 3 premiers), et le focus est mis sur le premier lien ou
bouton du contenu. À 150 s : si la page a un champ texte ou nombre dans son contenu, on y tape « 42 »
sans enregistrer, puis le focus revient au lien ou bouton. On compte, pendant les 180 s, avec un
`MutationObserver` sur toute la page :

3. **redessins complets du contenu** : nombre de fois où `<main>` est remplacé, ou bien tous ses enfants
   le sont en même temps ;
4. **nœuds DOM remplacés** : éléments retirés de la page (chaque élément retiré compte pour lui et tous
   ses descendants), hors horloge de l'en-tête ;
5. **graphiques rafraîchis** : nombre de moments (changements à moins de 2 s l'un de l'autre regroupés)
   où un dessin `svg` (graphique, carte du ciel, icône) est ajouté, retiré ou modifié ;
6. **sauts de défilement** : relevés toutes les 500 ms, nombre de fois où la position de la page a changé
   sans qu'on la touche ;
7. **perte du focus** : 1 si l'élément qui avait le focus ne l'a plus à la fin (ou n'est plus dans la
   page), 0 sinon (« — » si la page n'a ni lien ni bouton dans son contenu) ;
8. **saisie perdue** : 1 si le texte tapé à 150 s n'est plus dans le champ à 180 s, 0 sinon (« — » si la
   page n'a pas de champ) ;
9. **volets refermés** : nombre de volets ouverts au début qui sont fermés (ou ne sont plus dans la page)
   à la fin.

Outils : `c_port/station-reseau/tools/banc_rendu_partiel.py` et
`scripts/banc-station-vigie-rendu-partiel.cjs`. Commande (depuis `c_port/`) :

```
make banc-vigie-rendu-partiel SORTIE=/chemin/resultat.json
```

L'outil a été essayé une fois, en 40 s au lieu de 180 s, pour vérifier qu'il tourne (pas une mesure,
résultats non gardés). La mesure « avant » et la mesure « après » sont lancées **une fois chacune**.

## 2. Seuils, gelés avant la mesure

Après les changements, pour chaque page :

| Critère | Seuil |
| --- | --- |
| Redessins complets du contenu en 3 min | **0** |
| Sauts de défilement | **0** |
| Perte du focus | **0** |
| Saisie perdue | **0** |
| Volets refermés | **0** |
| Nœuds remplacés en 3 min | au plus **10 %** du nombre « avant » (ou ≤ 200 si « avant » était sous 2 000) |
| Graphiques rafraîchis en 3 min | au plus **4** (une fois par minute au plus, plus un décalage) |
| Temps total à l'ouverture | pas plus lent que « avant » de plus de 20 % + 100 ms |
| Erreurs de script | **0** |

Et sans perte de fonction : `make essai-vigie-station` complet finit « tout est bon » ; aucune route,
aucune réponse de l'API ne change (aucun fichier C touché) ; un essai nouveau
(`scripts/test-station-vigie-rendu-partiel.cjs`) vérifie sur l'accueil l'absence de redessin complet,
la conservation du défilement et du focus pendant plusieurs relectures, et qu'aucune relecture ne part
quand l'onglet est caché.

Une page qui dépasse un seuil est dite telle quelle dans les résultats, avec la raison ; on ne change pas
un seuil après coup.

## 3. Ce qui n'est pas mesuré

- un vrai récepteur, la vraie Station d'essai (tout vient des faux récepteurs, sur 127.0.0.1) ;
- un téléphone, un navigateur autre que Chromium ;
- le ressenti à l'œil (clignotement) : seulement les nœuds remplacés, qui en sont la cause ;
- l'onglet caché n'est pas mesuré par le banc (Chromium sans écran garde les onglets « visibles ») :
  il est vérifié par l'essai.

## 4. Résultats (mesurés le 21/12/2026, après le gel)

Une mesure « avant » (interface d'origine), une mesure « après » (`coquille.js` en rendu partiel),
chacune lancée une fois, 180 s, sur la même machine (partagée avec d'autres agents : les temps
d'ouverture varient d'une centaine de millisecondes d'un passage à l'autre).

### Ce qui a changé

- `coquille.js` (commune à toutes les pages) : le balisage neuf est accordé à la page affichée, nœud
  par nœud, au lieu de `innerHTML` sur toute la page ; une relecture au même balisage ne touche rien ;
  les écouteurs posés par le rendu précédent sont retirés avant d'en poser de nouveaux (pas de double
  clic) ; les fenêtres ouvertes après `<main>` restent ; les volets gardent leur état ; une relecture
  périodique ne remet pas à zéro un champ, une case ou une liste ; les graphiques (svg autres que les
  icônes) sont redessinés par les relectures au plus une fois par minute, tout de suite après un rendu
  demandé (choix du récepteur, langue, bouton) ; onglet caché : aucune relecture, elle repart au retour.
  Compteurs `Vigie.rendus` pour les essais.
- `systeme-sauvegardes.js` et `systeme-disques.js` : les adresses `#creer` et `#place` prises sans
  recharger la page ouvrent leur fenêtre aussitôt (événement `hashchange`). Avant, la fenêtre ne
  s'ouvrait qu'au rebranchement de la relecture suivante (jusqu'à 15 s) ; sans rebranchement, elle ne
  s'ouvrait plus (trouvé par `make essai-vigie-station`).
- Aucun fichier C, aucune route, aucune réponse de l'API : seuls des fichiers de l'interface, embarqués
  dans le programme.

### Avant / après

Format : premier affichage / total (ms) ; redessins complets ; nœuds remplacés ; graphiques rafraîchis ;
sauts ; focus perdu. Saisie perdue et volets : « — » et 0 partout (aucune de ces pages n'a de champ ni
de volet dans son contenu).

| Page | Avant | Après |
| --- | --- | --- |
| accueil | 259 / 773 ; 36 ; 26 229 ; 36 ; 0 ; 1 | 239 / 800 ; 0 ; 2 ; 1 ; **1** ; 0 |
| etat-ciel | 166 / 714 ; 36 ; 23 245 ; 36 ; 0 ; 1 | 225 / 798 ; 0 ; 0 ; 0 ; 0 ; 0 |
| etat-position | 141 / 676 ; 18 ; 4 496 ; 18 ; 0 ; 1 | 288 / 835 ; 0 ; 0 ; 0 ; 0 ; 0 |
| etat-liaisons | 167 / 698 ; 35 ; 10 878 ; 35 ; 0 ; 1 | 276 / 828 ; 0 ; 0 ; 0 ; 0 ; 0 |
| etat-journal | 153 / 694 ; 18 ; 2 876 ; 18 ; 0 ; 1 | 263 / 820 ; 0 ; 0 ; 0 ; 0 ; 0 |
| flux | 148 / 693 ; 36 ; 13 050 ; 36 ; 0 ; 1 | 285 / 863 ; 0 ; 3 ; 3 ; 0 ; 0 |
| flux-detail | 142 / 679 ; 36 ; 13 982 ; 36 ; 0 ; 1 | 187 / 744 ; 0 ; 7 ; 4 ; 0 ; 0 |
| diagnostics | 157 / 701 ; 18 ; 7 220 ; 18 ; 0 ; 1 | 297 / 842 ; 0 ; 4 ; 2 ; 0 ; 0 |
| systeme | 150 / 717 ; 18 ; 4 232 ; 18 ; 0 ; — | 250 / 818 ; 0 ; 0 ; 3 ; 0 ; — |
| systeme-recepteurs | 150 / 731 ; 18 ; 4 060 ; 18 ; 0 ; 1 | 299 / 874 ; 0 ; 0 ; 0 ; 0 ; 0 |

Erreurs de script : 0 avant, 0 après.

### Seuils

- Redessins complets : **tenu** (0 partout ; avant : 18 à 36 en 3 min, soit à chaque relecture).
- Nœuds remplacés ≤ 10 % d'« avant » : **tenu** (au plus 7, sur flux-detail ; avant : 2 876 à 26 229).
- Graphiques rafraîchis ≤ 4 : **tenu** (au plus 4, sur flux-detail ; avant : à chaque relecture).
- Focus perdu : **tenu** (0 partout ; avant : perdu sur toutes les pages qui ont un lien ou un bouton).
- Saisie perdue, volets refermés : **tenus**, mais sans objet (aucun champ ni volet sur ces pages).
- Temps total à l'ouverture ≤ « avant » + 20 % + 100 ms : **tenu** sur toutes les pages, mais
  « après » est partout plus lent de 30 à 160 ms (premier affichage aussi, alors que le premier rendu
  est fait comme avant, par `innerHTML`) : vraisemblablement la charge de la machine partagée, non
  prouvé.
- Erreurs de script : **tenu** (0).
- **Sauts de défilement = 0 : NON TENU sur l'accueil (1 saut).** Raison, trouvée par un diagnostic
  après la mesure (hors protocole, même Station, accueil seul, 180 s) : au cours du passage, le bandeau
  de tête de l'accueil a changé de texte (état de la Station) et grandi de 40 px ; le contenu restant
  le même élément, Chromium a appliqué l'« ancrage du défilement » (*scroll anchoring*) : il a déplacé
  la position (300 → 264 px) pour que le texte en haut de l'écran reste à sa place. Avant, avec la page
  réécrite en entier, l'ancrage ne jouait pas : la position ne bougeait pas, mais c'est le contenu qui
  se décalait sous les yeux, ce que le critère ne voit pas. Le seuil reste tel quel ; aucun réglage n'a
  été fait pour le tenir (couper l'ancrage ferait sauter le contenu à la place).
  **Décision du propriétaire du 21/12/2026** : ce recalage est accepté tel quel (le texte lu reste à
  l'écran) ; le seuil reste « non tenu » dans ce compte rendu.

## 5. Essais

- `scripts/test-station-vigie-rendu-partiel.cjs` (nouveau, lancé par `make essai-vigie-station`) :
  accueil, 5 relectures : `<main>` et tous ses blocs restent les mêmes éléments, 0 nœud retiré sur 609,
  défilement (300 px) et focus gardés, carte du ciel gardée ; un clic sur le récepteur 2 donne un seul
  rendu et le montre tout de suite ; onglet caché 12 s : aucune relecture, puis relecture au retour ;
  Ciel et signal, 65 s : `<main>` gardé, graphiques redessinés au plus 2 fois. 15 vérifications.
  Avec l'ancienne `coquille.js`, il échoue (pas de compteur de rendus, et page réécrite).
- `make essai-vigie-station` : tout l'essai d'interface existant de la Station, avec le nouvel essai :
  « tout est bon » (1 874 lignes « ok », 0 échec, 16 min). Le premier passage, avant la correction de
  `systeme-sauvegardes.js` ci-dessus, avait 1 échec (fenêtre `#creer` jamais ouverte).
- Parité avec l'oracle Rust, `make test-station-reseau` (Station Rust construite depuis ce dépôt) :
  184 300 cas comparés, 0 écart, 11 624 contrôles propres au C, 0 échec, « IDENTIQUE » ; bancs Rust/C
  sur 127.0.0.1 : API 923 comparaisons, alertes 216, hub 262, 0 écart.

## 6. Ce qui n'est pas vérifié

- la vraie Station d'essai, un vrai récepteur, un téléphone, un autre navigateur que Chromium ;
- le ressenti à l'œil (clignotement) : seulement les nœuds remplacés ;
- les pages de réglages (pas de relecture périodique) : seulement par leurs essais existants ;
- les temps d'ouverture sont bruités (machine partagée).
