# Disques et déplacement des données / Disks and data relocation

## Inventaire / Inventory

Station et l’agent Hub partagent le même lecteur Linux en lecture seule. Il distingue
SD, eMMC, SSD confirmé, disque rotatif et type inconnu. Une clé USB non rotative
n’est pas automatiquement présentée comme un SSD. Les tailles physiques et les
capacités des volumes montés sont séparées ; l’espace disponible est celui accessible
au processus. Avertissement dès 90 %, critique dès 95 %. Les numéros de série et UUID
ne sont pas exposés. Les types RAID/LVM non identifiables restent inconnus.

Station and the Hub agent share a read-only Linux inventory. Physical capacity is
separate from mounted filesystem capacity. Available space is process-available
space; warning starts at 90%, critical at 95%. SD/eMMC, positively identified SSD,
rotating disk and unknown media are distinguished. Non-rotating USB is not proof of
SSD. No serial numbers or filesystem UUIDs are exposed.

Le Hub ouvre des alertes de remplissage, défaut SMART et données sur SD. Les mesures
absentes ou inconnues ne résolvent pas un défaut déjà observé. Le résumé utilise les
volumes physiques, même si l’ancien indicateur de disque principal est absent.

Hub alerts cover filesystem fill, SMART faults and important data on SD. Missing
or unknown reports do not resolve an existing fault. Physical-volume findings feed
the summary even when the legacy primary-disk metric is absent.

SMART utilise seulement `smartctl -j -H -n standby` : aucun autotest, activation ou
réparation. Délai 2 s/disque, budget global 8 s, sortie 64 Kio. Sans accès ou outil,
la santé reste inconnue. L’agent Hub conteneurisé ne sonde pas ses propres périphériques
en les présentant comme ceux de l’hôte. Le minuteur hôte collecte un rapport réduit
avec `deploy/host/storage-smart.py`, importé par l’agent : fichier ordinaire non
modifiable par groupe/autres, sans lien, 64 Kio maximum, âge maximal 360 s. Identités
de démarrage (empreinte), génération noyau du disque (`diskseq`), périphérique et taille
doivent correspondre. Sans `diskseq`, la santé reste inconnue. Un agent natif avec
HOST_ROOT=/ peut lire SMART directement. Aucun minuteur réel n’a été exécuté en test.

SMART is a bounded read-only health query, not a full self-test or a guarantee against
failure. Missing permissions/tools and sleeping devices remain unknown. A container
observing host storage does not query its own devices as if they were host disks.
It imports the bounded, sanitized host timer report only when boot generation,
kernel disk generation, device and size match and the report is at most 360 s old.
Missing generation evidence, stale/future reports, links or writable reports are
refused. Local tests use fake sysfs trees and probe callbacks, not physical disks.

### Copie vérifiée / Verified copy primitive

`deploy/failover/storage_copy.py` prépare une copie séparée sous verrou de journal
exclusif : aperçu lié à un manifeste SHA-256, contrôle des chemins par descripteurs
sans liens, refus des montages imbriqués/fichiers spéciaux/liens physiques, réserve
d’espace de 10 % ou 1 Gio minimum, copie bornée, empreintes source/destination
comparées, permissions et dates de modification conservées, fsync avant résultat.
Les ACL/xattrs non pris en charge sont refusés. Limites : 100 000 entrées, 1 Tio.
Le comptage est borné pendant l’énumération, avant le tri des noms ; le budget
est partagé par tous les sous-dossiers.
L’original reste intact et toute interruption impose une réconciliation explicite.
Le résultat `activation_allowed:false` est volontaire : cet outil ne prouve ni
l’arrêt des producteurs ni la cohérence PostgreSQL et ne bascule aucun chemin.

The copy primitive retains the original, pins path components without symlinks,
rejects hardlinks/special files/nested mounts and unsupported ACL/xattrs, preserves
modes/mtimes, bounds enumeration before sorting using a shared tree budget,
checks the confirmed SHA-256 manifest and disk-space reserve, hashes
both trees again and syncs data before recording success. Interrupted copies cannot
be retried automatically. It is not a writer-quiescence or database-consistency
proof and deliberately cannot activate the candidate.

