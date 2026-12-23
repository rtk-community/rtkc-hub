# Collecte facultative et prévisualisation hors ligne des catalogues NTRIP

## Collecter une copie partenaire

`mh-amonts-collecte` effectue une seule collecte sur demande explicite. Aucun
service ne le lance. Construire les deux programmes avec
`make build/mh-amonts-collecte build/mh-amonts` depuis `c/rtkc-hub`.
La syntaxe ci-dessous montre l'enchaînement. Employer uniquement l'hôte et le port
d'un partenaire autorisé, dans un répertoire privé de l'opérateur. Réserver un
chemin à chaque origine, avec une seule collecte à la fois sur ce chemin.

```sh
build/mh-amonts-collecte --collecter HOTE PORT --sortie nord.dat &&
  build/mh-amonts --age-max 300 --local 2 local.dat --tls-strict \
    --amont 10 auto nord.dat --tls verifie
```

- Fournir un nom DNS ASCII ou une IPv4 décimale, puis un port de 1 à 65 535
  sans zéro initial. Le collecteur demande uniquement la racine `/` en HTTPS
  avec `Ntrip-Version: Ntrip/2.0`. Aucun chemin distant, identifiant, paramètre
  de requête ou en-tête libre n'est accepté. Les variables de proxy sont ignorées.
- Le client du Hub exige TLS 1.2 au minimum et valide la chaîne et le nom ou
  l'IP avec les autorités de confiance d'OpenSSL. Utiliser un environnement
  de confiance, notamment pour `SSL_CERT_FILE` et `SSL_CERT_DIR`. Seul le statut
  HTTP 200 convient. Aucune redirection, nouvelle tentative ou connexion en
  clair. Le délai d'inactivité vaut 5 secondes. La collecte est limitée à
  15 secondes en tout, résolution comprise.
- Le corps est limité à 8 Mio. Le même contrôle qu'en comparaison impose le
  marqueur final, au plus 65 536 lignes STR et la validité de chacune. Une
  table explicitement vide est admise. Une table tronquée ou invalide est refusée.
- Le programme date la copie à la fin de la réception avec l'horloge locale.
  Il écrit le corps exact dans un fichier temporaire privé du même répertoire,
  fixe sa date de modification, synchronise et ferme le fichier avant de le
  renommer. La destination doit être absente ou ordinaire. Le programme refuse
  les liens symboliques finaux. La date et le contenu changent ensemble.
- Le succès donne le code 0 sans sortie. Les arguments invalides donnent 2.
  Un échec de transport, de contrôle ou d'écriture donne 1. Dans les deux cas
  d'échec, la dernière copie reste inchangée, avec sa date d'origine. Le `&&`
  de l'exemple évite alors de traiter l'ancienne copie comme une collecte réussie.
  Pour comparer deux dates, conserver la précédente sous un autre nom et lire
  les deux avec `--precedent`.

## Prévisualiser les copies hors ligne

Cet outil du Hub aide à décider quelles lignes conserver avant une éventuelle fédération.
Il lit des copies locales en lecture seule et affiche les décisions dans le terminal.
Il n'ouvre aucune connexion, ne consulte aucune configuration du service, ne lance
aucun relais et n'installe aucun catalogue. Les copies doivent être stables pendant la lecture.

### Utilisation

Depuis `c/rtkc-hub`, construire le programme avec `make build/mh-amonts`.
Exemple avec trois fichiers déjà fournis par l'opérateur et un âge maximal de 300 secondes.

```sh
build/mh-amonts --age-max 300 --local 2 local.dat \
  --amont 20 60 sud.dat --amont 10 5 nord.dat
```

- `--local AGE FICHIER` désigne la copie du catalogue local, de priorité réservée 0.
- Chaque `--amont PRIORITE AGE FICHIER` désigne un partenaire. Attribuer une priorité
  unique entre 1 et 65 535 à chacun des 1 à 16 partenaires. Le plus petit nombre prime.
  L'ordre des groupes dans la commande ne change pas le rapport.
- Les âges et le plafond sont des secondes entières de 0 à 4 294 967 295. Utiliser
  le temps écoulé depuis **la collecte**, au même instant de référence pour tous les
  fichiers. Un âge égal au plafond est admissible. Au-delà, le programme écarte
  l'amont entier sans ouvrir son fichier. Un local périmé arrête la simulation.
  En mode numérique, les dates des fichiers et l'horloge n'interviennent pas.
- Pour un partenaire, `--amont PRIORITE auto FICHIER` demande l'âge calculé à
  partir de la date de modification. L'outil ouvre le fichier, lit cette date
  sur le même descripteur et ne lit le corps que si la copie reste admissible.
  La référence est commune aux partenaires et exprimée en secondes Unix
  entières. Une date future rend la copie indisponible. Une date modifiée
  manuellement ou lors d'une copie fausse l'âge. Ce mode convient aux fichiers
  produits par le collecteur et préservés dans un répertoire de confiance.
  Aucun état TLS n'est déduit du fichier ni de sa date.

