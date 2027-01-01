<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Publier une version du hub

Cette page dit comment on fabrique une version du hub et comment on en fait une version GitHub.
Elle s'adresse au mainteneur du dépôt. Le paragraphe 5 s'adresse à toute personne qui télécharge
une version pour l'installer.

**À retenir : rien ne se publie tout seul.** Le flux automatique fabrique l'archive et prépare
une version **en brouillon**, que le public ne voit pas. Une personne la relit et la publie à la
main.

**Ce qu'est une version du hub.** Le hub se construit sur la machine qui l'installe
(`docker compose build`) : le projet ne publie aucune image. Une version, c'est donc **les
sources de l'étiquette, vérifiables** : une archive `rtkc-hub-<version>.tar.gz`, son empreinte
(`SHA256SUMS`) et la signature de cette empreinte (`SHA256SUMS.sig`).

**Aucune version sans signature.** Si le secret de la clé privée manque (paragraphe 2), le flux
refuse de créer une version et dit pourquoi.

**État du flux au 23 décembre 2026 :** le secret `CLE_PUBLICATION_HUB` est déposé dans
l'environnement `publication`, et la clé publique est inscrite dans le dépôt. Le flux a tourné
dans GitHub en **essai à blanc** sur `main` : les tâches « version et étiquette » et « archive
des sources » sont vertes. Un essai à blanc ne signe rien et ne crée rien. La lecture des règles
de l'environnement dans GitHub, la lecture des étiquettes, le passage de l'archive d'une tâche à
l'autre, la signature avec la vraie clé et la création du brouillon n'ont donc jamais été
joués : ils le sont pour la première fois avec la première étiquette, `v1.0.0-rc.1`
(paragraphe 7).

## 1. Ce que fait le flux, et qui fait quoi

Le flux est le fichier [`.github/workflows/publication.yml`](../.github/workflows/publication.yml).
Il démarre dans deux cas seulement : une étiquette Git `v…` est poussée, ou quelqu'un le lance à
la main dans l'onglet « Actions ». Il ne démarre jamais pour une « pull request ».

| Qui | Fait quoi |
| --- | --- |
| Le mainteneur | prépare les notes et le journal, vérifie que les essais sont verts, pose l'étiquette, relit le brouillon, clique sur « Publier » |
| Le flux, tâche « version » | refuse l'étiquette si elle n'a pas la forme `vX.Y.Z` ou `vX.Y.Z-rc.N`, si elle ne correspond pas à `c/rtkc-hub/VERSION`, si les notes manquent, si `CHANGELOG.md` ne cite pas la version (pour une version définitive : s'il n'a pas sa rubrique « Hub X.Y.Z — date »), si le commit n'est pas dans `main`, si son numéro est antérieur à celui de `main`, si c'est une version candidate d'une version définitive déjà étiquetée, si la clé publique de publication n'est pas dans le dépôt, si le script de vérification ou celui d'installation porte une autre clé, si cette page ne cite pas la clé, ou si l'environnement `publication` n'est pas protégé (paragraphe 2, étapes 1 et 2) |
| Le flux, tâche « archive » | fabrique l'archive des sources avec `tools/archive_publication.sh` (`git archive` du commit, deux fois, les deux résultats doivent être identiques), puis la relit |
| Le flux, tâche « brouillon » | reprend l'archive, la refabrique à partir du commit de l'étiquette et exige le même fichier, relit les règles de l'environnement, écrit `SHA256SUMS`, le signe avec la clé privée (`SHA256SUMS.sig`), vérifie cette signature avec la clé publique du dépôt et avec `deploy/verifier-version.sh`, écrit les notes, crée la version GitHub **en brouillon** avec l'archive, `SHA256SUMS` et `SHA256SUMS.sig` |
| Le relecteur désigné dans l'environnement `publication` (paragraphe 2) | contrôle l'exécution (paragraphe 4, étape 5), puis donne son accord : sans lui, la tâche « brouillon » ne démarre pas et ne reçoit pas la clé privée |
| L'exploitant d'un hub | vérifie l'archive qu'il a téléchargée avant d'installer (paragraphe 5) |

Les tâches « version » et « archive » sont en lecture seule (le dépôt, et pour « version » les
réglages d'Actions, afin de relire les règles de l'environnement), et ne voient jamais la clé
privée. Seule la tâche « brouillon » peut écrire et reçoit la clé privée ; elle ne construit
rien et ne décompresse jamais l'archive reçue.

**Ce qui garde la clé privée, c'est l'environnement `publication`, pas ce flux.** GitHub remet un
secret d'environnement à toute tâche, de tout fichier de flux, sur toute branche, qui écrit
`environment: publication`. Sans relecteur obligatoire et sans restriction aux étiquettes `v*`,
toute personne qui peut pousser une branche dans le dépôt pourrait donc se faire remettre la clé.
C'est pourquoi les réglages 1 et 2 du paragraphe 2 sont obligatoires, et se font avant de déposer
la clé.

**Deux clés à ne pas confondre.** La clé de publication dont parle cette page signe les versions
du logiciel ; elle appartient au projet. Elle n'a rien à voir avec la clé
`data/updates/signing.key` d'un hub installé, propre à chaque installation, qui signe les
versions de la Station que ce hub distribue à ses bases
([`docs/exploitation.md`](exploitation.md)).

## 2. Réglages à faire une fois dans GitHub

Ces réglages se font une fois, par le responsable du dépôt, **dans cet ordre**, dans le dépôt
`rtk-community/rtkc-hub`. Ceux qui ont été faits pour le dépôt de la Station ne valent pas ici :
chaque dépôt a son environnement, ses règles et son secret. Les deux premiers (l'environnement,
puis la protection des étiquettes et de la branche `main`) sont **obligatoires**, et doivent
être en place et relus à l'écran **avant** de déposer la clé privée (étape 4).

