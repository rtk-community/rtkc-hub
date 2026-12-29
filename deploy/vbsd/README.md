# Moteur du VBS

Tout ce qui concerne le moteur extérieur `vbsd` est dans ce dossier : la recette de son image et ses versions épinglées ([Dockerfile](Dockerfile)), son installation ([installer.sh](installer.sh)), son lanceur ([entrypoint.sh](entrypoint.sh)) et les essais. Aucune ligne de ses sources n’y est.

| Pour | Faire |
|---|---|
| L’installer | rien : `deploy/install.sh` et `deploy/update.sh` le font en dernier, si la machine a 1,8 Go de mémoire, 4 Go libres et un processeur x86-64 ou ARM 64 bits. Sinon : `HUB_VBS=on` dans `.env`, puis `sudo ./deploy/update.sh` |
| L’allumer, l’éteindre | un clic dans Vigie, **Réseau › NEAR et VBS › VBS** (administrateur, à confirmer) |
| Le refuser ou le retirer | `HUB_VBS=off` dans `.env`, puis `sudo ./deploy/update.sh` ; ses réglages et son journal restent |
| Remettre pour le hub la copie du programme | `docker compose --profile vbs-moteur run --rm vbsd-programme` |
| Le relancer | `docker compose --profile vbs-moteur up -d vbsd` |

Le hub et le caster marchent sans lui : un rover reçoit alors la base la plus proche. Une compilation qui échoue garde la version en place et n’arrête ni l’installation ni la mise à jour. L’image n’est recompilée que si un fichier de sa recette ou de son lanceur a changé. Guide complet : [Installer et mettre en service le VBS](../../docs/guides/installer-vbs.md).

# Supervision de la consigne VBS et conservation du journal