Fournir le **corps** des tables en UTF-8, avec des fins de ligne LF ou CRLF, sans
en-têtes de transport. Les lignes vides, les commentaires commençant par `#`, les
lignes `CAS;` et `NET;` sont ignorés. Terminer chaque table par `ENDSOURCETABLE`.
Le fichier local généré par le Hub peut omettre ce marqueur s'il contient au moins
une ligne `STR;`. Pour un local volontairement vide, fournir le marqueur seul.
Les lignes non vides après le marqueur, les caractères de contrôle et les types
de lignes inconnus interrompent la lecture. Utiliser des fichiers ordinaires,
sans lien symbolique final, de 8 Mio au plus, avec au plus 8 192 octets par
ligne hors fin de ligne et 65 536 décisions au total.

## Déclarer les conditions de collecte TLS

L'aperçu `mh-amonts` **ne vérifie aucun certificat**. Il applique une politique aux déclarations
de l'opérateur sur la collecte passée de chaque copie. Il n'établit aucune session
TLS et ne garantit ni l'origine ni l'intégrité des fichiers.

Après le fichier d'un partenaire, ajouter éventuellement `--tls ETAT`. La déclaration
ne concerne que ce partenaire. Pour limiter tous les amonts aux collectes déclarées
vérifiées, placer `--tls-strict` juste après le fichier local.

```sh
build/mh-amonts --age-max 300 --local 2 local.dat --tls-strict \
  --amont 20 60 sud.dat --tls verifie --amont 10 5 nord.dat --tls clair
```

Le programme examine ici les lignes de la copie 20 et écarte la copie 10 malgré sa
priorité. Le local n'est jamais soumis à la politique TLS.

| État déclaré | Sens donné par l'opérateur | Mode ordinaire | Mode strict |
|---|---|---|---|
| `verifie` | Le collecteur a validé le certificat et le nom du serveur TLS | Examine | Examine |
| `invalide` | La validation TLS a échoué | Écarte | Écarte |
| `clair` | La collecte n'était pas chiffrée | Examine | Écarte |
| `inconnu` ou option absente | La validation TLS n'est pas renseignée | Examine | Écarte |

Un refus TLS écarte le catalogue entier sans ouvrir son fichier, avant le contrôle
d'âge et la résolution des conflits. Les autres partenaires restent admissibles.
Une déclaration manquante après `--tls`, répétée pour un même amont ou non reconnue
rend la commande invalide. Les valeurs sont sensibles à la casse.

## Repérer les points absents d'une nouvelle copie

Ajouter `--precedent FICHIER` à la fin du groupe de chacun des partenaires à
comparer, après son éventuelle déclaration TLS. Utiliser la dernière copie complète
et fiable de **la même origine**. Exemple avec deux partenaires.

```sh
build/mh-amonts --age-max 300 --local 2 local.dat \
  --amont 10 5 nord.dat --tls verifie --precedent nord-avant.dat \
  --amont 20 60 sud.dat --precedent sud-avant.dat
```

Le rapport ajoute des diagnostics à la ligne 0 de chaque partenaire comparé.
Par exemple, la sortie suivante indique que le point proposé à la ligne 7 de
`nord-avant.dat` n'apparaît plus chez le partenaire 10. Les données du partenaire
20 ne permettent pas de conclure.

```text
priorite	ligne	decision	reference_priorite	reference_ligne	tls_declare
10	0	compare	-	-	verifie
10	0	disparu	10	7	verifie
10	1	retenu	-	-	verifie
20	0	indisponible	-	-	inconnu
```

Seul `disparu` renvoie à une ligne **de la copie précédente**. Le programme retient
la première occurrence non virtuelle de chaque ancien nom et cherche le nom dans
la table actuelle du même partenaire, avant de départager les priorités. Un point
toujours annoncé mais devenu virtuel, masqué par le local ou dépassé par un autre
partenaire reste présent dans cette comparaison. Un point absent ici peut rester
disponible ailleurs.

Les deux fichiers doivent passer les contrôles du profil et comporter le marqueur
final. Une table contenant uniquement `ENDSOURCETABLE` déclare explicitement un
catalogue vide. Un fichier vide, tronqué, illisible ou comportant une ligne STR
invalide empêche toute conclusion pour cette origine. La péremption ou le refus TLS
de la collecte actuelle bloque aussi la comparaison. L'âge et la déclaration TLS
du groupe concernent exclusivement la copie actuelle. La copie historique ne fournit
jamais de point à la fusion. L'opérateur reste responsable du choix de cette copie.

