# Audit : Station de RTK Community face à la concurrence (5-6/11/2026)

Demande du propriétaire (5/11, 21 h 34) : « fais un audit de Station vis-à-vis de la concurrence,
corrige et améliore ce qui doit l'être pour être le meilleur logiciel de gestion d'une base RTK du
marché et du monde ». Le premier audit du jour (`audit-rtkbase.md`) comparait à RTKBase seul ;
celui-ci élargit à tout ce qui gère une base RTK aujourd'hui, et fixe ce qui a été corrigé le
soir même et ce qui reste.

Sources : pages et notes de version publiques des produits, lues le 5/11 (RTKBase 2.7, Emlid
Reach RS3 / Emlid Flow / Emlid Caster, Septentrio mosaic-X5 et PolaRx5S, SNIP, Trimble Alloy et
NetR9, Onocoy et Geodnet). Pas d'essai en main de ces produits : ce qui est noté est ce que leurs
éditeurs annoncent.

## 1. Le terrain

Quatre familles gèrent une base RTK :

1. **Logiciels libres sur micro-ordinateur** : RTKBase (Stefal), le plus répandu avec Centipède ;
   RTKLIB/str2str derrière. Une base par Pi, réglée depuis le navigateur.
2. **Récepteurs intégrés** avec leur propre interface web : Septentrio (mosaic-X5, PolaRx5S),
   Trimble (Alloy, NetR9), Leica (GR/GM), u-blox (X20P sans interface). Le logiciel de gestion est
   *dans* le récepteur : une seule marque, un seul récepteur.
3. **Écosystèmes propriétaires** : Emlid (Reach RS3 + application Flow + Emlid Caster), où la base
   se règle depuis le téléphone et le caster est un service en ligne.
4. **Casters et réseaux** : SNIP (caster complet, payant au-delà du gratuit), Emlid Caster
   (gratuit, limité), Onocoy et Geodnet (réseaux rémunérés qui imposent un format de flux).

Station de RTK Community est seule à cumuler : plusieurs récepteurs de marques différentes sur un même
Pi, conversion native (UBX, SBF, Unicore → RTCM, RINEX), lien avec un hub (conseils, contrôle de
position, télémétrie, mises à jour), sauvegarde chiffrée, double authentification.

## 2. Comparaison point par point

Légende : **A** = la station fait mieux ou autant ; **M** = manque corrigé ce soir ; **R** = reste
à faire ; **—** = sans objet ou choix assumé.

