# Protocole, amendement « LACA » : une base sans coordonnée publiée sur trois jours

Amendement au protocole `protocole-2.md`, commité seul le 23/11/2026, **avant d'avoir regardé le moindre
résultat du réseau d'épreuve**.

## Le fait

Au lancement du rejeu du Languedoc, la construction des passages a échoué : la base **LACA** (Lacaune) n'a
pas de coordonnée dans la combinaison hebdomadaire publiée par le RGP pour les semaines des jours 300, 303
et 304 (les trois jours calmes). Vérifié sur l'archive : LACA est absente de toutes les combinaisons
hebdomadaires du 30 septembre au 28 octobre 2026, et présente à partir de celle du 4 novembre. Elle a
pourtant des mesures ces trois jours (96 fichiers par jour), avec le même récepteur et la même antenne
(mêmes numéros de série) qu'aux jours 320 et 321. Ses coordonnées publiées des semaines du 4, du 8 et du
18 novembre s'accordent à 2 mm près.

La campagne a été arrêtée aussitôt. Quelques passages sans LACA parmi leurs bases ont eu le temps d'être
joués (avec le binaire gelé) ; **aucun résultat n'a été ouvert**, seuls les messages d'erreur ont été lus.

## La décision

1. Pour les jours 300, 303 et 304, LACA prend la **coordonnée publiée de la première semaine où elle
   figure** (combinaison du 4 novembre 2026), rangée dans un fichier de complément à côté des coordonnées du
   jour. Toutes les autres stations gardent la coordonnée de la semaine du jour, comme le veut le protocole.
   Le réseau, les passages, les jours et les critères ne changent pas.
2. **Vérification par mesure, avant d'ouvrir les résultats des voies** : sur chacun des trois jours, la
   position de LACA mesurée depuis les sept autres bases (passages de jackknife de LACA, voie « base
   seule », époques fixées du premier rover) est comparée à cette coordonnée. Si l'écart moyen dépasse
   **2 cm en plan ou 4 cm en hauteur** sur un des trois jours, la coordonnée est tenue pour non valable ce
   jour-là, et le repli du point 3 s'applique à ce jour.
3. **Repli** (seulement si la vérification échoue) : le jour concerné est joué sans LACA, avec les sept autres
   bases pour tous les passages, et sans jackknife ce jour-là (il faut huit bases pour retirer l'une d'elles) ;
   les passages de pannes du jour 303 remplacent alors LACA par BANN.
4. Les passages de jackknife de LACA des jours 300, 303 et 304 sont marqués dans le rapport : leur vérité
   n'est pas celle de la semaine du jour.

Le rapport donne les écarts mesurés au point 2.