**Aucun retrait n'est préconisé.** Une absence dans une copie complète reste un
constat ponctuel à confirmer avec le partenaire. En cas d'indisponibilité, conserver
la dernière copie fiable et attendre une collecte complète pour comparer à nouveau.

## Lire le rapport

La sortie est un tableau délimité par des tabulations. Chaque couple `priorite`,
`ligne` repère une ligne physique du fichier correspondant, numérotée à partir de 1.
En cas de collision, le couple `reference_priorite`, `reference_ligne` renvoie à la
ligne actuelle qui a priorité. Un tiret indique une valeur sans objet. Voici un exemple
où le local possède déjà le point de la ligne 3 du partenaire 10.

```text
priorite	ligne	decision	reference_priorite	reference_ligne
0	2	retenu	-	-
10	3	conflit_local	0	2
10	4	retenu	-	-
20	1	conflit_amont	10	4
20	2	virtuel	-	-
```

Dès qu'une option `--tls` ou `--tls-strict` est présente, une dernière colonne
`tls_declare` rappelle l'état fourni par l'opérateur pour chaque partenaire.
Elle vaut `inconnu` si la déclaration est absente et `-` pour le local.
Sans ces options, la sortie à cinq colonnes est inchangée.

| Décision | Signification |
|---|---|
| `retenu` | Première ligne admissible pour ce nom. La liste prévisionnelle est formée de ces lignes. |
| `doublon` | Même nom déjà retenu ou réservé dans ce catalogue. |
| `conflit_local` | Le nom est déjà occupé dans le catalogue local, y compris par un point virtuel. |
| `conflit_amont` | Une ligne admissible d'un partenaire plus prioritaire occupe le nom. |
| `virtuel` | Le point est déclaré virtuel ou demande une position, ou sa désignation évoque un service virtuel. |
| `invalide` | Ligne STR d'un partenaire incompatible avec le profil ci-dessous. |
| `obsolete` | Un seul diagnostic de ligne 0 pour le catalogue partenaire périmé. |
| `tls_invalide` | Ligne 0, échec TLS déclaré, quel que soit le mode. |
| `tls_non_chiffre` | Ligne 0, collecte déclarée en clair, exclue en mode strict. |
| `tls_non_renseigne` | Ligne 0, vérification TLS non renseignée, exclue en mode strict. |
| `compare` | Ligne 0, les deux copies ont pu être comparées, même si aucune absence n'est signalée. |
| `disparu` | Ligne 0, le point de la ligne précédente référencée est absent de la copie actuelle de cette origine. |
| `indisponible` | Ligne 0, copie actuelle illisible, tronquée ou invalide. Aucune de ses lignes ne participe à la fusion. |
| `precedent_indisponible` | Ligne 0, copie précédente inexploitable. La copie actuelle complète reste utilisable. |

Les noms de montage sont comparés octet par octet, casse comprise. La première
occurrence admissible dans la table prioritaire gagne, même si d'autres métadonnées
diffèrent. Une ligne virtuelle locale réserve son nom si elle apparaît en premier.
Une ligne virtuelle ou invalide distante ne réserve rien. Le programme classe
les diagnostics par priorité puis par numéro de ligne. Il ne recopie aucun champ,
chemin ou nom dans la sortie ou les erreurs. Ne fournir ni URL ni identifiants en
argument, car la commande peut rester visible dans l'historique du terminal.

Le programme renvoie 0 si le rapport est complet, même avec des exclusions ou
des comparaisons indisponibles. Seuls les partenaires dotés de `--precedent`
peuvent signaler une erreur de lecture dans le rapport. Une erreur de lecture
du local ou d'un autre partenaire, un dépassement de capacité du rapport ou
une erreur d'écriture renvoie 1. Les arguments incorrects donnent 2. En cas
d'échec, écarter toute sortie. Toutes les données sont contrôlées avant l'affichage.
Le plafond de 65 536 décisions inclut les diagnostics de comparaison. Chaque
copie précédente accepte au plus 65 536 lignes STR.

## Périmètre du contrôle

Le profil accepte les lignes STR de 19 champs, avec un nom compatible avec le Hub
(1 à 100 caractères ASCII parmi lettres, chiffres, point, tiret et souligné,
sauf `.` et `..`), un format renseigné et des indicateurs NMEA et solution binaires.
Une ligne STR locale incompatible interrompt la prévisualisation afin de protéger
les noms locaux. La valeur 1 de l'un des deux indicateurs suffit à exclure la ligne.
Le programme écarte aussi les noms commençant par `NEAR`, `VBS` ou `VRS`, et les
mots `NEAR`, `NEAR4`, `VBS`, `VRS`, `virtual`, `virtuel` ou `virtuelle` dans
l'identifiant ou le générateur, sans distinction de casse ASCII.