1. **Environnement `publication`** (Settings › Environments › New environment, nom exact
   `publication`). Créez-le vous-même, avant tout lancement du flux : s'il n'existe pas, GitHub
   le crée vide, donc sans aucune protection, au premier lancement. À régler, tout est
   obligatoire :
   - « Required reviewers » : cochez la case et désignez la ou les personnes qui donnent
     l'accord ;
   - « Allow administrators to bypass configured protection rules » : **décochée** ;
   - « Deployment branches and tags » : « Selected branches and tags », puis une seule règle,
     de type « Tag », avec le motif `v*`. Aucune branche. Le flux n'accepte que le motif `v*`
     (ou `v[0-9]*`) : tout autre motif, même s'il commence par « v », est refusé.

   Si vous êtes seul à tenir le dépôt, désignez-vous vous-même comme relecteur et laissez
   « Prevent self-review » décochée : sinon vous ne pourriez plus donner l'accord à votre propre
   étiquette, et la publication resterait bloquée. C'est une limite à connaître : l'accord
   protège alors contre un flux lancé à votre insu, pas contre une erreur de votre part. Dès
   qu'une deuxième personne de confiance tient le dépôt, désignez-la et cochez
   « Prevent self-review ». Tant qu'il n'y a qu'un relecteur sans cette case, le flux le
   rappelle par un avertissement à chaque publication ; il ne s'arrête pas pour cela.

   Le flux relit ces règles dans GitHub avant de fabriquer l'archive, puis juste avant de signer
   (`tools/environnement_publication.py`), et s'arrête si l'une manque. Ce contrôle sert à voir
   un oubli. Il ne remplace pas les règles : un autre fichier de flux ne le lancerait pas.
2. **Protection des étiquettes `v*` et de la branche `main`** (Settings › Rules › Rulesets),
   par deux règles, obligatoires toutes les deux :
   - cible « tags », motif `v*` : création réservée aux mainteneurs, suppression et déplacement
     interdits. Sans elle, toute personne qui peut écrire dans le dépôt peut pousser une
     étiquette `v…` sur un commit de son choix, et il ne resterait que l'accord du relecteur ;
   - cible « branches », branche `main` : toute modification passe par une « pull request »
     relue (« Require a pull request before merging »), poussée directe, poussée forcée
     (« Block force pushes ») et suppression interdites, **administrateurs compris** (aucune
     exception dans « Bypass list »). Deux garanties de cette page reposent sur `main` : le
     flux ne signe que le commit d'une étiquette qui est dans `main`, et l'exploitant prend le
     script de vérification, donc la clé publique, dans `main` (paragraphe 5). Si quelqu'un
     pouvait pousser directement dans `main`, il pourrait y mettre un script de vérification
     qui porte une autre clé, ou y pousser un commit non relu puis l'étiqueter.

   **Le flux ne contrôle pas ces deux règles** : il relit seulement celles de l'environnement.
   Relisez-les à l'écran avant de déposer le secret, et après tout changement de réglages.
