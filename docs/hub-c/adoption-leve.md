# Adoption d'un levé absolu (hub C)

Une position de base fausse rend fausses toutes ses corrections. Le hub juge donc chaque levé calculé avant
de le laisser devenir la **position de référence**. Le calcul et son résultat ne changent pas : le levé reste
lisible, avec ses avertissements. Seule son adoption est gardée, par le hub lui-même ; la page montre la même
décision.

La règle est la **règle N** du levé absolu, la même fonction pour le hub, la Station et le script
qui juge l'épreuve : `mh_leve_controler`, `src/leve_controle.c` ([`leve-partage.md`](leve-partage.md)). La liste de ses
raisons est fermée, et n'existe qu'à un endroit : `src/leve_controle_raisons.def`.

## Règles

« 1 cm / 2 cm » : en plan / en hauteur ; « 5 cm » : l'un ou l'autre. Une valeur exactement au seuil est du bon côté. La
raison la plus grave décide ; toutes sont dites. Le plan est la distance horizontale (est et nord ensemble).

| | Constat | À confirmer | Refusé |
|---|---|---|---|
| N1 | antenne vide ou `ADVNULLANTENNA` ; absente de la table ; table sans l'antenne d'aucun satellite employé, ou pas de table | | `antenna_missing` ; `antenna_not_in_table` ; `satellite_antennas_missing` |
| N1 | satellites écartés du calcul, faute d'antenne dans la table | plus de 3 (**provisoire**) : `satellites_excluded` | |
| N2 | antenne, radôme, numéro, hauteur ou récepteur changés pendant les mesures ; antenne déclarée autre que celle annoncée, sans confirmation qu'elle était en place | | `equipment_changed` ; `antenna_differs_from_file` |
| N3 | jours lus **dans** les orbites, horloges et biais différents des jours mesurés ; produits rapides et finaux mélangés | | `products_other_day` ; `products_mixed` |
| N4 | durée : la plus courte de celle des mesures et de celle du calcul retenu | moins de 23 h : `short_session` | moins de 12 h : `too_short` |
| N4 | pas du calcul : une époque toutes les 30 s, ou 60 s | | plus de 60 s : `interval_not_supported` |
| N4 | part des époques présentes qui ont une solution dans le calcul retenu | | moins de 95 % : `incomplete_solution` |
| N5 | plus grand trou, dans les mesures ou dans le calcul retenu, sans le début ni la fin | plus de 2 h : `long_gap` | |
| N6 | époques avec au moins 5 GPS à deux fréquences, code et phase | moins de 95 % : `few_dual_gps` | moins de 80 % : `too_few_dual_gps` |
| N7 | GPS + Galileo contre GPS seul, positions retenues | plus de 1 cm / 2 cm : `solutions_differ` ; pas de second avis : `no_second_opinion` | plus de 5 cm : `solutions_disagree` |
| N8 | moyenne fixée contre dernière solution, si la moyenne est retenue | plus de 1 cm / 2 cm : `mean_differs` | plus de 5 cm : `mean_disagrees` |
| N9 | première contre seconde moitié des mesures | plus de c : `halves_differ` ; une moitié sans solution : `half_missing` | plus de 5 cm : `halves_disagree` |
| N9 | les 4 dernières heures calculées seules contre la position retenue | plus de 2 cm en plan ou en hauteur (**provisoire**) : `end_differs` ; pas de solution : `end_missing` | |
| N10 | précision estimée | plus de 1 cm / 2 cm : `sigma_high` ; absente : `sigma_missing` | plus de 5 cm : `sigma_too_high` |
| N11 | étalonnage sans le bon radôme ; sans L1 ou L2 | `radome_not_calibrated` ; `calibration_incomplete` | |
| N12 | mesures venant d'une base voisine (Station seulement) | | `neighbour_data` |
| N13 | position à plus de 10 m, à plat, de la position autonome du récepteur (Station seulement) | inconnue : `autonomous_unknown` | `far_from_autonomous` |