Les dossiers configurés de Station (état, configuration, RTCM, RINEX) sont rapprochés
du montage le plus précis, après résolution des liens. Un chemin absent/inconnu n’est
pas déclaré sain. L’alerte SD exige un SSD monté, accessible en écriture, avec espace
disponible. Les archives Hub et le volume PostgreSQL local sont repérés depuis les montages
Docker réels, même pour un conteneur arrêté. Le chemin configuré est rapproché du
montage le plus précis ; les chemins ambigus sont refusés. Le rôle
`local_database_volume` signale seulement un volume local : il ne prouve pas que le
Hub l’utilise, notamment lorsque sa base est distante. Les variables et chemins
privés Docker ne sont pas exportés dans le rapport.

Station configured state/configuration/RTCM/RINEX paths are mapped to their longest
matching mount after resolving links. Hub archives and local PostgreSQL volumes
are mapped using actual Docker mounts, including stopped containers. Ambiguous
mappings are rejected. A local database volume is not proof that the Hub uses it;
remote databases are not represented as local storage. Private Docker environment
values and host data paths are not exported in the report.

## Déplacement depuis les interfaces / Moving from both interfaces

Station (code propriétaire) et Hub (administrateur avec MFA) proposent les données
et SSD enregistrés par le contrôleur local. Le navigateur n’envoie jamais de chemin
libre. L’aperçu est lié au manifeste SHA-256 et conservé dans un journal privé ; la
confirmation consomme ce plan exact, valable cinq minutes et invalidé par le
redémarrage du contrôleur. Un changement de contenu depuis l’aperçu refuse la
copie ; le parcours des bases actives dont l’arrêt modifie les fichiers demande
encore un aperçu cohérent propre à leur adaptateur. Les listes et résultats publics excluent les
chemins, variables et secrets de l’installation.

Sous le même verrou que les producteurs, le contrôleur fige les écritures, exige
une preuve de cohérence (dont arrêt propre pour PostgreSQL), recontrôle les identités,
réalise la copie vérifiée, recontrôle la quiescence, bascule puis vérifie la destination
et la reprise. L’original est conservé. Chaque phase est durable ; après interruption,
aucune reprise automatique ni répétition de la bascule. Le Hub garde une intention
unique par plan avant l’appel, même si sa propre base devient indisponible ensuite.

Both interfaces use registered IDs, a private stored preview and explicit
confirmation. Admission and writer exclusion cover freeze, consistent-copy evidence,
identity revalidation, verified copy and switch verification. They are released
before producer restart; the durable resuming state prevents automatic replay. The original
is retained. Interrupted jobs require explicit installation reconciliation; they
never auto-retry. No browser-supplied path or claim of stopped writers is accepted.

**Limite d’installation :** l’adaptateur réel d’enregistrement des données/disques,
de coordination des producteurs et de bascule de configuration reste à fournir et
qualifier. Le service Unix est désactivé par absence de configuration. Le banc local
prouve le parcours HTTP/DB/socket et la copie réelle de fichiers temporaires ; SSD,
arrêt PostgreSQL, verrous des vrais producteurs et bascule matérielle sont simulés.
Il ne constitue pas une migration de base réelle ni une qualification power-cut.

**Installation limit:** actual device/dataset registry, writer coordination and
configuration-switch adapters are not yet supplied as qualified deployment code.
Without the configured private service, relocation is unavailable. Tests perform
real temporary-file copies with simulated device/writer/switch evidence; no real
database migration, SSD operation or power-loss qualification is claimed.

## Lot 2 — exclusion coopérative / Cooperative exclusion

`deploy/failover/storage_lease.py` fournit un verrou Linux partagé pour les
producteurs et exclusif pour la maintenance, sur le même fichier précréé.
L’installation doit provisionner ce fichier une seule fois ; ni ouverture ni
fermeture ne le recréent ou ne le suppriment. Les liens, droits trop ouverts,
identifiants invalides et remplacements de fichier/répertoire sont refusés.
L’acquisition est immédiate : un conflit refuse l’action au lieu d’attendre
indéfiniment. Le producteur garde son verrou pendant toute son activité et doit
vérifier son identité avant chaque écriture bornée.

Six essais Linux locaux couvrent des processus distincts, concurrence de lecteurs,
exclusion de migration, mort brutale, identité persistante, remplacement de chemin
et refus des liens/droits. Cela ne constitue PAS encore le raccordement des vrais
producteurs Station/Hub/PostgreSQL. Aucun service ne l’active automatiquement.
Un arrêt propre PostgreSQL reste indispensable même après acquisition exclusive.

