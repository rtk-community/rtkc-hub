# Protocole, amendement I : durée de service et bases écartées à tort qui s'accumulent

Amendement au protocole `protocole-2.md`, commité seul **avant le moindre calcul de cette confirmation**.
Décision du propriétaire du 24/11/2026 : confirmer, avec le même binaire pour les deux durées de chauffe, le
constat hors critère du § 7.4 du rapport (« après trois heures de service, le VBS+ fixe moins »).

## 1. Ce qui est déjà vu

Le constat vient de la comparaison de deux séries qui ne sortaient pas du même binaire : les passages du
sujet A (chauffe de quinze minutes, binaire du gel du second rover) et les rejeux du critère D4 avec la veille
livrée (chauffe de trois heures, binaire `vp_banc_d6`, code du commit `31efe1e5`). Chiffres vus : VBS+ fixé
30,1 % → 26,6 % dans le Languedoc, 18,4 % → 8,2 % en Alsace ; 229 et 213 bases écartées en quatre heures.

## 2. Ce qui est rejoué

- **Un seul binaire** : `vp_banc_d6` (empreinte SHA-256 commençant par `1d112a07c4456076`), celui de la série
  de trois heures, qui est gardée telle quelle (`d4-livree`, `d4-al-livree`).
- **Série nouvelle** : les mêmes passages (Languedoc : 27, 30, 31 octobre, 16 et 17 novembre, fenêtres de 04,
  08, 12 et 16 h, 240 passages ; Alsace du 18 novembre : 48 passages), mêmes options à la lettre (veille
  livrée, premier rover d'évaluation, lecture au fil de l'eau par quarts d'heure, SET1 à hauteur d'antenne
  ignorée), **sauf la chauffe : quinze minutes** au lieu de trois heures. La fenêtre notée est la même heure.
- Aucun jour nouveau. Trois tâches au plus.

## 3. Chiffres donnés

Pour chaque durée de chauffe et chaque région :

- bases écartées et bases revenues par la veille : pendant la chauffe, pendant l'heure notée, et le **nombre de
  bases hors service au début et à la fin de l'heure notée** (moyenne par passage) ;
- VBS+ : époques fixées, époques de fausse fixation, épisodes ; les mêmes pour la base seule et le VRS, qui
  servent de témoins (la veille ne les touche pas) ;
- l'écart « trois heures moins quinze minutes » avec son intervalle à 95 % par bootstrap sur les jours
  (Languedoc ; l'Alsace n'a qu'un jour) ;
- à part, sans calcul nouveau : le nombre de bases hors service au fil des exécutions de 24 heures du sujet F.

Contrôle rapporté : la série de quinze minutes de ce binaire comparée, passage par passage, à celle du
sujet A (autre binaire, lecture d'un bloc). Si elles sont égales, la comparaison du § 7.4 était juste ;
sinon l'écart est donné.

## 4. Verdict, fixé d'avance

| | Énoncé chiffré |
|---|---|
| **I1** constat **confirmé** | avec le même binaire, le VBS+ fixe au moins **2 points** de moins après trois heures qu'après quinze minutes, dans chacune des deux régions, et l'intervalle à 95 % du Languedoc ne contient pas zéro |
| constat **infirmé** | moins de 1 point d'écart dans les deux régions |
| sinon | **partiel**, dit région par région |
| **I2** cause confirmée | il y a en moyenne plus de bases hors service au début de l'heure notée après trois heures qu'après quinze minutes, et les deux témoins (base seule, VRS) bougent de moins de 0,5 point |

Ce n'est pas un critère d'acceptation : aucun réglage livré ne change. Le résultat sert au propriétaire pour
juger le service continu.
