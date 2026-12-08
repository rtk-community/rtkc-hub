<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Maquettes de la Station : style « Vigie »

Le style « Vigie » est une proposition d'interface pour la Station RTK Community. Il couvre l'accueil et tous les
onglets. Ce sont **des maquettes** : les pages ne sont reliées à aucune Station et **toutes les valeurs sont
inventées** (Ferme des Quatre-Vents, montages QVNT, QVNS et QVNE, adresses en `.example`). Aucun code de la
Station n'est modifié.

Ce dossier est séparé de `docs/maquettes/station-accueil/` (style « Cadran », PR d’un agent) pour qu'aucun
fichier ne soit en commun.

## Ouvrir les maquettes

Ouvrez `index.html` dans un navigateur, ou directement `accueil.html`. Les onglets et sous-onglets sont des
liens : on passe d'une page à l'autre comme dans la vraie Station.

Le bouton **Affichage**, en haut à droite, règle :

- la langue : français ou anglais ;
- le thème : sombre ou clair ;
- les **couleurs pour daltoniens** : bleu, jaune et vermillon à la place du vert, de l'orange et du rouge, et
  des hachures sur les zones à surveiller ou en panne, pour ne jamais compter sur la couleur seule ;
- **Arrêter les animations** (balayage de la carte du ciel, points « en direct »). Elles s'arrêtent aussi
  d'elles-mêmes quand l'appareil le demande (réglage « réduire les animations »).

Le choix est gardé dans le navigateur et suit d'une page à l'autre. Les pages `accueil-alerte-daltonien.html`
et `accueil-alerte-clair.html` montrent toujours leur réglage à l'ouverture.

Les pages s'adaptent à la largeur de l'écran : la même page sert au bureau et au téléphone.

## Décisions du propriétaire (08/12/2026)

- **Vigie partout** : l'accueil de la Station est dans le style Vigie, comme les autres onglets. Le style
  « Cadran » (PR d’un agent) n'est pas retenu pour l'accueil.
- **État « Station injoignable »** (`accueil-injoignable.html`) : quand la page ne reçoit plus rien du boîtier.
  Ce n'est pas la panne de diffusion : la station diffuse peut-être encore. La page le dit, propose quoi
  vérifier, réessaie seule, et garde les dernières valeurs reçues, passées en gris avec leur heure.
- **Mots d'état lisibles en thème clair** : en clair, les petits mots verts, orange, rouges et bleus (« Diffuse »,
  « À surveiller », « Mise à jour disponible »…) sont écrits un cran plus foncé pour tenir le contraste de
  4,5 pour 1. Les fonds, les bordures et les pictogrammes gardent la couleur choisie. Rien ne change en sombre.

## Animations (décision du propriétaire du 08/12/2026)

Les mêmes règles servent aux maquettes de la Station, du back-office et des pages publiques (elles sont
écrites une seule fois, dans `station-accueil/vigie/generateur/gen.py`).

| N° | Animation | Où |
|---|---|---|
| 1 | Les cartes arrivent en douceur à l'ouverture, l'une après l'autre (un demi-temps de seconde) | toutes les pages |
| 2 | Un grand chiffre s'éclaire un court instant, comme quand sa valeur vient de changer | tuiles de chiffres |
| 3 | Les courbes et les barres se dessinent à l'ouverture | graphiques, barres, jauge du disque |
| 4 | Une onde part d'une base muette | carte des bases du back-office |
| 5 | Boutons, liens et lignes de tableau changent de couleur en douceur ; un bouton s'enfonce un peu à l'appui | partout |
| 6 | Le bandeau « ne répond plus » glisse du haut, et la page passe au gris en fondu | Station et back-office injoignables |
| 7 | Un trait fin bleu traverse le haut de la page à l'ouverture | toutes les pages |

Toutes s'arrêtent avec le réglage **Arrêter les animations** du menu « Affichage », et avec le réglage
« réduire les animations » de l'appareil. Les pages publiques n'ont pas de script : elles suivent seulement
le réglage de l'appareil.

Dans une maquette rien ne change vraiment : le n° 2 est donc joué en boucle lente (toutes les 9 secondes)
pour montrer l'effet. Dans la vraie page, il ne se jouera que quand la valeur change.

## Ce que montrent les pages

