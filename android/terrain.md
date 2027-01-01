# Relevé de terrain sur Android

## Avant de partir

1. Choisir le récepteur et vérifier la hauteur d’instrument. Sur une installation neuve, le profil Centipède utilise `crtk.net`, le port 2101 et le montage NEAR. Les profils existants sont conservés.
2. Lire l’adresse et le mode de transport affichés au démarrage. La position GGA part vers le caster après confirmation. Le profil sur le port 2101 utilise une connexion sans chiffrement. Choisir le mode récepteur seul pour travailler sans corrections.
3. Dans **Relevé et carte**, sélectionner le projet puis la couche. Le bouton **+** propose notamment des modèles de haies, cours d’eau, bornes, parcelles et bassins.
4. Choisir le fond, puis les couches visibles. Le cadastre et les tracés de réseaux sont indicatifs. À partir du zoom 14, les deux couches de réseaux peuvent demander des données IGN pour la zone affichée. Un fond local MBTiles suspend ces requêtes cartographiques. Les corrections NTRIP ont leur propre interrupteur.

## Sur le terrain

- **Mesurer un point** accumule des observations. Vérifier les règles de mesure avant l’enregistrement.
- **À la canne** lance le premier sommet. Appuyer sur **+ Sommet** à l’arrêt. Se déplacer ensuite, puis appuyer sur **Mesurer**. Le bouton **−** retire le dernier sommet validé. **Tracé…** permet d’en choisir un autre à retirer. **Terminer** garde uniquement les sommets validés.
- **Auto…** sert à régler une cadence de mesure. Le passage au diagnostic suspend une collecte automatique en cours.
- Le bandeau flottant distingue RTK fixe, RTK flottant et position indisponible. Le compteur Galileo OSNMA demande un rapport récent du récepteur. Il décrit l’authentification des données de navigation annoncée par le récepteur. La qualité de position reste à contrôler séparément.
- Toucher le bandeau pour ouvrir l’assistant. Les questions sont traitées sur le téléphone. La consultation HTTPS du Hub demande un jeton d’appareil. Une connexion NTRIP anonyme ne suffit pas à identifier une session. Un signalement demande une confirmation distincte après prévisualisation.

## Parcelles

Dans **⋯ → Parcelles**, reprendre une surface mesurée ou construire son contour avec des points du projet, des coordonnées Lambert-93 ou des appuis longs sur la carte. Les contours de travail sont conservés dans le stockage privé de l’application, séparément des mesures. Exporter aussi ces surfaces avant de changer de téléphone. La copie du GeoPackage contient les relevés d’origine.

La découpe utilise deux points orientés. A se trouve à gauche et B à droite. Sans cible, la coupe passe par les deux points. Une surface cible déplace la coupe parallèlement. Si les deux surfaces sont saisies, leur somme doit correspondre au total à 0,01 m² près. Cette tolérance vérifie la saisie. Elle ne représente pas la précision du relevé. Les aires affichées sont projetées sur la grille Lambert-93. Une coupe qui créerait plusieurs morceaux disjoints est refusée.

Vérifier l’aperçu avant de confirmer. L’export des surfaces actives exclut les parents déjà découpés. Pour revenir en arrière, annuler les découpes dans l’ordre inverse.

| Échange | Contenu |
| --- | --- |
| GeoJSON, KML | Contours géographiques et attributs de travail |
| XML GML 3.2 | Contours en Lambert-93, sans validation administrative Télépac |
| ISOXML 4.3 | Noms et contours simples des objets de nature Parcelle, superficie entière en m² |

Pour un terminal acceptant cet échange, placer le fichier dans `TASKDATA/TASKDATA.XML` selon les instructions du constructeur. Tester sur une copie. L’application peut aussi relire un fichier ISOXML 4 autonome en UTF-8. Elle recalcule les surfaces, crée des copies et ignore les consignes de travail. Les trous, les limites multiples et les fichiers associés ne sont pas pris en charge. Aucun pilotage direct de machine.

## Hauteurs et vue 3D

Dans **⋯ → 3D**, choisir deux points A et B du même système pour lire la distance horizontale, le dénivelé B moins A et la pente. Sans hauteur connue, un point reste disponible en 2D. La vue ne reconstruit pas une surface entre les points.

La seconde entrée 3D ouvre un fichier LAS brut 1.2 à 1.4 ou XYZ à trois colonnes en mètres séparées par des espaces. Vérifier les unités et le référentiel avant toute interprétation. L’import conserve jusqu’à 30 000 points et l’affichage en présente jusqu’à 3 000. Le nuage externe reste séparé des relevés GNSS. Le format compressé LAZ et la capture par un capteur du téléphone ne sont pas pris en charge.