| Fonction | RTKBase 2.7 | Septentrio (mosaic / PolaRx) | Trimble Alloy / NetR9 | Emlid RS3 + Flow | SNIP / Emlid Caster | Station de RTK Community | État |
|---|---|---|---|---|---|---|---|
| Plusieurs récepteurs, plusieurs marques | non | non (le récepteur) | non | non | — | oui, chaînes et onglets | A |
| Réglage complet depuis le navigateur | oui | oui | oui | application | oui | oui (Réglages, 5/11) | A |
| Casters NTRIP v1/v2, TLS | 2 sorties, v1/v2 | serveur + client NTRIP, TLS | oui | 1 sortie (+ Emlid Caster) | — | jusqu'à 3 (Station) ou sans limite (Master), v1/v2, TLS, filtres par caster | A |
| Caster NTRIP local | oui | oui (mosaic) | oui | non | c'est le produit | oui, v1/v2, table des sources, Basic | A |
| Serveur TCP, sortie série | oui | oui | oui | oui (série, Bluetooth) | — | oui | A |
| Enregistrement RINEX natif | via convbin (RTKLIB) | oui, 3.x, Hatanaka, plusieurs tâches | oui | oui (3.x) | — | oui, 3.04/3.05/4.02, horaire/quotidien, gzip, purge, archive web | A (Hatanaka fait le 6/11) |
| Envoi des fichiers (FTP/SFTP/HTTP) | non | oui (FTP push) | oui (FTP, courriel) | non | — | **oui ce soir** : envoi rclone (SFTP, FTP, S3, HTTP…) à la fermeture de chaque fichier | M |
| Surveillance matérielle (température, alimentation, disque, horloge) | partielle (page système) | oui (du récepteur) | oui | batterie | — | oui, 10 s, 24 h d'historique, alertes avec hystérésis | A |
| Surveillance des flux (débit, satellites, latence, reconnexions) | partielle | oui | oui | oui | oui | oui, graphiques 24 h, par sortie | A |
| **Alertes envoyées** (courriel, push, webhook) | non | SNMP, courriel (PolaRx) | courriel | push Flow | courriel (SNIP) | **oui** : ntfy, webhook, Telegram, courriel (6/11), à la levée et à la résolution | M |
| **Diagnostic automatique** (cause probable, gestes, corrélation entre bases) | non | interférences seulement (AIM+, dans le récepteur) | alertes par seuil | non | non | **oui (6/11)** : six agents internes sur la station (ciel appris par jour sidéral, prévisions, coordinateur), agent réseau du hub qui reconnaît les modes communs entre bases et retient ses actions automatiques ; sans IA externe ni coût | M |
| Contrôle de la position (antenne déplacée, coordonnée fausse) | non | non | oui (position monitoring) | non | — | oui par le hub (contrôle croisé) ; **ce soir** : écart entre la position du récepteur et la position déclarée signalé en surveillance | M |
| Chien de garde du service | systemd Restart | matériel | matériel | — | — | **oui ce soir** : `WatchdogSec` systemd, battement envoyé par la boucle de surveillance | M |
| Mot de passe de l'interface | oui | oui, niveaux | oui, niveaux | compte Emlid | oui | **oui ce soir** : connexion facultative (Basic, mot de passe haché PBKDF2) ; écritures gardées par code ou TOTP | M |
| Double authentification | non | non | non | compte Emlid | non | oui (TOTP) | A |
| Sauvegarde de la configuration | export/import settings | oui | oui | — | oui | sauvegarde chiffrée age, locale et distante ; **ce soir** : retour à une copie de `station.toml` depuis la page | M |
| Mise à jour du firmware du récepteur | non | oui (le récepteur) | oui | oui (Flow) | — | oui, depuis la page, en maintenance | A |
| Mise à jour du logiciel | script `update` | fichier | fichier | Flow | — | par le hub (A/B, retour arrière automatique) | A |
| Vue du ciel, C/N0 par signal | barres SNR, carte | oui, spectre (mosaic) | oui, spectre, anti-brouillage | oui | décodage | vue polaire, barres par bande, faits, comparaison croisée des récepteurs | A (spectre : — ; carte : R, décision du propriétaire) |
| Multi-langue, thème sombre | partiel | anglais | anglais | plusieurs | anglais | FR/EN, sombre | A |
| Réseaux rémunérés (Onocoy, Geodnet) | oui (mountpoint Onocoy) | — | — | — | — | casters NTRIP v2 avec filtre : compatible ; pas de preuve de contribution | — |
| Spectre, anti-brouillage, anti-leurrage | non | oui (mosaic) | oui | non | — | hors de portée d'un logiciel (il faut le récepteur) | — |

## 3. Ce qui a été corrigé les 5 et 6/11

1. **Alertes envoyées** (`[notify]`) : ntfy (sujet, jeton facultatif), webhook JSON, Telegram
   (jeton du robot dans `secrets/notify-telegram`, jamais dans `station.toml`). Envoyées à la
   levée, au changement de niveau et à la résolution des alertes de surveillance, au redémarrage
   demandé depuis la page et à l'essai (« Envoyer un essai »). Niveau minimal et silence entre
   deux envois réglables. Réglées depuis la page Réglages.
2. **Connexion à l'interface** (`[api] user`) : mot de passe haché (PBKDF2-HMAC-SHA256, 600 000
   tours, sel) dans `secrets/ui-password` ; HTTP Basic sur toute l'interface et l'API sauf
   `/health` (lanceur A/B) ; réglée et retirée depuis la page (code ou TOTP exigé).