The explicitly provisioned Linux lease is shared by writers and exclusive for
maintenance. It is nonblocking and never silently creates/replaces/deletes a lock.
Writers must retain it for their entire lifetime and recheck identity before each
bounded write. Six local tests include actual separate processes and process death.
This primitive is not yet wired to all production writers and is not proof of a
clean database shutdown. Missing cooperative participation must keep migration
unavailable; no service or migration is enabled by this addition.

### Registre privé / Private registry

`storage_registry.py` lit un journal `StateStore` privé, explicitement provisionné :
`schema:1`, révision positive, dictionnaires `datasets` et `targets` (ID vers chemin
absolu), 128 entrées maximum chacun. Les chemins enregistrés restent côté service.
Les jeux de données imbriqués sont refusés pour éviter des verrous distincts sur
les mêmes fichiers. L’identité de sélection lie révision, périphérique, inode,
démarrage Linux et génération du disque. La place libre est relue, mais n’est pas
confondue avec l’identité immuable de l’aperçu.

La preuve SSD est conservatrice : NVMe ou ATA non rotatif avec `diskseq`. USB,
RAID, overlay et preuves manquantes ne sont pas admis automatiquement. Le registre
ne monte aucun disque, n’exécute aucun SMART et ne modifie aucune configuration.
Il reste à raccorder son provisionnement à l’installation/interface et aux cycles
réels des producteurs ; ce module seul n’active pas la migration.

The private StateStore registry binds registered IDs to canonical host paths and
fresh filesystem/device evidence. Overlapping datasets are rejected to prevent
independent locks protecting the same files. Only supported nonrotating NVMe/ATA
with disk generation is currently admitted; unknown media remain unavailable.
The eight local registry tests cover real temporary directory probing, synthetic
Linux device evidence and fail-closed selection. They do not qualify physical SSDs,
USB bridges, production configuration switching or live PostgreSQL migration.

### Raccordement des producteurs / Producer admission

Les lanceurs Station/Master et les services Hub natifs prennent maintenant leurs
verrous avant toute connexion ou écriture lorsque les deux réglages explicites
`RTKC_STORAGE_LOCK_DIR` et `RTKC_STORAGE_DATASETS` sont présents.
Le second contient les IDs séparés par virgules, sans doublons. Un seul réglage,
un verrou absent ou une maintenance en cours refuse le démarrage. Sans les deux,
le comportement historique reste inchangé et la migration ne doit pas être admise.
Le dossier de verrous est privé (0700), hors des données déplacées ; chaque fichier
est précréé en 0600, dont `maintenance-gate.lock`. Aucun fichier n’est recréé.

Le producteur prend brièvement le verrou partagé de la porte d’entrée, puis garde
les verrous partagés des données pendant sa vie. Les enfants héritent des verrous
de données pour couvrir une conversion encore vivante après la mort du parent.
La maintenance ferme la porte en exclusif, arrête les producteurs enregistrés,
puis prend les verrous exclusifs des données ; elle ne tente pas l’ordre inverse.
Le redémarrage normal n’est possible qu’après libération de la porte. Le
coordinateur enregistre désormais resuming après la bascule vérifiée, libère
les verrous, puis redémarre et vérifie la santé. Un essai avec les vrais verrous
Linux couvre cet ordre et évite l’interblocage à la reprise.
Les producteurs externes, PostgreSQL et leurs redémarrages restent à coordonner
par l’installation : le verrou seul ne prétend pas les arrêter.

With both explicit settings present, native Station and Hub entry points acquire
process-lifetime shared leases before side effects. The shared admission gate is
released after acquiring dataset leases; child processes inherit the data leases.
Maintenance holds the exclusive gate before stopping writers and then acquiring
data exclusivity. No implicit provisioning or activation occurs. External writers,
database lifecycle and service restart policies still require installation wiring.

### Preuve d’arrêt PostgreSQL / PostgreSQL shutdown evidence

`postgres_control.py` accepte uniquement un cluster et un exécuteur enregistrés.
Il lie l’arrêt rapide et borné à l’identifiant système de PostgreSQL, puis exige
l’état `shut down` de `pg_controldata` et un processus arrêté. Une absence de PID,
un arrêt brutal, un secours en récupération ou une identité différente ne suffit
pas. Une réponse perdue n’entraîne pas un deuxième ordre. L’exécuteur doit vérifier
l’identité du processus/conteneur à chaque appel et borner temps et sortie.

