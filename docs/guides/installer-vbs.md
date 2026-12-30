# Installer et mettre en service le VBS (station virtuelle)

**Fonction expérimentale, éteinte par défaut.**

> **À lire d'abord.** Ce dépôt contient la **partie hub** du VBS : les réglages, l'écran de suivi
> et les fichiers que le hub prépare. Il **ne contient pas le code du moteur de calcul**. Le
> moteur s'appelle `vbsd`. C'est un service extérieur, publié dans son propre dépôt :
> <https://github.com/philippebourcier/millipede-vbs-service> (de Philippe Bourcier). Il
> s'appuie sur la bibliothèque MRTKLIB (<https://github.com/h-shiono/MRTKLIB>, licence
> BSD-2-Clause, voir [`THIRD_PARTY.md`](../../THIRD_PARTY.md)).
>
> Tout ce qui le concerne ici est dans [`deploy/vbsd/`](../../deploy/vbsd/README.md) : la recette qui
> télécharge `vbsd` et MRTKLIB sur GitHub, chacun à une version précise, et les compile, puis le
> lanceur. L'installation du hub s'en sert à la fin, quand la machine le permet. Sans moteur, le hub
> et le caster marchent, mais aucune station virtuelle n'est servie.

## Les mots de ce guide

- **Moteur** : le programme `vbsd`, qui calcule les bases virtuelles.
- **Lanceur** : le petit programme, fourni par ce dépôt (`deploy/vbsd/entrypoint.sh`), qui
  démarre et arrête `vbsd` dans son conteneur.
- **Recette** : le fichier qui dit à Docker comment construire une image.
- **Consigne** : l'ordre de marche ou de repos que le hub écrit pour le moteur.
- **Sourcetable** : la liste des points de montage que le caster montre aux rovers.
- **Tuile** : une case de la grille qui découpe la carte.

## À quoi ça sert

Un rover reçoit d'habitude les corrections d'une base réelle. Avec le VBS, il se connecte au
point de montage `VBS` du caster et reçoit les corrections d'une **base virtuelle**, calculée
près de lui à partir des bases voisines.

Qui fait quoi :

- le **moteur `vbsd`** calcule la base virtuelle ;
- le **caster** envoie vers `vbsd` un rover dont la base la plus proche est entre 13 et 60 km
  (`vbs_min_km` et `vbs_max_km` dans `deploy/caster/caster-vbs.yaml`) ;
- le **hub** écrit les fichiers dont `vbsd` a besoin, allume ou éteint la fonction, et montre
  son état dans Vigie (**Réseau › NEAR et VBS › VBS**).

Il arrive que `vbsd` refuse une position. Il répond alors « 404 ». Deux causes : pas assez de
bases autour, ou une base absente du document de coordonnées. Dans ce cas, **le caster sert au
rover la base la plus proche**, comme le fait le point de montage `NEAR`. Le rover n'est donc
pas laissé sans corrections.

Le nombre de places VBS est limité : 16 rovers à la fois par adresse si le VBS est public, par compte sinon ; les
suivants reçoivent la base la plus proche (`vbs_connections_per_client`, `deploy/caster/caster.yaml`).

Ce qui se passe quand `vbsd` ne répond pas du tout n'est pas écrit dans le dépôt : voir
« Ce qui n'est pas encore prouvé ».

Le hub ne promet **aucune précision** : l'écran affiche toujours « Qualité des positions : non
vérifiée ».

## Ce qu'il faut avant de commencer

