# Pays annoncé pour une base

Le pays déclaré est le code de trois lettres du champ `country`. Lors de la création d'une base
ou de son inscription, un code fourni est conservé. Une chaîne vide demande de laisser le pays
vide. Si le champ est omis et que la latitude et la longitude sont connues, le hub cherche un pays
sur sa carte locale. Une base sans position reste sans code. La ligne de la table NTRIP générée
par le hub laisse alors le champ vide. Un point issu de la transformation d'une base reprend le
pays de cette base. Les lignes d'un catalogue distant conservées telles quelles restent celles
du fournisseur.

## Corriger une ancienne fiche

Ouvrir **Bases**, choisir une base locale, puis **Réglages et accès**. Dans **Pays déclaré au
caster**, comparer le code enregistré à la proposition. **Utiliser** copie cette proposition
dans le champ. Seul **Enregistrer le pays** transmet le changement. On peut aussi saisir un
autre code ou effacer le champ. Cette action est disponible pour l'opérateur et l'administrateur.

Une lecture, une mise à jour du logiciel ou un changement de position ne modifient jamais un
pays déjà enregistré. La carte et ses filtres continuent à regrouper les points d'après leur
position. Le pays annoncé au caster reste une information distincte.

## Limites du calcul

La fiche demande `GET /api/v1/bases-extras?mountpoints=CODE`. Seul l'élément du nom demandé
reçoit `country_suggestion`, un code ou `null`. La liste normale ne calcule pas la distance aux
frontières. Le calcul réutilise en mémoire le fond mondial déjà livré, sans requête extérieure.

Le fond [Natural Earth](../../crates/hub/static/geo/SOURCES.md) est simplifié à 12 km. Le hub
laisse environ 20 km de marge autour des segments, côtes et contours intérieurs compris.
Ni les coordonnées invalides, ni la haute latitude au-delà de 85°, ni la bande voisine du
méridien de changement de date, ni une zone ambiguë ou sans fond lisible ne donnent de code.
Les petites îles et certains pays étroits peuvent ainsi rester sans proposition. Cette indication
géographique approximative ne définit aucune limite administrative.

Les identifiants du fond `ALD`, `PSX`, `SAH` et `SDS` sont respectivement rendus par les codes
`ALA`, `PSE`, `ESH` et `SSD` du [répertoire de l'ONU](https://unstats.un.org/unsd/methodology/m49/).
Les identifiants sans correspondance retenue restent vides.