3. **Reprendre la clé privée de publication.** Le hub et la Station sont signés par **la même
   clé** : il n'y a pas de clé à créer. Sa création est décrite dans le dépôt de la Station
   ([`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station), page
   `docs/publication.md`, paragraphe 2). Il faut une des copies hors ligne de la clé privée.

   **Jamais dans une conversation avec un assistant, jamais dans un message, jamais dans un
   journal ni une capture d'écran** : une clé privée qui a été affichée ou copiée ailleurs est à
   considérer comme perdue (paragraphe 8).

   Sur une machine Linux (ou WSL sous Windows) avec OpenSSL 3 (`openssl version` doit répondre
   `OpenSSL 3.` ou plus), copiez la clé dans un dossier en mémoire, qui ne touche pas le disque :

   ```sh
   umask 077
   mkdir /dev/shm/cle-publication && cd /dev/shm/cle-publication
   cp /chemin/de/la/copie/cle-publication-station.pem cle-publication.pem
   chmod 600 cle-publication.pem
   printf 'ed25519:%s\n' "$(openssl pkey -in cle-publication.pem -pubout -outform DER | tail -c 32 | base64)"
   ```

   La dernière commande doit répondre exactement la ligne du fichier
   [`deploy/cle-publication.pub`](../deploy/cle-publication.pub) du dépôt, rappelée au
   paragraphe 8. Sinon, ce n'est pas la bonne clé : n'allez pas plus loin.
4. **Déposer la clé privée dans GitHub**, comme secret de l'environnement `publication` (et pas
   comme secret du dépôt : seule la tâche « brouillon », après l'accord du relecteur, doit la
   recevoir). **Ne déposez pas le secret tant que les étapes 1 et 2 ne sont pas faites et relues
   à l'écran.** Nom exact du secret : `CLE_PUBLICATION_HUB`. Valeur : tout le contenu du fichier
   de la clé privée, première ligne (« BEGIN ») et dernière ligne (« END ») comprises.

   La voie normale est l'outil `gh` : la clé va du fichier à GitHub sans passer par l'écran, par
   le presse-papiers ni par l'historique du terminal.

   ```sh
   gh secret set CLE_PUBLICATION_HUB --env publication --repo rtk-community/rtkc-hub < cle-publication.pem
   gh secret list --env publication --repo rtk-community/rtkc-hub
   ```

   La seconde commande doit montrer `CLE_PUBLICATION_HUB`. GitHub ne montre plus jamais la
   valeur d'un secret : gardez vos copies hors ligne. Puis effacez la copie de travail :

   ```sh
   shred -u cle-publication.pem
   ```

   Sans `gh` seulement, par la page de GitHub (Settings › Environments › `publication` › « Add
   environment secret ») : la clé passe alors par l'écran et par le presse-papiers. Personne
   derrière l'écran, pas de partage d'écran ni d'enregistrement en cours, historique et
   synchronisation du presse-papiers coupés ; videz le presse-papiers aussitôt après. En cas de
   doute, considérez la clé comme vue par quelqu'un d'autre (paragraphe 8).
5. **La clé publique est déjà dans le dépôt**, à trois endroits qui doivent porter la même
   ligne : le fichier `deploy/cle-publication.pub` et la ligne `CLE_PUBLICATION="…"` des scripts
   `deploy/verifier-version.sh` et `deploy/installer-debian.sh`. La CI et le flux de publication
   le contrôlent. Pour le contrôler depuis la racine d'une copie du dépôt :

   ```sh
   python3 -I tools/signature_publication.py depot --exiger
   python3 -I deploy/test-signature-publication.py
   ```

   La première commande doit répondre « clé de publication : ed25519:…, la même dans :
   deploy/verifier-version.sh, deploy/installer-debian.sh ». Elle refuse aussi si cette page ne
   cite pas la clé du dépôt.

Pourquoi la clé est écrite dans le script : une archive, son `SHA256SUMS` et sa signature sont
téléchargés au même endroit. Si la clé publique venait aussi de là, celui qui remplacerait
l'archive remplacerait la clé avec. Elle vient donc du dépôt, avec le script de vérification.

## 3. Numéros de version

- Le numéro du hub est dans un seul fichier : `c/rtkc-hub/VERSION`, de la forme
  `MAJEUR.MINEUR.CORRECTIF` (par exemple `1.0.0`), sans suffixe. Il se relève avec
  `tools/paquet/nouvelle-version.sh`, par une modification relue comme les autres ; la CI
  refuse un numéro qui recule (`tools/paquet/versions.py`).
- Une **version définitive** porte l'étiquette `vX.Y.Z` (par exemple `v1.0.0`).
- Une **version candidate** porte l'étiquette `vX.Y.Z-rc.N` (par exemple `v1.0.0-rc.1`, puis
  `v1.0.0-rc.2`) : N est un nombre entier à partir de 1, précédé d'un point. `X.Y.Z` doit être
  le numéro du fichier `VERSION`. Pour une version candidate, **le fichier `VERSION` ne change
  pas** : le programme de la candidate `1.0.0-rc.1` porte le numéro `1.0.0`. Vigie (**Serveur** et
  **Mises à jour**), le rapport technique et le lien « Signaler un problème » disent
  `1.0.0-rc.1`, d'après l'étiquette installée que l'agent de la machine relève dans le dépôt.
  Sans cette étiquette, ou sans nouvelles de l'agent, **Serveur**, le rapport et le lien disent
  `1.0.0` : c'est alors le nom de l'archive et de son dossier (`rtkc-hub-1.0.0-rc.1`) qui dit quelle
  candidate est installée. Pendant un quart d'heure environ après une mise à jour, l'ancienne
  candidate peut encore être dite.
- **Ordre des versions** : `1.0.0-rc.1`, puis `1.0.0-rc.2`, … `1.0.0-rc.9`, `1.0.0-rc.10`, puis
  `1.0.0`. C'est l'ordre de la norme SemVer.
- **Le point avant N compte.** SemVer compare comme un nombre un identifiant fait seulement de
  chiffres (`rc.10` vient après `rc.9`), mais comme un texte `rc10`, qu'il classerait avant
  `rc2`. Le flux refuse donc la forme collée (`v1.0.0-rc1`), ainsi que `rc.0` et un zéro devant
  (`rc.01`).
- **On ne publie pas un numéro déjà dépassé.** Si `main` est passée à `1.0.1`, une étiquette
  `v1.0.0…` posée après coup est refusée. De même, une version candidate (`v1.0.0-rc.3`) est
  refusée quand l'étiquette de la version définitive (`v1.0.0`) existe déjà dans le dépôt. Ce
  second contrôle se fait dans le flux seulement (il lit les étiquettes du dépôt) ; il ne
  refuse pas une candidate de rang plus petit qu'une candidate déjà posée (`rc.1` après `rc.2`).

Ces règles sont contrôlées par `tools/version_publication.py`, lancé par le flux. Pour essayer
une étiquette avant de la poser :

```sh
python3 -I tools/version_publication.py refs/tags/v1.0.0-rc.1
```

## 4. Publier, pas à pas

Avant de publier, vérifier les commandes de Vigie et des guides sur les programmes
de la version candidate. Suivre la [procédure hors ligne](validation/commandes-installees.md)
avec les images Hub, VBS et PostgreSQL en cache et le dossier des exécutables Station.
Depuis le dépôt de la candidate, dans un environnement isolé, exécuter

```sh
python3 -B tools/essai_commandes.py --hub "$IMAGE_HUB" --vbsd "$IMAGE_VBSD" --station "$BIN_STATION"
```

Conserver le résultat avec la révision testée. Si une dépendance manque ou si une
commande échoue, résoudre le problème avant publication. Le contrôle sans Docker de
la CI ne suffit pas pour valider les programmes livrés.

1. **Préparer, par une modification relue et entrée dans `main` :**
   - les notes `docs/notes-de-version/<version>.md` (par exemple `1.0.0-rc.1.md`). Leurs liens
     vers le dépôt s'écrivent en relatif (`../../README.md`, `../publication.md`) : le flux les
     convertit, et refuse un lien relatif d'une autre forme ;
   - une ligne dans `CHANGELOG.md` qui cite la version entière, par exemple `1.0.0-rc.1` (sans
     elle, le flux refuse l'étiquette). Une version définitive demande plus : sa rubrique
     « `## Hub X.Y.Z — date` », écrite par `tools/paquet/nouvelle-version.sh` ;
   - le paragraphe « Installation rapide » du `README.md` : dire qu'une version existe et
     renvoyer au paragraphe 5 de cette page ;
   - `c/rtkc-hub/VERSION`, seulement si le numéro change ;
   - **pour la version définitive qui suit des versions candidates** (`1.0.0` après
     `1.0.0-rc.1`), lancez `tools/paquet/nouvelle-version.sh hub 1.0.0` : `VERSION` porte déjà
     ce numéro et ne change pas, mais la rubrique « À venir » du journal devient
     « Hub 1.0.0 — date ». **Faites-le en dernier, une fois la dernière candidate validée** :
     l'outil l'accepte une seule fois, tant qu'aucune rubrique ne porte ce numéro, et ce qui
     s'ajoute ensuite sous « À venir » serait à déplacer à la main. Il exige l'étiquette d'une de
     ces candidates dans votre copie du dépôt (`git fetch --tags origin`), mais ne sait pas si
     elle a été validée : c'est à vous d'en décider.
2. **Vérifier que les essais sont verts** sur le commit de `main` qu'on va étiqueter (onglet
   « Actions »). Le flux de publication ne rejoue pas ces essais.
   Jouer aussi, à la main, toute la chaîne avec la **Station publiée** : appairage, corrections
   jusqu'au rover, mise à jour après accord, coupure et retour du hub. Le même essai passe chaque
   dimanche (`c23-preuves.yml`), avec la Station construite depuis ses sources publiées ; ici, il juge le
   programme que les utilisateurs installent. Ce programme vient de l'archive de la Station pour PC (`x86_64-unknown-linux-musl`),
   signature vérifiée comme l'explique sa page de publication.

   Il faut un PC sous Ubuntu 24.04 avec `git` et `make`. Le premier script installe le
   reste : gcc-14, PostgreSQL 19, `python3-cryptography`, les bibliothèques, et le droit de créer un
   réseau privé sans être administrateur. Il change donc les réglages du PC et arrête son service
   PostgreSQL : à lancer sur un PC d'essai, jamais sur la machine d'un hub.

   ```sh
   .github/scripts/c23-preuves-outils.sh
   make -C c_port BUILD=build-rover-asan build-rover-asan/rtkc-rover
   make -C c/rtkc-hub verif-station-chaine-c STATION_C=/chemin/de/l/archive/rtkc-station
   ```

   La vérification dure un quart d'heure environ et n'utilise pas le réseau.
3. **Faire un essai à blanc** : onglet « Actions » › « Publication » › « Run workflow », sur la
   branche `main`. L'archive est fabriquée et contrôlée sous le nom `X.Y.Z-essai`, rien n'est
   signé, rien n'est créé. Si une tâche échoue, corriger avant d'aller plus loin. Sur un PC, la
   même chose se joue sans GitHub :

   ```sh
   python3 -I tools/version_publication.py refs/heads/main
   mkdir /tmp/essai-archive && tools/archive_publication.sh 1.0.0-essai /tmp/essai-archive
   python3 -I deploy/test-signature-publication.py
   ```

4. **Poser l'étiquette sur ce commit précis**, celui des étapes 2 et 3, et la pousser. Donnez
   son identifiant à `git tag` : sans lui, l'étiquette tomberait sur la tête de `main` du
   moment, qui a pu avancer depuis vos contrôles.

   ```sh
   git fetch origin main
   commit=…                              # l'identifiant complet du commit contrôlé aux étapes 2 et 3
   git merge-base --is-ancestor "$commit" origin/main && echo "dans main"
   git tag v1.0.0-rc.1 "$commit"
   git rev-parse 'v1.0.0-rc.1^{commit}'  # doit répondre le même identifiant
   git push origin v1.0.0-rc.1
   ```

5. **Suivre le flux** dans l'onglet « Actions ». Quand l'archive est faite, GitHub demande
   l'accord du relecteur (« Review deployments ») : c'est cet accord qui donne la clé privée à
   la tâche « brouillon ». **Si aucun accord n'est demandé, l'environnement n'est pas protégé** :
   annulez l'exécution et refaites les étapes 1 et 2 du paragraphe 2 avant toute autre étiquette.
   **Le relecteur refuse toute demande d'accord qu'il n'attendait pas.** Avant de donner
   l'accord, il contrôle :
   - **d'abord, et par lui-même, que le commit de l'exécution est dans `main`** et que c'est
     celui qui a été relu et essayé (étape 2). C'est le contrôle qui compte. L'identifiant du
     commit est affiché en haut de la page de l'exécution ; sur son propre PC :

     ```sh
     git fetch origin main
     git merge-base --is-ancestor <identifiant du commit> origin/main && echo "dans main"
     ```

     Pourquoi par lui-même : pour une étiquette, GitHub exécute le fichier de flux **du commit
     étiqueté**. Un commit qui n'est pas dans `main` peut porter un fichier de même nom, avec
     les mêmes tâches et les mêmes étapes, qui ne contrôle rien et affiche tout en vert. Les
     coches vertes des points suivants ne valent donc que si ce premier point est acquis ;
   - que c'est bien le flux « Publication » (fichier `.github/workflows/publication.yml`), et
     pas un autre flux qui demanderait le même environnement ;
   - que la référence est l'étiquette attendue (`v1.0.0-rc.1`, par exemple), posée par une
     personne connue ;
   - que la tâche « version et étiquette » est verte, étapes « Le commit de l'étiquette est
     dans main » et « Règles de l'environnement » comprises, et que la tâche « archive des
     sources » est verte.

   Un seul doute : refuser (« Reject »). Rien n'est alors signé ni créé.

   **L'accord se donne dans les 24 heures** qui suivent la tâche « archive » : l'archive
   déposée pour la tâche « brouillon » n'est gardée qu'un jour. Passé ce délai, ou pour
   relancer la tâche « brouillon » le lendemain, relancez toutes les tâches (« Re-run all
   jobs ») : relancer « brouillon » seule échouerait, faute d'archive.
6. **Relire le brouillon** dans « Releases » : un fichier `rtkc-hub-<version>.tar.gz`, un
   fichier `SHA256SUMS`, un fichier `SHA256SUMS.sig`, les notes (elles rappellent la clé
   publique : comparez-la au fichier `deploy/cle-publication.pub` du dépôt), la case
   « pre-release » cochée pour une version candidate. Télécharger les trois fichiers et les
   vérifier comme au paragraphe 5. Installer l'archive sur une machine d'essai si possible, et
   corriger alors dans le brouillon la phrase des notes qui dit que l'archive n'a été installée
   nulle part : dire sur quelle machine et ce qui a été vu.
7. **Publier** : bouton « Publish release ». C'est le seul geste qui rend la version publique.
8. **L'annoncer aux hubs installés** : par une modification relue de `main`, ajouter la version à
   [`deploy/versions-publiees.json`](../deploy/versions-publiees.json) (paragraphe 4 bis).
   **Jamais avant l'étape 7** : une étiquette qui n'existe pas encore est ignorée, et les hubs
   écrivent « impossible à vérifier » tant qu'elle est dans la liste. C'est aussi cette liste que lit
   `deploy/installer-debian.sh` : **tant qu'elle est vide, il refuse d'installer**.

En cas d'échec d'une tâche : la relancer (« Re-run jobs », dans les 24 heures ; au-delà,
« Re-run all jobs »), ou lancer le flux à la main sur l'étiquette. Si un brouillon existe déjà pour cette étiquette, le flux refuse de l'écraser : le
supprimer d'abord (paragraphe 6).

## 4 bis. Annoncer une version aux hubs installés

Chaque hub lit la liste `deploy/versions-publiees.json` de la branche `main`, toutes les 5
minutes, avec la récupération `git` qu'il fait déjà. Rien n'est envoyé, rien n'est suivi, et
**rien ne s'installe seul** : un administrateur voit un bandeau, puis clique « Mettre à jour »
dans **Système › Mises à jour**. La liste est vide tant qu'aucune version n'est annoncée.

```json
{"format": 1, "versions": [
  {"version": "1.0.1", "etiquette": "v1.0.1", "publiee_le": "2027-01-10T09:00:00Z",
   "gravite": "normale",
   "resume": {"fr": "Corrige la carte des bases.", "en": "Fixes the base map."},
   "etalement": [[0, 10], [3, 50], [7, 100]],
   "suspendue": false}
]}
```

| Champ | À écrire |
| --- | --- |
| `version`, `etiquette` | le numéro, et le même avec `v` devant. L'étiquette doit exister dans le dépôt et son commit être dans `main` |
| `publiee_le` | date et heure UTC de la publication ; l'étalement compte à partir d'elle |
| `gravite` | `normale` : bandeau jaune ; `securite` (faille corrigée) ou `defaut-grave` : bandeau rouge |
| `resume` | une ligne par langue, 300 caractères au plus, sans mise en forme |
| `etalement` | paires `[jour, pourcentage de hubs]`, croissantes, terminées par 100 |
| `suspendue` | `false` ; `true` arrête l'annonce |

**La gravité se déclare, elle n'est jamais devinée.** Absente ou mal écrite, elle vaut
« normale ». Mettez `securite` ou `defaut-grave` seulement si laisser l'ancienne version en
service est dangereux. Une version ordinaire publiée ensuite ne cache pas la précédente : tant
que la correction grave manque sur un hub, son bandeau reste rouge.

**Le numéro monte toujours.** Une version de numéro plus bas publiée après une plus haute (une
`1.0.5` après la `1.1.0`) n'est annoncée à aucun hub déjà en `1.1.0`, même grave : donner à une
correction de sécurité un numéro plus haut que toutes les versions publiées.

**L'étalement.** Avec les valeurs ci-dessus, 10 % des hubs montrent le bandeau le premier jour,
la moitié au troisième, tous au septième. Chaque hub fait son propre tirage, sur sa machine : il
ne change pas d'un jour à l'autre, et il est refait à chaque version. Une version `securite` ou
`defaut-grave` est montrée à tous tout de suite, quel que soit l'étalement écrit. « Rechercher »
montre toujours la version, même avant le tour de ce hub.

**Suspendre.** Dès qu'une version annoncée se révèle fautive : `"suspendue": true`, par une
modification de `main`. Au passage suivant de chaque hub (5 minutes environ), le bandeau
disparaît et l'installation est refusée ; une installation demandée mais pas encore commencée
est retirée. Un hub qui l'a déjà installée le lit dans Système ›
Mises à jour. Ne retirez pas l'entrée et ne supprimez pas l'étiquette : les hubs perdraient cette
information. La suspension ne ramène aucun hub en arrière.

**Versions candidates.** Une version `-rc.N` n'est montrée qu'à un hub déjà installé sur une
candidate, ou dont l'administrateur a allumé « Proposer aussi les versions candidates (rc) »
(éteint d'origine).

**Contrôler avant de proposer la modification :**

```sh
python3 -I deploy/host/versions_publiees.py strict deploy/versions-publiees.json && echo bon
```

Les essais du dépôt refusent un fichier mal formé. Un hub, lui, ignore l'entrée fautive et écrit
« impossible à vérifier » plutôt que « à jour ».

## 5. Vérifier une version téléchargée, puis l'installer

Sur une installation neuve de Debian 13 ou Ubuntu 24.04, `deploy/installer-debian.sh` fait tout ce paragraphe seul, avec la clé
publique qu'il porte ([`docs/exploitation.md`](exploitation.md#installation-sur-une-debian-13-neuve)).
Ce qui suit est la marche à la main.

Chaque version porte trois fichiers : l'archive `rtkc-hub-<version>.tar.gz`, `SHA256SUMS`
(l'empreinte de l'archive) et `SHA256SUMS.sig` (la signature de `SHA256SUMS` par la clé de
publication). Vérifier une version, c'est vérifier la signature de `SHA256SUMS`, puis
l'empreinte de l'archive.

**Ne prenez pas les fichiers « Source code (zip) » et « Source code (tar.gz) »** que GitHub
ajoute à chaque page de version : GitHub les fabrique à la demande, ils ne sont pas signés.

Téléchargez les trois fichiers dans le même dossier, depuis la page de la version ou ainsi (ici
pour la version `1.0.0-rc.1`). Remplacez cet exemple partout par le numéro réellement publié.
Sans les trois fichiers ou en cas d’erreur, arrêtez-vous.

```sh
mkdir version-hub
```

```sh
cd version-hub
```

```sh
base=https://github.com/rtk-community/rtkc-hub/releases/download/v1.0.0-rc.1
```

```sh
curl -fsSLO "$base/rtkc-hub-1.0.0-rc.1.tar.gz"
```

```sh
curl -fsSLO "$base/SHA256SUMS"
```

```sh
curl -fsSLO "$base/SHA256SUMS.sig"
```

**Avec le script de vérification.** Prenez `verifier-version.sh` dans le dépôt (pas dans
l'archive que vous voulez vérifier), puis :

```sh
curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/verifier-version.sh
```

```sh
bash verifier-version.sh rtkc-hub-1.0.0-rc.1.tar.gz
```

Rien n'est installé ni modifié, et `sudo` n'est pas nécessaire. La réponse attendue est une
ligne « signature de publication vérifiée (clé ed25519:…), empreinte de … vérifiée ». Toute
autre réponse (« signature absente », « signature fausse », « empreinte SHA-256 fausse »…) veut
dire : n'installez pas ce fichier. `bash verifier-version.sh --cle` écrit la clé que le script
porte.

**À la main, avec `openssl` seulement** (OpenSSL 3). La clé publique est la ligne du fichier
[`deploy/cle-publication.pub`](../deploy/cle-publication.pub) du dépôt, branche `main` ; la même
est écrite au paragraphe 8 de cette page. **Ne la prenez jamais sur la page de la version** :
ses notes la rappellent, mais cette page se modifie avec les mêmes droits que les fichiers à
télécharger. Qui remplacerait l'archive y remplacerait aussi la clé.

```sh
cle='ed25519:…'        # la ligne de deploy/cle-publication.pub
{ printf '\060\052\060\005\006\003\053\145\160\003\041\000'; printf '%s' "${cle#ed25519:}" | base64 -d; } > cle-publication.der
sed 's/^ed25519://' SHA256SUMS.sig | base64 -d > SHA256SUMS.sig.bin
openssl pkeyutl -verify -pubin -inkey cle-publication.der -keyform DER -rawin -in SHA256SUMS -sigfile SHA256SUMS.sig.bin \
  && sha256sum -c --ignore-missing SHA256SUMS
```

La première réponse doit être `Signature Verified Successfully`, la seconde `OK` pour
l'archive. (La deuxième ligne remet la clé au format qu'attend `openssl` : un en-tête fixe de 12
octets, puis les 32 octets de la clé.)

**Ce que cette vérification prouve, et ce qu'elle ne prouve pas.** Elle prouve que l'archive est
celle que le flux de publication du dépôt a signée : quelqu'un qui remplacerait les fichiers de
la page de téléchargement, sans la clé privée, serait refusé. Elle ne prouve rien si le dépôt
lui-même, ou la clé privée, est tombé entre d'autres mains : la clé publique et le script
viennent du dépôt, branche `main`. Leur valeur tient donc à la protection de cette branche
(paragraphe 2, étape 2), que vous ne pouvez pas voir de l'extérieur. Comparez la clé affichée par le script avec celle du paragraphe 8, lue dans
le dépôt, et avec l'historique du fichier de la clé (« History » sur sa page) : elle ne change
que par une modification relue et annoncée. Elle ne dit rien non plus de ce que l'installation
télécharge ensuite (paragraphe 7).

**Installer cette version précise, depuis l'archive vérifiée :**

```sh
tar xzf rtkc-hub-1.0.0-rc.1.tar.gz
```

```sh
cd rtkc-hub-1.0.0-rc.1
```

```sh
less deploy/install.sh                # le lire avant de le lancer
```

```sh
sudo ./deploy/install.sh              # options : sudo ./deploy/install.sh --help
```

Le hub s'installe dans ce dossier : placez-le d'abord là où il restera (par exemple
`/opt/rtkc-hub`). **Limite importante :** `deploy/update.sh` et le bouton de mise à jour de
Vigie passent par `git` ; un hub installé depuis l'archive ne se met donc pas à jour avec eux.

**Installer cette version précise en gardant `git`**, pour pouvoir mettre à jour ensuite :
clonez le dépôt sur l'étiquette, puis comparez le clone à l'archive vérifiée.

```sh
git clone --branch v1.0.0-rc.1 https://github.com/rtk-community/rtkc-hub
```

```sh
tar xzf rtkc-hub-1.0.0-rc.1.tar.gz
```

```sh
diff -r --no-dereference --exclude=.git rtkc-hub-1.0.0-rc.1 rtkc-hub \
  && diff <(cd rtkc-hub-1.0.0-rc.1 && find . -type f -perm -u+x | sort) \
          <(cd rtkc-hub && find . -name .git -prune -o -type f -perm -u+x -print | sort) \
  && echo "identiques"
```

```sh
cd rtkc-hub
```

Arrêtez-vous si le message `identiques` n’est pas apparu. Pour restaurer un serveur,
**remettez les fichiers sauvegardés maintenant**, avant tout démarrage.
Pour une installation neuve, lancez le programme de la version vérifiée.

```sh
sudo ./deploy/install.sh
```

La réponse « identiques » dit que les fichiers du clone sont ceux de l'archive signée : la
première comparaison porte sur le contenu des fichiers et sur les liens (comparés comme des
liens, sans les suivre), la seconde sur la liste des fichiers exécutables, que `diff -r` ne
regarde pas. Ces commandes demandent `bash` et les outils GNU (`diff`, `find`). Faites cette
comparaison sous Linux : sous Windows, `git` peut changer les fins de ligne. **Limite
importante :** un clone posé sur une étiquette n'est sur aucune branche. Le bouton « Mettre à jour le
hub » de Vigie, `deploy/update.sh main`, et `deploy/update.sh` sans argument si l'étiquette n'est pas
dans la liste des versions publiées, le font alors avancer vers le dernier code de la branche par
défaut du dépôt. Ce n'est pas une version publiée, et rien n'y est vérifié. Ce comportement est rejoué
sur de petits dépôts d'essai (`deploy/test-maj-suivi.py`, `deploy/test-update-relance.sh`) ; il n'a pas
été essayé sur un hub installé.

**Pour passer d'une version publiée à la suivante**, et à rien d'autre : le bouton « Mettre à
jour » de Système › Mises à jour, ou

```sh
sudo ./deploy/update.sh                    # la dernière version publiée
sudo ./deploy/update.sh --version v1.0.1   # celle-ci
```

Sans argument, `update.sh` ne reste sur les versions publiées que si une version publiée est installée
([exploitation](exploitation.md#mises-à-jour)).

La version doit être dans la liste des versions publiées et ne pas être suspendue ; un hub déjà
plus récent n'est pas ramené en arrière. La signature de l'archive n'est pas vérifiée par cette
voie : elle fait confiance au dépôt `git` (paragraphe 7).

## 6. Retour arrière

**Un brouillon raté** (mauvais fichiers, mauvaises notes) : le supprimer dans « Releases ».
Personne ne l'a vu. Corriger, puis relancer le flux à la main sur la même étiquette. Si la
correction demande un autre commit, ne pas déplacer l'étiquette : poser la suivante (`-rc.2`).
Une étiquette déplacée arrête le flux : avant de créer le brouillon, il compare le commit de
l'étiquette à celui de l'archive, et ne crée rien s'ils diffèrent.

**Une version publiée qui se révèle fautive :**

1. si elle est annoncée, **la suspendre d'abord** dans `deploy/versions-publiees.json`
   (`"suspendue": true`, paragraphe 4 bis) : les hubs cessent de la proposer ;
2. la retirer de la vue du public en la repassant en brouillon
   (`gh release edit v1.0.0-rc.1 --draft`), ou au moins la marquer « pre-release » pour qu'elle
   ne soit plus la dernière version proposée ;
3. écrire en tête de ses notes ce qui ne va pas ;
4. corriger dans `main`, puis publier une nouvelle version avec un nouveau numéro. On ne
   remplace jamais les fichiers d'une version déjà publiée, et on ne réutilise jamais une
   étiquette : des personnes ont peut-être déjà vérifié les anciennes empreintes ;
5. si la faute est grave, relever la version minimale (paragraphe 8).

**Sur un hub déjà installé avec la version fautive :** le retour à une version précédente n'est
pas automatique. `deploy/update.sh` fait une copie de la base avant chaque mise à jour, et
[`docs/exploitation/restauration.md`](exploitation/restauration.md) décrit la remise en service
depuis une sauvegarde. Le retour d'un hub en service à une version publiée plus ancienne n'a
pas été essayé.

## 7. Limites connues

- **La signature avec la vraie clé se joue pour la première fois avec la première version
  candidate, `1.0.0-rc.1`.** Avant elle, le flux n'a tourné dans GitHub qu'en essai à blanc
  (23 décembre 2026), et la signature et sa vérification n'ont été essayées qu'avec des clés
  jetables, sur un PC et dans GitHub.
- **L'installation depuis une archive n'a pas été essayée.** `deploy/install.sh` part du dossier
  où il se trouve et n'appelle pas `git`, mais aucune installation complète n'a été faite depuis
  une archive publiée, ni sur un PC ni sur un Raspberry Pi.
- **`deploy/installer-debian.sh` n'a jamais pris une vraie version** : il a été essayé avec une
  version et une clé d'essai, jusqu'à l'appel de `deploy/install.sh`. Il ne lit pas
  `VERSION_MINIMALE` : il ne prend que la plus haute version non suspendue de la liste de `main`.
- **La mise à jour ne vérifie aucune signature.** `deploy/update.sh` passe par `git` : avec
  `--version`, il installe le commit de l'étiquette, après avoir contrôlé qu'elle est dans la
  liste des versions publiées et dans `main` ; sans argument, il fait de même avec la dernière version
  publiée si une version publiée est installée, et suit une branche sinon. Dans tous les
  cas, il fait confiance au dépôt. Un hub installé depuis l'archive, sans `git`, ne reçoit
  aucune annonce : Vigie y écrit « impossible à vérifier ».
- **L'annonce d'une version n'a jamais servi pour de vrai.** Aucune version du hub n'est encore
  annoncée ; la lecture, l'étalement et l'installation ont été essayés sur de petits dépôts
  d'essai et un faux hub, pas sur un hub installé.
  L'installation sous Windows (`deploy/install.ps1`, pour essayer seulement) prend la branche
  `main` et ne vérifie rien non plus.
- **La signature couvre les sources du dépôt, pas ce que l'installation télécharge ensuite.**
  `deploy/install.sh` installe des paquets Debian et Docker, télécharge le fichier d'antennes
  `igs20.atx`, et la construction tire des images de registres publics. Les images de base des
  `Dockerfile` sont fixées par leur empreinte ; plusieurs images des fichiers `docker-compose`
  ne le sont pas (liste : `python3 -I tools/images_epinglees.py compose`), ni les paquets
  installés dans les images. Le moteur du VBS, sauf `HUB_VBS=off`, vient de
  deux autres dépôts, à des commits fixés. Voir [`docs/images-epinglees.md`](images-epinglees.md).
- **Il faut OpenSSL 3 sur la machine qui vérifie** : c'est la version de Debian 12 et 13 et
  d'Ubuntu 24.04. La vérification a été essayée avec OpenSSL 3.0.13 seulement. Sur un système
  plus ancien, le script s'arrête et le dit : vérifiez alors l'archive sur un autre ordinateur.
- **Une archive ancienne et bien signée reste acceptée tant que la version minimale est vide.**
  La signature ne dit pas qu'une version est la dernière. Seul le relèvement de
  `VERSION_MINIMALE` (paragraphe 8) écarte une version retirée, et une copie ancienne de
  `verifier-version.sh` garde son ancienne version minimale : reprenez toujours le script dans
  le dépôt.
- **Même clé que la Station.** Une fuite de la clé privée, par l'un ou l'autre dépôt, touche
  les deux produits (paragraphe 8).
- **La protection de `main` et des étiquettes n'est pas contrôlée par le flux.** Il relit les
  règles de l'environnement `publication`, pas les règles du dépôt (paragraphe 2, étape 2).
  Si `main` accepte une poussée directe, le contrôle « le commit est dans `main` » et la clé
  publique lue dans `main` ne valent plus rien, et rien ne le signale.
- **Lecture des étiquettes du dépôt : jamais jouée dans GitHub.** Le refus d'une candidate
  posée après sa version définitive lit les étiquettes par `git ls-remote`, sans identifiant,
  comme la lecture de `main` juste avant. Si cette lecture échoue, le flux s'arrête avant de
  fabriquer l'archive, sans rien signer.
- **L'archive n'est pas recomparée au commit fichier par fichier.** `git archive` applique
  certains attributs de `.gitattributes` qui changent le contenu des fichiers. Le script refuse
  ceux qu'il connaît (`export-ignore`, `export-subst`, `ident`, `eol=crlf`, `filter`,
  `working-tree-encoding`) et fixe les réglages de fin de ligne ; le dépôt n'en porte aucun
  aujourd'hui. C'est une liste, pas une comparaison du contenu.
- **Contrôle des règles de l'environnement : jamais joué dans GitHub.**
  `tools/environnement_publication.py` a été essayé sur des réponses écrites pour l'essai,
  d'après la forme documentée de l'API de GitHub. Si le jeton du flux n'a pas le droit de lire
  ces règles, ou si la forme réelle diffère, le flux s'arrête avant de fabriquer l'archive, sans
  rien signer : cela se verra à la première étiquette, pas à l'essai à blanc (qui ne fait pas ce
  contrôle).
- **Passage de l'archive entre les tâches : jamais joué dans GitHub.** Les actions `checkout`,
  `upload-artifact` et `download-artifact` sont fixées par leur empreinte, reprise du flux de la
  Station ; leur fonctionnement réel dans ce flux se verra à la première étiquette (un essai à
  blanc ne dépose rien).
- **Archive reproductible sur une même machine, pas garantie d'une machine à l'autre.** Deux
  fabrications du même commit ont donné le même fichier sur un PC (git 2.43, gzip 1.12). Avec
  une autre version de `git` ou de `gzip`, les octets peuvent différer : c'est pourquoi on signe
  le fichier réellement joint à la version. La tâche « brouillon » refabrique l'archive et exige
  le même fichier que celui de la tâche « archive » : si les deux tâches tournaient avec des
  outils différents, elle s'arrêterait sans rien signer, et il suffirait de relancer le flux.
- **Les essais ne sont pas rejoués par le flux.** Il contrôle l'étiquette, l'archive et la
  signature. Les essais du hub sont ceux de l'onglet « Actions », à vérifier à la main à
  l'étape 2.
- **Pas d'attestation de provenance GitHub** pour l'instant.
- **Un essai à blanc ne laisse pas de fichier à télécharger.**

## 8. Clé de publication : perte, vol, remplacement

Clé publique en service : `ed25519:TLGx94ZQeCJB8BQjmCJmFZVITLA/xBTSfpEp6g6Sc8U=`, inscrite dans
ce dépôt le 23 décembre 2026. C'est la même clé que celle de la Station
([`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station)). Chaque
remplacement ajoutera une ligne ici, avec sa date.

Version minimale acceptée par `deploy/verifier-version.sh` : aucune pour l'instant
(`VERSION_MINIMALE=""`).

**Relever la version minimale.** Quand une version publiée est retirée pour une faute grave
(faille de sécurité, archive fautive), écrivez dans `deploy/verifier-version.sh`, par une
modification relue, le numéro de la première version saine : `VERSION_MINIMALE="X.Y.Z"` (ou
`X.Y.Z-rc.N`). `python3 -I tools/signature_publication.py depot` refuse une valeur mal formée
ou plus grande que la version du dépôt. Notez-la sur la ligne ci-dessus et dans `CHANGELOG.md`.
Dès lors, le script repris dans le dépôt refuse toute archive plus ancienne, même bien signée.
Ne la relevez jamais au-delà de la dernière version publiée : plus rien ne serait accepté.

**Changer de clé** touche **les deux dépôts**, le hub et la Station, puisqu'ils partagent la
clé : nouvelle clé (créée comme le décrit la page de publication de la Station), nouveau secret
à la place de l'ancien dans chaque dépôt (`CLE_PUBLICATION_HUB` ici, paragraphe 2, étape 4),
nouvelle clé publique dans `deploy/cle-publication.pub`, `deploy/verifier-version.sh` et
`deploy/installer-debian.sh` par une modification relue, une ligne dans cette page et dans `CHANGELOG.md`, puis une nouvelle
version signée avec la nouvelle clé. Le script ne porte qu'une clé : dès que la modification est
dans `main`, l'ancienne n'est plus acceptée.

```sh
cle='ed25519:…'        # la nouvelle clé publique
printf '%s\n' "$cle" > deploy/cle-publication.pub
sed -i "s#^CLE_PUBLICATION=\".*\"\$#CLE_PUBLICATION=\"$cle\"#" deploy/verifier-version.sh deploy/installer-debian.sh
python3 -I tools/signature_publication.py depot
python3 -I deploy/test-signature-publication.py
```

**La clé privée est perdue** (plus aucune copie, mais personne d'autre ne l'a) :

1. plus aucune version ne peut être signée avec elle, ni pour le hub ni pour la Station ;
   changer de clé comme ci-dessus ;
2. les versions déjà publiées restent bonnes, mais le nouveau script ne les accepte plus :
   l'écrire en tête de leurs notes, avec l'ancienne clé publique pour qui veut les vérifier à
   la main (paragraphe 5) ;
3. publier une nouvelle version, signée avec la nouvelle clé.

**La clé privée a pu être vue ou copiée par quelqu'un d'autre** (ordinateur perdu, clé affichée
dans une conversation ou un journal, compte GitHub compromis, doute sérieux) :

1. tout de suite : supprimer le secret `CLE_PUBLICATION_HUB` de l'environnement `publication`
   de ce dépôt, **et** le secret de la Station dans le sien ;
2. repasser en brouillon les versions signées depuis la date du doute
   (`gh release edit vX.Y.Z --draft`), dans les deux dépôts, et contrôler que les fichiers des
   versions plus anciennes n'ont pas changé (leurs empreintes sont dans leurs notes) ;
3. changer de clé comme ci-dessus, sans attendre ;
4. l'annoncer : en tête des notes des versions concernées, dans `CHANGELOG.md`, et par le canal
   de [`SECURITY.md`](../SECURITY.md). Dire à partir de quelle date une signature de l'ancienne
   clé ne vaut plus rien, et demander de reprendre `verifier-version.sh` dans le dépôt ;
5. publier une nouvelle version signée avec la nouvelle clé.

Une copie ancienne de `verifier-version.sh` gardée sur une machine continue d'accepter
l'ancienne clé : c'est pour cela qu'il faut l'annoncer, et toujours reprendre le script dans le
dépôt.
