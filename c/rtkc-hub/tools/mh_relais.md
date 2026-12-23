# Partager localement le flux d'une base fixe

`mh-relais` sert à plusieurs lecteurs de confiance sur **une seule machine**.
Chaque instance partage une seule liaison NTRIP pour un point choisi par
l'opérateur. Les deux extrémités sont imposées à `127.0.0.1`. Aucune écoute
au démarrage du Hub, aucune publication et aucune installation automatique.

## Utilisation

1. Vérifier dans [la prévisualisation des catalogues](mh_amonts.md) le nom,
   l'origine retenue et l'âge de la copie. Confirmer auprès de l'exploitant
   que la base diffuse **le même flux à tous** et que le partage est autorisé.
   Une ligne de catalogue ne suffit pas à le garantir. Le relais ne lit pas
   les copies et ne détecte pas un changement d'origine ou de statut.
2. Identifier un serveur NTRIP local de confiance qui sert ce point sans
   identifiants. Dans l'exemple fictif, il écoute sur le port 2101. Vérifier
   que le port local 32101 est libre.
3. Depuis `c/rtkc-hub`, construire le programme et le lancer au premier plan.

```sh
make build/mh-relais
build/mh-relais --ecoute 32101 --amont-local 2101 --point-fixe Base_1 --attente-ms 3000
```

Les clients demandent maintenant `/Base_1` à `127.0.0.1` sur le port 32101.
Pour arrêter le relais, utiliser Ctrl+C ou SIGTERM. Les connexions se
ferment et les réglages disparaissent. Une erreur de paramètres donne le
code 2 avant toute écoute. Un échec au démarrage ou sur l'écoute donne 1.

**Limite de confiance.** Tout processus pouvant joindre ce port local peut
demander les corrections. Réserver l'usage à un environnement local maîtrisé.
Les échanges sont en clair, sans authentification. Aucun nom d'hôte, serveur
distant, proxy, redirection ou secret n'est configurable. Une liaison vers
un partenaire extérieur est hors du périmètre de cet outil. Le relais ne
vérifie pas la nature ni l'intégrité des données binaires de la source.

## Déroulement

- Les deux ports doivent être distincts, entre 1 et 65 535. Le délai
  d'abandon est compris entre 1 et 60 000 millisecondes. Écrire ces trois
  nombres en décimal sans zéro initial. Le nom est sensible à la casse,
  limité à 100 caractères parmi les lettres ASCII, chiffres, tiret, point
  et tiret bas. Les noms `.`, `..` et les préfixes NEAR, VRS ou VBS, toutes
  casses confondues, sont refusés. Exclure aussi tout autre point qui exige
  une position ou une solution individuelle.
- Le premier GET valide ouvre l'unique liaison à la source, avec une
  requête NTRIP 2 produite sur place. Les demandes suivantes partagent
  cette liaison, y compris pendant son ouverture. Chaque lecteur rejoint
  le flux en cours, éventuellement au milieu d'une trame. Aucun rattrapage.
- Le dernier départ lance le délai d'abandon. Pendant ce délai les données
  sont jetées. Un retour annule la fermeture. Une coupure, un refus ou un
  délai d'inactivité de la source met fin à la liaison. Seule une nouvelle
  demande valide peut rouvrir le flux. Aucune reconnexion en boucle.
- Une requête aval doit viser le chemin exact en HTTP/1.0 ou HTTP/1.1.
  Seuls les champs `Host`, `User-Agent`, `Accept`, `Ntrip-Version` et
  `Connection` sont admis. `Host` est obligatoire en HTTP/1.1 et vaut
  `127.0.0.1`, avec ou sans le port d'écoute. Toute autre donnée du lecteur
  entraîne son refus ou sa déconnexion. Aucune GGA ni commande n'est transmise.
- L'amont accepte le format `ICY 200 OK` ou HTTP 200 avec le type
  `gnss/data` ou `application/octet-stream`, sans longueur ni compression,
  en continu ou par blocs HTTP. Les abonnés reçoivent le corps décodé en
  continu après `ICY 200 OK` pour HTTP/1.0 ou HTTP 200 pour HTTP/1.1.
  Une requête invalide donne 400, un échec avant confirmation donne 502.
- Chaque instance admet jusqu'à 64 clients, y compris les connexions en
  attente de requête. Chaque en-tête est limité à 8 Kio et chaque file de
  sortie à 128 Kio. Les tampons TCP du système s'y ajoutent. La lecture
  d'une demande et l'ouverture amont disposent chacune de 5 secondes.
  Une sortie bloquée 5 secondes ou une file pleine écarte le seul abonné
  concerné. Sans données utiles pendant 15 secondes, la source est fermée.

## Essai local

`make essai-relais` lance les contrôles avec les assainisseurs. Pour tester
le binaire ordinaire, utiliser `python3 -I tests/essai_relais.py build/mh-relais`.
L'essai utilise des ports temporaires de la boucle locale et des octets
fictifs. Il attend vingt cycles à dix abonnés avec une seule connexion par
cycle, un retour avant fermeture sans nouvel appel, une fin de flux propre
et l'isolement d'un lecteur lent. Il vérifie aussi les refus, l'absence de
transmission des en-têtes du lecteur et l'absence d'appels au proxy fictif.
