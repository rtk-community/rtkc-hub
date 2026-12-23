# Reprendre le catalogue d’un site

L’outil `mh-sites` applique localement une photographie ou un événement d’une origine fixée par l’exploitant. Il ne se connecte à aucun site, ne publie rien et ne crée aucune source. Son entrée doit provenir d’un transport authentifié et autorisé. Le champ `origine` contrôle la cohérence du document, il ne prouve pas l’identité de l’émetteur.

Construire le programme avec `make build/mh-sites` depuis `c/rtkc-hub`. Réserver à chaque couple site et origine un dossier privé accessible à son seul propriétaire sur un système de fichiers local. L’outil verrouille le dossier à chaque commande. Chaque commande est indépendante.

```sh
mkdir -m 700 etat-nord
build/mh-sites etat-nord EST NORD 300 recevoir < photo.json
build/mh-sites etat-nord EST NORD 300 statut
build/mh-sites etat-nord EST NORD 300 table
build/mh-sites etat-nord EST NORD 300 retirer
build/mh-sites etat-nord EST NORD 300 autoriser
```

- Les deux noms doivent différer. Une origine ne peut pas écraser l’état d’une autre ou celui du site local. Avant toute réception, le dossier est vide.
- La durée de validité se règle localement entre 1 et 86 400 secondes. Conserver la même durée et une horloge système correcte. La date de collecte vient de l’horloge de l’origine, en secondes entières : une avance d’au plus 2 secondes sur l’horloge locale est admise, pour `recevoir` comme pour `table`. Au-delà, l’événement est refusé avec le code 1. Un événement accepté en avance reste valide au plus 2 secondes de plus que la durée réglée, et `statut` affiche alors un âge de 0. L’âge porte sur la collecte à l’origine et ne démontre aucunement la fraîcheur des corrections.
- `recevoir` lit un objet JSON avec exactement cinq champs. Le champ `type` vaut `photo` ou `delta`, `origine` reprend le nom explicite, `sequence` est un entier strictement positif qui croît à l’origine et survit à son redémarrage, `collecte` donne l’heure de collecte en secondes Unix et `points` associe chaque point fixe à sa ligne STR. Un delta retire un point avec la valeur JSON `null`. Les clés en double, les flux virtuels, les noms incohérents, les lignes multiples et les trames de données dans le catalogue sont refusés. Une photo vide est un retrait global explicite.
- Après une lacune de séquence ou une péremption, attendre une photo complète au moins aussi récente que la dernière séquence manquante. Les doublons ne prolongent pas la validité. Pour revenir à un contenu antérieur, émettre une nouvelle photo de ce contenu avec une séquence supérieure et une date de collecte valide.
- `retirer` bloque les nouvelles lectures de table. Une lecture déjà commencée restitue l’instantané acquis sous verrou. Elle peut finir après le retrait si son consommateur est lent. Pour une révocation immédiate, interrompre aussi le consommateur et retirer sa copie. Les mises à jour restent possibles, sans annulation du retrait. `autoriser` lève la suspension mais ne contourne ni la péremption ni une lacune. `statut` donne la dernière séquence, la séquence à rattraper, le retrait, l’effectif et l’âge, sans reproduire les lignes STR.
- `table` restitue le corps du catalogue utilisable par [mh-amonts](mh_amonts.md). Conserver le code de retour du producteur, le marqueur de fin, la date d’origine et la priorité de chaque partenaire. Ne remplacer une copie précédente que sur succès. L’écriture d’une nouvelle copie ne remet pas l’âge de collecte à zéro. Utiliser l’âge déclaré à partir de la date d’origine.
- L’état est privé et plafonné à 16 Mio, le catalogue à 8 Mio et 65 536 points. Un remplacement est préparé avant publication. Une interruption peut laisser une copie temporaire privée ignorée à la reprise. Ne pas modifier le fichier d’état à la main.

| Code | Signification |
|---|---|
| 0 | Opération acceptée |
| 1 | Document, accès, codage ou écriture en erreur |
| 2 | Événement ancien ou déjà pris en compte |
| 3 | Photographie requise |
| 4 | Site retiré localement |

`make essai-sites` rejoue deux récepteurs de catalogue et une origine, sans liaison réelle. Il vérifie aussi les deux bords de l’avance d’horloge admise (2 secondes acceptées, 3 refusées). L’acheminement des événements, la reconvergence en temps réel et la continuité d’une session rover relèvent d’un banc séparé.