Une valeur inconnue ou absurde compte comme la pire possible, sauf là où le tableau demande une confirmation (N7, N9, N10,
N13). N12 et N13 viennent de la Station : le hub, qui ne sait pas, répond « sans objet », sans effet.

**c** (N9) sera réglé par l'épreuve, entre 1 et 2 cm en plan et 2 et 3 cm en hauteur. En attendant, le hub emploie la
borne la plus sévère, 1 cm et 2 cm : valeur **provisoire**, à un seul endroit (`MH_LEVE_C_PLAN_M`, `MH_LEVE_C_HAUT_M`).

**Fin des mesures** (N9) : une antenne déplacée après la coupure du milieu change peu les deux moitiés. Les 4 dernières
heures seules le montrent mieux. Le seuil est **provisoire** lui aussi, à un seul endroit (`MH_LEVE_FIN_M`) : 2 cm, choisi
sur des ciels fabriqués, plus calmes que le vrai, et à régler sur de vraies journées. **Un déplacement dans les dernières
heures peut rester invisible** : dans ces essais, une antenne montée de 5 cm, ou même de 10 cm, à 23 h ne se voit pas.
Ne pas toucher à l'antenne avant la fin du levé, et refaire un levé en cas de doute.

**La part d'époques fixées n'est pas une raison.** Elle est affichée avec le résultat. Une bonne journée peut n'avoir que
quelques pour cent d'époques fixées ; demander une confirmation à chaque fois cacherait les vrais avertissements.

## La base d'aujourd'hui

Un levé peut être bon et ne plus être celui de la base. Le hub compare donc aussi le levé à la base telle qu'elle est,
à chaque lecture de la liste et à l'adoption, par la même fonction (`juger_leve`, `src/routes_survey.c`) :

| Constat | À confirmer | Refusé |
|---|---|---|
| base archivée | | `base_archived` : la réactiver d'abord |
| modèle d'antenne changé depuis le levé | | `antenna_changed_since` |
| antenne déclarée déplacée ou remplacée après le début du levé | `antenna_moved_since` | |
| hauteur d'antenne changée depuis le levé | ARP et centre de phase : `antenna_height_changed` | repère au sol : `marker_height_changed` |
| distance à la référence actuelle ou à la dernière 1005 | plus de 10 m : `far_from_base`, avec la plus grande distance | plus de 50 km de **tout** ce que le hub sait : `too_far_from_base` |

**10 m** : la distance déjà employée pour la position du récepteur seul (N13). Une position grossière, fausse de quelques
mètres, ne demande rien. **50 km** : une position d'appairage arrondie au centième de degré est fausse de 1 km au plus, au
dixième de degré de 10 km au plus ; elle demande un accord, jamais un refus. Une 1005 vide, au centre de la Terre, ne
compte pas. Une hauteur déclarée après un levé fait sans elle n'est pas un changement.

## Ce qui est mesuré

La position adoptée est celle que le calcul **retient** : la moyenne des solutions fixées quand au moins la moitié des
solutions le sont, sinon la dernière solution. Pour chaque levé, le hub fait maintenant deux calculs de plus, sur les deux
moitiés des mesures, avec les mêmes satellites que le calcul retenu ; la coupure est la première époque à partir du
milieu (12 h pour une journée entière), et elle est dans les deux moitiés. Une antenne qui a bougé vers le milieu se voit
là, et nulle part ailleurs avec un récepteur GPS seul. Un troisième calcul, sur les 4 dernières heures seules, montre un
déplacement plus tardif (environ un dixième de temps de calcul en plus).

Le résultat enregistré porte, en plus des champs du calcul :

