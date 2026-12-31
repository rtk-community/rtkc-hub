# Choix des bases par NEAR

NEAR reste actif par défaut. Les options suivantes sont désactivées en l’absence de
leur mot-clé. Les inscrire dans le dernier champ (19) de la ligne STR du point
virtuel, dans l’en-tête du Hub. Séparer les mots par des espaces puis recharger
la configuration. Conserver les autres champs. Les accès directs ne changent pas.

## Qualification à la connexion

Avec `near-qualify`, préférer les bases ayant déjà fourni une position 1005 ou
1006 et deux époques MSM avec des mesures, en progression de 30 secondes au plus
pour la même station. La qualification repart de zéro à chaque connexion.
Si aucune base autorisée ne satisfait ce critère, la distance départage les
candidates comme auparavant. Cette préférence peut conduire à une base plus éloignée.

La préférence cesse après un changement de format sans progression MSM, un retard confirmé ou plus de 35 secondes sans avancée. La base reste utilisable en dernier recours. La surveillance ordinaire de la progression reste active sans profil.

## Distance et postes fixes

Le rayon facultatif se règle avec `near-km=30` pour limiter les bases réelles à 30 km. L’entier positif est limité à 20 038 km. Une valeur absente, invalide ou nulle laisse le rayon désactivé. Une nouvelle position valide hors zone suspend la diffusion. Une GGA erronée ne remplace jamais la dernière position valide.

Un poste fixe peut envoyer une seule GGA. L’ancien mot-clé expérimental `near-gga` est ignoré, y compris sur une table existante. Les délais ordinaires du transport restent applicables.

## Repère des coordonnées

Avec `near-frame=ETRF2000` ou `near-frame=ITRF2020`, NEAR écarte uniquement
les candidates dont le repère connu est différent de celui demandé. En l’absence
de repère connu, la base reste candidate. Le Hub reprend le repère déclaré de
chaque base locale dès qu’un point virtuel le demande. Une ligne personnalisée
peut aussi porter explicitement ce mot-clé. Aucune coordonnée n’est transformée.

## Profil du récepteur

Créer un point virtuel par profil utile. Par exemple, ajouter `near-bands=L1+L2`
pour un rover GPS bifréquence ou `near-bands=L1+L5+E1+E5a` pour un rover GPS et
Galileo. Choisir ensuite ce point dans le rover. Les bandes reconnues sont
L1, L2, L5 (GPS), G1, G2 (GLONASS), E1, E5a, E5b, E6 (Galileo), B1I, B1C,
B2I, B2a et B3 (BeiDou). Une liste inconnue désactive cette préférence.

Parmi les bases autorisées dans le rayon et le repère demandés, la préférence
va aux bases où chaque bande demandée a une cellule MSM active depuis moins de
30 secondes. Viennent ensuite la qualification éventuelle, puis la distance et
l’hystérésis. Si le profil manque partout, le choix habituel reste disponible.
Si les observations sont inconnues sur toutes les bases, la préférence est neutre.
Chaque bande expire séparément. Un identifiant de signal identique sur une autre
constellation ne compte pas. E5 (Galileo, bande combinée), B2b (BeiDou), QZSS,
SBAS et NavIC ne font pas partie de ces profils. Le contenu diffusé ne subit
aucune conversion supplémentaire.

## Vérification locale

Depuis la racine du dépôt, après avoir préparé le caster en mode essais et compilé
`build/test/caster`, lancer `python3 tools/migration-caster/essai_selection.py DOSSIER_PREPARE`.
Les points de montage et les trames sont synthétiques. Les scénarios de fraîcheur et
d’expiration attendent chacun un peu plus de 30 secondes.