Cinq essais unitaires et huit contrôles sur un vrai PostgreSQL 17 jetable local,
sans réseau ni volume hôte, passent. L’arrêt normal est admis, l’arrêt immédiat est
refusé ; seul le conteneur créé pour le banc est supprimé. Ce résultat ne qualifie
pas encore l’aperçu cohérent, la migration de PostgreSQL ni un disque physique.

The registered PostgreSQL control adapter requires matching system identifier,
confirmed clean primary shutdown and stopped process; absence alone is refused.
Five unit tests and eight real isolated PostgreSQL fixture checks cover clean and
immediate shutdown. This is stop-evidence qualification, not an integrated database
migration or hardware result. No production service is stopped or enabled.

Pour un cluster inscrit dans `StorageJob(postgres=...)`, l’aperçu exige un arrêt
propre préalable. Le plan lie l’identité PostgreSQL au chemin enregistré.
La preuve est relue avant copie et avant bascule. L’aperçu ne commande aucun
arrêt. Le raccordement au cycle de service et au changement de configuration
de l’installation reste à réaliser.

Le banc local PostgreSQL 17 passe 15 contrôles. Il copie le cluster arrêté
avec le copieur vérifié, recharge le chemin de la copie depuis un journal
persistant, démarre la copie et vérifie le chemin et les données en SQL.
Le journal de configuration appartient au banc. Le raccordement aux fichiers
de configuration et au cycle de service de l’installation reste à réaliser.

Le coordinateur accepte un service PostgreSQL enregistré par jeu de données.
Il persiste le chemin de la copie vérifiée, relâche les verrous, démarre PostgreSQL
et vérifie le chemin SQL et l’identité du cluster avant de reprendre les autres
producteurs. Le banc jetable teste l’adaptateur avec les commandes PostgreSQL
réelles. Le déploiement Compose doit encore fournir ses commandes de cycle de vie
et utiliser ce chemin persistant au démarrage.

Pour démarrer une copie déjà vérifiée, joindre explicitement
`docker-compose.postgres-storage.yml` au fichier Compose principal.
Définir `RTKC_PG_SELECTION_DIR` sur le journal privé du service et
`RTKC_PG_COPY_ROOT` sur la racine absolue enregistrée des copies.
Le lanceur sélectionne uniquement une copie existante de la même version majeure
que l’image du service db (PostgreSQL 19 depuis le 28/11/2026) et refuse une
sélection invalide ; une copie d’une autre version (par exemple 17) est refusée
avec un renvoi vers `docs/exploitation/montee-postgresql.md`, sans être modifiée. L’adaptateur d’installation doit appliquer cet override
au moment de recréer le service après bascule. Le banc teste le vrai lanceur
dans PostgreSQL 17 isolé et vérifie les données après redémarrage (mesures faites
avant le passage à PostgreSQL 19 ; les sondes `tests/local` visent maintenant 19,
pas encore relancées sur cette version).

L’installation peut passer `ComposePostgres.start` à `PostgresService`.
Elle doit fournir un exécuteur borné qui lève une erreur sur tout échec, les
deux fichiers Compose absolus, le nom de projet et l’ID complet du conteneur
enregistré. L’adaptateur vérifie que ce conteneur est arrêté et recrée seulement
`db` avec la surcharge. Le contrôle SQL du chemin reste effectué par
`PostgresService` après recréation. Le test de la commande Compose utilise
un exécuteur simulé. Le lanceur PostgreSQL a son propre banc jetable réel.

`ComposePostgres.service` assemble les callbacks privés du service et
l’adaptateur de recréation. Le banc `tests/local/probe-postgres-compose.py`
utilise un projet Compose isolé, arrête PostgreSQL, vérifie la copie, recrée
`db` avec la surcharge et retrouve les 100 lignes de test en SQL. La pile
complète Station/Hub et le provisionnement du contrôleur restent à qualifier.

`storage_install.py provision ROOT` crée les journaux et le dossier socket
privés. `storage_install.py serve ROOT --adapter MODULE` charge les callbacks
de confiance fournis par l’installation via `storage_options()`. Les surcharges
`docker-compose.storage-controller.yml` raccordent Hub ou Station au socket
via `RTKC_STORAGE_SOCKET_DIR=ROOT/socket`. Le contrôleur doit tourner sous
le même UID Linux que le client. Le choix des producteurs et des chemins,
ainsi que leur configuration réelle, restent à fournir par l’installation.

