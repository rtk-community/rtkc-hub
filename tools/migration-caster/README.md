# Contrôle de migration du caster livré avec le Hub

La version construite par `scripts/caster-c23.sh` ou par `deploy/docker/caster.Dockerfile` dispose du contrôle ci-dessous. Le dossier [caster](../../caster/README.md) reste identique à la copie épinglée. Une compilation directe depuis ce dossier produit la version d’origine sans l’extension.

## Utilisation

Depuis la racine du Hub, dans un environnement de construction disposant des dépendances du caster, de GNU patch et de sha256sum, exécuter les commandes suivantes.

```sh
programme="$(scripts/caster-c23.sh)"
"$programme" -c deploy/caster/caster.yaml --check-migration
```

`caster -c FICHIER --check-migration` vérifie hors ligne le seul fichier YAML. Cette option
est facultative et indépendante de `--check` et de `--resume`. Elle accepte `--yaml-seul`,
déjà implicite. Elle ne charge aucun fichier nommé et ne démarre aucun service.

Après validation du YAML, chaque réglage écrit est repéré par sa ligne. Les noms affichés
proviennent des tables internes. Les valeurs, les chemins et les noms de clés inconnues
restent masqués, même en cas d'erreur.

| État | Sens pour la migration |
|---|---|
| active | Le schéma prévoit la prise en compte du réglage au démarrage ou au rechargement. |
| désactivée | Valeur absente, liste vide, booléen faux, zéro qui éteint une fonction ou réglage TLS sur une écoute sans TLS. |
| sans effet | Fonction demandée et marquée `sans_effet` dans le schéma, dont `proxy`, `syslog` et `graylog`. |
| à convertir | Clé de reprise sans équivalent dans le schéma, parmi `node`, `syncer_auth`, `endpoint` et `webroots`. |
| inconnue | Clé non reconnue dans sa section. Seule sa ligne est indiquée. |

Le code est **1** dès qu'une fonction demandée reste sans effet, qu'une conversion est
nécessaire ou qu'une clé est inconnue. Un fichier illisible ou invalide et un échec d'écriture
du bilan donnent aussi **1**. Le code **2** signale une erreur d'utilisation.
Le code **0** indique que le contrôle n'a trouvé aucun de ces obstacles. Il reste à vérifier
les fichiers associés avec `--check` et à tester le service dans son environnement.

Le bilan de `caster-reprise` construit depuis les sources préparées signale aussi les sections copiées qui restent sans effet. Un retour 0 de la reprise indique que les fichiers et les réglages ont été repris sans écart constaté. Le contrôle de migration vérifie séparément leur prise en charge. La lecture courante garde sa tolérance des clés inconnues.

## Construction et vérification

Le script `preparer.sh` reçoit le dossier source, un dossier de destination vide et le choix `production` ou `essais`. Il travaille sur une copie de construction. Il vérifie les empreintes des fichiers concernés, applique l’adaptation C23 puis contrôle le résultat. Tout écart arrête la construction. Le mode d’essai ajoute les jeux de données et les extensions des essais du binaire et de reprise. Les deux modes utilisent le même correctif de production.

Lancer `sh tools/migration-caster/essai.sh` pour contrôler la préparation, le refus d’une source déjà modifiée, les essais unitaires de tous les fichiers changés par `tests.patch` (la liste en est tirée : rien à ajouter ici), le schéma, la reprise, le service entier du caster adapté, puis tous les scénarios NEAR, MSM, VBS et d’accès (limites de connexions, bannissements) de ce dossier (environ six minutes). La chaîne `scripts/essai-caster-c23.sh` inclut ces contrôles. Les essais prennent le premier bloc de 800 ports libre à partir de 25600, et le gardent jusqu’à la fin ; `CASTER_ESSAI_PORT` impose le premier port. Un port déjà pris par un autre programme arrête le scénario avec un message qui le nomme. Pour ne rejouer que certains scénarios, `python3 -I tools/migration-caster/essai_continuite.py DOSSIER_PRÉPARÉ NOM…`, après `make build/test/caster` dans ce dossier. Les essais de la copie épinglée restent indépendants.

### Journal pendant la diffusion

Le premier paquet d’une base suivie reste visible. Une synthèse par minute pour tout le
caster remplace ensuite les annonces tous les cent paquets. Elle compte séparément les
paquets ayant des abonnés et les remises aux files des rovers après filtrage.

Le test `essai_journal.py` remplit un tube sans bloquer la réception des corrections,
vérifie la reprise et recompte les lignes perdues. Le programme `essai_file.c` immobilise
une écriture de fichier, remplit séparément les 4 Mio et les 16 384 places, puis vérifie la destination après
réouverture et l’annonce des 17 refus. Les deux essais font partie de `essai.sh`.

## Mise à jour

Lors d’une nouvelle version du composant, vérifier d’abord si les changements sont déjà intégrés. Pour ceux qui restent nécessaires, les reporter dans un dossier de travail distinct de la copie épinglée et relire le résultat. Les correctifs correspondent aux différences Git sans contexte (`git diff --relative=caster -U0`), séparées entre `src` et `tests`. Pour chaque jeu, calculer les empreintes SHA-256 des fichiers concernés, chemins relatifs à la racine du composant, avant et après modification. Respecter les fins de ligne LF. Mettre à jour ensemble les correctifs et les empreintes, puis rejouer les essais sur les deux versions.

## Silence du moteur VBS

Chaque élément de `vbs` peut définir `silence_timeout`, de 1 à 86 400 secondes. Sans ce
réglage, 10 secondes sans lecture déclenchent le repli sur la base la plus proche.
Après rechargement, le nouveau délai s’applique aux nouvelles connexions. Le délai
avant un nouvel essai du moteur reste réglé séparément par `retry_delay`.

Les relais conservent leurs deux délais, 60 secondes par défaut. Le réglage global
`ntripcli_default_read_timeout` s’applique au début de la connexion. Le réglage
`silence_timeout` du relais s’applique ensuite pendant la diffusion.

L’essai `essai_silence.py` suspend seulement son propre moteur simulé puis le réveille.
Le scénario figé `10-vbs` garde sa comparaison exacte. Le nom du client contient deux
mots, là où l’ancienne règle en attendait un. Seule la ligne exacte de ce client est
remplacée par le repère du banc. Les compteurs du journal portent sur les octets réels.
La requête fait 181 octets, en comptant les fins de ligne. La première connexion envoie
aussi une GGA de 83 octets, soit 264 au total. Les anciens témoins de 177 et 260 octets
étaient trop courts de quatre octets. L’essai `essai_temoin_vbs.py` refait ces deux
calculs et vérifie qu’un autre nom ou une autre version reste visible.

Après fermeture de la source, les cent consultations HTTP de `09-charge` demandent
la même table sans base active que le client HTTP c3 de `01-sourcetable`.
L’ancienne empreinte `5dda17d37c8a776f` ne correspondait pas à ce témoin complet.
Le corps compte 293 octets. La réponse échappée, avec la date HTTP, mesure
519 caractères. Après normalisation de la date, on obtient `0cbe1321a9025816`.
Une lecture isolée après fermeture de la base donne la même empreinte.
`essai_temoin_table.py` refait le calcul depuis la réponse complète et vérifie
chaque ligne. Ce contrôle hors ligne ne mesure ni les délais ni la concurrence.
