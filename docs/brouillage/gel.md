# Gel de la mission « interférences et leurres » (04/12/2026)

Ce fichier accompagne le commit « gel : ». Le protocole (`docs/brouillage/protocole.md`) n'est pas modifié par ce
commit. À partir d'ici, plus rien ne bouge avant la fin de l'épreuve : ni le code, ni les seuils, ni les critères.
Aucun jour d'épreuve n'a été lu par le détecteur.

## Ce qui est gelé

| Objet | Valeur gelée |
|---|---|
| Dépôt et branche | `rtk-community/rtkc-hub`, `travail/interferences-leurres`, partie du `main` du 03/12/2026 |
| Code | `c_port/vbs-plus` à ce commit (détecteur `src/vp_brouillage.c`, injecteur `banc/vp_perturber.c`, banc) |
| Binaire de l'épreuve | `vp_banc` construit avec gcc-14 (`make CC=gcc-14`), empreinte SHA-256 `737826d66a97a70c8684551425bdf54825b88003d9b8907ff67dc6b5cb6f7ace` ; reconstruit de zéro à ce commit, il doit redonner cette empreinte |
| Seuils du détecteur | ceux de `vp_reglages_brouillage_defaut`, inchangés depuis le dernier état du réglage ; tableau « Réglages à geler » de `docs/brouillage/reglage.md` |
| Veille (indicateur B) | celle de `main` : bruit du filtre 6 mm, seuil en plan 2,5 cm (décision du propriétaire du 04/12/2026) |
| Graine de l'épreuve | 2412 (réglage : 2411) |
| Jours d'épreuve | 27, 30 et 31 octobre, 16 et 17 novembre 2026 (Languedoc) |
| Récepteurs | 8 bases et 20 rovers du Languedoc (liste du protocole) |
| Découpage et lecture | protocole, § 10 ; journées de 24 heures lues par tranches d'un quart d'heure (§ 12) |

## Contrôles au gel

- gcc-14 et clang-18, `-std=c23 -Wall -Wextra -Wpedantic -Werror` : aucun avertissement.
- 12 programmes d'essai verts (`t_brouillage` : 37 essais) ; ASan et UBSan ; fuzz (dont `fz_brouillage`).
- Mutation, une passe par module : détecteur, 122 mutants tués sur 150 après les essais ajoutés (28/11) ;
  injecteur, 137 sur 150 (04/12), 3 de plus sous ASan. Les survivants sont décrits un par un dans le journal.
- Le dernier état du réglage, rejoué sur cette base, donne les mêmes fichiers que le 28/11.
- La lecture par tranches d'une journée de 24 heures donne le même résultat que la lecture d'un bloc.

## Ce que le jour de réglage annonce (chiffres de réglage, pas des preuves)

- **T3 ne devrait pas être tenu** : un code qui dérive de 1 cm par minute sans la phase n'est presque pas vu
  (8 % sur les bases, 24 % sur les rovers). C'est une limite de construction du détecteur d'un récepteur seul.
- **T5 ne devrait pas être tenu** : 0,40 fausse alarme par récepteur et par jour hors époques manquantes (3,13 à
  la lettre) pour 0,1 visé ; et, côté bases, la veille livrée écarte des bases saines (2,5 par base et par jour
  sur le jour de réglage, bases hors service 35 % du temps).
- T1, T2 (sauf les séries L5, jugées avec la veille), T4 et T7 étaient tenus sur le jour de réglage.

L'épreuve est lancée une seule fois. Ses interruptions éventuelles sont notées dans
`docs/brouillage/epreuve-journal.md`.