3. **Chien de garde** : `WatchdogSec=120` et `NotifyAccess=main` dans le service ; la station
   envoie `READY=1` au démarrage et `WATCHDOG=1` à chaque pas de surveillance (10 s) ; sans
   `NOTIFY_SOCKET` (conteneur, essai), rien n'est envoyé.
4. **Retour à une copie** : les copies `station.toml.avant-*` sont listées dans Réglages ; un clic
   remet l'une d'elles en service (après validation pour l'édition, la configuration du moment
   étant copiée à son tour), puis redémarrage.
5. **Envoi des enregistrements** : `push = "dépôt:chemin"` sur une sortie `rinex` (rclone, comme
   la sauvegarde : identifiants dans `rclone.conf` seulement) ; chaque fichier fermé est envoyé
   dans `chemin/AAAAMMJJ/` ; journal `push.jsonl` ; erreur affichée sur la sortie.
6. **Filtres par caster depuis la page** : types retirés ou gardés pour un caster, dans le
   formulaire (Onocoy, Geodnet et Centipède n'attendent pas la même chose).
7. **Écart de position** : quand le récepteur émet sa propre 1005/1006 et qu'elle diffère de plus
   de 0,30 m de la position déclarée (que la station réécrit), la surveillance le signale ; un
   récepteur sans position fixe (0, 0, 0) n'est pas signalé (la station injecte).

8. **Agents internes** (demande du 6/11, « IA interne avec plusieurs agents, sans IA externe
   payante, en corrélation avec le hub ») : Signal, Flux, Matériel, Position, Enregistrements et
   Coordinateur sur la station ; agent réseau sur le hub (document 19 du contrat). Aucun produit
   du marché ne fait ce rapprochement entre bases : une baisse de C/N0 vue sur six bases à la fois
   n'est pas six antennes en panne, et plusieurs bases « déplacées » ensemble accusent les
   corrections, pas les antennes — le hub ne les rétrograde plus.

## 4. Ce qui reste (par ordre)

1. ~~**Hatanaka**~~ (RINEX compact `.crx`) : fait le 6/11 (`gnss_engine::crinex`), compression au
   fil de l'eau et décompression. Sortie identique octet pour octet à RNX2CRX 4.1.0, hors ligne
   de programme et de date. Fichiers lus par CRX2RNX, et réciproquement, sur des RINEX 3.05 et
   4.02 avec valeurs absentes, indicateurs, horloge et événements. Option des enregistrements de
   la Station, format du portail RINEX du hub.
2. **Carte** sur la page d'état : décision du propriétaire (position précise ou arrondie).
3. **Contrôle autonome de la position** : solution PPP avec éphémérides diffusées
   (`gnss-engine::ppp`) toutes les heures, comparée à la position déclarée ; au-delà de quelques
   mètres, alerte (antenne déplacée, coordonnée fausse) sans dépendre du hub.
4. ~~**SNMP**~~ (lecture seule) : fait le 7/11 (`snmp.rs`), agent v1/v2c désactivé par défaut,
   groupe `system` de MIB-2 et état de surveillance (alertes, pire niveau, machine, une ligne par
   chaîne, une ligne par alerte) ; communauté dans un fichier de secret, aucune réponse à une
   mauvaise communauté, SET refusé, réponses bornées à un datagramme. Racine par défaut : bac à
   sable de Net-SNMP, à remplacer par un numéro d'entreprise IANA.
5. ~~**Courriel**~~ comme canal d'alerte : fait le 6/11. SMTP par `lettre` (déjà utilisé par le
   hub, TLS rustls) ; TLS ou STARTTLS exigés hors relais local ; mot de passe d'application dans
   `secrets/notify-smtp`. Essayé contre un faux serveur SMTP (conversation, authentification,
   message).
6. **Preuve de contribution Onocoy/Geodnet** : rien à faire côté station tant que ces réseaux
   acceptent une source NTRIP v2 ordinaire ; à vérifier avec un compte.

## Complément Station du 7 novembre — contrôle autonome