Ajouter `--dataset ID` pour chaque jeu enregistré lors du provisionnement.
Monter `ROOT/leases` via `RTKC_STORAGE_LEASE_DIR` et passer les IDs via
`RTKC_STORAGE_DATASETS`. Les services Rust Hub et Station prennent alors
les mêmes verrous que le contrôleur avant toute écriture. Employer un contrôleur
par UID et par ensemble de données local. Les producteurs externes, notamment
PostgreSQL, les sauvegardes et Ginan, requièrent toujours leur propre coordination
par l’adaptateur d’installation. Les deux configurations Compose sont validées
par rendu et les verrous par essais locaux. La pile complète n’a pas été lancée.

La surcharge Hub fait aussi passer backup et Ginan par le verrou partagé.
Leurs images doivent fournir Bash, stat et flock. Configurer
`RTKC_STORAGE_EXTERNAL_USER` avec l’UID et le GID du contrôleur, et
vérifier les droits sur les volumes concernés avant activation. MongoDB
et les redémarrages du site restent sous la responsabilité de l’adaptateur.

MongoDB Ginan prend également les verrous avant son entrypoint officiel.
Le lanceur refuse un dossier MongoDB ou des volumes Ginan non inscriptibles.
L’image locale Ginan a été vérifiée sous UID/GID 10001 avec des volumes jetables,
dont un refus lorsque le volume de sortie perd les droits d’écriture. MongoDB 7 a démarré sans réseau sous UID/GID 10001 sur un volume jetable.
Un ping local a réussi, le verrou exclusif a été refusé pendant son exécution
et accepté après son arrêt propre. La pile complète reste à valider.

Le banc `tests/local/probe-isolated-storage-stack.py` démarre le noyau
Station/Hub, QC, transformation, PPP, SSR, backup et MongoDB sur un réseau
Docker interne. Il vérifie l’état stockage via l’API Hub authentifiée et
l’exclusion par verrou lorsque les producteurs tournent. Il utilise un
registre de test et vérifie le démarrage du planificateur de sauvegarde.
Les images doivent être construites localement avec le préfixe et le tag
du banc. Le moteur Ginan, l’agent hôte et les profils VBS/ACME restent hors
de ce banc, de même que la migration depuis l’interface Station.

Le banc Station `tests/local/probe-station-storage-api.py` vérifie le code
propriétaire, l’aperçu, la confirmation, la copie réelle de fichiers jetables,
la conservation de la source et le refus de rejouer le plan. Le cycle des
producteurs et le SSD sont simulés. Le banc Compose vérifie aussi la réception
d’un rapport de l’agent hôte sans accès à l’hôte réel, et la réponse HTTP du
frontal à un jeton ACME fictif. L’émission de certificat reste hors banc.
Ginan passe le démarrage à blanc avec les tables publiques du script
`produits.sh` et le fichier IGS20 ANTEX local, montés en lecture seule.
VBS charge une base ETRF2000 fictive et écoute sur 2102 dans un conteneur
sans réseau. Ces essais ne qualifient ni calcul GNSS ni flux VBS.

### Conserver les surcharges lors des mises à jour

Avant activation, inscrire durablement dans le fichier privé `.env` :

```dotenv
COMPOSE_FILE=docker-compose.yml:docker-compose.storage-controller.yml:docker-compose.postgres-storage.yml
```

Ajouter seulement les surcharges effectivement activées, dans cet ordre. Ne
jamais retirer celle de PostgreSQL tant que la copie est la base active.
La mise à jour vérifie les réglages et les conteneurs existants avant la
sauvegarde et avant de reconstruire. Une surcharge manquante bloque la mise
à jour. Relancer le provisionnement de l'installation avant d'activer le
conteneur de sauvegarde sous le nouvel UID:GID. La santé Docker du conteneur
signale un échec de sauvegarde ou de purge.

### Récupération après interruption PostgreSQL

Sur l’installation standard, le volume db-data est détenu par l’UID 999 en
0700. Un contrôleur sous UID 10001 ne peut pas lire la base à copier. Préparer
un adaptateur et des droits dédiés sur un banc avant toute activation.

