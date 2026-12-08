<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Maquettes du hub : style « Vigie »

Ce sont des maquettes du back-office du hub, de la même famille que les maquettes de la Station
(`docs/maquettes/station-accueil/vigie/`). Les pages ne sont reliées à aucun hub et **toutes les valeurs sont
inventées** : réseau « Réseau Bocage », bases, lieux, personnes, adresses en `.example`, positions des cartes.
Aucune vraie position n'est montrée. Aucun fichier du hub (`crates/hub`) n'est modifié.

## Ouvrir les maquettes

Ouvrez `index.html` dans un navigateur : il liste chaque écran, au bureau et au téléphone. On peut aussi
ouvrir directement `accueil.html` ; les rubriques et sous-rubriques sont des liens, comme dans le vrai hub.

Le bouton **Affichage**, en haut à droite, règle la langue (français ou anglais), le thème (sombre ou clair),
les **couleurs pour daltoniens** (avec des hachures, pour ne jamais compter sur la couleur seule) et
**Arrêter les animations**. Le choix est gardé dans le navigateur, sous les mêmes noms que dans le vrai
back-office pour la langue et le thème ; les maquettes de la Station le lisent aussi.

Chaque écran existe en deux pages : `nom.html` pour le bureau (1440 px) et `telephone-nom.html` pour le
téléphone (dessinée à 390 px, vérifiée à 360 et 320 px), car le contenu change (tableaux au bureau, listes au
téléphone).

Les polices sont celles des maquettes de la Station (`../station-accueil/vigie/polices/`) : ce dossier doit
rester à côté. Aucun appel à Internet.

## Ce que montrent les pages

| Rubrique | Pages (fichiers) |
|---|---|
| Accueil | Vue d'ensemble (`accueil.html`) : carte du monde par continent, puis pays, puis bases une à une ; connexion (`connexion.html` et ses deux états) ; le hub ne répond plus (`accueil-injoignable.html`) |
| Bases | Liste et carte (`bases.html`), fiche d'une base (`base-qvnt.html`), Signal des bases (`signal.html`), Modération (`bases-moderation.html`), Appairages (`appairages.html`), Banc (`banc.html`), Decipede (`decipede.html`) |
| Rovers | Connectés (`rovers.html`), Carte (`rovers-carte.html`), Modération (`rovers-moderation.html`), Appareils et applications (`appareils.html`) |
| Alertes | Alertes (`alertes.html`), Rapports (`rapports.html`), Agents IA (`agents.html`) |
| Statistiques | `statistiques.html` |
| Réseau | Réglages du caster, avec les onglets, le choix recommandé et « Prendre les choix recommandés » (`caster.html`), Flux de corrections (`flux.html`), Sessions (`sessions.html`), Transformations (`transformations.html`), VBS (`vbs.html`), Calculs GNSS : sources SSR (`ssr.html`) et Ginan (`ginan.html`) |
| Système | Serveur (`serveur.html`), assistant du Secours pas à pas (`secours.html`), Mises à jour (`mises-a-jour.html`), Casters publics (`casters-publics.html`), Ressources (`ressources.html`), Déplacement SSD (`disques.html`), Textes légaux avec les cases à remplir (`textes-legaux.html`), Comptes et droits (`comptes.html`) |

## Détails ajoutés après la revue du design (08/12/2026)

Le propriétaire a coché ces lignes de `docs/design/revue-details.md`. Le style, la structure et les couleurs
ne changent pas.

| Ligne | Ce qui a été ajouté | Où le voir |
|---|---|---|
| C2 | Écran de connexion, avec la place du message au-dessus du formulaire | `connexion.html`, `connexion-expiree.html` (session finie), `connexion-refusee.html` (mot de passe refusé) |
| C5 | Bandeau « Le hub ne répond plus » : heure des dernières valeurs, nouvel essai automatique, page en gris | `accueil-injoignable.html` |
| C8 | Gabarit « Disponible avec le hub C » : cadre en pointillés, cadenas, une phrase qui dit pourquoi ; l'entrée du sous-menu porte aussi le cadenas | `fonction-eteinte.html` |
| A1 | Rovers › Modération tient dans l'écran du téléphone (la phrase du signalement passe à la ligne) | `telephone-rovers-moderation.html` |
| A2, A3 | Un nom de base, un point de montage ou une adresse très longs passent à la ligne au lieu de sortir de l'écran | toutes les pages |
| A5 | Largeur de référence du téléphone : **360 px** (320 px au minimum). Les pages `telephone-*.html` sont mesurées à ces deux largeurs | toutes les pages téléphone |
| B1, B2 | En thème clair, les petits mots d'état sont écrits un cran plus foncé (contraste de 4,5 pour 1) ; fonds et pictogrammes inchangés | thème clair, avec ou sans couleurs pour daltoniens |
| E1 | Repère du clavier : cadre de 2 px dans le bleu d'accent, autour de l'élément actif | touche Tab sur n'importe quelle page |
| E3 | Zones qui défilent de côté : une ombre au bord montre qu'il y a une suite ; un tableau plus large que l'écran est atteignable au clavier et porte un nom | onglets, sous-menus, tableaux |
| B6 | La langue et le thème sont rangés sous les mêmes noms que dans le vrai back-office (`rtkc.lang`, `rtkc.theme`) | menu « Affichage » |

