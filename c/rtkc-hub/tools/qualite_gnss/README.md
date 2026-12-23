# Qualité GNSS sur rejeux appariés

L’analyseur décrit séparément direct, NEAR et VBS. Il attend des solutions GNSS datées et un témoin indépendant. Des paquets de transport seuls ne permettent aucune appréciation de la qualité. Aucun relevé de terrain ni résultat de campagne n’est fourni.

## Utilisation locale

Depuis ce dossier, avec Python 3.9 ou plus récent et sa bibliothèque standard, exécuter les tests puis indiquer le dossier privé contenant les trois fichiers d’entrée.

```powershell
python -B test_analyse_gnss.py
python -B analyse_gnss.py "C:\chemin\vers\campagne"
python -B analyse_gnss.py --seuil-fix-m 0.05 "C:\chemin\vers\campagne"
```

L’option `--seuil-fix-m` fixe, en mètres, l’erreur au-delà de laquelle un FIX est compté à part. Sa valeur par défaut est 0,10 m. Elle s’applique séparément à l’erreur horizontale et à l’erreur verticale. Le seuil est fini, positif ou nul, et la comparaison est stricte. Choisir le seuil avant de lire les résultats et le noter avec la campagne. Le rapport le rappelle dans `seuil_fix_m`.

Le rapport JSON est écrit sur la sortie standard. Le code de sortie 0 indique une analyse exécutée, même si la couverture est incomplète. Le code 2 signale un refus, avec un diagnostic sur la sortie d’erreur. Les tests utilisent uniquement des cas arithmétiques artificiels dans le répertoire temporaire du système. Ils n’écrivent rien dans ce dossier.

## Préparation des trois fichiers

Utiliser UTF-8 et des décimales avec un point. Une coordonnée s’écrit avec des chiffres, un point décimal facultatif suivi d’au moins un chiffre, et un signe `+` ou `-` facultatif en tête, par exemple `12`, `-0.25` ou `+129805.1875`. Les tirets bas, les exposants, les espaces, la virgule et les écritures `.5` ou `5.` sont refusés. Conserver les fichiers bruts dans un dossier privé. Inscrire au plan **toutes les traces prévues**, même sans résultat. Chaque trace décrit une heure sur la grille commune allant de 0 inclus à 3 600 000 ms exclus. Le pas est constant sur une trace. L’origine temporelle est le début du rejeu, avant le premier FIX. Préparer les trois modes avec la même origine, les mêmes observations et les mêmes réglages du solveur.

### `plan.json`

L’objet racine contient exactement deux tableaux, `traces` et `rejeux`. Tous les champs ci-dessous sont obligatoires. Les identifiants sont des chaînes de 1 à 96 caractères parmi `a-z`, `0-9`, `_` et `-`. Employer un identifiant unique et stable par source physique, sans alias.

| Champ de chaque élément de `traces` | Valeur |
|---|---|
| `trace` | Identifiant unique de cette heure réservée |
| `temoin` | Identifiant de la source de vérité indépendante |
| `reservee`, `temoin_independant` | Deux booléens JSON à `true`, à renseigner après vérification |
| `duree_s`, `pas_ms` | Durée de 3600 s et pas entier positif divisant 3 600 000 |
| `distance_m` | Distance en mètres, positive ou nulle, définie avant le rejeu par rapport à la même référence physique pour les trois modes |
| `materiel` | Classe du récepteur parmi `geodesique`, `embarque`, `mobile`, `autre` |
| `bandes` | Tableau non vide sans doublon. Valeurs admises `L1 L2 L5 L6 E1 E5a E5b E5 E6 B1 B1C B1I B2 B2a B2b B3 G1 G2 G3` |
| `geometrie` | Visibilité du ciel pendant la trace parmi `ouverte`, `partiellement_masquee`, `masquee`, `mixte` |
| `observations_sha256`, `reglages_sha256` | Empreintes des observations et des réglages communs, chacune sur 64 caractères hexadécimaux minuscules. Une même empreinte d’observations ne peut compter pour deux traces |

Un élément de `rejeux` représente une exécution réelle. Chaque couple trace et mode est unique.

| Champ de chaque élément de `rejeux` | Valeur |
|---|---|
| `trace` | Identifiant figurant dans `traces` |
| `mode` | `direct`, `NEAR` ou `VBS` |
| `observations_sha256`, `reglages_sha256` | Empreintes des fichiers réellement utilisés, identiques à celles du plan de la trace |
| `entrees_moteur` | Tableau non vide des identifiants de toutes les sources alimentant le moteur de corrections, y compris les contributions indirectes, sans doublon |

