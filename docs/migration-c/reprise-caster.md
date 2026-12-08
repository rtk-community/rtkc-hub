# Reprise des données de l'ancien caster vers le nouveau

État : 08/12/2026. Note de conception et marche à suivre. **Rien de ce qui est décrit ici n'a été
lancé sur le Raspberry Pi d'essai ni sur la station d'essai**, et aucune donnée réelle n'a été lue : tout
a été essayé sur des données fabriquées, dans des dossiers temporaires d'une machine d'essai.

- « Ancien caster » : le caster d'origine, celui qui est en service.
- « Nouveau caster » : celui du dépôt `rtk-community/caster`, écrit en C23.
- L'outil de cette note : `reprise-caster` (`c/reprise-caster/`, arrive par une PR à part).

Cette note a été écrite d'après les **formats de données** seulement (fichiers de configuration
du caster, fichiers que le hub génère, tables PostgreSQL du hub, documents d'exploitation) et le
comportement observé sur 127.0.0.1. Le code de l'ancien caster n'a pas été lu.

## 1. En bref

- Changer de caster ne déplace **presque rien** : les comptes, les points de montage et les règles
  de blocage sont dans la base du hub, et le hub les réécrit dans les fichiers du caster. La base
  du hub ne bouge pas.
- Ce qu'il faut reprendre, ce sont les **fichiers du dossier du caster** (une dizaine dans
  l'installation du dépôt). Ils sont repris **octet pour octet**, vérifiés par empreintes et par
  comptages (nombre de comptes, de points de montage, de règles).
- La coupure prévue pour les utilisateurs est celle d'un **redémarrage du caster** : quelques
  secondes pour le caster, **moins d'une minute** avant que toutes les bases et tous les rovers
  soient revenus (chiffres et réserves au § 6).
- Le retour arrière est possible à tout moment : l'ancien dossier n'est jamais modifié, et l'outil
  sait remettre le dossier du nouveau caster dans son état d'avant.
- L'outil ne fait **aucune écriture sans l'option `--appliquer`** : par défaut il simule et dit ce
  qu'il ferait. Aucun mot de passe, jeton ou clé n'apparaît dans ce qu'il affiche.

## 2. Où sont les données aujourd'hui

