# Protocole, amendement G : budget statistique, épisodes et intervalles de confiance

Amendement au protocole `protocole-2.md`, commité seul **avant le moindre calcul du sujet G**. Il fixe aussi la
façon dont **toutes** les comparaisons entre voies de la mission (sujets A, B, D) sont chiffrées.

## 1. Épisodes

Les fausses fixations sont rares et groupées. Elles sont comptées par **épisodes**, pas par époques : un
épisode est une suite d'époques fixées fausses d'un même rover sur une même voie, sans interruption de plus
de 60 secondes entre deux époques fausses. Chaque tableau donne les deux nombres (époques, épisodes) ; les
intervalles de confiance et les verdicts portent sur les **épisodes**. Toutes les fausses fixations sont
listées au rapport, épisode par épisode (jour, heure, rover, voie, durée, erreur).

## 2. Intervalles de confiance

Pour chaque comparaison entre voies et **pour chaque tranche de distance** : intervalle de confiance à 95 %
par **bootstrap sur les jours** (les jours sont tirés avec remise, tous les passages d'un jour tiré vont
ensemble ; jamais de passages mélangés). 10 000 tirages, graine notée au rapport, intervalle par les
centiles 2,5 et 97,5. Grandeurs : écart de taux d'époques fixées (VBS+ moins VRS, VBS+ moins base seule) et
écart du nombre d'épisodes de fausse fixation par 100 heures-rover.

Avec cinq jours par réseau, ces intervalles sont larges ; ils sont donnés tels quels. Un écart dont
l'intervalle contient zéro est dit **non établi**, quelle que soit sa valeur.

## 3. Puissance du banc

Pour la comparaison VBS+ contre VRS, sur chaque réseau et sur les deux réunis :

- nombre moyen d'épisodes par jour et par voie, et sa dispersion d'un jour à l'autre (variance observée
  rapportée à celle d'une loi de Poisson) ;
- **nombre de jours qu'il faudrait** pour établir un écart de 20 % du nombre d'épisodes de fausse fixation
  entre deux voies, avec une confiance de 95 % (test bilatéral) et une puissance de 80 %, en comptant la
  dispersion observée et l'appariement par jour (les deux voies voient les mêmes jours) ;
- le plus petit écart que les jours disponibles permettent d'établir avec la même confiance.

Le rapport dit en clair ce que les données permettent de conclure et ce qu'elles ne permettent pas. Il n'y a
pas de critère d'acceptation : c'est une mesure du banc lui-même.
