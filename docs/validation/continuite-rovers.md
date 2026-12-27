# Mesurer les corrections que les rovers ont effectivement reçues

Le critère prioritaire est la suite d'observations décodées par le client. Le contrôle distingue une époque absente, une trame différente, une réception tardive et une observation dégradée. Il complète le [banc d'endurance](../exploitation/endurance-caster.md). Il n'engage aucune campagne longue.

## Reproduction

Utiliser Python 3.11 ou plus récent et les binaires déjà construits du Hub C, du caster et de PostgreSQL. Reprendre uniquement la section « Installation dédiée » du banc d'endurance. Pour comparer le filtrage, préparer également le caster d'essai de la révision à évaluer dans un répertoire vide. Utiliser uniquement des sources locales de confiance, le module de test de cette préparation est importé.

```sh
python3 -B scripts/endurance/test_banc.py
python3 -I -B scripts/endurance/test_continuite.py
B=$(mktemp -d)
sh tools/migration-caster/preparer.sh caster "$B" essais
make -C "$B" build/test/caster
export PATH="$(pg_config --bindir):$PATH"
```

Les deux essais d'intégration exigent une machine de test Linux, un compte non privilégié et un espace réseau limité à `lo`. Exécuter chaque commande séparément. La seconde utilise `target/caster-c23/caster`. Pour comparer exactement le même binaire entre les deux bancs, installer une copie du binaire préparé à cet emplacement dans une copie de travail jetable.

```sh
sudo unshare --net -- sh -ec '
  ip link set lo up
  exec runuser -u "$SUDO_USER" -- env PATH="$1" python3 -I -B scripts/endurance/essai_chemins.py "$2"
' sh "$PATH" "$B"
sudo unshare --net -- sh -ec '
  ip link set lo up
  exec runuser -u "$SUDO_USER" -- env PATH="$1" python3 -I -B scripts/endurance/essai_services.py --pile-jetable
' sh "$PATH"
```

Les programmes n'acceptent ni adresse distante, ni PID, ni cluster existant. Les identifiants sont propres au banc. Réserver la machine à cet usage. Conserver les bilans JSON et les révisions des binaires. Le code de sortie est nul si toutes les observations correspondent au scénario, y compris les alertes explicitement provoquées.

## Quatre chemins dans le caster

Le générateur attend 50 ms entre deux époques et poursuit ses émissions sans attendre les lectures du rover. Chaque série comporte 40 observations.

| Épreuve | Ce que le client doit lire |
|---|---|
| Arrêt de la source VBS simulée après la douzième correction | Une 1005 de la base de repli entre les corrections 12 et 13, et les 40 observations dans l'ordre |
| Plafond de deux connexions atteint par la source et le rover | Le caster reste sur la base de repli. Aucun abonnement supplémentaire au VBS |
| Écart de position annoncé de 10 cm et disparition de la cellule GPS L2 pendant trois époques | Les 40 observations plus les deux alertes attendues, même si les octets reçus correspondent à ceux envoyés |
| NEAR4, GPS 1077 suivi d'une fin Galileo 1094 écartée par le filtre | 40 trames GPS 1074 avec DF393 à zéro. Cette exigence nécessite la correction de #121 ou une révision qui l'intègre |

Un échec sur la dernière épreuve avec 40 observations reçues et 40 fins absentes signifie que les groupes sont incomplets. Ne pas interpréter le nombre de trames non identiques comme un nombre d'époques perdues. La configuration du filtre et la bascule VBS restent celles de la version évaluée.

## Pannes de la pile intégrée

Le banc ouvre un flux synthétique sur un point dédié et garde un rover TLS connecté. Un autre compte du banc mesure la première observation neuve après chaque admission. La première série comprend douze admissions successives. Le générateur des tentatives les espace de 125 ms au minimum. Si la première correction prend plus de 150 ms, l'intervalle double jusqu'à une seconde. Il diminue après trois réponses rapides. Le générateur suspend les nouvelles demandes quand le rover initial ne confirme plus la progression d'observations fraîches depuis 250 ms. Ce réglage est limité au client de test.

