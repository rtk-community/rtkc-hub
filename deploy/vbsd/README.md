# Supervision de la consigne VBS et conservation du journal

Le [profil `vbs`](../../docker-compose.yml) est facultatif. Le moteur, son image et son lanceur restent à fournir séparément. Le Hub publie les réglages et inventorie le journal en lecture seule. Ces scripts permettent de raccorder le lanceur ou de purger un volume laissé au repos. Ils ne lancent aucun moteur et ne produisent aucun rapport d’activité.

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

## Raccordement du lanceur

Le lanceur définit une fonction `vbs_appliquer` dans son propre shell, puis charge les bibliothèques et appelle la veille. Le [simulateur inerte](essai-supervision.sh) donne un exemple complet de cette fonction.

```sh
. /opt/vbs/journal.sh
. /opt/vbs/supervision.sh
vbs_veiller /etc/vbs /var/log/vbsd /var/lib/vbs/bin/vbsd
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

Depuis ce dossier, `sh essai-supervision.sh` simule les consignes, les erreurs, les reprises et la purge dans un dossier temporaire. `sh essai-journal.sh` vérifie la lecture et les limites de suppression. Depuis `c/rtkc-hub`, `make essai-journal-conteneur` vérifie aussi la carte de réglage et `make essai-vbs-journal` le chemin depuis l’API jusqu’aux fichiers d’un dossier temporaire. Ces essais n’exigent ni moteur ni image externe.
