# Gel de la mission « veille et trois constellations » (30/11/2026)

> **Note du 04/12/2026.** Cette fiche décrit le code tel qu'il était gelé pour l'épreuve : la veille y valait 12 mm
> et 2,0 cm par défaut. Depuis, le propriétaire a refusé ce réglage et le code est revenu à 6 mm et 2,5 cm. Pour
> rejouer une exécution A ou C de l'épreuve avec le code d'aujourd'hui, ajouter
> `--reglage sigma_if_m=0.012 --reglage base_plan_m=0.020` ; l'exécution B est alors le défaut.

Ce fichier accompagne le commit « gel : ». Le protocole (`docs/reel/protocole-3.md`) n'est pas modifié par ce
commit. À partir d'ici, plus rien ne bouge avant la fin de l'épreuve : ni le code, ni les réglages, ni les
critères. Les jours d'épreuve (20, 21, 22, 24 et 25 novembre 2026) sont téléchargés **après** ce commit.

## Ce qui est gelé

| Objet | Valeur gelée |
|---|---|
| Code | `c_port/vbs-plus` à ce commit. Depuis le commit `592368a1` (contrôles complets verts : gcc-14 et clang-18 sans avertissement, essais, ASan et UBSan, fuzz), seuls le README et l'outil de lecture `reel/profils-bilan.py` ont changé |
| Binaire de l'épreuve | `vp_banc` construit avec gcc-14 (`make CC=gcc-14`), empreinte SHA-256 `c2c6ffc9f7eed571ea2a2bd042bd3c1ccf5150e4afeda016a2f75f554a0c5575` ; reconstruit de zéro, il redonne la même empreinte |
| Binaire de départ (non-régression) | `main` de `rtk-community/rtkc-hub` à `b3b9bf0d`, empreinte `158a521333644d99…` |
| Veille livrée (décision du propriétaire, pas un réglage) | bruit de mesure du filtre 12 mm, seuil en plan 2,0 cm |
| Ancienne veille (exécution B) | `--reglage sigma_if_m=0.006 --reglage base_plan_m=0.025` |
| Service complet (exécutions A et B) | `--constellations GERC` ; BeiDou dans le cœur réseau ; GLONASS servi par le VBS+ depuis la base d'ancrage jusqu'à 50 km |
| Service d'origine (exécution C) | sans option : GPS + Galileo |
| Premier rover d'évaluation | celui du dépôt, non modifié ; avec BeiDou, il porte les satellites sans chercher leurs entiers (`VP_ROVER1_ENTIERS`) ; il ne fixe jamais GLONASS |
| Second rover d'évaluation | réglages par défaut de `vp_rover2` : entiers BeiDou cherchés (sauf géostationnaires), repli sur GPS + Galileo, GLONASS flottant avec un code pesé deux fois moins |
| Profils de rover | G, GE, GEC, GER, à partir des mêmes mesures |
| Réseaux et passages | `reel/nord.stations`, `reel/idf.stations`, `reel/nord-idf.passages` (IGNP reste dans les réseaux) |
| Épreuve simulée | graine 2911, tous les scénarios, mailles de 30, 60 et 95 km, exécutions A et B |

## Ce que les jours de réglage ont réglé (et rien d'autre)

1. **Premier rover et BeiDou.** Avec les entiers de BeiDou, il fixait moins qu'à deux constellations : −5,5 points
   sur les 9 passages simulés calmes (graines 1 à 3). Avec BeiDou porté sans entiers : +0,6 point. C'est le seul
   réglage fait.
2. **Second rover** : rien n'a été changé après les jours de réglage.
3. **La veille** : rien (décision du propriétaire). Les voies VRS et VBS : rien.

## Critères d'outil au gel

- **S0** (rien ne change par défaut) : **tenu**. 23 passages (11 simulés, 12 réels du 14/11 à 04 h), fichiers
  identiques à ceux du binaire de départ pour les deux rovers, à réglage de veille égal.
- **S1** (ciel calme simulé, graines 1 à 3, 9 passages) : **tenu sur les voies de réseau** par les deux rovers
  (premier rover, VBS+ : GEC +0,6 point, GER +0,9 ; second rover : 99,3 % partout, aucune fausse fixation).
  **Pas tenu à la lettre sur la voie « base seule » pour le second rover avec BeiDou** : 3 époques comptées
  fausses (2 épisodes, à plus de 30 km, erreur en hauteur de 10,0 cm pour un seuil à 10 cm) contre 0 sans
  BeiDou. Le profil est mesuré quand même, comme le protocole le prévoit.

## Ce que les jours de réglage ont montré et qui n'est pas réglé

- **IGNP, base à horloge libre** : le VBS+ livré se dégrade quand IGNP est une base (passages idf-a et idf-c).
  Voir la précision du 30/11 dans le protocole et « Limites connues » du README de `c_port/vbs-plus`. Les
  critères E1, E4, E6 et E7 risquent de ne pas être tenus à cause de ces passages ; ce sera dit, et chaque
  lecture sera donnée aussi sans eux.
- **E3 sur un jour de réglage** (19/11, deux jeux de bases) : 15 exclusions avec l'ancienne veille, 11 avec la
  nouvelle. Le critère « au plus la moitié » ne serait pas tenu sur ce jour.
- **Passage sans données** : IGNP n'a pas de mesures le 23/11 vers 14 h (passage idf-b), 165 passages de
  réglage lus sur 168.

Ces chiffres de réglage ne sont pas des preuves. L'épreuve est lancée une seule fois.