| Champ | Contenu |
|---|---|
| `mesures_n` | tout ce que juge la règle N, valeur par valeur ; `null` : inconnu ; `sans_objet` : ne se pose pas au hub |
| `check_retained_enu` | position retenue de GPS + Galileo moins celle de GPS seul : est, nord, haut, en mètres |
| `check_retained_minus_last_enu` | position retenue moins dernière solution du même calcul ; nul si la dernière solution est retenue |
| `satellites_without_antenna` | satellites écartés du calcul : ils ont orbite et horloge, mais pas d'antenne dans la table, ou une antenne aux valeurs impossibles ; absent si aucun. Les avertissements nomment aussi ceux des autres calculs du levé |
| `warnings_text` | les avertissements de `warnings`, avec un code et deux langues : `code`, `fr`, `en` ; `warnings` reste en français, sans code. Un levé plus ancien ne l'a pas |
| `step_s` | pas moyen des solutions, en secondes, lacunes ignorées ; `null` : cadence irrégulière ou moins de trois solutions |
| `hours` | durée utile : solutions × `step_s`, au plus la session ; `null` quand `step_s` l'est, et un avertissement dit pourquoi |

`check_ge_minus_g_enu`, l'écart des **dernières** solutions, reste comme avant. Il ne sert à la décision que pour un levé
d'une version plus ancienne, sans `check_retained_enu`.

**Second avis** : N7 n'en a un que si 80 % des époques ont au moins quatre Galileo à deux bandes **ayant un biais de
phase** dans les produits, et si le calcul GPS + Galileo en a **vraiment employé** au moins quatre, avec la phase de deux
bandes, dans 80 % des époques calculées : un Galileo observé sans orbite, sans horloge ou sans antenne ne compte pas. Un récepteur GPS seul, ou Galileo E1/E5b (CODE ne publie pas de biais E5b), n'en a donc
jamais. Le calcul GPS seul doit couvrir lui aussi 80 % des époques calculées : sans les orbites ou les horloges GPS, il ne
confirme rien. Deux positions exactement égales n'en font pas un non plus : c'est le même calcul fait deux fois.

**Heures des mesures** : le calcul et la règle gardent une époque à moins d'une demi-seconde de son pas ; les pas perdus
pour cette raison sont dits dans les avertissements du levé (`epochs_off_time`).

**Produits** : les jours sont lus dans les dates des fichiers, pas dans leur nom. CODE ferme ses orbites et ses biais à 0 h
du lendemain, compris : ce jour-là n'est pas compté. Une date illisible, ou un fichier vide, donne des jours inconnus,
donc un refus. Des produits sans fichier de biais (IGS) ne sont pas refusés pour cela : il manque alors le second avis. Une
famille qui ne se lit pas dans le fichier ne prouve pas un mélange.

**Produits entiers** : avant le calcul, le hub vérifie que les orbites, les horloges et les biais de chaque jour vont du
début à la fin du levé, sans trou de plus de 15 minutes. Sinon il essaie la famille suivante, puis attend : l'état du levé
dit ce qui manque. Un fichier téléchargé trop court est effacé et repris à l'essai suivant ; un fichier déposé à la main
n'est jamais effacé. Trente jours après la fin du levé, il échoue avec cette raison.

**Heure des mesures** : une mesure compte si son heure est à moins d'une demi-seconde de celle du pas (30 s), dans la règle
comme dans le calcul. Quand un pas a une mesure à l'heure exacte, le calcul prend celle-là.

**Panne du calcul** (disque plein, par exemple) : le levé est repris après 5 min, 30 min puis 2 h tant que l'enregistrement
existe, et son état le dit ; après trois reprises, il échoue. Un enregistrement introuvable ou un calcul sans solution
échoue tout de suite.

**Antenne** : celle notée au lancement du levé, avant ses mesures ; elle était donc en place. Une base qui diffuse
`ADVNULLANTENNA` et dont l'antenne réelle est déclarée au hub n'est pas refusée pour cette différence.

**Cadences acceptées** : le calcul prend les mesures à 0 et 30 s de chaque minute. Conviennent les cadences qui en donnent une
toutes les 30 s (1, 2, 3, 5, 6, 10, 15 et 30 s, et plusieurs mesures par seconde) ou toutes les 60 s (4, 12, 20 et 60 s).
Les autres (25, 40, 45, 90 s…) laissent plus d'une minute entre deux époques communes : la position serait fausse de
plusieurs décimètres.