Exclure les témoins des entrées du moteur **avant les rejeux**. L’analyse refuse tout recoupement entre les témoins et les entrées déclarées, y compris entre traces différentes. Elle ne pilote pas le moteur. La réservation, les empreintes, la synchronisation, la provenance des sources et leur indépendance réelle restent à établir à partir des journaux de campagne. Le contrôle porte sur les déclarations et ne détecte pas les alias ou omissions.

### `temoins.csv` et `solutions.csv`

Utiliser ces en-têtes exacts, dans cet ordre, respectivement pour les témoins et les solutions.

```csv
trace,temoin,t_ms,e_m,n_m,u_m
```

```csv
trace,mode,t_ms,etat,e_m,n_m,u_m
```

Chaque ligne porte le temps entier `t_ms` depuis le départ, sur la grille du plan. Les positions sont en mètres dans le même repère local est, nord, haut pour la trace, avec la même référence verticale et le même point physique. Fournir une référence indépendante par époque, y compris en répétant la position d’un témoin fixe. Une référence inconnue doit rester absente, sans interpolation.

Pour les solutions, renseigner les trois coordonnées uniquement pour `FIX`. Pour `FLOAT`, `AUTRE` et `AUCUNE`, laisser les trois dernières cellules vides. `AUCUNE` indique l’absence de solution constatée. Une ligne omise indique un trou du journal. Un mode non exécuté est omis de `rejeux` et de `solutions.csv`. Les fichiers CSV restent requis, au minimum avec leur en-tête. Les doublons, les temps hors grille, les champs inconnus et les positions non finies sont refusés. Les valeurs absolues des coordonnées et les distances sont bornées à 50 000 000 m.

## Lecture du rapport

- `par_distance` garde les trois tranches, même vides. Les bornes 10 et 30 km appartiennent toutes deux à la tranche centrale. `par_configuration` détaille chaque combinaison présente de distance, matériel, bandes et géométrie.
- `epoques_appariees_avec_temoin` compte les instants avec un témoin et un état explicite dans chacun des trois modes. Une trace complète exige cette couverture pendant l’heure entière. Le minimum de six traces complètes s’applique à chaque tranche de distance. `minimum_atteint_partout` et `toutes_traces_completes` distinguent l’atteinte du minimum et la complétude du plan fourni. Un état explicite sans solution contribue à la couverture du journal.
- `taux_fix` est une fraction de 0 à 1. Son dénominateur est la somme des époques prévues, y compris les trous et les rejeux absents. Une cadence plus élevée donne davantage de poids à une trace. Une interruption après FIX compte pour une perte, y compris lors d’un trou. Le début de chaque trace remet cet état à zéro.
- `temps_premier_fix_s` porte sur les traces ayant obtenu un FIX. `echecs_sans_fix` conserve les échecs au terme de l’heure, y compris les rejeux absents que dénombre aussi `rejeux_absents`. `traces_sans_fix_final` inclut également les traces ayant perdu le FIX avant la fin. Aucun délai fictif n’est attribué.
- `erreurs_fix_m` utilise les FIX avec témoin de chaque mode. `erreurs_fix_communs_m` retient exactement les mêmes époques avec témoin et FIX dans **les trois modes**. Cette sélection peut écarter les périodes difficiles. Lire ces distributions avec les taux, les pertes et les effectifs. L’erreur H vaut la norme des écarts est et nord. L’erreur V vaut la valeur absolue de l’écart vertical.
- Les distributions donnent `n`, `p50` et `p95` par interpolation linéaire au rang `(n − 1) × p`, compté depuis zéro, ainsi que `max`, la plus grande valeur observée. Une statistique sans observations vaut `null`.
- Un quantile peut cacher un mauvais cas rare. Les erreurs en FIX donnent donc aussi `au_dela_du_seuil`, le nombre d’époques dont l’erreur dépasse strictement `seuil_fix_m`, et `episodes_au_dela_du_seuil`. Un épisode est une suite d’époques consécutives d’une même trace, toutes retenues dans la distribution et toutes au-delà du seuil. Une époque sous le seuil, sans FIX, sans témoin, manquante ou hors des époques communes termine l’épisode. Ces comptes décrivent les écarts au témoin. Ils ne désignent pas à eux seuls une fausse fixation, dont la cause reste à établir sur les journaux.
- Les agrégats ne contiennent ni coordonnées, ni identifiants, ni empreintes. Ils ne classent pas les modes.