| Donnée | Où elle est | Qui l'écrit |
|---|---|---|
| Bases (points de montage), mot de passe de chaque source, pays, position | base du hub, table `bases` | le back-office |
| Règles de blocage par adresse | base du hub, table `ip_blocks` | le back-office |
| Comptes du back-office, rôles | base du hub, table `users` | le back-office |
| Réglages du hub | base du hub, table `settings`, et fichier `.env` | le back-office, l'installateur |
| Historique des connexions (sessions, trafic par minute, positions arrondies des rovers) | base du hub : `sessions`, `traffic`, `gga_points`, `rover_sessions` | le hub, qui interroge le caster toutes les 5 s |
| Journal de modération | base du hub, `moderation_log` | le back-office |
| `sourcetable.dat`, `source.auth`, `blocklist` du caster | dossier du caster, sous-dossier `generated/` | **le hub**, à partir de sa base (et le script de démarrage du caster pour le compte d'administration) |
| `caster.yaml`, `caster-vbs.yaml`, `host.auth`, `sourcetable.header`, `blocklist` de départ | dossier du caster (`deploy/caster/` du dépôt) | l'installateur, à la main |
| Journaux du caster (accès, messages) | sortie du conteneur, gardée par Docker : 5 fichiers de 10 Mo au plus | le caster |

Deux conséquences :

1. La **source de vérité** des comptes et des points de montage est la base du hub. Les fichiers
   du caster en sont une copie, que le hub refait à chaque changement.
2. L'ancien caster **ne contrôle pas les rovers** (pas de compte par rover) : il n'y a donc aucun
   compte de rover à reprendre dans ses fichiers.

## 3. Ce qui est repris

| Quoi | Fichier | Comment | Preuve |
|---|---|---|---|
| **Comptes** des sources et compte d'administration | `generated/source.auth` | octet pour octet, mêmes droits d'accès | empreinte ; nombre de comptes ; en cas d'écart, chaque compte perdu, changé ou en plus est nommé (jamais son mot de passe) |
| Comptes vers les casters amont | `host.auth` | idem | idem |
| **Points de montage** | `generated/sourcetable.dat`, `sourcetable.header` | idem | empreinte ; nombre de lignes `STR` ; point de montage nommé en cas d'écart |
| **Droits** : qui peut émettre sur quel point de montage ; quotas et blocages par adresse | `source.auth` (la clé de chaque ligne), `generated/blocklist`, `blocklist` | idem | empreinte ; nombre de règles ; règle nommée en cas d'écart |
| **Réglages** du caster | `caster.yaml`, `caster-vbs.yaml` | idem | empreinte ; nombre de lignes de réglage |
| Clés et certificats, s'il y en a dans le dossier | `*.key`, `*.pem`, `*.crt` | idem | empreinte |
| Tout autre fichier ordinaire du dossier | | idem | empreinte |
| **Historique** : journaux du caster, **si on les donne à l'outil** (`--journaux`) | fichiers datés | ligne par ligne, **seulement les lignes de moins de 182 jours** ; rangés à part dans `historique-ancien/` | nombre de lignes gardées et écartées |

« Octet pour octet » est voulu : le nouveau caster lit les mêmes fichiers que l'ancien
(`docs/contrats/` du dépôt caster). Le dossier garde la **même disposition** (mêmes sous-dossiers),
donc les chemins écrits dans `caster.yaml` restent bons si le nouveau dossier est monté au même
endroit.

## 4. Ce qui n'est pas repris, et pourquoi

| Quoi | Pourquoi | Ce qu'on fait à la place |
|---|---|---|
| La **base PostgreSQL du hub** (bases, blocages, comptes du back-office, réglages, historique des connexions, modération) | elle ne change pas de place : le hub reste le même, seul le caster change | rien à reprendre ; par précaution, une sauvegarde juste avant la bascule (`deploy/backup.sh`) |
| **Comptes et droits des rovers** | l'ancien caster n'en a pas | rien. Le nouveau caster sait le faire (`rover_auth_file`, éteint par défaut) : c'est une fonction nouvelle, à allumer plus tard, pas une reprise |
| **Connexions en cours** (bases et rovers branchés au moment de la bascule) | une connexion ne se transmet pas d'un programme à l'autre | elles sont coupées ; bases et rovers se rebranchent seuls (§ 6) |
| **Compteurs en mémoire** de l'ancien caster (octets, paquets, numéros de connexion) | ils repartent de zéro à chaque démarrage, déjà aujourd'hui | rien : le hub garde l'historique dans sa base, et vit déjà avec un caster qui redémarre (exercice P3 de `docs/exploitation/pannes.md`) |
| **Journaux du caster gardés par Docker** | ils ne sont pas dans le dossier du caster ; ils portent des adresses de clients ; Docker les borne déjà à 50 Mo | ils restent là où ils sont tant que l'ancien conteneur existe. Si on veut les garder : les extraire dans un dossier et le donner à l'outil (`--journaux`), qui ne garde que les lignes de moins de 182 jours. **Non essayé avec de vrais journaux Docker** |
| Lignes de journal de **plus de 182 jours**, ou sans date en tête de fichier | conservation de 6 mois, borne stricte : une ligne dont on ne peut pas prouver l'âge n'est pas gardée | écartées et comptées dans le rapport |
| **Conversion** des valeurs que le nouveau caster lit autrement (booléens inhabituels, règle de blocage mal écrite, empreinte de mot de passe d'un type refusé…) | ce n'est pas le rôle de cet outil, et un outil existe déjà pour ça | `caster-reprise` (dépôt caster, `docs/reprise.md`) les trouve à l'essai à blanc ; on les corrige **dans l'ancien dossier** avant la bascule (§ 5) |
| Synchronisation de nœuds, fichiers servis (`node`, `endpoint`, `webroots`) | le nouveau caster ne les fait pas encore | `caster-reprise` le signale comme bloquant ; l'installation du dépôt ne s'en sert pas |
| Propriétaire et groupe des fichiers, droits des dossiers, dossiers vides, liens | l'outil ne tourne pas forcément en administrateur ; un lien n'est jamais suivi | lancer l'import sous le compte du nouveau caster ; les liens sont listés « NON-REPRIS » |
| Fichiers hors du dossier donné (`.env`, `data/tls/`, sauvegardes) | ils appartiennent au hub, pas au caster | ils ne bougent pas |

## 5. L'ordre

Trois outils, chacun son rôle :

| Outil | Dépôt | Rôle | Écrit ? |
|---|---|---|---|
| `reprise-caster` | `rtkc`, `c/reprise-caster/` | copier les données dans un lot scellé, les poser, vérifier, revenir en arrière | seulement avec `--appliquer` |
| `caster-reprise` | `caster` | à l'essai à blanc : dire ce que le nouveau caster lirait autrement que l'ancien | écrit un dossier d'essai, qu'on efface |
| `caster --check` | `caster` | le nouveau caster relit le dossier posé et dit s'il l'accepte | non |

### Quelques jours avant : essai à blanc

Sur une **copie** du dossier de l'ancien caster (jamais sur la machine en service sans accord) :

1. `caster-reprise COPIE /tmp/essai` puis lire son rapport. Pour chaque écart : corriger la valeur
   dans l'ancien dossier (elle reste lisible par l'ancien caster), ou décider de l'accepter.
   Effacer `/tmp/essai`.
2. `reprise-caster exporter --ancien COPIE --lot /tmp/lot` (simulation), puis la même commande avec
   `--appliquer`.
3. `reprise-caster importer --lot /tmp/lot --nouveau /tmp/nouveau` (simulation), puis avec
   `--appliquer`.
4. `reprise-caster verifier --lot /tmp/lot --ancien COPIE --nouveau /tmp/nouveau` : doit finir par
   « Verdict : aucun écart. »
5. `caster -c /tmp/nouveau/caster.yaml --check` : le nouveau caster doit accepter le dossier.
6. `reprise-caster retour --lot /tmp/lot --nouveau /tmp/nouveau --appliquer` : `/tmp/nouveau`
   doit avoir disparu. Tout effacer.

### Le jour J

| Étape | Geste | Service |
|---|---|---|
| 1 | Sauvegarde de la base du hub (`deploy/backup.sh`) | en marche |
| 2 | **Geler les écritures** : plus de base, de compte ni de règle de blocage ajoutés ; arrêter le back-office, ou au moins n'y rien changer (c'est lui qui réécrit `generated/`) | caster en marche, rovers servis |
| 3 | `reprise-caster exporter --ancien ANCIEN --lot LOT --appliquer` | en marche |
| 4 | `reprise-caster importer --lot LOT --nouveau NOUVEAU` (simulation, lire), puis avec `--appliquer` | en marche |
| 5 | `reprise-caster verifier --lot LOT --ancien ANCIEN --nouveau NOUVEAU` → « aucun écart » | en marche |
| 6 | `caster -c NOUVEAU/caster.yaml --check` | en marche |
| 7 | **Arrêter l'ancien caster, démarrer le nouveau** sur `NOUVEAU` | **coupure** |
| 8 | Contrôler : la sourcetable liste les bases ; une base se rebranche ; un rover reçoit des corrections ; `/health` du hub dit `"caster":true` | reprise |
| 9 | Relancer le back-office, réglé pour écrire dans `NOUVEAU/generated/` ; le hub réécrit alors ses fichiers | en marche |
| 10 | `reprise-caster verifier --lot LOT --nouveau NOUVEAU` : si le hub a réécrit un fichier, l'outil dit s'il y a **les mêmes comptes et les mêmes points de montage** (0 perdu, 0 changé) | en marche |
| 11 | Chaque jour tant que `NOUVEAU/historique-ancien/` existe : `reprise-caster purger --nouveau NOUVEAU --appliquer` (§ 8) | en marche |