Garde-fou : `EXIGE=1 node scripts/mesure-maquettes.cjs docs/maquettes/hub sortie.json …` sort en erreur si un
texte est sous le contraste demandé ou si une page dépasse de l'écran.

## Animations (décision du propriétaire du 08/12/2026)

Sept animations discrètes, les mêmes que pour la Station : voir `../station-accueil/vigie/README.md`, section
« Animations ». Elles s'arrêtent avec **Arrêter les animations** et avec le réglage de l'appareil.

## Propositions nouvelles (le hub ne le fait pas encore)

Les pages les marquent « nouveau ». Le propriétaire les a validées pour les maquettes (06/12/2026) ; chacune
demandera son propre travail dans le hub.

- **VBS par cellules, pour le monde entier.** Chaque zone est découpée en hexagones (nid d'abeille) ou en
  carrés de 10, 20, 30, 40 ou 50 km. Au centre de chaque cellule, une base virtuelle est calculée ; tous les
  rovers de la cellule la reçoivent. Réglage par zone, **automatique** (taille d'environ la moitié de l'écart
  médian entre bases voisines, arrondie à 10 km, revue chaque nuit, changée seulement si elle tient 7 jours) ou
  **manuel**. Aujourd'hui, le hub calcule une base virtuelle par rover.
- **Rovers situés et rangés.** Zone (monde, continent, pays, région), milieu (terre, mer, air) et type
  d'usage : géomètre, engin agricole, travaux publics, voiture ou camion, à pied, position fixe, bateau, drone,
  aviation. La forme du symbole dit le type, la couleur dit le milieu. Le type est celui que l'application
  déclare, sinon il est deviné par la vitesse, la hauteur au-dessus du sol et le lieu. Filtres d'altitude et de
  vitesse, tri. Il faudra calculer la vitesse (deux positions successives, ou la phrase RMC) et lire la hauteur
  au-dessus du sol dans un modèle de terrain.
- **Bases situées.** Situation (toit, mât au sol, pylône, littoral ou port, montagne, plateforme en mer,
  navire), altitude, et mouvement mesuré : une base qui ne bouge pas comme la plaque (environ 2,5 cm/an en
  Europe) est signalée.
- **Règles de modération.** Bases : position déplacée de plus de 10 cm → quarantaine ; mouvement hors plaque,
  altitude annoncée fausse → à regarder ; une base mobile (navire) n'entre jamais dans le VBS ni dans Ginan.
  Rovers : vitesse impossible → positions ignorées pour le VBS ; un rover dans les airs est signalé, **jamais
  coupé** ; un type déclaré différent du type deviné reste une simple remarque.

PRIDE PPP-AR est montré sur la page Ginan comme un complément possible (contrôle indépendant des positions des
bases), pas comme un remplaçant ; il n'est pas installé.

## Captures

Le dossier `captures/` contient des images des pages principales, au bureau et au téléphone, dont l'accueil
en anglais et l'accueil en thème clair avec les couleurs pour daltoniens.

## Refaire les pages

Le générateur est dans `generateur/` (Python 3, sans bibliothèque en plus). Il reprend celui de la Station
(`../station-accueil/vigie/generateur/`) pour le style, l'en-tête et la traduction.

```bash
cd docs/maquettes/hub/generateur
python3 build_hub.py        # écrans dans generateur/hub/project/ (non suivi par Git)
python3 export_hub.py ..    # pages autonomes, hub.css, hub.js, index.html
```

`heights_hub.json` garde la hauteur mesurée de chaque écran.