**Base plus lente que 30 s** : la durée compte une époque par pas (60 s, par exemple). Si la cadence change pendant les
mesures, elle compte 30 s par époque, donc plutôt trop peu.

## Pourquoi ces seuils

- **1 cm et 2 cm** : des seuils de contrôle entre calculs, ceux que le calcul emploie déjà pour avertir. Ce n'est pas une
  précision annoncée : celle du levé n'est pas encore mesurée. Au-delà, c'est à l'opérateur d'en décider.
- **5 cm** : l'écart à partir duquel la surveillance du hub signale d'origine une base comme déplacée. Le seuil ne suit
  pas le réglage de la surveillance : la relâcher ne doit pas ouvrir l'adoption. Un tel écart entre deux calculs est une
  contradiction : au moins un des deux est faux, rien ne dit lequel, et aucune confirmation n'est proposée.
- **Antenne** : sans étalonnage, la hauteur est fausse de plusieurs centimètres, et rien dans le calcul ne le montre.
- **Antennes de satellite** : sans elles, l'erreur de hauteur peut dépasser 10 cm, et les deux calculs la partagent. Une
  table qui ne contient que des antennes de réception fait donc refuser le levé. S'il ne manque que quelques satellites,
  ils sont écartés du calcul, comptés et nommés dans les avertissements. Au-delà de trois, le levé est à confirmer et la
  table est à mettre à jour. Trois est un seuil **provisoire**, à un seul endroit (`MH_LEVE_ECARTES_MAX`) : c'est ce que
  donnent des lancements plus récents que la table (Galileo part par deux, GPS un par un).

### Valeurs vues pour le seuil des 4 dernières heures

Ciels entièrement fabriqués (`tools/essai_leve_journee.py --tableau`), 24 h à 30 s, GPS + Galileo sauf mention, en mm ;
bruit fort : 1 m sur le code, 5 mm sur la phase. Écart entre les 4 dernières heures seules et la position retenue :

| Bonnes journées | Nombre | En plan | En hauteur |
|---|---|---|---|
| bruit d'origine | 6 | 0 à 2 | 0 à 6 |
| bruit fort | 6 | 2 à 5 | 1 à 10 |
| bruit fort, GPS seul | 3 | 2 à 4 | 0 à 4 |

| Antenne déplacée (bruit fort) | 5 cm, en haut | 5 cm, à l'est | 10 cm, en haut | 10 cm, à l'est |
|---|---|---|---|---|
| à 16 h | 4 / 48, vu | 39 / 6, vu | 4 / 99, vu | 79 / 10, vu |
| à 18 h | 4 / 49, vu | 54 / 2, vu | 5 / 101, vu | 84 / 13, vu |
| à 20 h | 5 / 51, vu | 52 / 4, vu | 5 / 100, vu | 102 / 5, vu |
| à 22 h | 7 / 22, vu | 27 / 52, vu | 10 / 42, vu | 41 / 86, vu |
| à 23 h | 6 / 10, **non vu** | 23 / 53, vu | 8 / 19, **non vu** | 39 / 64, vu |

Chaque case : écart en plan / en hauteur, et si `end_differs` sort. La plus mauvaise des bonnes journées est à 10 mm, le
plus petit déplacement visible à 22 mm : 2 cm les sépare, sans marge pour un vrai ciel. À 23 h, une antenne montée n'est
vue par aucun contrôle.

Ces seuils n'ont pas été réglés sur les jeux d'essai.

## API

`POST /api/v1/surveys/{id}/adopt`

```json
{"point": "arp", "confirm": true,
 "expected_computed_at": "2026-12-01T10:00:00.123456+00:00", "expected_reasons": ["solutions_differ"],
 "expected_frame": "ETRF2000"}
```

