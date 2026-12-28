# Adoption d'un levé absolu (hub C)

Une position de base fausse rend fausses toutes ses corrections. Le hub juge donc chaque levé calculé avant
de le laisser devenir la **position de référence**. Le calcul et son résultat ne changent pas : le levé reste
lisible, avec ses avertissements. Seule son adoption est gardée, par le hub lui-même (`src/leve_adoption.c`) ;
la page montre la même décision.

## Règles

| Constat | Décision | Code de raison |
|---|---|---|
| Les deux calculs (GPS + Galileo, et GPS seul) s'écartent de plus de **5 cm**, en plan ou en hauteur | refus | `solutions_disagree` |
| Précision estimée au-delà de 5 cm, en plan ou en hauteur | refus | `sigma_too_high` |
| Écart entre les deux calculs de plus de 1 cm en plan ou 2 cm en hauteur | à confirmer | `solutions_differ` |
| Pas de second calcul, ou deux calculs strictement égaux (un seul système suivi : rien n'est contrôlé) | à confirmer | `check_missing` |
| Moins de 80 % des époques fixées | à confirmer | `few_fixed` |
| Nombre d'époques fixées inconnu | à confirmer | `fixed_unknown` |
| Précision estimée au-delà de 1 cm en plan ou 2 cm en hauteur | à confirmer | `sigma_high` |
| Précision estimée inconnue | à confirmer | `sigma_missing` |
| Rien de tout cela | accepté | |

Une valeur exactement au seuil est du bon côté. La raison la plus grave décide ; toutes sont dites. Le plan
est la distance horizontale (est et nord ensemble).

## Pourquoi ces seuils

- **1 cm et 2 cm** : la précision attendue d'un levé de 24 h avec une antenne calibrée (manuel, partie 6), et les
  seuils que le calcul emploie déjà pour avertir. Au-delà, le levé n'a pas la qualité promise, sans être
  forcément faux : c'est à l'opérateur d'en décider.
- **5 cm** : l'écart à partir duquel la surveillance du hub signale d'origine une base comme déplacée. Un levé
  dont les deux calculs diffèrent d'autant porte en lui l'écart que le hub signalerait ensuite. C'est aussi
  plusieurs fois l'erreur d'un rover RTK près de sa base (1 à 2 cm), qui s'y ajoute en entier. Le seuil ne suit
  pas le réglage de la surveillance : la relâcher ne doit pas ouvrir l'adoption.
- **80 %** : la part de solutions que la surveillance exige déjà pour conclure. Le PPP met d'ordinaire moins d'une
  heure à fixer : 80 % laisse cette mise en route à un levé de 6 h.

Peu d'époques fixées, ou une valeur absente, ne prouvent pas une position fausse. Un levé flottant de 24 h, ou un
récepteur GPS seul, peuvent être bons : les refuser les exclurait pour toujours. D'où la confirmation. L'écart entre
deux calculs des mêmes mesures est, lui, une contradiction : au moins un des deux est faux, rien ne dit
lequel, et aucune confirmation n'est proposée.

Un levé d'une heure s'écarte souvent de plusieurs centimètres en hauteur. Il peut être refusé : cette durée sert à
essayer, pas à poser une référence. Ces seuils n'ont pas été réglés sur les jeux d'essai.

## API

`POST /api/v1/surveys/{id}/adopt` `{"point": "arp", "confirm": true}` ; `confirm` est facultatif et vaut faux.

| Réponse | Code | Suite |
|---|---|---|
| 409 | `survey_confirm_required` | renvoyer avec `"confirm": true` après accord d'une personne |
| 409 | `survey_unreliable` | refaire un levé ; `confirm` n'y change rien |

Le corps porte `error` (texte complet en français), `error_en` (le même en anglais) et `reasons` (codes). Une page ou
un client plus ancien n'envoie pas `confirm` : il reçoit ce refus et affiche `error`, qui dit quoi faire. Rien n'est
changé dans la base. `GET /api/v1/bases/{mp}/surveys` ajoute `adoption_checks` : pour chaque levé calculé, par
numéro, `verdict` (`ok`, `confirm`, `refused`), `reasons`, `fr`, `en`.

Les contrôles d'avant restent : antenne changée, hauteur changée ([`point-reference.md`](point-reference.md)).
Une adoption confirmée est écrite au journal du hub, et avec sa raison dans le journal des bases s'il est allumé.

## Levés d'avant la mise à jour

Ils sont jugés au moment de l'adoption, sur leurs valeurs enregistrées. S'il en manque, ils sont à confirmer.
Une position **déjà adoptée** n'est ni retirée ni jugée de nouveau : la surveillance PPP de la base la contrôle.

## Autres voies qui écrivent la position

| Voie | Règle |
|---|---|
| Adoption de la moyenne PPP, bouton ou API | ne vient pas d'un levé ; ses propres gardes : [`adoption-ppp.md`](adoption-ppp.md) |
| Alignement sur le réseau, correction automatique de la surveillance | ne lisent aucun levé ; leurs propres contrôles |
| Position saisie (`PATCH /api/v1/bases/{mp}`) | inchangée : la personne donne des nombres, le hub ne sait pas d'où ils viennent (`ref_source` : `manual`) |
| Position annoncée par la Station (1005) | inchangée : elle vient du récepteur |
| `hubctl`, assistant et serveur MCP | aucune commande n'adopte un levé |
| Recalcul automatique d'un levé avec les produits finaux | ne change que le levé, jamais la position de la base |
| Commande `gnss-ppp survey` | écrit un fichier, jamais la base |

## Écart voulu avec le hub Rust

Le Rust adopte tout levé calculé. Déclaré dans `c/rtkc-hub/banc/ecarts_c.json` (`corps_c` : la confirmation ;
`champs` : `adoption_checks`). Essais : `make check-leve-adoption`, `make essai-point-reference`,
`make vigie-leve-check`.