Les étapes 1 à 6 se font **caster en marche** : elles ne lisent que des fichiers. Si l'une d'elles
échoue, on s'arrête et rien n'a changé pour les utilisateurs.

Si l'import est interrompu (coupure de courant, commande tuée) : relancer la même commande. Elle
reprend où elle s'était arrêtée ; ce qui était déjà posé est reconnu, rien n'est fait deux fois.
Si, entre-temps, quelqu'un a posé ou modifié un fichier dans le dossier du nouveau caster, l'outil
ne l'écrase pas : il s'arrête avant d'écrire et nomme le fichier. On fait alors le retour arrière
(§ 7), qui sait mettre ce fichier de côté, puis on recommence l'import.

L'étape 7 dépend de l'installation (Docker : changer l'image et le dossier monté du service
`caster`). **Elle n'est pas écrite ni essayée ici** : cette mission s'arrête aux données. Elle
devra dire aussi comment le compte d'administration est remis à chaque démarrage, comme le fait
aujourd'hui le script de démarrage du conteneur de l'ancien caster.

## 6. Durée de coupure prévue

| Quoi | Durée | D'où vient le chiffre |
|---|---|---|
| Étapes 3 à 6 (export, import, vérification), **sans coupure** | moins de 5 s | mesuré sur la machine d'essai (4 cœurs) : 2 000 comptes, 2 000 points de montage, 200 règles et un journal de 94 Mio (1,5 million de lignes) : export 0,6 s, import 1,0 s, vérification 0,6 s, retour 0,2 s |
| Étape 7, le caster lui-même | quelques secondes | Docker relance l'ancien caster en 0,5 s (`docs/exploitation/pannes.md`, P3). **Non mesuré avec le nouveau caster** |
| Rover sans corrections | **5 à 30 s, moins d'une minute** | P3 : caster tué puis relancé, rover resservi 4 s après. P3b : après un arrêt d'une minute, rover resservi 25 s après le retour du caster, le temps que la Station se rebranche. Mesuré avec l'ancien caster, sur une pile simulée |
| Sur un vrai Raspberry Pi, avec de vraies bases | **non mesuré** | à mesurer le jour d'un essai réel, avec l'accord du propriétaire |

