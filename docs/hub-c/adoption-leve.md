# Adoption d'un levé absolu (hub C)

Une position de base fausse rend fausses toutes ses corrections. Le hub juge donc chaque levé calculé avant
de le laisser devenir la **position de référence**. Le calcul et son résultat ne changent pas : le levé reste
lisible, avec ses avertissements. Seule son adoption est gardée, par le hub lui-même (`src/leve_adoption.c`) ;
la page montre la même décision.

## Règles

| Constat | Décision | Code de raison |
|---|---|---|
| Les positions retenues par les deux calculs (GPS + Galileo, et GPS seul) s'écartent de plus de **5 cm**, en plan ou en hauteur | refus | `solutions_disagree` |
| La position retenue s'écarte de plus de 5 cm de la dernière solution du même calcul | refus | `mean_disagrees` |
| Précision estimée au-delà de 5 cm, en plan ou en hauteur | refus | `sigma_too_high` |
| Écart entre les deux calculs de plus de 1 cm en plan ou 2 cm en hauteur | à confirmer | `solutions_differ` |
| Pas de second calcul, ou Galileo trop peu suivi pour en faire un vrai contrôle | à confirmer | `check_missing` |
| Position retenue à plus de 1 cm en plan ou 2 cm en hauteur de la dernière solution du même calcul | à confirmer | `mean_differs` |
| Levé d'une version plus ancienne, qui ne comparait pas la position retenue | à confirmer | `retained_unknown` |
| Aucun modèle d'antenne appliqué (antenne non déclarée, `ADVNULLANTENNA`, ou absente des fichiers ANTEX) | à confirmer | `antenna_no_model` |
| Moins de 80 % des époques fixées | à confirmer | `few_fixed` |
| Nombre d'époques fixées inconnu | à confirmer | `fixed_unknown` |
| Précision estimée au-delà de 1 cm en plan ou 2 cm en hauteur | à confirmer | `sigma_high` |
| Précision estimée inconnue | à confirmer | `sigma_missing` |
| Rien de tout cela | accepté | |

Une valeur exactement au seuil est du bon côté. La raison la plus grave décide ; toutes sont dites. Le plan
est la distance horizontale (est et nord ensemble).

## Ce qui est comparé

La position adoptée est celle que le calcul **retient** : la moyenne des solutions fixées quand au moins la moitié des
solutions le sont, sinon la dernière solution. C'est elle qui est jugée, par trois valeurs du résultat enregistré,
propres au hub C (le calcul de la position, lui, ne change pas) :

| Champ | Contenu |
|---|---|
| `check_retained_enu` | position retenue de GPS + Galileo moins celle de GPS seul : est, nord, haut, en mètres |
| `check_retained_minus_last_enu` | position retenue moins dernière solution du même calcul ; nul si la dernière solution est retenue |
| `galileo_share` | part des solutions où Galileo apporte au moins quatre satellites de plus que GPS seul, de 0 à 1 |

`check_ge_minus_g_enu`, l'écart des **dernières** solutions, reste comme dans le Rust. Il ne sert à la décision que pour
un levé d'une version plus ancienne, sans `check_retained_enu`. S'il dépasse 1 cm ou 2 cm, l'avertissement du calcul
reste affiché avec le levé.

Le second calcul n'est un contrôle que si `galileo_share` atteint 80 %. Quatre satellites suffisent à calculer une
position ; avec moins, les deux calculs n'en font presque qu'un. Part inconnue : un écart de moins de 0,1 mm sur les
deux axes compte comme une absence de contrôle.

## Pourquoi ces seuils

- **1 cm et 2 cm** : la précision attendue d'un levé de 24 h avec une antenne calibrée (manuel, partie 6), et les
  seuils que le calcul emploie déjà pour avertir. Au-delà, le levé n'a pas la qualité promise, sans être
  forcément faux : c'est à l'opérateur d'en décider.
- **5 cm** : l'écart à partir duquel la surveillance du hub signale d'origine une base comme déplacée. Un levé
  dont les deux calculs diffèrent d'autant porte en lui l'écart que le hub signalerait ensuite. Le seuil ne suit
  pas le réglage de la surveillance : la relâcher ne doit pas ouvrir l'adoption.
- **80 %** d'époques fixées, et 80 % d'époques avec Galileo : des choix prudents, pas des limites mesurées. La
  surveillance emploie aussi 80 %, mais pour autre chose : la part des solutions qui montrent une base déplacée.

Peu d'époques fixées, ou une valeur absente, ne prouvent pas une position fausse. Un levé flottant de 24 h, ou un
récepteur GPS seul, peuvent être bons : les refuser les exclurait pour toujours. D'où la confirmation. L'écart entre
deux calculs des mêmes mesures est, lui, une contradiction : au moins un des deux est faux, rien ne dit
lequel, et aucune confirmation n'est proposée.

Ces seuils n'ont pas été réglés sur les jeux d'essai.

## API

`POST /api/v1/surveys/{id}/adopt`

```json
{"point": "arp", "confirm": true,
 "expected_computed_at": "2026-12-01T10:00:00.123456+00:00", "expected_reasons": ["solutions_differ"]}
```

Seul `point` est obligatoire ; `confirm` vaut faux d'origine. `expected_computed_at` et `expected_reasons` disent quel
levé a été montré : le `computed_at` du levé et les `reasons` de son avis, repris tels quels de la liste (l'ordre des
raisons est libre). Un levé peut être recalculé tout seul, avec les produits finaux, entre l'affichage et l'accord : si
l'un des deux a changé, le hub répond 409 et n'adopte rien, même pour un levé sans reproche. La page de la base les
envoie toujours, puis montre le nouveau levé et ses raisons.

**Compatibilité** : un client qui n'envoie pas ces deux champs garde l'ancien comportement. Son `confirm` vaut alors
pour le levé tel qu'il est au moment de la demande, sans que le hub puisse vérifier ce qui a été lu. Les envoyer est
conseillé.

| Réponse | Code | Suite |
|---|---|---|
| 409 | `survey_confirm_required` | renvoyer avec `"confirm": true` après accord d'une personne |
| 409 | `survey_changed` | relire le levé (position et raisons), puis demander un nouvel accord |
| 409 | `survey_unreliable` | refaire un levé ; `confirm` n'y change rien |

Le corps porte `error` (texte complet en français), `error_en` (le même en anglais) et `reasons` (codes). Une page ou
un client plus ancien n'envoie pas `confirm` : il reçoit ce refus et affiche `error`, qui dit quoi faire. Rien n'est
changé dans la base. `GET /api/v1/bases/{mp}/surveys` ajoute `adoption_checks` : pour chaque levé calculé, par
numéro, `verdict` (`ok`, `confirm`, `refused`), `reasons`, `fr`, `en`.

Les contrôles d'avant restent : antenne changée, hauteur changée ([`point-reference.md`](point-reference.md)).
Une adoption confirmée et une adoption refusée sont écrites au journal du hub, avec le numéro du compte. L'accord et
sa raison sont aussi notés dans le journal des bases, s'il est allumé.

## Levés d'avant la mise à jour

Ils sont jugés au moment de l'adoption, sur leurs valeurs enregistrées. S'il en manque, ils sont à confirmer :
c'est le cas de tous les levés calculés avant l'ajout de `check_retained_enu`.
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

La comparaison du service PPP avec le Rust (`tools/compare_gnss_ppp_live.py`) admet, dans le résultat enregistré, ces
champs, `step_s` et la durée utile, après avoir vérifié leurs valeurs. Essai : `make essai-comparaison-leves`.