Seul `point` est obligatoire ; `confirm` vaut faux d'origine. `expected_frame` est le repère affiché (`frame` de la liste).
`expected_computed_at` et `expected_reasons` disent quel
levé a été montré : le `computed_at` du levé et les `reasons` de son avis, repris tels quels de la liste (l'ordre des
raisons est libre). Un levé peut être recalculé tout seul, avec les produits finaux, entre l'affichage et l'accord : si
l'un des trois a changé, le hub répond 409 et n'adopte rien, même pour un levé sans reproche. La page de la base les
envoie toujours, puis montre le nouveau levé et ses raisons. Le levé est relu et gardé en l'état jusqu'à l'écriture : un
recalcul arrivé pendant la demande est vu aussi.

**Compatibilité** : un client qui n'envoie pas ces champs garde l'ancien comportement. Son `confirm` vaut alors
pour le levé tel qu'il est au moment de la demande, sans que le hub puisse vérifier ce qui a été lu. Les envoyer est
conseillé.

| Réponse | Code | Suite |
|---|---|---|
| 409 | `survey_confirm_required` | renvoyer avec `"confirm": true` après accord d'une personne |
| 409 | `survey_changed` | relire le levé (position et raisons), puis demander un nouvel accord |
| 409 | `survey_unreliable` | suivre le conseil écrit dans `error` ; `confirm` n'y change rien |

Le corps porte `error` (texte complet en français), `error_en` (le même en anglais) et `reasons` (codes). Une page ou
un client plus ancien n'envoie pas `confirm` : il reçoit ce refus et affiche `error`, qui dit quoi faire. Rien n'est
changé dans la base. `GET /api/v1/bases/{mp}/surveys` ajoute `adoption_checks` : pour chaque levé calculé, par
numéro, `verdict` (`ok`, `confirm`, `refused`), `reasons`, `fr`, `en`, et après un refus `advice_fr` et `advice_en`. L'avis est
celui de l'ARP ; `points` porte celui des autres points quand il est différent.

Une adoption confirmée et une adoption refusée sont écrites au journal du hub, avec le numéro du compte. L'accord et
sa raison sont aussi notés dans le journal des bases, s'il est allumé.

**Avant de lancer** : `launch_checks`, dans la même liste, dit ce qui empêchera déjà d'adopter un levé lancé maintenant :
`antenna_missing`, `antenna_not_in_table`, `radome_not_calibrated`, `interval_not_supported`, avec `verdict`, `fr` et `en`.
Le champ est absent s'il n'y a rien à dire. `POST /api/v1/bases/{mp}/surveys` lance quand même le levé, et répond la même
liste dans `warnings`. La page le montre au-dessus du bouton, et demande un accord si le levé est déjà perdu. L'antenne n'est
cherchée que si la table est chargée ; la cadence est estimée sur les deux dernières heures de contrôle de qualité, et n'est
signalée que si elle est nettement différente de 30 et de 60 s.

**Sur la fiche** : un levé plus ancien que le dernier reste montré, avec ses dates et ses boutons, quand il est mieux jugé que
lui. Un essai court ne cache donc pas un bon levé.

## Levés d'avant la mise à jour

Tous les levés calculés avant cette version sont à confirmer ; ils sont refusés si les deux calculs s'écartent de plus de
5 cm, si la précision estimée dépasse 5 cm, ou s'ils ont été calculés sans modèle d'antenne. Ils sont jugés au moment de
l'adoption, sur leurs valeurs enregistrées, avec la raison `older_version`.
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
`champs` : `adoption_checks`, `launch_checks` et `warnings`). Essais : `make check-leve-adoption`, `make check-leve-partage`,
`make essai-point-reference`, `make vigie-leve-check`.

La comparaison du service PPP avec le Rust (`tools/compare_gnss_ppp_live.py`) admet, dans le résultat enregistré, ces
champs, `step_s` et la durée utile, après avoir vérifié leurs valeurs. Essai : `make essai-comparaison-leves`.
