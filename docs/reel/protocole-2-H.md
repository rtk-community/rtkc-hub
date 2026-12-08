# Protocole, amendement H : terme d'altitude de la troposphère du VBS+

Amendement au protocole `protocole-2.md`, commité seul **avant la moindre mesure de ce sujet**. Décision du
propriétaire du 24/11/2026 : mesurer le terme d'altitude sous un critère chiffré, y compris sur les passages
qui empirent. **Aucun réglage livré ne change** : l'option reste éteinte par défaut, quel que soit le résultat.

## 1. Ce qui est mesuré

L'option `--altitude` du banc, **telle qu'elle est** (aucune ligne de code changée pour ce sujet) : le VBS+
tient compte de l'altitude quand il étend la part non dispersive (troposphère) entre ses bases et le rover.
Sans elle, au bord d'un réseau en relief, il extrapole comme si tout était à la même altitude.

## 2. Ce qui est déjà vu, et ce qui ne l'est pas

Déjà vu (rapport, § 6.4) : l'option a été jouée sur les **75 passages du Languedoc où le VBS+ avait un
épisode** de fausse fixation. Résultat connu : épisodes 84 → 51 (premier rover) et 162 → 89 (second rover) ;
6 et 15 passages avec plus de fausses fixations ; pour le premier rover, 316 époques ajoutées dans les
passages pires pour environ 1 670 retirées dans les autres. Sur l'Alsace du 14 novembre (mission précédente) :
407 → 396 époques, deux passages pires.

Ce choix de 75 passages était **biaisé en faveur du remède** : les 285 autres passages n'avaient aucune
fausse fixation du VBS+, ils ne peuvent donc que rester égaux ou empirer, et ils n'ont pas été joués. Jamais
vu non plus : l'Alsace du 18 novembre avec cette option. C'est ce que ce sujet mesure.

Les seuils ci-dessous sont donc écrits **en connaissant** les chiffres des 75 passages. Ce qui reste ouvert,
c'est ce que font les 285 autres passages et l'Alsace du 18 novembre.

## 3. Jours, réseaux, réglages

- Languedoc : les **360 passages** du sujet A (27, 30, 31 octobre, 16 et 17 novembre ; six fenêtres ; les
  douze passages de `reel/languedoc.passages`), les deux rovers d'évaluation, chauffe de quinze minutes, SET1
  à hauteur d'antenne ignorée.
- Alsace du 18 novembre : les **72 passages** du sujet B, les deux rovers.
- Aucun jour nouveau. Réglages livrés gelés ; second rover gelé (`72e3ab2a`) ; seule différence : `--altitude`.
- **Référence et même binaire.** La référence est la série du sujet A (binaire du gel du second rover). Le
  rejeu avec l'option se fait avec le binaire final (`vp_banc_d7`). Avant tout rejeu avec l'option, ce
  binaire rejoue **sans** l'option une fenêtre par jour (04 h : 60 passages du Languedoc) et 12 passages
  d'Alsace : si les compteurs des quatre voies et des deux rovers sont égaux à ceux de la référence sur tous
  ces passages, la référence est gardée ; sinon toute la référence est rejouée avec le binaire final avant de
  conclure.
- Trois tâches au plus.

## 4. Critères

Comptés sur le VBS+, pour **chacun** des deux rovers d'évaluation, avec l'option contre sans l'option.

| Critère | Énoncé chiffré | Jugé sur |
|---|---|---|
| **H1** gain | épisodes de fausse fixation : **au moins 30 % de moins** | Languedoc, 360 passages |
| **H2** la règle | **aucun passage** avec plus d'époques de fausse fixation (déjà connu comme non tenu : 6 et 15 passages) | Languedoc et Alsace |
| **H3** passages qui empirent, en nombre | **au plus 5 % des passages** ont plus d'époques de fausse fixation (18 sur 360) | Languedoc |
| **H4** passages qui empirent, en poids | les époques de fausse fixation **ajoutées** dans les passages qui empirent font **au plus un quart** de celles **retirées** dans les passages qui s'améliorent | Languedoc |
| **H5** époques fixées | pas plus de **0,5 point** de moins | Languedoc |
| **H6** réseau sans relief | pas plus d'épisodes au total, et au plus 5 % de passages qui empirent (3 sur 72) | Alsace, 18 novembre |

Rapporté sans critère : la pire aggravation d'un passage ; la liste de tous les passages qui empirent (avant,
après, rover, régime du VBS+) ; l'écart d'épisodes par tranche de distance avec son intervalle à 95 % par
bootstrap sur les jours (`protocole-2-G.md`) ; les époques de fausse fixation en plus des épisodes.

## 5. Verdict, fixé d'avance

- H2 est dit à part : s'il n'est pas tenu, le terme **ne passe pas la règle** de la mission et ne peut pas
  devenir un réglage livré sans une décision du propriétaire.
- Le terme est dit **proposable** si H1, H3, H4, H5 et H6 sont tenus pour les deux rovers ; **proposable pour
  un rover seulement** si un seul les tient ; **à reprendre** sinon.
- Dans tous les cas, l'option reste éteinte par défaut.