La durée de coupure ne dépend pas de la quantité de données : tout est copié et vérifié **avant**
d'arrêter l'ancien caster.

## 7. Retour arrière

Quand revenir : bases qui ne se rebranchent pas, rovers sans corrections, refus d'identifiants
inattendus, ou simple doute.

1. Arrêter le nouveau caster, relancer l'ancien sur son dossier d'origine. **L'ancien dossier n'a
   pas été touché** : l'outil ne l'ouvre qu'en lecture. C'est le même geste que l'étape 7, à
   l'envers, et la même durée de coupure.
2. Remettre le back-office sur l'ancien dossier `generated/`. Ce qui a été créé dans le
   back-office depuis la bascule (une base, un blocage) est dans la base du hub : le hub le
   réécrit dans les fichiers de l'ancien caster. Rien n'est perdu.
3. Pour nettoyer : `reprise-caster retour --lot LOT --nouveau NOUVEAU` (simulation), puis avec
   `--appliquer`. Le dossier du nouveau caster revient exactement à son état d'avant l'import :
   les fichiers posés sont retirés, ceux qui avaient été remplacés sont remis.
   - Si un fichier a été modifié depuis l'import (le hub a réécrit `source.auth`, par exemple),
     l'outil **ne l'écrase pas** et le dit. Avec `--malgre-modifications`, il le copie d'abord dans
     `NOUVEAU.mis-de-cote/`, puis revient en arrière. Une copie déjà mise de côté par un retour
     précédent n'est jamais écrasée : l'outil s'arrête et demande de déplacer ce dossier.
   - Si un dossier du nouveau caster a été remplacé par un lien, ou si le journal de reprise
     (`NOUVEAU/.reprise/journal`) a disparu, l'outil s'arrête sans rien écrire ni effacer : le
     retour se finit alors à la main, avec les copies gardées dans `NOUVEAU/.reprise/avant/`.
   - Un retour interrompu se relance de la même façon.
4. La base du hub n'a pas été modifiée par la reprise : il n'y a rien à restaurer. La sauvegarde
   de l'étape 1 ne sert que si autre chose a mal tourné (`deploy/restore.sh`).

Le lot (`LOT`) se garde jusqu'à ce que la bascule soit jugée bonne, puis **s'efface** : il
contient les mots de passe des sources (dossier lisible par son seul propriétaire, fichiers en
`0600`). Il ne va jamais dans Git ni dans une conversation.

## 8. Conservation : 6 mois, borne stricte

- À l'export, une ligne de journal n'est reprise que si elle a **182 jours au plus** (réglable à
  moins avec `--conservation-jours`, jamais à plus). Une ligne sans date suit la ligne datée qui
  la précède ; sans ligne datée avant elle, elle est écartée. Une ligne datée de plus d'un jour
  dans le futur, ou d'un jour qui n'existe pas, est écartée aussi : son âge n'est pas prouvé.
- À l'import, le filtre est refait à la date du jour (un lot importé une semaine après l'export
  ne ramène pas des lignes devenues trop vieilles).
- Après la bascule, les lignes reprises vieillissent : `reprise-caster purger` les efface dès
  qu'elles dépassent la borne. **Il faut le lancer chaque jour** (une ligne de `cron`) tant que
  `historique-ancien/` existe ; au bout de 182 jours il est vide et l'outil le retire.
  La durée choisie à l'export est un plafond pour la purge : on peut la raccourcir, pas l'allonger.
  `verifier` signale une ligne en retard de purge comme un écart.