Le cahier S2 remplace le projet de PPP horaire ci-dessus par un diagnostic SPP
GPS/Galileo à deux fréquences, toutes les 30 secondes et médiane sur une heure.
Il est raccordé à Sky, Flux et aux agents dans la branche de travail PC. Les tests
synthétiques couvrent aussi les quatre paires isolées et le refus monofréquence.
Aucune qualification matérielle, précision absolue ou biais inter-signaux réels
n’est déduite de ces tests ; aucune correction n’est appliquée automatiquement.

Les quatre routes de mutation ci-dessus partagent désormais RESTART_PENDING via
un permis à libération automatique. Les autres opérations (maintenance, OTA,
TOTP, découverte automatique) nécessitent encore une revue de coordination ;
ce correctif ne constitue pas une transaction distribuée avec le Hub.

## Revue Station locale du 7 novembre — compléments

Le client Station borne les réponses JSON du Hub et refuse les pages d'événements non contiguës. Le curseur local est borné, identifié et persisté avant avancement mémoire. Cela ne constitue pas une livraison exactement une fois ni un journal durable des événements.

La mise à jour manuelle exige une signature vérifiée avec une clé publique pré-épinglée avant écriture/exécution du candidat. Le parcours positif est testé avec un ELF factice signé ; publication réelle, bascule physique et courses sur dossiers parents restent à qualifier. Extension locale du formulaire et de l'en-tête x-update-manifest à intégrer avec le producteur des publications.

Le lanceur évaluait le champ attempts comme expression Bash : exécution d'une commande témoin reproduite en dossier temporaire, sans élévation de privilège. Validation décimale bornée ajoutée. Lectures pending.json/installed.sha256 bornées et fichiers spéciaux refusés ; 27 cas locaux passent. Le parseur JSON minimal du lanceur n'est pas devenu un parseur strict ; l'audit complet reste ouvert.

Le changement de référence possède désormais une intention persistante avant HTTP, verrouillée par chaîne entre processus. Une confirmation répétée ne renvoie jamais le POST : consultation du registre, contrôle frais et contexte identique obligatoires. Acquittement persistant avant réécriture, configuration synchronisée avant état Applied. Après application, génération de référence strictement supérieure requise avant une autre opération. Descripteur de dossier ancré sous Linux, fichiers privés sans liens, lectures bornées et checksum ; suppression du JSON après initialisation refusée. Une suppression de tout le dossier par l'opérateur reste indétectable. Les éditeurs externes ne participent pas au verrou et une course après la dernière vérification de configuration reste possible : pas de transaction distribuée ni de qualification de coupure électrique. Les écritures télémétrie et métadonnées sont un chantier séparé.

Les trois réécritures utilisent config_file::Snapshot : verrou de fichier commun, dossier ancré sous Linux, source bornée sans suivi de lien, vérification contenu/inode avant publication, sauvegardes et temporaires exclusifs privés et synchronisés. La correction garde ce verrou pendant HTTP et ne rouvre plus une nouvelle configuration après acquittement. Les liens de dossier secrets sont refusés. Courses avec un éditeur ne prenant pas le verrou après la comparaison finale, suppression du verrou par un opérateur et transaction globale secrets/configuration restent hors de la preuve.

Firmware storage: exclusive private download files, unique JSON temporaries and fsync before publication. Result-write failure retains the running marker, preventing silent replay. Full serialization of multiple Hub job producers and ancestor-directory replacement races are not qualified by this change.

Receiver restart authorization uses the already loaded validated configuration before input startup. It prevents a previously prepared job from overriding a revoked local permission or changed target/key. Artifact signature does not sign scheduling fields; local directory/producer races and a compromised same-user configuration remain separate work.

Firmware producers now recheck JOB/RUNNING while holding a private file lock through exclusive file and job publication. Startup holds the same lock through execution/result publication. A two-thread producer race retains exactly one job and file; symlink/FIFO/shared-mode locks refuse. Hostile directory or lock replacement by a noncooperating process remains outside the lock guarantee.

Version publication now holds a private apply lock; previous/current use unique link temporaries and pending is private/fsynced before current. Existing pending or version paths refuse. The launcher is a separate process and does not take this lock; concurrent hostile hierarchy changes and power-cut ordering are not qualified. Descriptor anchoring prevents subsequent child writes being redirected by renaming the opened directory.