- Un hub installé et qui marche (voir [les guides d'installation](README.md)).
- Un compte **administrateur** de Vigie.
- Au moins une vraie base : tant que le hub est en **mode démonstration**, la page montre un VBS
  fictif et l'interrupteur réel ne peut pas être actionné.
- Les **coordonnées de vos bases** en ECEF (X, Y, Z en mètres), dans le repère de votre réseau.
  Le repère par défaut du VBS est `ETRF2000` (variable `VBS_FRAME`).
- Un **accès à internet** depuis le serveur pendant la construction du moteur : Docker Hub pour
  l'image Debian, les dépôts de paquets Debian, et `github.com` pour `vbsd` et MRTKLIB.
- La **licence du moteur** : l'inventaire [`THIRD_PARTY.md`](../../THIRD_PARTY.md) note
  BSD-3-Clause pour `vbsd`, relevée sur le fichier `LICENSE` de son dépôt. L'image garde dans `/usr/share/doc/vbsd` les fichiers de licence
  de `vbsd`, de MRTKLIB et de tomlc99 (composant rangé dans MRTKLIB, licence MIT).
- De la place sur la machine : 4 Go libres pour la compilation. Le conteneur du moteur est limité à
  512 Mio de mémoire (`HUB_VBS_MEMORY` dans `.env`) : c'est une borne, pas une mesure.

## Les étapes

Les commandes se lancent sur le serveur, dans le dossier du dépôt (celui qui contient
`docker-compose.yml` et `.env`).

### A. Le moteur

La partie B (Vigie) peut se faire sans la partie A, mais aucune station virtuelle n'est servie
sans moteur.

1. **D'ordinaire, il n'y a rien à faire** : `deploy/install.sh` et `deploy/update.sh` l'installent en
   dernier, une fois le hub démarré, et le laissent éteint. Il n'est pas installé d'office sur une machine
   de moins de 1,8 Go de mémoire, avec moins de 4 Go libres, ou dont le processeur n'est ni x86-64 ni
   ARM 64 bits.

   Pour savoir s'il est là : la page **Réseau › NEAR et VBS › VBS** écrit « Programme vbsd absent » ou
   « Le programme vbsd n'est pas installé » dans le cas contraire.

   Ce que l'image contient, et ce que le service `vbsd` de `docker-compose.yml` lui donne
   (détails : [`deploy/vbsd/README.md`](../../deploy/vbsd/README.md)) :

   | Quoi | Où, dans le conteneur `vbsd` |
   | --- | --- |
   | le programme | `/usr/local/bin/vbsd` ; l'installation en pose une copie dans un volume à part (`vbs-programme`), que le hub lit pour l'outil de décision et que ce conteneur n'a pas |
   | l'état dit au hub | `/var/lib/vbs/bin` |
   | les fichiers écrits par le hub | `/etc/vbs`, en lecture seule |
   | le journal du moteur | `/var/log/vbsd` |
   | le caster à joindre | `caster:2101` (variable `VBS_CASTER` du conteneur), avec le mot de passe `NTRIP_SERVICE_PASSWORD` |
   | le port d'écoute | `2102` (variable `VBS_LISTEN` ; aucun port n'est publié : le moteur est seul avec le caster sur le réseau interne `vbs`, sans accès à internet) |

   Le lanceur relit la consigne du hub toutes les cinq secondes. Il ne démarre le moteur que
   lorsque le hub le demande (étape 6) et que ses fichiers sont écrits (étape 10).

2. **S'il manque**, demandez-le dans `.env`, puis relancez la mise à jour :

   ```sh
   sudo sed -i 's/^HUB_VBS=.*/HUB_VBS=on/' .env    # ou ajoutez la ligne HUB_VBS=on
   sudo ./deploy/update.sh
   ```

   Si la compilation échoue (le plus souvent, un téléchargement refusé ou coupé), le message le dit, le hub
   continue sans le moteur, et la mise à jour suivante réessaie.

3. **Pour ne pas l'avoir** : `HUB_VBS=off` dans `.env`, puis `sudo ./deploy/update.sh`. À la première
   installation : `sudo HUB_VBS=off ./deploy/install.sh`.

   Une installation plus ancienne qui avait `vbs` dans `COMPOSE_PROFILES`, ou `VBS_ENABLE=1`, garde son
   moteur et ses réglages. Le mot `vbs` peut être retiré de `COMPOSE_PROFILES` : il n'a plus d'effet.

### B. Dans Vigie

4. **Éteignez le mode démonstration** s'il est encore allumé : **Système › Données**, carte
   « Mode démonstration », interrupteur « Montrer des bases et des rovers fictifs ». Il s'éteint
   aussi tout seul à la première vraie base.

5. **Ouvrez Réseau › NEAR et VBS › VBS.** La page s'appelle « VBS (station virtuelle) ». Elle affiche
   « Éteinte sur ce hub ».

6. **Cliquez sur « Allumer le VBS »** et confirmez. Seul un administrateur voit ce bouton. Le
   hub ajoute le point de montage `VBS` à la sourcetable, écrit la consigne de marche pour
   `vbsd` et fait relire sa configuration au caster, sans rien redémarrer. Le changement est
   inscrit au journal.

7. **Préparez le document de coordonnées.** C'est un fichier JSON. Son objet `sources` donne,
   pour chaque point de montage, `x_m`, `y_m` et `z_m` en mètres. Exemple avec deux bases
   inventées :

   ```json
   {
     "sources": {
       "BASE1": { "x_m": 4200000.000, "y_m": 170000.000, "z_m": 4780000.000, "reference_frame": "ETRF2000" },
       "BASE2": { "x_m": 4210000.000, "y_m": 180000.000, "z_m": 4770000.000, "reference_frame": "ETRF2000" }
     }
   }
   ```

   `reference_frame` dit le repère des coordonnées. Une base sans ce champ prend celui du hub
   (`VBS_FRAME`) ; l'écran d'import dit combien sont dans ce cas. Vérifiez le repère avant d'importer. **Gardez ce fichier** : le hub ne rend pas les
   coordonnées une fois importées.

8. **Ouvrez « Références des bases »**, dans la carte « Administration VBS » de la page (ou par
   le bouton **Index** de la barre du haut, rubrique « Administration VBS », ligne « Références
   et coordonnées VBS »).

9. **Importez le document** : dans « Importer des coordonnées ECEF », cliquez sur le champ
   « Document JSON » et choisissez votre fichier `.json` sur votre ordinateur. Le nombre de
   points et les premiers noms s'affichent. Le bouton « Importer » reste grisé tant que le
   fichier n'est pas lisible. Cliquez sur **« Importer »** et confirmez. Il faut le rôle
   opérateur ou administrateur.

10. **Cliquez sur « Régénérer les fichiers »** et confirmez (opérateur ou administrateur). Le
    hub répond « Fichiers régénérés. » ou « Fichiers inchangés. ». Il réécrit les fichiers de `vbsd`
    (`base_cache.json`, `coordinates.json`, `reference-manifest.json`).

    Sans document de coordonnées, `vbsd` refuse partout et le caster sert la base la plus proche.

### C. Réglages facultatifs

Ces réglages sont dans `.env`. Après un changement, relancez `docker compose --profile vbs-moteur up -d`.

| Variable | Valeur par défaut | À quoi elle sert |
| --- | --- | --- |
| `VBS_MOUNTPOINT` | `VBS` | nom du point de montage |
| `VBS_FRAME` | `ETRF2000` | repère affiché à la ligne « Repère » |
| `VBS_TILES` | `hex` | forme de la grille habituelle |
| `VBS_WITNESSES` | vide | bases témoins, exclues du calcul (noms exacts, séparés par des virgules, sans espaces) |
| `VBS_ADMIN` | `1` | `0` ferme les outils « Administration VBS », même pour un administrateur |
| `VBS_ENABLE` | `0` | seulement la valeur de départ, tant que rien n'est réglé dans Vigie |
| `VBS_COVERAGE_MAX_KM` | `28` | portée dessinée sur la carte de couverture |
| `VBS_COVERAGE_STALE_H` | `12` | âge, en heures, au-delà duquel la carte est dite périmée |

Les 28 km de la carte et les 60 km du caster ne mesurent pas la même chose : 28 km est la portée
montrée sur la carte, 60 km est la distance jusqu'où le caster envoie un rover vers `vbsd`.

Deux réglages se font dans Vigie :

- **Taille et forme des tuiles**, par zone (page Réseau › NEAR et VBS › VBS, administrateur) : interrupteur
  « Régler les tuiles par zone », « Hexagones » ou « Carrés », « Surface d'une tuile (km²) », de
  25 à 2 500 km², puis **« Enregistrer et activer »**. **Ce réglage n'a pas d'effet avec le
  moteur construit par la recette** : la version de `vbsd` qu'elle télécharge ne connaît pas
  l'option `--zones`. Vigie écrit alors « Non géré par ce vbsd » et la grille habituelle sert
  partout. Avec un `vbsd` qui connaît cette option, les zones ne sont lues qu'au démarrage du
  moteur. Le hub ne le redémarre pas : il faut lancer la commande ci-dessous, qui coupe les
  rovers du VBS pendant le redémarrage.

  ```sh
  docker compose restart vbsd
  ```

- **Journal de `vbsd`** (page **Système › Données**, ligne « Journal de vbsd », champ « Durée du
  journal (jours) ») : désactivé par défaut, de 1 à 182 jours. Ce journal contient la position
  des rovers : écrivez-le dans votre politique de confidentialité. Le désactiver efface tous les
  fichiers.

## Vérifier que ça marche

Dans **Réseau › NEAR et VBS › VBS**, la carte « État observé » montre ce que le hub constate, ligne par ligne :

| Ligne | Ce qu'il faut lire |
| --- | --- |
| Programme vbsd installé | « oui » |
| Interrupteur | « allumé » |
| Moteur | « en marche », avec l'heure de son démarrage |
| Arrêts imprévus | la ligne ne paraît que si le moteur s'est arrêté de lui-même, avec la cause |
| Fichiers de référence écrits par le hub | « oui » |
| vbsd connecté au caster | « oui, flux de bases tirés : » et un nombre quand un rover est connecté au VBS ; « aucun flux » sans rover, c'est normal |
| Rapport du moteur | un âge récent, ou « non disponible avec ce moteur » |
| Qualité des positions | toujours « non vérifiée » |

Attention à trois pièges :

- la mention **« Allumé (réglage) »** dit seulement que l'interrupteur est allumé, pas que le
  moteur tourne ;
- la **ligne `VBS` de la sourcetable** apparaît dès que l'interrupteur est allumé, même sans
  moteur ;
- un rover qui obtient une réponse sur `VBS` peut recevoir une base réelle relayée, pas une base
  virtuelle.

Pour aller plus loin :

1. Dans la carte **« Couverture »**, cliquez sur **« Recalculer »** (opérateur ou
   administrateur). Les tuiles se colorent : « Station virtuelle », « Base la plus proche » ou
   « Hors couverture ».
2. Dans **« Décision pour une position »**, saisissez « Latitude (°) » et « Longitude (°) »,
   puis cliquez sur **« Demander à vbsd »**. C'est une simulation : elle ne mesure pas la
   précision.
3. Connectez un **rover témoin** au point de montage `VBS` et regardez s'il obtient une
   position fixée. C'est la seule vraie vérification.

## Éteindre

1. Dans **Réseau › NEAR et VBS › VBS**, cliquez sur **« Éteindre le VBS »** et confirmez (administrateur). Le
   point de montage `VBS` quitte la sourcetable, `vbsd` reçoit la consigne de repos et le caster
   ne le contacte plus. Un rover déjà connecté passe sur la base la plus proche ; à sa connexion
   suivante, `VBS` est refusé : il doit choisir `NEAR` ou une base.
2. **Laissez le lanceur du moteur en marche**, même au repos : c'est lui qui efface les
   fichiers de journal arrivés à échéance.
3. Pour retirer aussi le moteur : `HUB_VBS=off` dans `.env`, puis `sudo ./deploy/update.sh`. Le
   conteneur et le programme sont retirés ; les réglages, les coordonnées et le journal restent.

   Le journal n'est alors plus purgé tout seul : voir « Entretien autonome » dans
   [`deploy/vbsd/README.md`](../../deploy/vbsd/README.md). Lisez l'avertissement en gras de
   cette page avant de lancer la purge à la main.
4. Pour fermer aussi les outils « Administration VBS » : `VBS_ADMIN=0` dans `.env`, puis
   `docker compose up -d`. Les références déjà enregistrées sont gardées.

## En cas de problème

| Ce que vous voyez | Ce que ça veut dire | Quoi faire |
| --- | --- | --- |
| Pas de bouton « Allumer le VBS » | votre compte n'est pas administrateur | demandez à un administrateur |
| L'interrupteur est grisé, la page parle de VBS fictif | mode démonstration | étape 4 |
| « Programme vbsd absent » | le moteur n'est pas installé | étape 2 |
| « Conteneur du moteur arrêté » | le lanceur ne donne plus de nouvelles depuis une minute | `docker compose --profile vbs-moteur up -d vbsd` |
| « En panne, relancé » | le moteur s'arrête de lui-même ; la page dit pourquoi (port pris, IPv6 absent, mémoire, coordonnées refusées…) | corrigez la cause ; le lanceur réessaie toutes les 30 secondes |
| « Fichiers de vbsd non écrits » | le hub n'a pas encore écrit ses fichiers | étape 10 |
| « Aucune base de confiance : importez le document de coordonnées. » | pas de coordonnées | étapes 7 à 10 |
| « vbsd ne tire aucun flux » | un rover est servi par le VBS mais le moteur ne lit aucune base du caster | vérifiez que la ligne `NTRIP_SERVICE_PASSWORD` du fichier `.env` n'est pas vide |
| « Références en attente d'application » | le moteur n'a pas encore pris les nouveaux fichiers | attendez, puis comparez « Demandées par le hub » et « Appliquées par le moteur » |
| « Rapport du moteur périmé » | le moteur n'écrit plus son rapport depuis plus de 8 secondes | regardez le conteneur `vbsd` |
| La carte dit « Calcul périmé » | le calcul de couverture ne se refait plus | vérifiez `vbsd`, puis « Recalculer » |
| Les zones de tuiles restent « Pas encore appliqué » | `vbsd` ne les lit qu'au démarrage | `docker compose restart vbsd` |
| Les zones de tuiles disent « Non géré par ce vbsd » | la version de `vbsd` de la recette ne connaît pas les zones | rien à faire : la grille habituelle sert partout |
| Les outils « Administration VBS » ont disparu | `VBS_ADMIN=0`, ou mode démonstration | remettez `VBS_ADMIN=1`, ou étape 4 |

Le lanceur du moteur dit lui aussi où il en est : `repos` (éteint), `indisponible` (programme
absent ou non exécutable), `attente` (un des trois fichiers du hub manque), `demande` (tout est
là). Pour le lire :

```sh
docker compose logs --tail 20 vbsd
```

Une ligne `vbsd : consigne=… jours=… supprimes=…` paraît à chaque changement. Les lignes du
moteur lui-même n'y sont jamais : elles peuvent contenir la position des rovers et vont dans le
journal de `vbsd`, s'il est activé. Détails :
[`docs/hub-c/exploitation-vbs.md`](../hub-c/exploitation-vbs.md).

## Ce qui n'est pas encore prouvé

- **Rien de ce guide n'a été joué de bout en bout sur un vrai serveur.** Les commandes
  `docker compose` de cette page n'ont pas été lancées pour l'écrire.
- **La construction du moteur.** La recette `deploy/vbsd/Dockerfile` est fournie, mais
  **l'image Docker n'a pas été construite pour écrire ce guide**. L'installation, le refus et les échecs
  sont essayés avec un faux Docker (`deploy/vbsd/essai-installer.sh`).
- **La station virtuelle elle-même.** Le lanceur, le hub et le caster ont été essayés avec le vrai `vbsd`
  compilé aux versions de la recette, hors de Docker et sur une machine sans IPv6 (son écoute a été
  détournée vers l'IPv4) : allumage, extinction, moteur tué, figé ou port pris. Aucune correction
  calculée n'a été contrôlée dans cet essai.
- **Le repli quand `vbsd` ne répond pas du tout** (conteneur arrêté ou absent alors que le VBS
  est allumé). Le dépôt décrit seulement le cas où `vbsd` répond « 404 » : le caster sert
  alors au rover la base la plus proche, comme le fait `NEAR`.
- **La précision, la tenue en charge et les pertes de position fixée.** Les essais du hub
  emploient un faux moteur : ils vérifient ce que le hub lit, écrit et affiche, rien de plus.
- **Les chiffres de mémoire et de processeur** sont des estimations, pas des mesures.
- **Le vrai matériel.** Seule l'installation du hub a été essayée sur un Raspberry Pi ARM64, avec
  une version antérieure à la première version candidate ; le VBS n'y a pas été essayé.

## Pour aller plus loin

- [`docs/hub-c/administration-vbs.md`](../hub-c/administration-vbs.md) : les outils
  « Administration VBS » et leurs droits.
- [`docs/hub-c/exploitation-vbs.md`](../hub-c/exploitation-vbs.md) : suivre la consigne, le
  journal et sa conservation.
- [`docs/integration-vbs-rtkc.md`](../integration-vbs-rtkc.md) : ce que le hub lit du moteur,
  la carte de couverture.
- [`deploy/vbsd/README.md`](../../deploy/vbsd/README.md) : ce que fait le lanceur du moteur.

Source : `docker-compose.yml`, `.env.example`, `deploy/caster/caster-vbs.yaml`,
`deploy/vbsd/Dockerfile`, `deploy/vbsd/installer.sh`, `deploy/vbsd/README.md`, `deploy/vbsd/entrypoint.sh`, `c/rtkc-hub/vigie/vbs.js`, `vbs-administration.js`, `vbs-zones.js`,
`systeme-donnees.js`.