- Le nouveau caster purge ses **propres** journaux (`log_retention_days`, 182 par défaut) ; il ne
  touche pas à `historique-ancien/`.
- Le plus simple, et le **choix recommandé** : **ne pas reprendre les journaux** (ne pas donner
  `--journaux`). Raison : l'historique utile (sessions, trafic) est déjà dans la base du hub, qui
  ne bouge pas ; ne rien reprendre évite d'avoir une purge de plus à surveiller pendant 6 mois.

## 9. Réglages et back-office

`reprise-caster` est un outil de passage, lancé à la main le jour de la bascule : il n'a pas
d'onglet dans le back-office et aucun service ne le lance. Ses seuls réglages sont ses options :

| Option | Choix recommandé | Raison |
|---|---|---|
| `--appliquer` | d'abord sans, lire, puis avec | voir ce qui sera écrit avant de l'écrire |
| `--journaux` | ne pas la donner | § 8 |
| `--conservation-jours` | 182 (défaut) | la durée déjà décidée pour les journaux du caster (04/12/2026) |
| `--malgre-modifications` (retour) | seulement après avoir lu la liste des fichiers modifiés | ils sont copiés de côté, mais autant savoir lesquels |

Ce qui manque pour que « tout soit réglable dans le back-office » : la purge de
`historique-ancien/` n'y est pas (ni bouton, ni réglage). Elle n'a de sens que si on reprend des
journaux. Décision attendue au § 11.

## 10. Ce qui est prouvé, et ce qui ne l'est pas

Prouvé par les essais de l'outil (`c/reprise-caster/tests/`, données fabriquées, sous ASan, UBSan
et valgrind) :

- sans `--appliquer`, rien n'est écrit (dossiers comparés avant et après chaque commande) ;
- migration complète : la cible contient exactement l'ancien dossier ;
- import coupé à **chacune** de ses étapes d'écriture, puis repris : même résultat ; coupé puis
  défait : la cible redevient ce qu'elle était ; retour lui-même coupé puis relancé ;
- dix-neuf sortes de lot abîmé (octet changé, fichier tronqué, absent, en trop, sceau faux, chemin
  qui sort du dossier…) : refusées **avant** toute écriture ;
- aucun secret factice, ni son SHA-256, ni aucune adresse de client dans aucune sortie, même
  quand un mot de passe est collé au mauvais endroit d'un fichier (ligne mal formée) ;
- lien mis à la place d'un dossier, journal de reprise disparu, fichier apparu pendant une
  coupure, deux retours forcés de suite : arrêt sans rien écraser ni effacer (cas trouvés par une
  relecture indépendante de l'outil, chacun a son essai) ;
- le dossier posé par l'outil, sur un exemple fabriqué à l'image de `deploy/caster/`, est accepté
  par `caster --check` (essai à la main, hors CI, les deux dépôts n'étant pas construits ensemble).

Pas prouvé :

- rien n'a été essayé sur le serveur d'essai, la station d'essai, ni sur de vraies données ;
- l'étape 7 (changer le caster dans Docker) et le temps de démarrage du nouveau caster ;
- la reprise de vrais journaux Docker (format des lignes, heure locale du conteneur) ;
- un dossier d'ancien caster disposé autrement que celui du dépôt (chemins absolus vers d'autres
  dossiers) : l'outil ne reprend que ce qui est **sous** le dossier donné ;
- une coupure de courant réelle (les essais tuent le programme ; ils ne coupent pas le disque) ;
- l'outil ne compare pas lui-même la base du hub aux fichiers : c'est le hub qui les réécrit, et
  l'étape 10 compare le résultat au lot.

## 11. Décisions attendues du propriétaire

1. **Journaux de l'ancien caster** : ne pas les reprendre (recommandé, § 8), ou les reprendre et
   accepter la purge quotidienne pendant 6 mois ?
2. **Deux outils** : `caster-reprise` (dépôt caster) convertit et écrit un dossier à plat ;
   `reprise-caster` (ce dépôt) copie tel quel, se reprend après coupure et sait revenir en
   arrière. Cette note emploie le premier pour l'essai à blanc et le second le jour J. Garder les
   deux ainsi, ou les réunir plus tard dans un seul ?
3. **Purge dans le back-office** : si la réponse au point 1 est « reprendre », faut-il un réglage
   et un bouton dans le hub C (onglet Caster) pour la purge de `historique-ancien/` ?
4. **Essai réel** : date et machine pour un essai à blanc sur une copie du dossier du serveur d'essai (rien
   avant un accord explicite).