Cette règle prudente peut écarter une base physique ou manquer un service virtuel
mal déclaré. Une table ne prouve ni l'activité ni l'âge des corrections. Le contrôle
porte sur l'âge déclaré ou calculé de **la copie**. Il ne vérifie ni les droits de diffusion,
ni les coordonnées, ni le contenu des flux. L'opérateur doit vérifier ces éléments
avant toute décision de publication.

## Protocole d'essai fixé avant exécution

Utiliser uniquement les tables fictives créées par `tests/essai_amonts.py` dans un
répertoire temporaire, hors réseau. Exécuter depuis `c/rtkc-hub` sous Linux.

```sh
make -B CC=gcc-14 build/mh-amonts essai-amonts
python3 -I tests/essai_amonts.py build/mh-amonts
make -B CC=clang-18 build/mh-amonts essai-amonts
python3 -I tests/essai_amonts.py build/mh-amonts
```

Résultats attendus pour chaque compilation et chaque exécution.

1. Compilation C23 sans avertissement. Aucun diagnostic des assainisseurs.
2. Rapport exact pour un local et plusieurs amonts, avec doublons, collisions,
   distinction de casse et numéros de ligne physiques. Inverser les arguments des
   partenaires conserve les mêmes octets. Changer les priorités change la sélection.
3. Une copie trop ancienne est écartée. Une copie à la limite du plafond reste
   admissible. Un local périmé fait échouer la prévisualisation.
4. Les services virtuels et les lignes distantes incompatibles sont exclus.
   Le même nom reste disponible pour un autre partenaire, sauf réservation locale.
5. Les métadonnées et les chemins portant des témoins aléatoires sont absents des
   deux sorties. Les fichiers d'entrée restent identiques.
6. Argument incorrect ou priorité répétée, fichier absent ou spécial, local
   invalide, table tronquée, octet interdit et dépassement des plafonds échouent
   sans rapport partiel. Une erreur d'écriture donne un code non nul.
7. Sans déclaration ni mode strict, les rapports historiques restent identiques.
   Avec ces options, les décisions indiquent l'état déclaré pour chaque amont.
   Les collectes invalides sont exclues dans les deux modes. En mode strict, seuls
   les amonts déclarés vérifiés sont examinés. Une copie écartée pour TLS reste
   exclue même si le chemin est absent ou la copie périmée.
8. Les déclarations répétées, mal placées ou inconnues échouent sans divulguer
   leur contenu. La limite de 16 partenaires vaut avec et sans déclaration.
9. Deux comparaisons simultanées conservent leurs origines et leurs numéros de
   ligne après permutation. Un ancien doublon ne produit qu'un constat d'absence.
   Une ligne encore présente mais virtuelle ou en conflit ne disparaît pas.
10. Une table explicitement vide se distingue d'un fichier vide. Péremption,
    refus TLS, erreur de lecture, table tronquée et ligne STR invalide ne produisent
    aucune disparition pour l'origine concernée. Les lignes partielles sont écartées.
    Une copie précédente inexploitable ne bloque pas la fusion de la nouvelle copie.

## Essai de collecte HTTPS en boucle locale

Depuis le même dossier, lancer les essais dédiés. Ils utilisent uniquement
`127.0.0.1` avec des ports attribués par le système et deux certificats jetables
générés par la commande `openssl`. Les autorités de test sont limitées aux
sous-processus de l'essai. Aucun partenaire ni magasin de confiance du système
n'est modifié.

```sh
make -B CC=gcc-14 build/mh-amonts-collecte build/mh-amonts essai-amonts-collecte
python3 -I tests/essai_amonts_collecte.py build/mh-amonts-collecte build/mh-amonts
make -B CC=clang-18 build/mh-amonts-collecte build/mh-amonts essai-amonts-collecte
python3 -I tests/essai_amonts_collecte.py build/mh-amonts-collecte build/mh-amonts
```

Résultats attendus pour chaque exécution.

1. Un certificat inconnu ou sans l'adresse attendue interdit la requête HTTP.
   Avec le bon certificat et malgré les variables de proxy, une seule requête
   arrive, sans identifiant. Le fichier privé contient exactement la table.
   Une lecture déjà ouverte continue à voir la copie précédente.
2. L'aperçu accepte la copie datée, écarte une copie trop ancienne et refuse
   une date future. Un âge manuel continue à primer s'il est fourni.
3. Une redirection, un statut autre que 200, une longueur annoncée non reçue,
   une table tronquée ou incompatible, une écriture interrompue, un dépassement
   de capacité ou une réponse trop lente conservent le fichier précédent et son
   horodatage. L'essai de réponse lente prend environ 15 secondes.