Après une interruption, arrêter les producteurs sous contrôle de
l’opérateur et conserver la sélection, le journal et les deux clusters.
Vérifier le chemin de données du service actif et son identité PostgreSQL
avant toute tentative. Si la copie sélectionnée a pu recevoir des écritures,
repartir de cette copie ou d’une sauvegarde cohérente. Le volume original
est alors potentiellement périmé. Ne jamais relancer sur le volume original
pour effacer une alerte. La présence du marqueur .postgres-copy-selected
empêche une mise à jour sans surcharge, même après arrêt et suppression
des conteneurs. Pour les migrations antérieures à ce marqueur, conserver
COMPOSE_FILE et la sélection dans la configuration privée persistante.

Arrêter le contrôleur de stockage afin de libérer ses verrous. Une fois
l’instance PostgreSQL correcte rétablie et vérifiée par l’adaptateur,
lire la phase et son empreinte avec :

```sh
python3 deploy/failover/storage_install.py inspect /chemin/prive/controleur
```

Pour revenir à idle, reprendre le même chemin, le module installé et
l’empreinte affichée :

```sh
python3 deploy/failover/storage_install.py reconcile /chemin/prive/controleur \
  --adapter adaptateur_installe --confirm-sha256 EMPREINTE
```

La commande archive les journaux et ne démarre ni ne déplace la base.
Avant bascule, elle accepte seulement l’original prouvé actif. Dès que
la phase indique une bascule possible, elle accepte seulement la copie
vérifiée et prouvée active. Si cette preuve manque, elle refuse. Le
retour vers l’original après écritures sur la copie exige une restauration
cohérente distincte.

Le contrôleur vérifie et synchronise .postgres-copy-selected à la racine
du projet avant de geler les producteurs. L’installation doit autoriser
l’UID du contrôleur à créer ce fichier ou le préprovisionner en 0600
avec cet UID propriétaire. Le dossier parent doit rester accessible.
Une erreur de droits bloque la migration avant l’arrêt de PostgreSQL.

Si une interruption en switching précède l’enregistrement de la copie,
la réconciliation peut retenir l’original à condition que la sélection,
le chemin actif, l’identité et la santé concordent. Après réconciliation,
contrôler et relancer les producteurs gelés avec l’adaptateur installé.
Ne pas réutiliser un dossier storage-copy-* partiel. Le conserver pour
diagnostic jusqu’à décision de l’opérateur. Après restauration volontaire
et preuve que l’original est de nouveau la base officielle, retirer le
marqueur et la surcharge ensemble lors d’une maintenance explicite.

Les nouvelles archives PostgreSQL sont privées (mode 0600). Pour en
récupérer une, demander à l’opérateur hôte de la copier dans un répertoire
privé avec un compte autorisé. Conserver le mode 0600 sur la copie.
Les archives existantes gardent leurs permissions jusqu’à intervention de
l’opérateur.

## Limite PostgreSQL du Hub

Le service db est plafonné par défaut à 1 Gio et deux cœurs. Les variables
HUB_DB_MEMORY et HUB_DB_CPUS permettent à l’opérateur d’ajuster ces valeurs.

Dans `.env`, donnez une limite de mémoire entre `512m` et `1t` (par exemple
`1536m` ou `2g`). Le service la convertit en Mio entiers, arrondis vers le bas.
Au démarrage, y compris après une bascule, `shared_buffers` reçoit le quart de
la limite, avec un plafond de 8 Gio. Le planificateur estime le cache disponible
avec `effective_cache_size`, égal à la limite jusqu'à 128 Gio. Cette estimation
ne réserve pas de mémoire supplémentaire. À 1 Gio, les réglages restent 256 Mio
et 1 Gio. Une limite invalide arrête le démarrage avant l'ouverture de la base.
Le minimum accepté ne garantit pas la tenue de la charge avec 60 connexions.

Un conteneur PostgreSQL 17.11 isolé, avec les réglages db de Compose et ces
limites, a traité 8 346 transactions pgbench en huit secondes à 12 clients,
sans échec ni OOM. Le pic cgroup était de 218 034 176 octets, clients
pgbench compris. Ce banc PC court ne couvre ni la charge réelle ni le Pi. Le profil livré réduit aussi max_connections à 60 et work_mem à 4 Mio. Le budget détaillé figure dans Compose.