Le code du moteur `vbsd` n’est pas dans ce dépôt : la [recette de l’image](Dockerfile) le récupère à la construction, à un commit épinglé, et y pose le [lanceur fourni](#lanceur-fourni). Le Hub publie les réglages et inventorie le journal en lecture seule. Les bibliothèques de ce dossier servent au lanceur fourni, à un lanceur écrit à part, ou à purger un volume laissé au repos. Elles ne lancent aucun moteur et ne produisent aucun rapport d’activité.

## Entretien autonome

Installer ensemble [purge.sh](purge.sh), [supervision.sh](supervision.sh) et [journal.sh](journal.sh). Ils utilisent `sh`, `dirname`, `cmp`, `head -c`, `tr`, `awk`, `date` avec les dates Unix (`-d @…`), `rm` et `sleep`.

Vérifier les deux montages avant le premier passage. La configuration doit être lisible et le volume du journal accessible en écriture. Utiliser deux dossiers dédiés, distincts, à des chemins absolus physiques sans barre finale, dont les parents sont protégés. **Dans un dossier de configuration valide, l’absence de `journal.conf` entraîne la suppression de tous les journaux quotidiens.**

Depuis le dossier des scripts, choisir une seule des deux commandes.

```sh
# Une purge immédiate
sh purge.sh --une-fois /etc/vbs /var/log/vbsd

# Une purge immédiate puis une veille au premier plan
sh purge.sh --veiller /etc/vbs /var/log/vbsd
```

Cette veille ne lit ni le programme ni `actif.conf`. Elle convient quand aucun processus n’écrit le journal. Si le lanceur reprend la main, arrêter la veille autonome avec `TERM` et confier la purge au lanceur pour coordonner la fermeture des fichiers.

## Lanceur fourni

[entrypoint.sh](entrypoint.sh) est le point d’entrée de l’image construite par [Dockerfile](Dockerfile). Il charge [journal.sh](journal.sh) et [supervision.sh](supervision.sh), définit `vbs_appliquer` et fait un passage toutes les cinq secondes.

- Le moteur lancé est celui de l’image. La copie dont le Hub se sert pour l’outil de décision est posée par [installer.sh](installer.sh), avec le service `vbsd-programme`, dans le volume `vbs-programme` : ce conteneur n’a pas ce volume.
- Sur `demande`, il calcule les empreintes SHA-256 de `base_cache.json` et de `coordinates.json` et les compare à `reference-manifest.json`. Tant que le manifeste ne décrit pas exactement la paire présente, rien n’est pris en compte : pas de démarrage, pas de rechargement. Quand la génération change, il envoie `HUP` au moteur. Le moteur relit ensuite les fichiers du dossier de configuration : une publication qui survient entre le contrôle et cette lecture est rattrapée au passage suivant.
- Sur `repos`, `indisponible` ou `attente`, il arrête le moteur : `TERM`, cinq secondes au plus, puis `KILL`.
- Un moteur qui s’arrête de lui-même est relancé au plus tôt 30 secondes après le démarrage précédent.
- Il interroge le moteur sur son port à chaque passage. Un moteur qui a déjà répondu puis se tait trois fois de suite est arrêté et relancé. `VBS_SONDE=0` dans `.env` coupe ce contrôle, une fois le conteneur recréé.
- Il écrit `moteur-etat.json` dans le volume partagé `/var/lib/vbs/bin`, que le Hub ne fait que lire : consigne, état du moteur, arrêts imprévus et leur cause, versions, adresse et heure de lancement du conteneur. Le Hub en tire l’[état montré dans Vigie](../../docs/integration-vbs-rtkc.md#ce-que-le-hub-lit-du-lanceur).
- `zones.txt` n’est lu qu’au démarrage du moteur. Le lanceur l’essaie d’abord avec `--zones … --decide`, puis écrit le résultat dans `zones-etat.txt`, au même endroit (`applied`, `none`, `unsupported`, `unwritable` ou `refused` suivi de la ligne du moteur). `applied` n’est écrit qu’une fois la copie `zones-en-service.txt` posée ; sinon l’état est `unwritable` et le moteur démarre sans zones. Le moteur au commit épinglé par la recette ne connaît pas l’option `--zones` : l’état attendu est alors `unsupported` et la grille par défaut sert partout.
- Les deux sorties du moteur passent par un tube. Avec une durée positive, chaque ligne va dans le fichier du jour UTC, relu au plus toutes les cinq secondes : après minuit, quelques lignes peuvent encore aller dans le fichier de la veille. À zéro, ou sans dossier inscriptible, les lignes sont écartées. Rien du moteur ne va sur la sortie du conteneur, qui ne porte que les messages du lanceur et le bilan des passages quand il change.
- Le mot de passe du compte de service (`NTRIP_SERVICE_PASSWORD`) est passé au moteur en argument (`--user hub-services --password …`) : il est visible dans la liste des processus du conteneur.

Variables lues : `VBS_CASTER`, `VBS_LISTEN`, `VBS_SONDE`, `VBS_ALLOW` (réseaux admis, par défaut les plages privées), `VBS_TILES`, `VBS_EXTRA_ARGS` (découpé en mots, sans jokers), `NTRIP_SERVICE_PASSWORD`. Pour les essais : `VBS_CONFIG_DIR`, `VBS_BIN_DIR`, `VBS_JOURNAL_DIR`, `VBS_MOTEUR`, `VBS_LIB_DIR`, `VBS_PERIODE`, `VBS_REPRISE`.

Le lanceur n’écrit pas de rapport `runtime.json` : c’est le [rapport du moteur](../../docs/integration-vbs-rtkc.md), et Vigie affiche « non disponible avec ce moteur » tant que le moteur ne l’écrit pas.

## Raccordement d’un autre lanceur

Le lanceur définit une fonction `vbs_appliquer` dans son propre shell, puis charge les bibliothèques et appelle la veille. Le [simulateur inerte](essai-supervision.sh) donne un exemple complet de cette fonction.

```sh
. /opt/vbs/journal.sh
. /opt/vbs/supervision.sh
vbs_veiller /etc/vbs /var/log/vbsd /usr/local/bin/vbsd
```

Un lanceur qui possède déjà une boucle peut appeler `vbs_passage` avec les mêmes arguments, au démarrage puis toutes les 30 secondes au plus, même au repos. La veille fournie attend cinq secondes entre deux passages. Borner le temps de traitement du lanceur et surveiller la cadence effective.

À chaque passage, `vbs_appliquer CONSIGNE JOURS` reçoit le nombre de jours à conserver et l’une des consignes suivantes.

| Consigne | Constat | Action du lanceur |
|---|---|---|
| `repos` | `actif.conf` absent, illisible, lien, ou différent de la seule ligne `actif=1` terminée par un saut de ligne | Arrêter son éventuel processus et fermer le journal |
| `indisponible` | Programme absent, lien ou fichier non exécutable | Rester au repos ou arrêter son processus |
| `attente` | `base_cache.json`, `coordinates.json` ou `reference-manifest.json` manque, est vide, illisible, non ordinaire ou lié | Attendre au repos |
| `demande` | Marqueur, exécutable et fichiers présents | Vérifier les références et la génération avant toute prise en compte, puis maintenir ou reprendre le service si possible |

La fonction s’exécute dans le shell du lanceur. Réserver les noms `vbs_*` à la bibliothèque et à cette fonction. Une consigne répétée doit rester sans effet si elle est déjà appliquée. Renvoyer zéro en cas de succès, une valeur non nulle en cas d’incident. Ne jamais bloquer sur le moteur ni quitter le shell depuis la fonction. Le lanceur reste responsable de ses processus, de l’arrêt sur signal, des reprises et de l’éventuel [rapport du moteur](../../docs/integration-vbs-rtkc.md).

## Journal et erreurs

1. La bibliothèque lit la durée avec `journal_jours /etc/vbs/journal.conf`. Un fichier absent ou illisible donne zéro. Pour la première ligne `jours=N` composée de chiffres, seuls les entiers de 1 à 182 sans zéro initial autorisent la conservation.
2. À zéro, le lanceur doit fermer le journal et cesser d’écrire avant de rendre la main. Pour une durée positive pendant la marche, écrire les lignes du moteur uniquement dans `/var/log/vbsd/vbsd-AAAA-MM-JJ.log`, en changeant de fichier à minuit UTC. Les lignes peuvent contenir des positions de rovers. Éviter toute copie dans les journaux du système ou du conteneur. Les sorties standard et d’erreur de la fonction sont écartées.
3. La bibliothèque appelle `journal_purger` même si la fonction signale un échec. Seuls les fichiers ordinaires correspondant au nom quotidien sont concernés. Le jour UTC courant compte dans la durée. À zéro, la purge les retire tous. Un dossier absent ou ambigu empêche la purge et entraîne une demande de repos avec fermeture du journal.

Le bilan `consigne=… jours=… supprimes=…` indique la consigne et le nombre de suppressions réussies. En mode autonome, la consigne est `entretien`. Un passage en erreur renvoie un statut non nul. La veille signale l’erreur et réessaie au passage suivant. Vérifier également l’[inventaire dans le Hub](../../docs/hub-c/exploitation-vbs.md).

## Vérification hors ligne

Depuis ce dossier, `sh essai-supervision.sh` simule les consignes, les erreurs, les reprises et la purge dans un dossier temporaire. `sh essai-journal.sh` vérifie la lecture et les limites de suppression. `bash essai-installer.sh` joue l’installation avec un faux Docker : machine trop petite, refus, reprise d’une ancienne installation, échecs. `sh essai-lanceur.sh` joue le lanceur fourni avec un faux moteur : repos, contrôle du manifeste, démarrage, rechargement, arrêt, reprise, état écrit, moteur figé, zones, journal et sortie du conteneur. Depuis `c/rtkc-hub`, `make essai-journal-conteneur` vérifie aussi la carte de réglage et `make essai-vbs-journal` le chemin depuis l’API jusqu’aux fichiers d’un dossier temporaire. Ces essais n’exigent ni moteur ni image externe.