Le programme arrête le Hub puis le rétablit. Il fait ensuite de même avec PostgreSQL. Les arrêts sont ordonnés et durent au moins cinq secondes chacun. Le caster et les connexions existantes restent en place. Chaque arrêt doit permettre une nouvelle session. Un échec de rétablissement, une interruption de plus de 500 ms entre lectures du rover initial, une différence d'octets ou une perte invalident le résultat. Pendant chaque arrêt, toutes les observations sauf au plus la dernière en transit doivent avoir été lues avant la remise en route. La comparaison finale inclut aussi cette dernière.

Ces seuils caractérisent le profil synthétique. Le test ne mesure ni une charge maximale ni la disponibilité mensuelle. Le démarrage à froid sans PostgreSQL, une coupure réseau silencieuse de longue durée et le comportement de récepteurs physiques restent à mesurer.

## Analyser deux captures locales

```sh
python3 -I -B scripts/endurance/controle_rover.py sortie-attendue.rtcm sortie-rover.rtcm
python3 -I -B scripts/endurance/controle_rover.py sortie-attendue.rtcm sortie-rover.rtcm --hz 20
```

Utiliser deux fichiers locaux distincts et alignés, de 8 Mio maximum chacun. La référence décrit la sortie attendue après transformation. Le profil de recette comporte une seule station, une 1074 ou 1077 GPS terminale par époque et éventuellement des positions 1005 ou 1006. Les corrections doivent progresser, y compris à la fin de la semaine GPS. Les mesures de temps de lecture nécessitent un banc actif.

* `perdues` compte les couples station et époque attendus qui manquent à la capture. Une inversion reste une anomalie distincte, même si les deux époques ont été reçues. `trames_non_retrouvees` compare le contenu des trames, y compris les messages de position.
* `--hz` indique la cadence attendue de la référence (1, 2, 5, 10 ou 20 Hz). Deux captures identiques peuvent contenir la même lacune en amont. Le programme estime les époques manquantes si chaque intervalle GPS correspond à un multiple de la période à un quart de période près. À 20 Hz, un intervalle de 150 ms suggère deux époques absentes. Une cadence ambiguë donne `cadence_incertaine` et une estimation nulle au sens JSON (`null`). Sans cadence fournie, aucune estimation n'est faite.
* Les bancs actifs exigent des horodatages de lecture finis et monotones. Ils mesurent l'intervalle maximal et le 99e centile entre corrections progressives, le nombre de pauses de plus de 500 ms et la somme des dépassements de ce seuil. Ils contrôlent aussi la référence à 20 Hz. Ces mesures ne couvrent pas le délai avant la première trame ni un éventuel silence après la dernière.

Le contrôle de qualité suit les cellules effectivement présentes pour les signaux GPS 2 et 8 et l'écart de la position ECEF annoncée à la première position. Trois absences consécutives du même signal ou trois écarts consécutifs de plus de 5 cm déclenchent un avertissement. Ces indices ne démontrent ni le déplacement physique d'une antenne, ni la perte de tous les signaux d'une bande, ni l'obtention d'une solution RTK fixe. Aucune exclusion de base n'est effectuée.


## Comptage des corrections lues

Chaque occurrence attendue ne peut servir qu’une fois. Deux trames identiques attendues et une seule lue donnent une absence. Les rangs partent de 1. Les inversions, octets invalides, CRC incorrects, ajouts et répétitions sont distincts. Le résultat de transport exige la même séquence non vide. Le bilan d’un scénario de panne peut réussir quand il retrouve exactement les pertes injectées. Cela ne signifie pas que la réception a été continue.

Le module commun est dans `scripts/temoin_rtcm/livraison.py`. Vérifier son contrat avec `python3 -I -B scripts/temoin_rtcm/test_livraison.py`.

Dans un espace réseau limité à la boucle locale, lancer la recette courte avec `python3 -I -B scripts/endurance/essai_reception.py DOSSIER_CASTER`. Le dossier contient le caster préparé avec les filtres et ses scénarios locaux. La vérification des fins de groupe est systématique dans cette recette. Les arrêts de services jetables restent une étape séparée.