Frame queue entries capture connection generation at ingestion; routing never derives it from later mutable InputStatus. New direct source context clears Sky and held completion state; no claim of full cross-chain provenance, since raw broadcast still carries only RTCM Frame.

Activation TOTP : confirmation sous le verrou unique du secret en attente, sans take/réinsertion après erreur ; cinq erreurs au plus. WritePermit commun aux trois routes et aux réglages, conservé après succès jusqu'à relance. Tests sans récepteur ni arrêt d'un service réel.

Téléchargements : permis conservé dans le lecteur du corps HTTP, libéré aussi sur abandon du client ; au plus quatre flux de 64 Kio. Le fichier ouvert est limité à sa taille initiale. Pas de gel du contenu modifié en place, ni garantie sur les ancêtres remplacés avant ouverture.

Lanceur : fichiers temporaires uniques remplacent rollback.json et comptes rendus d'image sans suivre leur ancienne entrée. Précontrôle des dossiers/cibles et dd nofollow/nonblock ; cela ne remplace pas l'ancrage par descripteurs et ne ferme pas les courses d'ancêtres. Aucun service ni root réel dans le banc.


7 novembre — Historique : admission unique conservée dans le worker bloquant même si HTTP est abandonné. Confirmation : verrou Rust partagé et contrôle du marqueur ouvert ; la dernière vérification puis suppression reste non atomique face à un éditeur externe. Le lanceur Bash ne partage pas encore ce verrou.

S2 : le contrôle d’identité MSM précède Feeder ; le contexte de connexion reste mémorisé lors du refus pour empêcher la réadmission par simple répétition du même contexte. Aucun changement du moteur partagé.

Notifications : abandon de read_to_string non borné au profit du lecteur de secrets commun, ancêtres retenus sous Linux. Pas de blocage FIFO. Journal de notifications encore à auditer séparément.


0087 — Journal notifications : verrou intra-processus sur contrôle de taille et append, lecteur de parents retenus commun sous Linux. Refus sans purge à 8 Mio ; entrée 16 Kio. Compteurs de livraison indépendants de journal_error. Pas de verrou contre écrivain externe, pas de transaction de ligne en cas de panne ni preuve de durabilité power-cut.


0088 : noms historiques du lanceur désormais réservés exclusivement, sans écrasement entre deux opérations dans la même seconde. Le banc fige UTC et conserve les deux marqueurs exacts. Les remplacements concurrents de parents et les écrivains externes restent hors preuve ; ce correctif ne remplace pas le verrou Rust partagé attendu.


0089 : next_due est actualisé aussi après une erreur rejouable, tout en conservant next_try_ms global. Une ressource en erreur ne garde plus une échéance zéro qui la rend prioritaire indéfiniment. Banc deux processus réels Station/Hub et PostgreSQL neuf ; refus409 répété avant correctif, générations accessibles après correctif. Sans changement des sources Hub.


0090 : expurgation des rapports étendue aux blancs Unicode et autorités URL avec identifiants. Aucun canal réseau nouveau ; tests sur chaînes fictives. Pas de garantie générale de détection de tout secret arbitraire.

## Publication automatique après changement de configuration / Automatic staging (0114)

FR : les tâches automatiques Station et firmware prennent maintenant la même garde
que les écritures de configuration juste avant leur publication sur disque. Une garde
indisponible termine cette tâche avec l’état `deferred` ; elle sera reconstruite au
prochain démarrage avec la configuration courante. Un échec de publication libère la
garde ; un succès la conserve jusqu’à la sortie du processus. Le téléchargement seul
ne bloque pas les changements locaux. Les tâches déjà déposées avant redémarrage
restent soumises à leurs validations de reprise habituelles.

EN: automatic Station and firmware tasks now acquire the configuration write gate
immediately before publishing to disk. If unavailable, the task stops as `deferred`
and is recreated at startup with current settings. A failed publication releases the
gate; success retains it until process exit. Downloading alone does not lock local
settings. Previously staged jobs still undergo their existing startup validation.