| Onglet | Sous-onglets (fichiers) |
|---|---|
| État | Vue d'ensemble (`accueil.html`, et les états `accueil-alerte.html`, `accueil-panne.html`, `accueil-injoignable.html`), Ciel et signal (`etat-ciel.html`), Position (`etat-position.html`), Liaisons (`etat-liaisons.html`), Journal (`etat-journal.html`) |
| Réglages | Récepteur 1 (`reglages.html`), Récepteur 2 (`reglages-r2.html`), Récepteur 3 (`reglages-r3.html`), Station (`reglages-station.html`), Avancé (`reglages-avance.html`), Appairage (`reglages-appairage.html`, et ses autres états `reglages-appairage-debut.html`, `-refuse.html`, `-relie.html`) |
| Enregistrements | Tous les récepteurs (`enregistrements.html`), puis un récepteur (`enregistrements-r1.html` à `-r3.html`) |
| Flux | Comparaison (`flux.html`), Qualité du signal (`flux-qualite.html`), Disponibilité (`flux-dispo.html`), Détail par récepteur (`flux-detail.html`) |
| Diagnostics | Bilan (`diagnostics.html`), Récepteurs, Réseau, Micro-ordinateur, Journaux (`diagnostics-*.html`) |
| Système | Machine (`systeme.html`), Programme, Récepteurs, Mises à jour, Sauvegardes, Disques et données, Arrêt et redémarrage (`systeme-*.html`) |

Les onglets suivent la décision du 11/11/2026 (État · Réglages · Enregistrements · Flux · Diagnostics ·
Système).

Une base peut avoir **jusqu'à 4 récepteurs**. Les maquettes en montrent 3 (Septentrio mosaic-X5, Unicore UM980,
Quectel LC29H) et une place libre « Ajouter un récepteur, 3 sur 4 branchés ».

L'accueil existe dans trois états :

- **normal** : tout diffuse ;
- **alerte** : signal affaibli au sud-ouest et liaison au hub instable ;
- **panne** : plus aucune diffusion, avec la cause et les boutons pour relancer la liaison ou lancer un diagnostic.

## Appairage avec le hub

Le sous-onglet **Réglages › Appairage** relie un récepteur au hub sans fichier à modifier, comme décrit dans
`docs/contrat-api/20-appairage.md` : la station envoie une demande, chacun affiche le même code
(`K7Q2-9XMP` dans l'exemple), l'administrateur du hub le compare et accepte. La page existe en quatre états,
reliés par une barre « Maquette, autres états » :

- **pas encore relié** : choix du récepteur, nom de base proposé, adresse du hub ;
- **en attente** : le code en grand, le temps qui reste (10 min), les étapes, ce que voit le hub ;
- **refusée** : le motif donné par l'administrateur et le bouton pour relancer ;
- **reliée** : le hub, la base, et ce que le hub a le droit de faire (jamais la mise à jour du récepteur
  d'office).

Le bouton « Appairage des récepteurs » de **Réglages › Station** mène à cette page.

## Repères du style

- Fond nuit (#0B0F14) et panneaux, ou thème clair ; titres en Bricolage Grotesque, texte en IBM Plex Sans,
  chiffres en IBM Plex Mono.
- Chaque constellation a une couleur **et une forme** : GPS rond, Galileo losange, GLONASS triangle,
  BeiDou carré.
- Trois états partout, avec un mot et une icône en plus de la couleur : « Diffuse » (vert), « À surveiller »
  (orange), « En panne » (rouge).

## Captures

Le dossier `captures/` contient des images des pages principales, au bureau (1440 px) et au téléphone (390 px),
dont l'accueil en anglais avec le thème clair (`bureau-normal-en-clair.png`).

## Refaire les pages

Les pages sont produites par les scripts de `generateur/` (Python 3, sans bibliothèque en plus) :

```bash
cd docs/maquettes/station-accueil/vigie/generateur
python3 build_all.py
python3 export.py ..
```

`build_all.py` fabrique les planches de l'outil de maquette, et `export.py` les transforme en pages autonomes
(`vigie.css` et `vigie.js` communs). La traduction anglaise est faite par `en.py`. Deux passages donnent
exactement les mêmes fichiers.

## Polices

Les polices sont dans `polices/` et les pages n'appellent rien sur Internet. Ce sont les fichiers d'origine,
non modifiés, sous licence SIL Open Font License 1.1 (texte à côté) : Bricolage Grotesque, IBM Plex Sans et
IBM Plex Mono. Origine et empreintes : `polices/README.md`.

## Limites

- Rien n'est relié à une vraie Station : les boutons (enregistrer, installer, redémarrer…) ne font rien.
