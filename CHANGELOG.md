# Journal des modifications

## À venir

- Caster. Sur demande, retirer le signal GPS L2 P(Y) des messages GPS MSM4 à MSM7 des bases UM980 concernées quand le L2C est présent.

- Documentation : configuration nominale et optimale de la machine du hub (cœurs, mémoire, disque) dans le README, en français et en anglais. Les guides et le manuel ne proposent plus d’installer le hub sur un Raspberry Pi, réservé à la Station.
- Programmes extérieurs. Une veille hebdomadaire signale les nouvelles versions et les sources indisponibles dans un même rapport, sans modifier les installations.

- Essais : l’essai de bout en bout attend la fin des programmes qu’il a lancés avant d’effacer son dossier de travail. Il pouvait finir en échec alors que tous ses contrôles étaient réussis.
- Caster. Son journal ne garde plus que le réseau de chaque client (/24 ou /48) et la position des rovers à 0,1° près, sans distance aux bases, comme l’annonce la page « Vie privée ». Dans Réseau › Caster, l’administrateur peut choisir de garder à part les adresses et positions exactes : pendant 24 h pour un dépannage, ou en permanence, chaque ligne 30 jours au plus. Revenir à « Réduites » efface tout de suite ce qui a été gardé. La durée suppose un serveur à l’heure : si son horloge recule de plus de deux jours, tout ce journal est effacé. Les demandes de confirmation de cette page sont maintenant lisibles, et la touche Tab y reste.
- Caster. Une fiche de base ou une plage d’adresses mal remplie ne bloque plus les autres : les champs sont contrôlés à la saisie, les anciennes valeurs sont corrigées, et le caster démarre toujours avec les lignes lisibles. Si le caster garde l’ancienne version d’un fichier, Vigie ouvre l’alerte « Fichier refusé par le caster » au lieu d’annoncer un rechargement réussi.
- Caster. Une plage IPv4 écrite sous sa forme IPv6 (`::ffff:192.0.2.0/120`) est maintenant enregistrée en IPv4 : le Hub reconnaît aussi les sessions déjà ouvertes et ses propres adresses. Plus large que `/112`, soit `/16` en IPv4, elle est refusée comme le serait la plage IPv4. Une ancienne règle à `/96` ou plus large n’est plus écrite dans le fichier du caster : la reposer en IPv4 si elle est encore utile.
- Caster. Un rover ou une base dont la liaison est coupée reprend sa place à son retour, en quelques secondes (jusqu’à une minute par l’accès TLS sur un réseau mobile lent), au lieu d’être refusé pendant plusieurs minutes. Deux appareils réellement connectés avec le même compte ne se remplacent pas : le premier garde sa place.
- Caster. La mémoire des connexions est plafonnée à la moitié de celle du conteneur : un client muet, trop en retard ou dont le réseau est coupé est fermé sans gêner les autres. Un client sans réseau est fermé au bout de deux minutes (`dead_peer_timeout`), ou de 30 secondes en général par l’accès TLS du frontal : un rover qui n’envoie rien ne voit pas cette fermeture et doit se reconnecter de lui-même après un temps sans données. Les bases, le Hub et les rovers lents qui reçoivent encore restent servis, y compris quand le caster fait lui-même le TLS. Quand la mémoire est presque pleine, seuls les nouveaux rovers sont refusés.
- Caster. Un mauvais mot de passe répété par un appareil n’écarte plus ses voisins de la même adresse, et le Hub n’est jamais ni banni ni privé de place. Une adresse est limitée à 1 000 connexions, réglable par `HUB_CASTER_MAX_PER_ADDRESS`. Rovers › Modération montre les bannissements en cours, permet de les lever et de déclarer une adresse sans limite.
- **Assistant IA.** Nouvelle page **Système › Assistant IA**, au même endroit : interrupteur, fournisseur, clé, modèle, limite, questions et comptes des IA extérieures. L’onglet « Comptes IA » de Comptes et droits disparaît ; son ancienne adresse mène à la nouvelle page. L’assistant est éteint d’origine et aucun fournisseur n’est choisi d’avance : Anthropic, Mistral AI, OpenAI, une IA de votre réseau, ou un autre service compatible OpenAI. Aucun n’a encore été essayé avec une vraie clé.
- Assistant IA. Ce qui est montré est ce qui part : « Envoyer ce texte » envoie exactement l’aperçu affiché, une seule fois, dans les 5 minutes. Si la question, la base ou le réglage a changé, rien ne part et la page montre un nouvel aperçu. `POST /api/v1/ai/ask` accepte pour cela le numéro d’un aperçu (`apercu`) ; sans lui, la route marche comme avant.
- Assistant IA. La clé se colle sur la page. Elle est essayée, puis gardée chiffrée ; seuls ses 4 derniers caractères sont montrés. Changer de fournisseur ou d’adresse la retire. Changer `JWT_SECRET` oblige à la coller de nouveau. `http://` n’est accepté que vers une IA de votre réseau.
- Assistant IA. Limite par mois : en dollars si le hub connaît le prix du modèle (20 d’origine), sinon en nombre de demandes (100 d’origine), aussi pour une IA de votre réseau. Une demande partie sans réponse lisible compte, avec un coût estimé.
- Assistant IA. **À vérifier avant la mise à jour** : une clé posée sur le serveur (`ANTHROPIC_API_KEY`) continue de marcher, mais le hub ne suppose plus de prix. Pour garder une limite en euros, mettez `AI_PRICE_IN_EUR_PER_MTOK` et `AI_PRICE_OUT_EUR_PER_MTOK` dans `.env`.
- Assistant IA. **À vérifier avant la mise à jour** : `rtkc-mcp` demande une adresse `https://` dans `HUB_URL`, sauf vers l’ordinateur où il tourne (`127.0.0.1`, `::1`, `localhost`), et `HUB_CA_FILE` si l’autorité est privée. Il n’envoie le jeton du compte IA qu’au hub réglé.
- Assistant IA. Le texte des demandes (question, réponse, message d’erreur) est effacé après 30 jours, durée réglable de 1 à 182 jours sur la page ; **la première purge après la mise à jour efface les textes plus anciens**. La question est gardée telle qu’elle est partie, adresses IP et courriels masqués. Seuls les opérateurs et les administrateurs lisent ces textes. La date, le modèle, les jetons et le coût restent 31 jours, pour que la limite du mois reste juste.
- Assistant IA et comptes IA. Ils ne reçoivent plus la position exacte d’une base ni d’un rover. Celle d’une base reste donnée à 0,1° près (environ 10 km). Dans une alerte, un rapport d’erreur ou une question, une position est retirée sous ses formes courantes (degrés, degrés et minutes, ECEF, phrase NMEA), pas sous toutes : n’écrivez rien de personnel dans la question ; dans la télémétrie d’une Station, elle l’est aussi sous d’autres noms ou en liste. Les distances entre bases, ou d’un rover à une base, leur sont données à 10 km près.
- Assistant IA et comptes IA. Dans le résumé du hub, les textes venus de l’extérieur sont rangés à part et raccourcis, et les rapports d’erreur ne donnent que leur code et leur nombre. Cela ne garantit pas qu’une IA ne se laisse jamais tromper. Sur un grand réseau, le résumé est raccourci par éléments entiers et le dit.
- Assistant IA. Chaque réponse porte « Texte produit par une IA, à vérifier ». Une Station ne reçoit rien d’une proposition tant qu’elle n’est pas approuvée ; un message proposé par une IA, 452 caractères au plus, lui arrive ensuite avec la mention « (rédigé avec une IA, approuvé par un opérateur) ».
- IA extérieures. Une proposition n’est décidée qu’une fois, même si plusieurs opérateurs répondent en même temps. Elle n’est plus acceptée après 7 jours, ni quand son compte IA est échu ou retiré : la page la dit « périmée », avec la raison, et son alerte se ferme. Si le hub s’arrête pendant une action, elle n’est pas rejouée et la page dit de vérifier son résultat.
- IA extérieures. Pour une alerte à acquitter, l’opérateur voit son niveau, sa base et son texte, donnés par le hub. Une IA ne propose d’acquitter que les alertes qu’elle peut lire, et les filtres de la liste des bases ne portent, pour elle, que sur ce qu’elle peut lire.
- Assistant IA. Une réponse sans aucun texte est affichée en échec, avec sa raison ; elle compte dans la dépense, car le fournisseur la facture. Une demande restée en cours plus de 10 minutes passe en échec et ne compte plus.
- Assistant IA. Quand la double authentification est exigée, elle l’est aussi pour allumer ou essayer l’assistant, changer sa limite et créer un compte IA.
- Assistant IA. L’outil `reports` n’est plus annoncé aux IA extérieures, qui n’y ont pas droit. Aucune IA extérieure n’a encore été essayée avec le hub. Migrations 0200 et 0201.
- Manuel. La partie Alertes liste les pannes que le hub ne signale pas, ou trop tard.
- Contrôle du dépôt. Une nouvelle migration doit porter un numéro plus grand que toutes celles déjà publiées, pour qu’une sauvegarde reste restaurable.
- Caster. Au démarrage, les fichiers de comptes et de configuration ne sont remplacés que par des fichiers complets. Si la place manque sur le disque, le caster démarre avec les derniers fichiers complets et le journal l’indique. Un premier démarrage sans place est refusé avec un message clair. Un fichier trouvé vide est refait et signalé ; si c’est celui des comptes des rovers, leur accès reste fermé jusqu’au passage du Hub. Une liste publiée par le Hub pendant le démarrage est gardée. Une configuration incomplète ou refusée par le caster ne remplace pas la dernière.
- NEAR. Une base mise en service automatiquement après l’appairage n’entre plus tout de suite dans NEAR : on peut la demander par son nom, et la page dit « Pas encore dans NEAR : position à contrôler ». Un opérateur la fait entrer d’un clic, ou le hub après une heure de position stable si le suivi PPP ou le contrôle RTK est allumé. Elle est publiée à la position qu’elle envoie, et non plus à celle, arrondie, de sa demande. Sa fiche dit l’écart quand elle est publiée trop loin de sa référence. Les bases déjà en service ne changent pas.
- NEAR. Une base écartée parce que son antenne a bougé n’y revient qu’après une heure de position stable, même si son suivi PPP était éteint entre-temps : cette heure compte à partir des premières positions calculées.
- NEAR. Le propriétaire d’une base ne peut plus la placer à plus de 500 m de la position qu’elle envoie (message 1005 ou 1006). Un opérateur le peut toujours. Une position donnée avant le premier message est gardée, et la base entre dans NEAR dès que ce message la confirme.
- Back-office. Nouveaux réglages : 128 connexions par adresse au plus (`HUB_MAX_CONNECTIONS_PER_IP`) et 60 s pour envoyer une requête (`HUB_REQUEST_TIMEOUT_S`). Des places sont gardées pour la sonde de santé et le tunnel SSH ; les longs envois et téléchargements vont au bout tant qu'ils avancent d'au moins 1 Kio par seconde. Un frontal installé sur une autre machine et absent de `HUB_TRUSTED_PROXIES` compte comme une seule adresse : le déclarer. **nginx ou Caddy installé sur la machine du Hub** : déclarez l'adresse de la passerelle Docker, et non `127.0.0.1` (commande dans `.env.example`).
- Back-office. Avec un Docker récent, le Hub n’acceptait qu’environ mille connexions : il relève maintenant lui-même sa limite de fichiers ouverts au démarrage.
- Pare-feu d’une Station. Les alertes de balayage sont notées dans Diagnostics avec les seuls droits du compte de la Station. Un journal que l’outil avait laissé au compte root revient de lui-même à la Station. Ce changement prend effet avec la prochaine version de la Station, qui installe cet outil.
- Sauvegarde et restauration depuis Vigie. L’administrateur télécharge une copie du Hub sur son ordinateur et la remet en service, sur la même machine ou sur une autre. Une ancienne copie est mise à niveau avant d’être restaurée, et le suivi reprend après une coupure. Vigie rappelle de télécharger une nouvelle copie quand les données de la dernière ont trente jours. Une mise à jour est refusée tant qu’une restauration interrompue n’est pas reprise.
- Restauration sur une autre machine. Les processeurs, la mémoire et les adresses internes de cette machine sont gardés. Les nouvelles liaisons reçoivent son adresse, y compris pour le tunnel WireGuard et l’adresse publique du caster. Les noms DNS de la copie et l’adresse publique d’une box sont gardés. Une Station ou un tunnel déjà réglé sur l’ancienne adresse IP doit être corrigé sur place, ou l’ancienne adresse redonnée à la nouvelle machine.
- Délier une Station. « Délier » retire tous ses accès à la base et garde l’historique. La Station ne revient qu’avec l’accord d’un opérateur. Elle retrouve alors ses bases, même si le récepteur a changé de nom, ou reçoit un autre nom. Si sa base est archivée ou en quarantaine, l’accord avec le même nom est refusé : réactiver la base dans sa fiche, ou donner un autre nom. « Couper la publication » retire un mot de passe de publication seul.
- Trajet des corrections. La fiche de chaque base locale indique où les corrections s’interrompent et quoi vérifier. La page Signal des bases rassemble les alertes et mène à la fiche. Le Hub reconnaît la cadence de chaque base, compte les époques incomplètes et suit les observations RTCM anciennes et MSM, même filtrées, sans lecture supplémentaire sur le caster.
- NEAR. Une base proche dont les observations n’avancent plus est remplacée, au besoin par une voisine en retard. Avec quelques secondes de retard, elle est gardée ; au-delà de 30 s, NEAR ne passe à une autre base que si elle est à moins de 50 km ou pas plus loin. La remplaçante doit envoyer ses observations en MSM seuls : une base qui y ajoute les messages 1004 ou 1012, réglage d’origine de RTKBase, n’est pas encore choisie à ce titre.
- NEAR. Si la base proche s’est figée ou a pris du retard, un rover qui n’envoie sa position qu’une fois y revient tout seul. Si la connexion de la base a été coupée net, il attend encore sa position suivante, comme avant.
- NEAR. Une base qui s’arrête sans cesse ne reprend pas les rovers à chaque sursaut. Après un seul arrêt, elle les retrouve dès que ses observations avancent. Si elle s’arrête de nouveau moins de dix minutes après sa reprise, que ses observations se figent ou que sa connexion soit coupée, elle les retrouve après une minute d’observations. Une base figée qui se reconnecte sans envoyer d’observations n’en reprend aucun. Si aucune autre base à l’heure n’est à moins de 50 km, elle n’attend pas cette minute, sauf si ses observations se figent de nouveau pendant qu’elle est en cours. Une base seule continue de servir. Pour une coupure de connexion, cela vaut pour les bases en MSM.
- NEAR. Les positions et les descriptions de station ne comptent pas comme des observations. Les éphémérides du Hub restent disponibles en accès direct.
- Filtres MSM. Quand un filtre retire la fin d’une époque MSM, le caster marque lui-même la fin sur le dernier message transmis.
- VBS. Un rover déjà servi par une base la garde pendant la préparation de la base virtuelle et n’en change qu’à la première observation reçue du VBS. Si le VBS ne répond pas à temps, le repli sur la base se fait avant la coupure pour inactivité.
- Essais. L’inscription d’une base est de nouveau comparée en entier à l’ancien hub, chaque jour. Deux différences voulues y sont inscrites avec leur raison : une nouvelle base reste en observation dans la table NTRIP, et le nom d’une base archivée est annoncé « déjà pris » dès l’inscription.
- Santé du caster. Le contrôle suit les ports réglés : un caster en « 443 seulement » n’est plus déclaré en panne, et un port public réglé mais resté fermé est signalé. `hubctl check` rend 1 quand le caster est en erreur.
- Sonde de service. La cadence observée sert à détecter une interruption. Un âge inconnu ou une seule époque ne suffisent plus à dégrader le service. Les mesures MSM et les identifiants RTCM sont contrôlés, sans signaler le passage normal d’une base à une autre.
- Collecte. Le relevé des sessions d’un réseau très chargé n’est plus refusé et demande moins de calcul.
- Comptes et droits. Chaque onglet montre seulement son contenu : Personnes, Rôles et droits, Appareils connectés. La double vérification, facultative, n’est plus signalée en orange.
- Essais. Chaque dimanche, si le code a changé, toute la chaîne est jouée en C, sans programme Rust : la vraie Station 1.0.0-rc.2, construite depuis ses sources publiées, le Hub, le caster, la station virtuelle et le rover. Avant chaque publication du Hub, l’essai se rejoue à la main avec le programme de l’archive signée (`docs/publication.md`).
- Contributions. Les propositions de code extérieures sont ouvertes, en brouillon. `CONTRIBUTING.md` et le modèle de demande de fusion donnent les règles.
- GNSS. Le relais espace les éphémérides par satellite. Le RINEX indique le pas observé et les pertes de verrouillage. Les reçus RINEX et PPK signalent les changements de référence.
- Bases. Sur grand écran, la base choisie apparaît sous les filtres à gauche de la carte.
- Appairages. Une Station peut attendre la décision du Hub et retrouver sa base après un redémarrage. La page affiche les observations de position, l’accès des rovers et le résultat de la mise en service. Les nouvelles liaisons se font sans code à recopier.

- Serveur loué. Le pare-feu fermait à internet le port 8443, que l’installation annonce ouvert aux Stations : une Station distante ne pouvait pas demander son appairage. `install.sh --vps` l’ouvre maintenant (`PARE_FEU_TLS_INTERNET=1`). L’administration reste fermée : ce port refuse les comptes et `/metrics` hors du tunnel, et le pare-feu ne l’ouvre pas sans `HUB_TLS_ADMIN=vpn`. **Hub déjà installé sur un serveur loué** : relancez `sudo ./deploy/install.sh --vps`, ou vérifiez que `.env` contient `HUB_TLS_ADMIN=vpn` (sinon ajoutez-le et lancez `docker compose up -d backoffice`), ajoutez `PARE_FEU_TLS_INTERNET=1`, puis lancez `sudo python3 deploy/pare-feu/rtkc-pare-feu installer`. Un quart des places reste à l’administration et au tunnel, et la première requête sur ce port doit arriver en 15 secondes.
- Stations. Le certificat du Hub accepte aussi un nom DNS complet. La page Appairages donne l’adresse à saisir et l’annonce HTTPS fournit l’empreinte de l’autorité du Hub.

- Bases. Une nouvelle inscription reste en observation avant diffusion. L’accord donné dans Appairages permet la mise en service à réception d’une position RTCM 1005 ou 1006 récente et cohérente. La table NTRIP conserve le nom technique avec la mention « Observation » et des coordonnées neutres.
- Stations. La révocation explicite retire aussi la reprise de la liaison. La mise à jour conserve le choix d’administration et privilégie l’adresse locale quand le port des Stations reste local.
- NEAR ne choisit plus le flux d’éphémérides du hub comme une base. Ce flux reste lisible par son nom.
- NEAR et SSR. L’avance du fichier est lue au démarrage. La distance affichée peut être enregistrée après un changement de configuration. Les alertes des groupes SSR retirés se ferment au rechargement.
- Montages. Le Hub signale les noms indisponibles, distingue un relais absent d’un changement enregistré et permet d’annuler une validation automatique expirée. Une base archivée ou en quarantaine reste dans cet état.
- VBS et météo. Une couverture incomplète conserve la carte précédente. Le calcul se limite aux alentours des bases. Les mesures d’ionosphère suivent le temps GPS, les grilles d’altitude et la durée des appels météo sont contrôlées.
- Vigie. Les pages Caster, Transformations et VBS regroupent les mesures et les réglages dans des panneaux adaptés au téléphone.
- Vigie. La barre de mise à jour reprend sa progression après un redémarrage ou dans un autre onglet. Une demande abandonnée ne montre plus la réussite précédente. « Recharger la page » ferme aussi le bandeau vert. Les bandeaux DNS et Secours précisent le motif des alertes. Les cartes DNS vides et les durées sur téléphone sont corrigées.
- Vigie. Le Rover public regroupe les options du récepteur et les relevés. Le sommaire du manuel se replie sur les petits écrans.
- Vigie. Données réunit les durées de conservation. Les pages de gestion des comptes, du secours et de la répartition distinguent les réglages des états relevés.
- Système. PostgreSQL dispose de 300 secondes pour s’arrêter.
- Vigie. Les alertes et les agents présentent les états en tête et regroupent les réglages et les explications par thème.
- Vigie. Les listes de rovers, leurs traces et les comptes NTRIP séparent les informations de session et les réglages d’accès.
- Vigie. L’accueil et les bases présentent les points à surveiller en premier. La fiche regroupe disponibilité, récepteurs et mouvement mesuré.
- Vigie. Les pages de gestion distinguent les rubriques par la couleur des titres et adaptent leurs bilans à la largeur de l’écran.
- Suivi GNSS. Le banc écarte les mesures périmées, la sélection SSR tient compte de l’âge des corrections d’horloge et un envoi bloqué rend la main après dix secondes.
- Contrôle qualité. Le suivi garde l’heure de capture et continue à lire les flux pendant les écritures. Une base retardée laisse les autres avancer dans la limite de la mémoire réservée.
- Contrôle qualité. Le suivi des bases retrouve les flux par leur nom dans un index et garde moins longtemps le verrou des instantanés. Si la mémoire manque pendant la préparation, le tour est abandonné. Les suivis en place continuent et le superviseur réessaie au tour suivant.
- Hub C. Chaque dimanche, douze essais des calculs et des services GNSS sont rejoués contre des réponses enregistrées, si le code a changé. Aucun programme Rust n’est construit ni lancé.
- Décipède. Traduction des alertes d’inclinaison et de PPS. Essais de reprise des levés, de changement de session du rover, du frontal et des sauvegardes.

- NEAR. Réglage de la disponibilité, de l’avance et de la distance de signalement, aperçu des changements et droits NEAR dans Comptes NTRIP.
- Vigie, **« Servie par NEAR »** : interrupteur dans la fiche d’une base, pastille, filtre et actions groupées dans la liste. Un aperçu montre avant d’enregistrer combien de rovers changeront de base, et « Annuler » reste 30 secondes. « Utilisée par le VBS » remplace « Exclure du VBS » : allumé, la base sert. Quand tout le réseau est réservé, la page des comptes NTRIP compte ceux qui ont NEAR sans aucune base (ils ne reçoivent rien par NEAR), et prévient pendant la saisie.
- Hub C, **NEAR base par base** (API) : un opérateur peut retirer une base de NEAR, seule ou par lot, avec un motif, et voir avant combien de rovers changeraient de base. La base reste utilisable par son nom. Une base dont l’antenne a bougé en sort d’office et y revient après une heure de position stable ; si trop de bases semblent bouger, rien n’est retiré et une alerte s’ouvre. L’aperçu suit la liste de chaque compte quand tout le réseau est réservé. Quand le caster n’a pas repris sa table, la réponse le dit.

- Vigie dit ce que le hub sait, et rien de plus. **Accueil** : une base locale en service qui se tait compte comme un point à surveiller même sans alerte ouverte (une base en quarantaine, en validation ou relayée d’un autre caster est dite à part), un nombre de rovers illisible n’est plus « 0 », et un caster ou des alertes illisibles donnent « État inconnu », plus jamais « Rien à surveiller » en vert ; un pic ou une demande d’appairage de la veille est marqué « hier » ; l’étiquette d’un groupe de bases reste lisible par-dessus les noms du fond de carte. **Statistiques** : quand des données sont sorties sans session ni rover enregistrés, les heures servies, les rovers différents et la courbe des rovers sont « inconnus » et non « 0 ». **Rovers** : la colonne « Distance » n’est plus coupée à 1 440 ni à 1 366 px. **Signal des bases** et **Modération** : en démonstration, ces pages expliquent qu’elles n’ont rien à montrer au lieu d’« Aucune base sur ce hub ».

- **Adoption d’une position**. Le hub C n’adopte plus la moyenne d’un calcul PPP arrêté, flottant ou vieux de plus de 10 minutes. Vigie relit la mesure juste avant d’enregistrer et redemande l’accord si elle a changé de plus de 5 mm ; avant, une moyenne qui bouge d’un rien était presque toujours refusée. L’alignement d’une base sur ses voisines (page Position des bases et Modération) envoie lui aussi l’écart montré, et est refusé s’il a changé. Le succès n’est annoncé que si la base a vraiment été adoptée. Essayé avec des flux simulés, pas avec un vrai flux PPP.

- **Réseau et Serveur** : une transformation dont le trafic n’est plus relevé est « ancienne », plus « en marche ». Couper la dernière source d’éphémérides prévient que le flux s’arrêtera ; un minimum illisible donne « Effet inconnu ». Des services illisibles ou une sauvegarde sur le même disque sont dits comme tels. Le trajet des corrections n’affirme plus rien de NEAR quand les bases n’ont pas pu être lues. Les flux du moteur VBS sont de nouveau comptés quand il se connecte avec le compte de service du hub.

- Serveur. Les administrateurs peuvent relire et télécharger un rapport technique en français. Le signalement public demande une confirmation distincte et ne joint jamais le rapport.

- **Mode démonstration** : la page Modération redit qu’elle n’a rien à montrer (elle annonçait une lecture incomplète), et Position des bases signale la base fictive dont la hauteur est fausse. **Position des bases** : une base qui n’a bougé qu’en hauteur donne cet écart, plus le petit écart à plat.

- **Pages publiques** : la page se relit seule toutes les 30 secondes, dit en clair ce que change la protection des pages, et ses interrupteurs sont plus grands et mieux nommés pour les lecteurs d’écran.

- **Mode démonstration** : les pics, les heures servies et les rovers différents des Statistiques sont remplis et s’accordent avec les connexions affichées. L’Accueil écrit « 1 base sur 3 » et sa pastille de nombre n’est plus décalée quand il n’y a pas de nom à montrer.

- Documentation : le guide « Comptes des rovers » décrit la page **Rovers › Comptes NTRIP**, qui existe ; il disait qu’elle restait à faire.

- Documentation : le README montre de vrais écrans de Vigie (données fictives du mode démonstration) à la place d’une maquette, et présente les pages du hub. `make captures-readme` refait toutes ces images.

- `sudo ./deploy/update.sh` sans option, sur un hub où une version publiée est installée, prend la dernière version **publiée**, avec les mêmes contrôles que `--version`, et ne passe plus à `main` par surprise. Rien de plus récent, ou dépôt injoignable : il le dit et ne change rien. Une version suspendue n’est jamais prise ; une candidate, seulement si une candidate est en place. `update.sh main` prend toujours le dernier code de `main`, et un hub qui suit `main` ne change pas. Le bouton « Mettre à jour le hub » de Vigie (volet « Avancé ») garde son effet : le dernier code de la branche suivie. Essayé sur des dépôts jetables, pas sur un hub installé.

- Installation du hub sur une **Debian 13 neuve** en trois lignes : `deploy/installer-debian.sh`. Il contrôle la machine, met Debian à jour après accord (les paquets qui seraient retirés sont montrés, vos fichiers modifiés sont gardés), prend la dernière version **publiée**, vérifie sa signature, puis lance `deploy/install.sh` dans `/opt/rtkc-hub`. Après un redémarrage ou une connexion coupée, la même commande reprend. `--sans-question` pour un usage automatique. Tant qu’aucune version n’est dans `deploy/versions-publiees.json`, il le dit et s’arrête. Essayé dans un conteneur Debian 13 x86 jusqu’à l’appel de `deploy/install.sh` ; pas encore sur une vraie machine. Si Debian se met déjà à jour seule, il attend, 15 minutes au plus.

- `deploy/install.sh` coupé à la question du mot de passe ne laisse plus un `.env` sans secrets, qui faisait échouer toutes les relances (« DB_PASSWORD manquant »).

- `deploy/update.sh` dit, à la fin, combien de mises à jour de Debian attendent et si un redémarrage est nécessaire. Il n’en installe aucune.

- Vigie, **Réseau › Transformations** : couper « Garder GLONASS » ne coupe plus aussi les MSM7 des autres constellations ; avant, l’enregistrement suivant pouvait laisser un flux publié sans aucune observation. Seules les règles touchées changent, et un changement de nom rend les règles JSON telles quelles. La page prévient, sous les interrupteurs, quand le flux publié n’aura plus d’observations, quand les MSM7 de GPS, Galileo et BeiDou sont tous coupés, et quand les règles coupent celui de GLONASS (1087) alors que « Garder GLONASS » est activé. Une transformation déjà abîmée se répare en rallumant « Garder les messages MSM7 » ; son interrupteur est alors montré coupé.

- Caster, **NEAR respecte les droits des comptes**. Quand des bases sont réservées, NEAR (et le repli du VBS) ne donne plus à un rover que les bases qu’il pourrait demander par leur nom : celles de son compte et celles ouvertes à tous. Avant, un compte limité à quelques bases pouvait recevoir par NEAR une base qui lui était refusée en direct. **À vérifier après la mise à jour, si tout le réseau est réservé** : un compte qui n’a que « NEAR » dans sa liste ne reçoit plus rien ; lui ajouter ses bases, ou lui donner tout le réseau. Un réseau ouvert ne change pas. Réglage `near_respect_rights` de `deploy/caster/caster.yaml`. Et une base réservée, mise hors de NEAR ou retirée d’un compte pendant qu’un rover la reçoit par NEAR n’est plus servie (aussitôt avec ce réglage, 15 secondes au plus sinon) : le rover passe à une autre base permise, ou attend, connexion ouverte, et reprend seul. Essayé sur une seule machine avec des bases et des rovers simulés, pas avec de vrais récepteurs.

- Vigie. Modération distingue les décisions à prendre, les bases muettes, les règles et l’historique. Les seuils de déplacement se règlent en centimètres.

- Modération. L’action en cas de déplacement s’enregistre en une fois. Le hub conserve les mouvements lus et permet de parcourir les changements plus anciens.

- Vigie. Les anciens liens de Ressources ouvrent les services sur Serveur ou le budget dans Ginan.

- Serveur. Un avertissement signale un agent déjà connu qui n’a plus envoyé de relevé depuis plus de dix minutes.

- Vigie. Serveur distingue les relevés anciens et les mesures absentes, affiche quatre courbes sur 24 heures et précise les conséquences d’un redémarrage.

- Vigie. Secours réunit l’assistant et les contrôles de bascule. Arrêter une fenêtre de maintenance demande confirmation.

- Vigie. Les huit pages publiques, les noms et la sécurité des pages se règlent ensemble. Les accords par base restent dans Caster.

- Ginan. La page distingue les demandes des observations récentes et regroupe les réglages de mémoire et de processeur.

- Sources SSR. La réception et la publication sont séparées. La confirmation d’une coupure indique les sources restantes et les utilisateurs concernés.

- SSR et PPP. Position des bases distingue les contrôles arrêtés des mesures valides. Le minimum d’adoption initial passe à 720 solutions. Les choix enregistrés sont conservés.

- Vigie. Réseau s’ouvre sur le trajet des corrections. Ses cinq onglets regroupent les pages existantes et l’Index conserve les accès directs.

- Réseau. Le trajet des corrections distingue les résultats récents des positions anciennes. L’accueil et Rovers excluent des clients les lectures internes de Ginan identifiées par le compte de service.

- Vigie, **Flux de corrections** : un service éteint s’affiche en gris, c’est son état normal. L’orange reste pour ce qui est allumé et ne marche pas (programme non installé, flux absent, en attente) ; Ginan « en essai », dont le flux arrive, est vert. « Aucune ne diffuse » est gris tant qu’aucune base n’est inscrite, orange ensuite.

- Vigie, page **Ginan** : les cinq réglages qui s’allument ou s’éteignent (combinaison, flux d’éphémérides, ambiguïtés, atmosphère régionale, contrainte ionosphérique) sont des interrupteurs comme dans le reste de Vigie, toujours enregistrés par leur bouton. « Avant d’allumer » tient en une phrase ; le pas à pas est dans un volet « Comment l’installer ». Les deux cartes « Combinaison SSR » s’appellent « État de la combinaison SSR » et « Réglages de la combinaison SSR ».

- Vigie, **Accueil** d’un propriétaire de base : seulement ses bases, leurs rovers et ses alertes. Les panneaux du hub (rovers du réseau, appairages, caster, serveur, débits, trafic) ne lui sont plus montrés : ils affichaient « Donnée inconnue » ou les totaux de tout le hub. Le compteur d’alertes de l’en-tête ne compte plus, pour lui, que les alertes de ses bases. À côté du nom du réseau, le nombre de bases dit « sur le hub ». Un lecteur ne voit plus le panneau des appairages, auxquels il ne peut pas répondre. Au-delà de 50 bases muettes, le bouton sous la liste mène bien aux bases.

- Vigie, **Système › Mises à jour** : quand la page dit de relancer avec « Mettre à jour le hub », ce bouton est toujours visible ; un compte qui ne l’a pas lit qu’un administrateur doit le faire. La version installée n’est plus écrite deux fois : le titre donne le numéro de la version publiée.

- Vigie en anglais : l’alerte d’alignement d’une référence traduit aussi « par le compte n° … ».

- Installation : `deploy/install.sh --ginan` sans `--vps` ne faisait rien, sans le dire. Il avertit maintenant et donne la marche à suivre.

- Mise à jour du hub, dans Vigie. Les administrateurs voient, sur toutes les pages, l’étape en cours, l’avancée de la construction, la durée et si les rovers seront coupés. La page reste ouverte pendant que le hub redémarre et se reconnecte seule. Pendant ce temps, redémarrer, nettoyer, mettre à jour le système, déplacer des données ou annuler la mise à jour est refusé (une autre action encore en attente s’annule toujours), et les actions planifiées attendent ; dès que la mise à jour est demandée, ces actions ne peuvent plus prendre sa place ; elle, si elle remplace une action en attente, le dit sans un mot. Après un échec ou une coupure, un bouton **Reprendre la mise à jour** refait la même demande. **Système › Mises à jour** n’a plus qu’un bouton principal ; le code en développement est dans un volet « Avancé », visible tant qu’aucune version n’est publiée. Le bouton de la page Serveur devient un lien vers cette page. Le compte rendu porte la date, l’action, le résultat et l’auteur. Essayé contre un faux hub et un hub local, pas sur une machine installée.

- Mise à jour du hub, côté machine. Pendant une mise à jour, la machine refuse le redémarrage, le nettoyage, les paquets du système, une seconde mise à jour, une restauration et une installation ; un refus demandé dans Vigie est noté dans le compte rendu, à redemander ensuite. Un `sudo reboot` tapé par erreur est retenu quand le système le permet, sans garantie : `update.sh` le dit au départ. Fermer le terminal n’arrête plus rien. Sans nouveau code, la réponse est « Déjà à jour » : ni construction ni coupure (`--reconstruire` pour construire quand même). Un dépôt posé sur une étiquette (« HEAD détaché ») prend enfin le dernier code tout de suite. **Sur un tel dépôt, la mise à jour qui apporte ceci est à demander deux fois** : la première, faite par l’ancien script, peut reconstruire l’ancien code et se dire réussie. Une mise à jour coupée pendant que `git` met en place les fichiers peut être reprise. Une construction figée est arrêtée au bout de 3 h (`RTKC_MAJ_CONSTRUCTION_MAX`), et une mise à jour après laquelle le caster ou Vigie ne répond pas est dite en échec. Chaque étape est écrite dans `data/host/maj-suivi.json`. **À savoir** : ces protections ne valent pas dès le début de la mise à jour qui les apporte ; cette fois-là, ne rien demander d’autre dans Vigie. Pas encore essayé sur un hub installé.

- Versions publiées du hub. Un bandeau prévient les administrateurs, sur toutes les pages de Vigie, quand une nouvelle version est publiée : jaune en temps normal, rouge pour une faille de sécurité ou un défaut grave, déclarés à la publication. **Rien ne s’installe seul** : **Système › Mises à jour** a deux boutons, « Rechercher » et « Mettre à jour » (installe exactement la version montrée). « Mettre à jour le hub » garde son effet, le dernier code de la branche suivie, et le dit maintenant. L’annonce est étalée sur 7 jours, sauf en rouge ; une version suspendue n’est plus proposée ; les versions candidates le sont seulement sur demande (réglage éteint d’origine). La page donne la date de la dernière recherche réussie et n’écrit « à jour » que si elle a pu le vérifier. Un hub dont le code a été modifié sur place est prévenu d’une correction grave, à reprendre à la main. L’accueil et la page Serveur ne conseillent plus une mise à jour à chaque changement du code. Aucune version n’est encore annoncée. Pas encore essayé sur un hub installé.
- Vie privée, comptes IA (il n’y en a aucun d’origine : seul un administrateur en crée). Un compte IA ne lit plus que la liste des données dont l’assistant a besoin : bases, alertes, calculs, corrections, statistiques des rovers. Toute autre lecture est refusée, y compris celle d’une fonction ajoutée plus tard. Les réponses sont aussi débarrassées des adresses IP, courriels, noms de compte et positions précises des bases, et ne contiennent ni carte des rovers ni alerte de sécurité ou d’appairage. Ces alertes ne sont plus jointes non plus aux questions de « Demander à l’assistant ». Un nouvel essai (`make essai-portee-ia`) appelle toutes les lectures du hub avec un compte IA. L’alerte d’alignement d’une référence sur le réseau désigne maintenant le compte par son numéro, plus par son nom. Si vous aviez créé un compte IA et n’en avez plus besoin, révoquez-le (**Système › Comptes et droits**).
- Vigie, page **Ginan** : le panneau d’information sur PRIDE PPP-AR est retiré ; aucun programme PRIDE n’est dans le hub. Un ancien lien vers ce panneau ouvre la page Ginan. L’export RINEX, lisible par PRIDE, ne change pas.

- Vigie, page **Ginan** : quand Ginan est éteint, une ligne d’état en tête et le reste replié. La page dit « Ce que Ginan publierait », et non plus qu’il publie. Allumer Ginan et lire son flux se font par des interrupteurs. Avant d’allumer, la page donne la mémoire à prévoir et dit si le programme est installé, absent ou inconnu (serveur qui n’a pas pu lire ses services). Pour l’installer, elle et les manuels donnent la marche à suivre qui agit partout : le profil `ginan` dans `COMPOSE_PROFILES`, puis `docker compose up -d ginan` ; `install.sh --ginan` seul, sans `--vps`, ne faisait rien. Au clavier, les interrupteurs gardent le focus. Elle montre aussi les orbites réellement utilisées ; la valeur d’origine et les réglages enregistrés ne changent pas.

- Vigie : aucune page n’annonce plus une fonction absente. **Moteurs** ne montre plus MRTKLIB ni RTKLIB-EX, et les fiches VBS, PPP et SSR mènent à leur page. La liste « À venir » de la page météo est retirée. **VBS** dit, avant et après « Allumer le VBS », quand le programme vbsd n’est pas installé. **Flux de corrections** dit « programme non installé » ou « flux absent » quand un service est allumé mais ne publie rien, et le schéma ne dessine que ce qui publie. L’application rover de Vigie n’annonce plus d’application Android pour l’adaptateur Prolific PL2303, qui n’est pas pris en charge ; elle cite les adaptateurs acceptés. **Ressources** dit quand Ginan n’est pas installé. VBS+ est marqué expérimental.

- Vigie, hub neuf sans aucune base : l’accueil dit « Aucune base reliée » et propose « Relier une base », au lieu de « Rien à surveiller » en vert. Les pages Bases, Signal, Modération, Agents et Sources SSR ne disent plus que tout est en ordre quand il n’y a rien à juger. Un propriétaire sans base lit « Aucune base n’est rattachée à votre compte », sur l’accueil, dans Bases et dans Signal, même quand le hub a des bases. Un nouvel essai parcourt toutes les pages du menu sur un hub vide, en français et en anglais, sur grand écran et sur téléphone.

- Documentation : le hub peut tourner sur un Raspberry Pi ; seul le serveur météo inclus (Open-Meteo) n’y est pas lancé d’office, faute d’essai. Deux pages se contredisaient.

- Bases. Création et modification plus rapides sur les grands réseaux, sans changement du format des fichiers du caster.

- Les calculs RINEX demandés par les rovers passent un par un et ne retiennent plus les connexions en attendant.

- Stations. Le Hub signale les fenêtres de mise à jour manquées, conserve les versions déployées et avertit en cas de perte du PPS ou de changement d’inclinaison sur Décipède.
- Rover. La page affiche l’arrivée réelle des corrections, change de liaison avec la base et cesse d’envoyer les positions anciennes. Le client C conserve l’historique à la reconnexion et renouvelle les alertes courantes. Sans donnée de la base pendant 30 s, la page ferme la liaison puis réessaie seule, NEAR compris (un client NTRIP direct, lui, garde sa connexion et attend). La sortie gpsd ne donne plus de position après 3 s sans nouvelle du récepteur, et la notification Android dit « Pas de position ».
- Exploitation. La purge suit une sauvegarde réussie et respecte le passage à l’heure d’été. Le frontal distingue le certificat d’essai et sert les ressources de la page rover.
- Levés. La fiche et la confirmation indiquent la durée utile, les produits, la solution, les écarts-types disponibles et les avertissements. La reprise préserve les annulations et les résultats déjà obtenus.
- DNS dynamique : la page, l’API et `docs/exploitation.md` disent maintenant clairement que rien n’est automatique. En mode actif, un serveur en panne reste dans le DNS tant qu’un administrateur ne lance pas le cycle. Le hub le signale : alerte critique et message rouge dans la page (qui disent aussi quand le hub ne sait pas s’il est encore dans le DNS), sans attendre un cycle et sans contacter le fournisseur. Les alertes décrivent l’action réelle (à blanc, encore présent, gardé, absent, groupe suspendu), en français et en anglais, et se ferment à l’extinction, au retrait du serveur ou du groupe. Un serveur en panne dès sa première mesure lève aussi une alerte. Un cycle ne retire plus un serveur en panne ou dégradé sans mesure valable, ni la dernière adresse IPv4 ou IPv6 publiée, même si elle n’est celle d’aucun serveur du groupe (sauf dans une famille où le groupe n’a aucun serveur) ; si un serveur sain de la même famille existe, même de secours, il la remplace ; après une écriture ratée ou coupée, il relit le fournisseur avant de conclure qu’il n’y a rien à changer. Essayé contre un faux fournisseur local seulement (`make essai-dns-verite`).

- Pare-feu. Quand nftables manque et ne peut pas être installé, l’outil dit en une phrase quoi installer et quelle commande relancer ; l’installateur du Hub et celui de la Station donnent la même commande.
- Pare-feu. Son essai, qui n’était plus joué, l’est de nouveau à chaque contrôle du déploiement : règles du hub et de la Station, syntaxe relue par `nft`, retour automatique, et reprise du pare-feu d’une ancienne installation.
- Essais. Le banc de comparaison du Hub contrôle les champs VBS selon le rôle, les refus PPP, les durées de surveillance et la migration du témoin historique de la pile complète.
- Bases. Nouveau rapport de qualité par base et par jour (**éteint d’origine**), page de Vigie **Bases › Rapports de qualité** : « réussi », « échoué », ou « ne peut pas juger » quand les mesures manquent. Il ne relit que ce que le hub mesure déjà : flux reçu, latence, trames rejetées, score, position annoncée, qualité des signaux, position PPP. Aucune moyenne de la journée ne juge : 5 minutes mauvaises de suite, 15 dans la journée ou une seule heure de mauvais signal suffisent pour l’échec, et la pire valeur est montrée avec son heure. Des coupures ou des trous de mesure trop nombreux ne donnent jamais « réussi ». Une panne du caster ou du contrôle qualité du hub, une quarantaine, ou le silence de toutes les bases suivies à la fois ne compte pas contre la base. Un propriétaire lit les rapports de ses bases ; export CSV. Les nombres propres au rapport sont des choix de départ, pas encore validés sur de vraies journées (`docs/hub-c/rapport-qualite-jour.md`).

- Alertes. Nouvelle page de Vigie **Alertes › Seuils et escalade** : les principaux seuils d’alerte du hub au même endroit, avec leur valeur en vigueur ; la page dit ce qu’elle ne montre pas. Les seuils de la surveillance des bases et de l’écart PPP s’y règlent ; ceux du fichier `.env` et les valeurs fixes s’y lisent. Aucun seuil n’est ajouté ni changé. L’administrateur peut aussi faire prévenir une deuxième personne, par courriel ou webhook, quand une alerte reste ouverte sans être acquittée ; une alerte qui passe d’avertissement à critique est à acquitter de nouveau et son délai repart (**éteint d’origine** ; 30 minutes et alertes critiques seulement au départ, un message toutes les 5 minutes au plus). Le webhook doit être en `https://`, sauf avec `ALERT_WEBHOOK_PRIVE=1`. Deux tables sont ajoutées à la base (migration 0189). Voir `docs/hub-c/alertes-escalade.md`.
- Vigie : les réglages météo n’ont plus qu’un seul endroit, **Réseau › Météo et ionosphère**. Le groupe « Météo GNSS » de Système › Données (export SINEX-TRO, contrôle EPN, ROTI, indice Kp) est retiré ; à sa place, une ligne « Météo et ionosphère : réglages dans Réseau » mène à la page. Aucun réglage enregistré ne change : ce qui était allumé le reste, ce qui était éteint aussi. La fiche d’une base dont l’export est éteint nomme maintenant le bon endroit. Le hub aussi, quand il refuse un fichier SINEX-TRO ou un contrôle EPN parce qu’il est éteint : son message envoyait vers un onglet qui n’existe pas dans Vigie. En haut de Système › Données, « rien n’est gardé pour l’instant » devient « aucun réglage allumé ici », car les mesures météo ne sont plus comptées sur cette page. Essai ajouté : `make vigie-donnees-meteo-check`.
- Documentation. Les pages qui citaient des fichiers absents du dépôt sont corrigées (guides, manuel en français et en anglais, architecture, API, contrat d’API, exploitation, inventaire des composants tiers), ainsi que cinq commentaires devenus faux (`deploy/install.sh`, `deploy/install.ps1`, `scripts/ci-installation.sh`, `docker-compose.yml`, `.github/workflows/c23-preuves.yml`) et des notes de travail restées dans les deux manuels. La page d’architecture dit que le caster est en C23, comme le code nouveau, et qu’un flux extérieur se relaie par une entrée `relay` : rien ne s’ouvre à la demande. Le manuel dit que le calcul autonome de la Station est raccordé (page Flux et alerte). Aucun programme ne change. Un essai (`scripts/essai-textes-accord.py`, lancé avec le contrôle des liens, y compris quand `deploy/`, `scripts/`, `.github/` ou `docker-compose.yml` changent) signale leur retour. Restent des chemins absents, non corrigés : dans des commentaires de `deploy/`, de `scripts/` et du code, dans les journaux de portage (`c_port/`, `c/rtkc-net/`, `tiers/`), dans `docs/exploitation/voie-a-54.md`, et les renvois à `AGENTS.md`. La phrase sur NEAR et le numéro de version ne sont pas touchés.

- Météo. Un serveur Open-Meteo est maintenant inclus dans le hub, pour le monde entier : l’installation et la mise à jour le mettent en place, sans adresse ni clé à donner. **La météo reste éteinte d’origine**, et un hub où elle est éteinte la garde éteinte après la mise à jour. Un administrateur l’allume d’un clic, à confirmer comme pour le VBS, dans **Réseau › Météo et ionosphère** ; la page dit maintenant « allumé » et « éteint », comme le VBS. Aucune position n’est envoyée et aucun accord n’est demandé avec ce serveur ; la page dit ce que voit l’hébergeur des données (Amazon, États-Unis) : l’adresse IP du hub et une bande de latitude. Avec toute autre adresse, l’accord de chaque propriétaire reste exigé, même sur l’ancien serveur local si son adresse avait été changée.
  - Le refuser : `HUB_METEO=off` dans `.env`, ou dès la première installation : `sudo HUB_METEO=off ./deploy/install.sh`. L’installation le met en place en dernier : l’arrêter à ce moment ne coûte que la météo. Pour tout arrêter : `docker compose --profile meteo-inclus down`. Il n’est pas lancé d’office sur un Raspberry Pi ou une autre machine ARM (pas encore essayé), sur un processeur sans AVX2 ni avec moins de 1,8 Go de mémoire ; `HUB_METEO=on` l’essaie quand même. Son programme vient de `ghcr.io` ; s’il manque, le hub démarre sans lui.
  - Après avoir éteint la météo, ce serveur garde un contact avec son hébergeur toutes les 10 secondes jusqu’à son redémarrage. Vigie donne la commande.
  - Il remplace l’option Docker `meteo` et ses trois services. Dans `.env`, `COMPOSE_PROFILES=meteo` et les lignes `OPEN_METEO_…` n’ont plus d’effet : la mise à jour le signale. L’ancien volume `open-meteo-data` n’est pas effacé tout seul : `docker volume ls | grep open-meteo-data`, puis `docker volume rm` suivi du nom affiché.
  - Modèle `ecmwf_ifs025` du centre européen ECMWF, cité avec chaque valeur comme ses conditions le demandent. Aucun modèle de Météo-France.
  - Non essayé : le conteneur lancé pour de vrai dans Docker, et un Raspberry Pi.
- Météo. Éteindre Open-Meteo ou changer son réglage n’attend plus la fin d’une demande en cours : la réponse arrivée après est jetée.
- Météo. Une réponse d’Open-Meteo qui annonce d’autres unités que hPa, °C et % est rejetée, au lieu d’être rangée comme des °C ou des hPa.

- Vigie, **Réseau › Météo et ionosphère** : un interrupteur d’ensemble dans le bandeau, pour tout allumer ou tout éteindre en deux gestes (l’interrupteur, puis « Allumer » ou « Éteindre » dans la fenêtre). Tout reste éteint d’origine et rien n’est envoyé avant la confirmation. La fenêtre dit quels services le hub contactera (Open-Meteo, la NOAA, le serveur de l’EPN), les réglages posés et ce qui reste coupé. La page allume ensuite, l’une après l’autre, chaque partie prête : sur un hub neuf, Open-Meteo, la mesure ROTI et l’export SINEX-TRO. L’indice Kp et la comparaison EPN restent coupés tant qu’aucune adresse n’est réglée, et la page le dit ; elle n’en pose aucune. Pour Open-Meteo, l’adresse d’origine est celle du serveur inclus dans le hub ; une adresse réglée à la main est gardée avec son budget, et un champ tapé mais pas enregistré doit d’abord être enregistré ou annulé. Une adresse déjà gardée qui appelle le service en ligne sans nommer de modèle (`models=`), ou qui nomme un modèle écarté, n’est pas allumée, ni ici ni par l’interrupteur d’Open-Meteo : la page le dit et mène au champ. Au clic « Allumer » ou « Éteindre », la page relit d’abord les réglages du hub : s’ils ont changé depuis l’ouverture de la fenêtre, rien n’est envoyé et la fenêtre est montrée de nouveau, à jour. Au premier refus du hub, la page s’arrête, montre l’état que le hub rend et propose « Réessayer ce qui reste ». Si le hub ne répond pas pendant un envoi, la page le dit (« pas de réponse du hub »), sans parler de refus ; c’est vrai aussi des interrupteurs de détail et de « Enregistrer », qui affichaient « [object Object] ». L’interrupteur d’ensemble ne donne jamais l’accord d’une base. Éteindre dit ce qui est effacé et ce qui est gardé ; une autre source météo réglée à la main n’est pas éteinte, et la page le dit ; éteindre puis rallumer ne remet à zéro ni le compteur du jour ni une pause demandée par le service. L’Index mène droit à cet interrupteur. Un lecteur ou un opérateur voit son état, sans pouvoir le changer. Essayé dans un navigateur contre un faux hub (dont un refus au milieu) et contre le hub, avec un faux serveur météo sur la même machine.

- Vigie : nouvelle sous-rubrique **Réseau › Météo et ionosphère**. Elle est toujours visible, même quand tout est éteint (c’est l’état d’origine) : son bandeau dit alors « Météo et ionosphère : coupé », ce qui peut être allumé aujourd’hui (l’indice Kp, affiché dans la page ; l’export SINEX-TRO, à prendre dans la fiche de chaque base ; la comparaison avec l’EPN, à lire dans la fiche de chaque base ; les mesures ROTI ; la météo du modèle, dans la fiche de chaque base dont le propriétaire est d’accord ; un essai d’Open-Meteo sur un lieu public) et ce qui viendra plus tard (les avis pour les antennes). Chaque partie a son interrupteur, qui passe au vert une fois allumé et s’applique dès le clic : Open-Meteo, agitation de l’ionosphère (ROTI), indice Kp, export SINEX-TRO, comparaison avec l’EPN. Le bandeau compte les parties allumées (« 2 parties sur 4 »). Une partie qui a besoin d’une adresse dit « pas prêt » tant qu’elle n’en a pas : rien n’est envoyé, et la page mène au champ à remplir. Pour Open-Meteo, la page montre le budget d’appels, le compteur du jour, l’état du service en une phrase (par exemple « Reprise dans 7 h 13 » quand le service demande d’attendre) et un essai sur cinq lieux publics, sans champ libre ; la mention « Weather data by Open-Meteo.com » et la licence CC BY 4.0 s’affichent avec chaque valeur montrée. Ouvrir la page n’écrit aucun réglage. Tant que l’indice Kp est éteint, l’ouvrir ne fait contacter aucun service ; une fois le Kp allumé, la page lit l’indice à chaque passage (toutes les minutes, pour un lecteur aussi) et le hub télécharge alors son fichier, au plus une fois tous les quarts d’heure. Rallumer la mesure de l’ionosphère alors qu’un indice Kp est resté réglé ne le relance pas en silence : la page demande « Avec l’indice Kp » ou « Sans l’indice Kp », et n’envoie rien avant ce choix. Sur un téléphone, les cinq interrupteurs se voient sans rien ouvrir et chacun a une zone de toucher de 44 px. Seul un administrateur peut changer ces réglages ; un opérateur ou un lecteur voit l’état. Pas encore dans cette page : le choix d’un serveur local. Essayé dans un navigateur contre un faux hub et contre le hub avec un faux serveur météo sur la même machine ; jamais contre le vrai service Open-Meteo ni sur un hub en service.

- Vigie, **Réseau › Météo et ionosphère** : nouveau panneau **Bases couvertes**, montré quand Open-Meteo est allumé (éteint d’origine). Le bandeau dit « 12 bases couvertes sur 40 » ; le panneau donne la liste, la dernière valeur gardée de chaque base et ce qui manque aux autres (accord, propriétaire, position), les bases distantes à part, et le nombre d’appels qu’il faudrait par jour comparé au quota. Lire cette page ne fait partir aucun appel vers Open-Meteo. Une base sans accord n’y a jamais de valeur, même si une voisine de la même case en a. Un administrateur peut y prévenir les propriétaires sans accord : un seul courriel par propriétaire, au plus un tous les 7 jours, noté au journal sans adresse ; ce n’est pas un accord, le propriétaire choisit toujours lui-même sur sa page Bases. Ce rappel suit le réglage « Prévenir le propriétaire », éteint d’origine ; le texte de ce réglage, dans Système › Données, le dit. Si le hub s’arrête pendant l’envoi, le courriel en cours se termine et aucun autre ne part : ceux qui n’ont rien reçu restent à prévenir. Si Open-Meteo est en panne, en pause ou arrêté, la liste le dit au lieu de promettre une valeur. Routes propres au hub C : `GET /api/v1/meteo/bases` et `POST /api/v1/meteo/accord/rappel`. Essayé sans réseau, contre un faux serveur météo et un faux serveur de courriel de la machine (`essai-meteo-sources`, `vigie-meteo-bases-check`) ; aucun vrai courriel envoyé.

- Vigie, fiche d’une base, onglet « Qualité » : nouvelle carte **Météo de cette base**. Quand Open-Meteo est allumé (éteint d’origine) et que le propriétaire a donné son accord, l’équipe du hub y lit la dernière analyse du modèle et son âge, la pression, la température, l’humidité, et les courbes de pression et de température sur sept jours. Avant, il fallait passer par une commande. Si la correction d’altitude est réglée, la pression est aussi montrée à l’altitude de l’antenne, avec la mention que le hub l’a modifiée ; sinon la carte dit pourquoi elle ne l’est pas. Sans accord, sans position ou sans valeur, une phrase le dit et aucun chiffre n’est montré ; si la source est en panne, en pause ou arrêtée, la carte le dit au lieu de promettre une valeur. L’âge avance tout seul sur une fiche laissée ouverte, et une valeur trop ancienne est dite telle dans les secondes qui suivent. Une lecture en échec est dite, sans effacer les courbes déjà montrées, et refaite au bout de 5 minutes. L’heure de l’analyse est en UTC, comme sur la page Météo. Les valeurs sont réservées à l’équipe : le propriétaire voit son accord, pas les valeurs, et sa fiche le lui dit. Ouvrir la fiche peut faire partir un appel vers Open-Meteo, compté dans les appels du jour ; une fiche laissée ouverte n’en demande un autre que si la dernière analyse est devenue trop ancienne, une fois par heure au plus. La source et la licence CC BY 4.0 sont citées avec leurs liens. Aucune route, aucun réglage nouveau. Essayé avec un faux serveur de la machine, jamais avec le vrai service.

- Vigie, **Réseau › Météo et ionosphère** : l’ionosphère se voit enfin. Avant, allumer la mesure ROTI ne montrait aucune valeur. Le panneau « Ionosphère » affiche maintenant l’agitation mesurée par vos bases (ROTI) : la médiane du réseau, et la base la plus agitée avec un lien vers sa fiche. Seules comptent les bases mesurées depuis moins d’une heure, ni archivées ni en quarantaine ; si les mesures se sont arrêtées, la page le dit, avec l’heure de la dernière. Pour l’indice Kp, il affiche la valeur, « pas d’orage magnétique » ou le niveau G de l’échelle publiée par la NOAA, et la courbe des 72 dernières heures. Si l’indice n’a pas été reçu, la page le dit, avec l’âge de la dernière tentative ; si le fichier n’est plus lu, elle dit que la valeur montrée est une valeur gardée. Une valeur de plus de 9 heures est dite ancienne, et la page ne conclut plus ni au calme ni à l’orage ; cette limite est provisoire. La fiche d’une base, onglet « Qualité », montre la courbe ROTI de 24 heures quand la mesure est allumée. Les valeurs ROTI sont brutes, sans seuil ni verdict. Rien n’est allumé d’origine ; tant que la mesure est éteinte, seule la liste de ce qui peut être allumé change à l’écran. L’indice Kp n’a toujours aucune adresse d’origine : il reste « pas prêt » tant qu’un administrateur n’en donne pas une. Nouvelle route de lecture, propre au hub C et réservée à l’équipe : `GET /api/v1/meteo/iono/bases` ; elle n’appelle aucun service et n’écrit rien. La route `GET /api/v1/bases/{mp}/iono` accepte `detail=false`, pour ne pas envoyer le détail par satellite. Essayé avec des flux simulés et un faux serveur de la machine, pas encore avec de vraies bases ni avec le vrai fichier de la NOAA.

- Météo des bases : le propriétaire donne maintenant son accord à l’écran ; avant, il fallait passer par une commande. Quand un administrateur a allumé Open-Meteo (éteint d’origine), la page **Bases** de chaque propriétaire affiche « La météo est proposée pour vos N bases. » avec un bouton « Voir et décider ». Le dialogue montre le point qui serait envoyé pour chaque base (le centre de sa case, jamais sa position), puis un seul bouton donne l’accord pour toutes ; « Annuler » n’envoie rien. Dans la fiche d’une base, onglet « Accès et droits », la rangée **Météo de cette base** permet au propriétaire de donner ou de retirer son accord. Un administrateur voit l’état et peut retirer un accord, jamais en donner un à la place du propriétaire. Le dialogue nomme toujours la base ou les bases concernées. Une base sans position enregistrée n’est pas proposée, et le bandeau le dit. La page Bases n’attend pas la lecture des accords pour s’afficher. Deux routes de lecture, propres au hub C : `GET /api/v1/bases/{mp}/meteo/accord` et `GET /api/v1/meteo/accord/mes-bases` ; elles n’appellent aucun service et n’écrivent rien. La règle de l’accord ne change pas. Essayé sans réseau, contre un faux serveur de la machine.
- Vie privée, météo des bases. Quand une base change de propriétaire, n’en a plus, ou que le compte de son propriétaire est supprimé, l’accord météo donné par l’ancien propriétaire est maintenant effacé ; avant, il restait en vigueur sans que le nouveau l’ait donné. Les valeurs gardées pour la case de la base sont effacées aussi, sauf si une autre base avec accord est dans la même case. L’effacement est noté dans le journal des actions. Si le hub était en train d’interroger le service météo au moment où un accord est effacé ou retiré, la réponse n’est plus gardée ni montrée. Le texte montré avant l’accord dit maintenant cette exception.

- Vigie, fiche d’une base, onglet « Accès et droits », carte « Autres données » : nouveau bloc **Comparaison avec une station EPN**. Il rend lisible un contrôle que le hub savait déjà faire mais qu’aucune page ne montrait : le retard troposphérique calculé pour la base, comparé à celui que publie une station voisine du réseau européen EPN. La comparaison reste éteinte d’origine : le bloc dit alors où un administrateur l’allume (Réseau › Météo et ionosphère, partie Troposphère), avec un lien, et ne propose aucun bouton. Une fois allumée, le bloc montre la station de référence de la base et le dernier résultat : jour comparé, date du téléchargement, distance et écart d’altitude entre la base et la station, nombre d’époques comparées, écart brut et écart ramené à la même altitude (moyenne, écart-type, minimum, maximum, en millimètres). Le hub ne donne aucun verdict : aucun seuil n’est fixé, et la page le dit. Un administrateur choisit la station (code de 4 ou 9 caractères) et lance « Contrôler » pour un jour ; un clic fait un seul téléchargement, même répété pendant l’attente ou après avoir lancé un levé dans la même carte. Pendant un contrôle, la station ne peut pas être changée. Un opérateur voit la station et le résultat sans pouvoir les changer ; le propriétaire d’une base ne voit pas ce bloc. Aucune route, aucun réglage ni aucune migration de plus, mais le hub se protège mieux pendant un contrôle : il refuse un second contrôle de la même base tant que le premier n’est pas fini (même après une page rechargée, ou lancé par un autre administrateur), et il ne garde pas un résultat si la station a changé ou si la comparaison a été éteinte pendant le téléchargement. Son refus « contrôle EPN éteint » mène maintenant à la bonne page (Réseau › Météo et ionosphère). Essayé dans un navigateur avec des réponses fabriquées pour les trois routes de la comparaison ; pas encore joué contre un hub en marche, et jamais avec un vrai fichier de l’EPN.

- Mise à jour du hub depuis Vigie. Le compte rendu dit maintenant le vrai résultat. Avant, une mise à jour du hub ou du système qui échouait pouvait être affichée « réussie ». Le nettoyage est aussi dit en échec dès qu’une de ses étapes échoue.

- Mise à jour du hub depuis Vigie. Le bouton marche quand le dépôt a été cloné par un compte ordinaire, comme le README le demande : `git` tourne sous l’identité du propriétaire du dossier, sans exception aux protections de `git`. **À faire une fois** sur une installation de ce type : `sudo ./deploy/update.sh` à la main, car l’ancien bouton ne peut pas se corriger lui-même.

- Pages « Mises à jour » et « Serveur » de Vigie. Quand la version installée ne peut pas être lue, que le dépôt distant ne répond pas ou que la branche suivie n’y existe plus, la page écrit « non vérifiable » au lieu de « à jour ». De même pour les paquets du système quand leurs dépôts ne répondent pas (« liste inconnue » sur la page « Serveur »).

- Mise à jour du hub. Une correction du script de la sauvegarde quotidienne, de celui du certificat public ou de celui de Ginan entre en service tout de suite : `deploy/update.sh` recrée le conteneur concerné quand son script est plus récent que lui. Avant, l’ancien script continuait jusqu’au redémarrage suivant. Essayé dans un dossier jetable, avec des doublures de Docker (`make maj-verite-check`) ; pas encore sur un hub installé.

- Sauvegarde chiffrée. Une copie n’est plus annoncée « hors machine » quand elle est restée sur le serveur. Avec `BACKUP_DIR_OFFSITE=1`, le script vérifie que `BACKUP_DIR` n’est ni sur le disque du système ni sur celui du hub ; sans ce réglage, qu’un support est bien monté quand le dossier est sous `/media`, `/run/media` ou `/mnt`. Partage réseau non monté, clé USB débranchée, support en lecture seule ou plein : la sauvegarde est dite en échec avec la raison dans la page « Serveur », et l’alerte « sauvegardes seulement sur ce serveur » se lève dès que la dernière copie hors machine dépasse le seuil réglé. L’archive est tout de même gardée dans `backups/chiffrees` et envoyée au dépôt distant s’il est réglé. **À vérifier** si `BACKUP_DIR` est un dossier ordinaire du serveur sous l’un de ces chemins, hors du dossier du hub : la sauvegarde sera dite en échec tant qu’il n’est pas déplacé. Essayé avec des doublures des outils de montage (`make sauvegarde-copie-check`) ; pas encore avec un vrai partage réseau.

- Sauvegarde chiffrée. Contenu de l’archive : après une restauration, elle emporte la base en service et non celle qui vient d’être écartée, même si une copie ordinaire est tombée pendant la restauration ; elle contient aussi `.env.ssr` (identifiants des fournisseurs SSR) ; une calibration d’antenne n’est plus laissée de côté à cause de sa taille ; un autre fichier écarté parce que trop gros est nommé dans le journal du service. Documentation : `.env.ssr` est dans les fichiers à remettre sur une machine neuve, et l’exemple de `backup.conf` peut être recopié tel quel (ses commentaires en bout de ligne faisaient échouer la sauvegarde).

- Calculs PPK des rovers (archive des bases allumée ; elle est éteinte d’origine). Un calcul qui attend son tour n’occupe plus de connexion à la base : une longue file ne peut plus rendre l’administration et les API indisponibles. Il est annoncé `queued` au lieu de `running`. Essai : `make essai-ppk-file`.

- Calculs PPK des rovers. Un calcul interrompu par un arrêt brutal du hub passe en échec au démarrage suivant, avec la raison ; un calcul resté ouvert pour une autre cause est clos par le passage de chaque heure, au-delà de 24 h, et ses fichiers partent aussitôt. Avant, il restait « en cours » sans fin et le journal du rover n’était jamais effacé.

- Données personnelles. Supprimer un compte efface aussi les fichiers des travaux RINEX et PPK de ses appareils (journal du rover, positions calculées). Un travail RINEX en cours à ce moment-là efface ses fichiers en finissant. Le passage de chaque heure efface les dossiers de travaux qui n’ont plus de travail en base, y compris ceux laissés par une version précédente.

- Sécurité du hub, mot de passe oublié. Sans `HUB_PUBLIC_URL`, l’adresse du lien envoyé par courriel est reconstruite à partir du nom et du port de la demande, une fois vérifiés ; l’en-tête de la demande n’est plus recopié. Une adresse mal formée ne donne aucun courriel (la page répond comme d’habitude, le journal du hub dit de régler `HUB_PUBLIC_URL`). Régler `HUB_PUBLIC_URL` reste facultatif, et conseillé quand le courriel est réglé : sans lui, le lien reprend toujours l’adresse annoncée par la demande lorsqu’elle est du réseau local ou déclarée, sans pouvoir vérifier que c’est bien celle du hub. Essayé de bout en bout avec un faux serveur de courriel (`essai-lien-mot-de-passe`).

- Sécurité du hub, mot de passe oublié. Changer le mot de passe ou l’adresse de courriel d’un compte, par son titulaire ou par un administrateur, annule les liens « mot de passe oublié » déjà envoyés pour ce compte ; désactiver le compte aussi, même s’il est réactivé ensuite. Une demande de lien faite au même instant qu’un changement d’adresse ou une désactivation ne laisse pas de lien utilisable. Avant, un lien restait bon jusqu’à la fin de ses 30 minutes. Même essai.

- Sécurité du hub, passerelle WebSocket des rovers. Tout ce qui attend l’envoi à un rover est limité à 256 Kio par session, réponses aux messages PING comprises : un client qui ne lit pas ne fait plus grossir la mémoire du hub, il est coupé. Un rover vers lequel plus rien ne part pendant 30 secondes rend sa place ; avant, il pouvait la garder sans limite. Un rover à qui rien n’est envoyé, ou qui lit moins vite que le caster n’envoie (essayé à 200 ko/s), garde sa liaison. Deux limites : un rover qui lit très lentement (essayé à 5 ko/s) un flux plus rapide que lui peut être coupé et doit alors se reconnecter ; et les 30 secondes ne partent qu’une fois pleins les tampons réseau de la machine, donc un client qui ne lit pas un flux à très faible débit garde sa place bien plus longtemps, sans que la mémoire du hub dépasse la limite. Essayé en clair et en TLS sur une seule machine (`essai-rover-ws-limites`).

- Hub, base de données lente ou muette. La passerelle des rovers et l’écoute des événements en direct n’attendent plus PostgreSQL dans le fil qui sert tout le réseau : les corrections continuent d’arriver aux rovers pendant la panne (les pages qui lisent la base attendent toujours son retour). Chaque connexion et chaque lecture de ces deux services est abandonnée après 5 secondes, puis réessayée ; au retour de la base, un appareil connecté reçoit les événements arrivés entre-temps. La passerelle emploie pour cela une connexion à PostgreSQL de plus, ouverte seulement quand un appareil enregistré est connecté. Essayé en suspendant une base jetable (`essai-rover-ws-limites`).

- Alertes. Un canal en panne (webhook, Telegram ou courriel) ne retient plus les autres : l’alerte suivante part aussitôt sur les canaux qui marchent, pour l’administrateur comme pour les propriétaires. Avant, un webhook en erreur bloquait toutes les alertes suivantes, même critiques, y compris sur Telegram. Un message déjà reçu par un canal n’y repart pas, même si le hub redémarre pendant la panne (seule exception : un arrêt brutal juste entre l’envoi et son inscription en base). Quand le canal revient, il reçoit d’abord les alertes de moins de deux minutes, puis celles qu’il a manquées, trois à chaque tour d’envoi (un tour toutes les dix secondes au plus, même après une longue panne), les alertes encore ouvertes et critiques en tête. Une alerte qu’un canal refuse ne bloque plus les autres, et une alerte relevée à « critique » pendant la panne repart sur tous les canaux. Essayé contre un faux webhook et un faux Telegram de la machine (`essai-alertes-canaux`). Une alerte qui passe de critique à avertissement pendant la panne d'un canal n'est pas envoyée une deuxième fois sur l'autre ; si elle redevient critique, elle repart. Une base qui change de propriétaire pendant une panne prévient aussi le nouveau ; les repères d'envoi d'un compte effacé sont retirés.

- Connexions à PostgreSQL. Le compte écrit dans `docker-compose.yml` oubliait `mh-poller` et les connexions à part : au plus fort, le hub pouvait en demander 47 pour 45 permises, dont 3 réservées. Le plafond passe à 60 et le groupe du back-office de 10 à 12 ; le contrôle `make budget-base-check` refait le compte d'après le code. À la mise à jour, le conteneur de la base est recréé pour prendre ce plafond.

- Arrêt du hub. Quand PostgreSQL ne répond plus (disque bloqué, serveur figé), le hub et ses tâches de fond s'arrêtent quand même, en 50 secondes au plus, et le disent dans leur journal ; avant, l'arrêt restait bloqué jusqu'à ce que Docker tue le conteneur. La surveillance du DNS dynamique abandonne une lecture après 5 secondes et n'occupe plus de place dans le groupe de connexions. Docker laisse maintenant 60 secondes au hub pour s'arrêter (`stop_grace_period`) ; un arrêt ordinaire reste de quelques secondes. Essayé sur la machine avec une base suspendue (`essai-arret-base-muette`).

- Journal des erreurs. Après un redémarrage de PostgreSQL, le hub rouvre la connexion de son journal des erreurs : les messages émis pendant la coupure (1 000 au plus par programme) y sont écrits au retour de la base, puis les suivants normalement. Avant, plus rien n’y était écrit jusqu’au redémarrage du hub, et l’écran des erreurs paraissait sain. Si l’adresse de la base accepte la connexion sans répondre, l’essai est abandonné après cinq secondes et l’arrêt du hub n’est pas retenu plus longtemps par ce journal. Essayé en arrêtant et en relançant une base jetable (`essai-journal-reprise`).

- Point de la position de référence. Une référence enregistrée au repère au sol n'est plus diffusée comme si c'était l'antenne : le relais la ramène à l'ARP avec la hauteur d'antenne de la base, et écrit cette hauteur dans les messages 1006. Sans hauteur sûre, il ne diffuse pas cette position, l'indique dans son statut et lève une alerte. RINEX et PPK suivent la même règle et annoncent le vrai point (ARP, centre de phase L1). L'adoption de la moyenne PPP et la correction automatique sont refusées quand la moyenne et la référence ne sont pas au même point (repère au sol d'un côté, antenne de l'autre). **À vérifier après la mise à jour** : une base dont la référence est au repère au sol voit sa 1005 monter de la hauteur d'antenne, ou son relais s'arrêter si cette hauteur manque. La même règle vaut partout où la référence change : une 1005 déclarée par la Station efface le point « repère au sol », l'alignement sur le réseau écarte ces bases et les nomme, passer du repère au sol à l'antenne demande aussi les coordonnées, et l'écart suggéré à la Station tient compte du point. Une hauteur différente de celle que la Station déclare (plus de 1 cm) compte comme incertaine. Changer le point ou la hauteur d'une référence au repère au sol ouvre une nouvelle génération de référence. L'alerte d'un relais supprimé ou désactivé se ferme. Vigie dit aussi le point quand il est déduit de l'antenne. La migration 0191 efface le point « repère au sol » des références prises dans une 1005. Écart voulu avec l'ancien hub Rust : `docs/hub-c/point-reference.md`. Essayé sur la machine (`check-point-reference`, `essai-point-reference`), pas sur un vrai récepteur.

- Adoption d'une position PPP. Une moyenne calculée avec un autre repère, un autre point, une autre hauteur ou une autre antenne que ceux de la base n'est plus adoptée : réponse 409 avec la raison, même quand le service PPP est arrêté. Avant, changer la hauteur puis adopter aussitôt décalait la base de toute la différence. La correction automatique suit la même règle, et l'adoption d'un levé est refusée si l'antenne a changé, ou la hauteur pour le point « repère au sol », même quand ce changement est en cours d'enregistrement. Le service PPP note ces réglages avec chaque moyenne (migration 0191) : après la mise à jour, attendre une nouvelle moyenne avant d'adopter. `docs/hub-c/point-reference.md`. Essayé sur la machine (`essai-point-reference`, `essai-ppp-relance`), pas sur un vrai récepteur.

- Contrôle des bases (PPP et RTK). Changer le repère, l’antenne, le point de référence ou la hauteur d’une base relance son suivi dans les 15 secondes environ ; la position, l’écart et la moyenne calculés avec l’ancien réglage sont effacés, et l’alerte d’écart PPP (`ppp:offset`) est fermée. Au démarrage du service, les moyennes gardées en base sont oubliées, car le réglage a pu changer pendant l’arrêt. Avant, l’ancien réglage servait jusqu’au redémarrage du service, avec de fausses alertes de déplacement. Une alerte signale aussi une base suivie en PPP qui n’a plus de solution neuve depuis 30 minutes (`PPP_SILENT_AFTER_S`, en secondes) ; le délai repart au redémarrage du service, et l’alerte se ferme quand la base quitte le suivi. Une époque en avance de plus de 5 secondes sur l’heure du serveur est refusée au lieu d’arrêter le contrôle RTK. **Conséquence à connaître** : si l’horloge du serveur retarde de plus de 5 secondes, toutes les liaisons RTK de contrôle s’arrêtent, alors qu’elles fonctionnaient avant ; l’état de chaque liaison en donne la raison, sans alerte dédiée. Garder l’heure du serveur synchronisée. Le hub C s’écarte ici volontairement du hub Rust.

- Sources météo. L’appel d’essai de l’administrateur respecte l’accord par base : il est refusé (code 409, rien n’est envoyé, rien n’est compté) sur une case où se trouve une base du hub alors qu’aucune base de cette case n’a donné son accord. Avant, l’essai acceptait n’importe quelle position. Une case sans base, ou avec au moins une base d’accord, passe. Essayé sans réseau, contre un faux serveur de la machine (`essai-meteo-sources`).

- Sources météo. Éteindre puis rallumer la source, changer de module, de grille ou d’un réglage, ou lancer « Reprendre », ne remet plus à zéro le compteur d’appels du jour, le nombre de refus du jour, ni la pause demandée par une réponse 429 du service. Avant, ces gestes effaçaient tout et le hub pouvait rappeler aussitôt un service qui venait de demander d’attendre. Les valeurs gardées sont toujours effacées à l’extinction. La pause est rattachée au serveur qui l’a demandée (nom et port de l’adresse) : un autre serveur n’est pas retenu, et revenir au premier retrouve la pause. Le même serveur écrit autrement (port d’origine écrit ou non, point final du nom, majuscules) est reconnu ; deux noms différents d’une même machine (nom et adresse IP, alias) ne le sont pas. Si un second serveur demande une pause pendant la première, la plus longue des deux est gardée, pour toute adresse. Un 429 sans `Retry-After` suit l’heure de remise à zéro annoncée jusqu’à 24 heures (1 heure avant) ; au-delà, elle compte pour 24 heures. Une pause finit toujours d’elle-même en 24 heures au plus : une échéance fausse (heure de la machine en avance, état abîmé) est ramenée à 24 heures, et une pause finie est retirée de l’état gardé. L’état affiché gagne la valeur `limite` et le champ `limit_until`. « Reprendre » lève une suspension (401, 403), jamais une pause 429. Un état gardé par la version d’avant se relit sans erreur. Dans l’autre sens, l’ancienne version ne sait pas lire un état qui porte une pause en cours : elle n’appelle plus (état `illisible`) jusqu’à « Reprendre », qui remet alors son compteur à zéro. Un état illisible n’est plus effacé par l’extinction : il reste illisible, sans aucun appel, jusqu’à « Reprendre » (champ `resume_module`) ou un changement d’un réglage du module, qui gardent désormais le compteur du jour et la pause quand ils sont encore lisibles. La page d’administration ne traduit pas encore l’état `limite`. Essayé sans réseau, contre de faux serveurs de la machine (`meteo-sources-check`, `essai-meteo-sources`).

- Sources météo. Un en-tête `Retry-After` de plus de 24 heures compte désormais pour 24 heures. Avant, il était lu comme absent : le hub revenait vers le service au bout de 60 secondes alors que celui-ci demandait d’attendre longtemps. Une valeur mal formée reste ignorée. Essayé sans réseau, contre un faux serveur de la machine (`meteo-http-check`).

- Qualité des flux. La cadence et la gigue d'un flux se mesurent avec une horloge qui ne recule jamais : une remise à l'heure du serveur ne fausse plus ces mesures. En direct, le hub C s'écarte ici volontairement de l'ancien hub Rust.

- Simulateur GNSS. Après un retard (machine chargée ou programme suspendu), le simulateur réseau envoie chaque seconde manquée au lieu de sauter à l'heure du réveil.

- Image du hub. Le serveur MCP est installé une seule fois, sous le nom `rtkc-mcp` ; la recette ne crée plus de lien du programme vers lui-même.

- Essais. L'essai du chargement de la fiche d'une base (`make vigie-base-chargement-check`) ne juge plus un temps écoulé : les lectures sont retenues puis rendues sur commande, et l'essai vérifie leur ordre, la page étant au repos (en-tête et onglets après une seule vague, fiche complète en deux vagues, six premières lectures suffisantes en HTTP/1.1, aucune lecture en double, aucun affichage ni lecture remis à plus tard par un minuteur). Son résultat ne dépend plus de la charge de la machine ; une fiche qui lirait en série ou en trois vagues échoue toujours. Le calcul des scripts à l'ouverture reste limité, en temps processeur de la page (200 ms, pour 11 à 37 ms mesurés) et non plus en temps écoulé.
- Essais. L'essai des pages « Calculs GNSS » de Vigie ne dépend plus de l'heure à laquelle il tourne : il échouait entre minuit et 0 h 47 (heure de Paris), quand la page écrit avec raison « depuis hier 23:29 ». Il relit maintenant l'instant en base et exige l'heure exacte affichée, avec « hier » quand c'est la veille, en français et en anglais (compte réservé d'une source SSR, divergence Ginan).

- Essais. La durée des traitements Ginan est mesurée avec une horloge qui ne recule pas, l'essai des clients lents est rétabli, et l'essai des interrupteurs de Vigie vérifie le message de refus affiché après un clic.

- Publication signée. Une version du hub est l'archive des sources de son étiquette (`rtkc-hub-<version>.tar.gz`), son empreinte (`SHA256SUMS`) et la signature Ed25519 de cette empreinte (`SHA256SUMS.sig`), par la même clé de publication que la Station : `ed25519:TLGx94ZQeCJB8BQjmCJmFZVITLA/xBTSfpEp6g6Sc8U=` (fichier `deploy/cle-publication.pub`). Le nouveau script `deploy/verifier-version.sh` vérifie une archive téléchargée avant l'installation, sans rien modifier. Le flux `.github/workflows/publication.yml` part d'une étiquette `vX.Y.Z` ou `vX.Y.Z-rc.N`, signe dans un environnement GitHub protégé et prépare une version **en brouillon** : rien n'est publié sans une personne. Marche à suivre : `docs/publication.md` ; notes de la première version candidate, `1.0.0-rc.1` : `docs/notes-de-version/1.0.0-rc.1.md`. Le secret de la clé privée est déposé dans l'environnement protégé. Le flux a tourné dans GitHub en essai à blanc le 23 décembre 2026, sur `main` (contrôle de la version et archive des sources ; rien de signé, rien de créé). La signature avec la vraie clé et la création du brouillon se jouent pour la première fois avec l'étiquette `v1.0.0-rc.1`. L'installation depuis une archive n'a pas été essayée. La mise à jour (`deploy/update.sh`) ne connaît pas encore les versions publiées et ne vérifie aucune signature.

- VBS. La recette qui construit l’image du moteur `vbsd` est fournie : `deploy/docker/vbsd.Dockerfile`, que `docker-compose.yml` désignait sans l’avoir. Elle télécharge `vbsd` et MRTKLIB à des commits épinglés, sans correctif, et y pose le lanceur du dépôt (`deploy/vbsd/entrypoint.sh`), qui suit la consigne du hub, contrôle les fichiers de référence avant de démarrer ou de recharger le moteur, et ne laisse aucune ligne du moteur sur la sortie du conteneur. Commande : `docker compose --profile vbs build vbsd` (guide `docs/guides/installer-vbs.md`). Le lanceur est essayé avec un faux moteur ; l’image n’a pas été construite et rien n’a été joué avec le vrai moteur. Le réglage des tuiles par zone reste sans effet avec ce moteur, qui ne connaît pas l’option `--zones`. L’image garde aussi le fichier de licence de tomlc99, composant rangé dans MRTKLIB. Licences relevées sur les fichiers `LICENSE` aux commits épinglés : BSD-3-Clause pour `vbsd`, MIT pour tomlc99 (`THIRD_PARTY.md`). La construction nocturne des images (`images.yml`) construit désormais aussi celle de `vbsd` ; ce flux n’a pas encore tourné avec elle. Le lanceur n’écrit plus l’état `applied` des zones quand leur copie en service n’a pas pu être posée.

- Documentation. Deux guides pas à pas pour l’installateur, à suivre une fois le hub installé : `docs/guides/installer-vbs.md` (VBS ; le moteur se construit avec la recette fournie) et `docs/guides/installer-open-meteo.md` (météo du hub). Liens depuis le README et `docs/exploitation.md`.

- Documentation. Pages corrigées parce qu’elles contredisaient `docker-compose.yml` ou le code : `.env.example` (le service `vbsd` n’est lancé qu’avec le profil `vbs`), `docs/deploiement-vps.md` (même point), guides météo (le hub installé est le hub C ; une erreur 400 n’ajoute pas d’attente).

- Réseau. Prévisualisation des catalogues, collecte HTTPS sur demande et partage local d’un flux de base fixe.
- Réseau. Outil `mh-sites` : reprise locale du catalogue des bases fixes d’un autre site (photo, delta, péremption, retrait local), sans liaison réelle entre sites.
- Sécurité du hub, compte. Changer l'adresse de courriel de son compte (« Mon compte », « Mes notifications », et les fenêtres de notifications des pages Alertes et Comptes) demande maintenant le mot de passe actuel : c'est à cette adresse qu'arrive le lien de « mot de passe oublié ». Le changement est noté au journal. Un administrateur peut toujours changer l'adresse d'un autre compte.
- Sécurité du hub, déconnexion. « Se déconnecter » ferme la session et rend aussi inutilisable le jeton reçu à la connexion ; avant, ce jeton restait bon jusqu'à 12 heures. Fermer un appareil depuis « Mon compte » fait de même. Les autres appareils restent connectés.
- Sécurité du hub, double vérification. Vérifié et verrouillé par un essai : la remplacer demande le mot de passe, la retirer demande le mot de passe et un code. Rien à changer dans le programme.
- Hub, fichiers d'état. Les fichiers du VBS et des pairs du tunnel WireGuard sont écrits d'un seul coup (fichier temporaire au nom tiré au hasard, puis renommage) : une coupure ou un disque plein ne laisse plus un fichier à moitié écrit. La configuration du caster était déjà écrite ainsi ; elle n'est pas modifiée.

- Surveillance des bases. Nouveau réglage, éteint par défaut : « ne peut pas juger ». Aujourd’hui, une base sans anomalie est dite « conforme » dès qu’il y a des données, même sans aucune position calculée ou avec une ou deux solutions seulement. Réglage allumé (Vigie, « Bases › Modération », bloc « Surveillance automatique »), le hub écrit « ne peut pas juger », avec la raison, quand les positions ne suffisent pas pour conclure. Aucune alerte nouvelle et aucun changement d’état pour ces bases ; une alerte « antenne déplacée » déjà ouverte reste ouverte tant que le hub ne peut pas juger. Aucun seuil nouveau : ce sont ceux de la règle « antenne déplacée » (3 solutions, 80 % des solutions). Détail : `docs/hub-c/surveillance-incertaine.md`.

- Hub. Le dernier relevé du serveur se lit par un index : l'accueil, la page Serveur et la page Ressources ne relisent plus tous les relevés gardés à chaque affichage.

- Journal. Export local facultatif par lots avec accusés de réception et file bornée.

- Vigie. La fiche d’une base s’affiche tout de suite : le titre et les onglets paraissent dès que la base est lue, puis chaque bloc se remplit à l’arrivée de ses données. Un bloc qui attend écrit « Chargement… », jamais un zéro ni une alerte. Un onglet ne lit que ce qu’il montre. La page Ressources fait de même, et ne lit plus l’inventaire de la machine quand le relevé suffit.

- Vigie. Sur l’accueil, une base sans position n’empêche plus la carte de s’ouvrir sur les bases : une base s’atteint en deux clics au plus. Un groupe d’une seule base ouvre sa fiche, une pastille de quelques bases proches donne leurs noms. Le repère d’un groupe est posé au centre de ses bases (en vue Monde, il était au centre du continent). Chaque nom de base des panneaux « Bases muettes », « Alertes » et de la recherche est un lien vers sa fiche.

- Vigie. Les onglets de la fiche d’une base (Qualité, Réglages et accès, Historique, Mises à jour, Récepteurs) sont bien visibles : l’onglet affiché est plein, les autres cerclés. Le texte courant est en Verdana ; les titres et les chiffres gardent leur police. Le bouton « Fonctions » de la barre principale s’appelle « Index ».

- Vigie, caster. L’inspecteur précise la durée réelle, la dernière réception des références et les niveaux MSM observés.

- Vigie. L’arrêt d’une transformation demande confirmation. Les boutons de déconnexion et d’enregistrement indiquent quand ils sont disponibles. La lecture de la sourcetable se distingue de l’accès au formulaire. Le graphique du trafic conserve les heures partielles et distingue les mesures absentes des zéros.

- Caster. Le Hub vérifie les quatre fichiers avant rechargement et signale une publication interrompue.
- Caster. Après un arrêt brutal, le Hub retire lui-même les fichiers de travail restés dans le dossier du caster (anciens mots de passe hachés), sans gêner la publication suivante.
- Caster. Le contrôle de migration (`--check-migration`) a un essai pour un fichier de configuration absent : code 1 et un seul message, sans numéro de ligne ni chemin.

- Sécurité du hub (relecture du code). Le webhook personnel d'un compte ne peut plus viser la machine ni le réseau interne ; pour un service du réseau local, poser `ALERT_WEBHOOK_PRIVE=1`. Les envois d'alertes ont une durée totale bornée. Un compte IA ne lit plus les comptes, connexions et journaux des rovers. Remplir la table des verrouillages ne lève plus un verrouillage en cours. Une tête de requête envoyée par petits bouts ne ralentit plus le serveur. Les fichiers de travail des rovers ne sont lisibles que par le hub, et un journal PPK refusé est effacé. La clé de signature des mises à jour et les fichiers déposés sont écrits sur le disque avant d'être annoncés. Une heure d'archive de plus de 16 Mio est de nouveau compressée et exportable. Les téléchargements de produits GNSS sont plafonnés.
- Installation et mise à jour. `.env` est toujours fermé aux autres comptes de la machine. L'outil qui applique les pairs WireGuard refuse toute ligne qui n'est pas celle d'un pair, et la mise à jour le repose. Une installation sans terminal dit que le pare-feu n'est pas appliqué. L'APK Android de développement n'est plus publié que depuis `main`.
- Vigie. Les rubriques apparaissent dès que le compte et le mode de démonstration sont connus si les données tardent. Le bilan est lu une seule fois par actualisation. Sur l’accueil, les offres destinées aux propriétaires sont lues en parallèle des statistiques.

- Vigie, comptes. Recherche des propriétaires et des bases sur le serveur, avec reprise de la pagination en cas de retrait.

- Vigie. L’index Fonctions donne accès aux rubriques autorisées, aux calculs GNSS et aux fiches par identifiant. Les onglets passent à la ligne sur téléphone.

- Vigie. Les interrupteurs actifs passent au vert, ou au bleu avec la palette pour daltoniens. Les règles de modération illisibles sont signalées sans proposer de les activer ou désactiver.

- Vigie, VBS. Les neuf opérations d’administration restent ouvertes d’origine ; le nouveau réglage `VBS_ADMIN=0` les ferme. Les changements de contexte entre démonstration et exploitation empêchent les écritures depuis un écran périmé.

- Vigie, Réseau. Catalogue des moteurs de correction par usage, disponibilité de NEAR sans rover, supervision et réglages de VBS+ sur publications locales. VBS+ reste éteint par défaut.
- Vigie, Système › Données. Chaque interrupteur s'applique dès le clic. Couper un réglage demande une confirmation quand cela efface des données. « Enregistrer » ne sert plus qu'aux durées et aux adresses, et reste visible en bas de l'écran.
- Vigie. Les interrupteurs de la validation automatique des appairages et des règles de modération sont de vrais interrupteurs, au clic et au clavier, verts quand ils sont allumés.
- Vigie, rovers. La carte conserve le dessin lors des actualisations sans changement. Le zoom au clavier vise le point sélectionné.
- Vigie, cartes. Fond OpenFreeMap plus lisible en thème sombre, noms de lieux en français, présent aussi sur la vue du monde de l'accueil. Si le fond ne peut pas s'afficher, la raison est écrite sous la carte.
- Vigie. Pendant une panne, « Réessayer » ne déclenche plus l'action d'un autre bouton des pages Bases, Base, Signal et Modération.
- Vigie, Accueil et Statistiques. Les courbes laissent un blanc quand un relevé manque, au lieu d'afficher zéro. Le pic, son heure et le détail des valeurs sont donnés dans Statistiques.
- Vigie, cartes et Statistiques. Les lectures se font en parallèle, le dessin arrive plus tôt sur une liaison lente.
- Vigie, cartes. Le fond OpenFreeMap est allumé d'origine. Le hub contacte tiles.openfreemap.org quand une carte est ouverte, y compris après la mise à jour d'un hub où ce réglage n'a jamais été touché. Il s'éteint dans Système › Données ; un choix déjà enregistré est gardé.
- Vigie, Accueil. Quand toutes les bases sont dans un seul pays, la carte s'ouvre sur ce pays entier.
- VBS. Ajout des outils de supervision et de conservation des journaux pour un lanceur externe.
- Vigie, Réseau › VBS. La carte montre le pays entier, sauf pour une petite couverture locale. Un ancien calcul dont plus aucune base n'est active n'est dessiné qu'à la demande.
- Vigie, Réseau › VBS. Nouvelle carte « Taille et forme des tuiles » : hexagones ou carrés, de 25 à 2 500 km², par pays ou par rectangle. Éteint par défaut. La page dit si vbsd a vraiment appliqué le réglage, ce qui demande son redémarrage. La carte de couverture a des vues « Monde » et « Europe », montre le contour des zones et dessine leurs tuiles à leur vraie taille.
- Vigie, Réseau › VBS. Une zone « pays » suit le tracé du pays, îles proches comprises, avec 10 km de marge (20 km pour cinq pays aux côtes très découpées), au lieu d'un rectangle. Un étroit couloir en mer relie les îles, car vbsd n'accepte qu'un seul contour par zone. Les Fidji gardent un rectangle.
- Vigie, Réseau › VBS. Couleurs des tuiles adoucies en thème clair ; la légende suit.
- Vigie, Bases › Banc. Une base que le hub ne lit plus n'apparaît plus avec ses anciennes mesures ; elle est nommée à part et peut être retirée du banc.
- Les lignes `BENCH_*` du fichier `.env` ne servent qu'à créer le banc : un redémarrage ne rallume plus une base coupée dans Vigie.

## 1.0 — première publication

C'est la première version publique du Hub de RTK Community et de son caster NTRIP.

### Ce que contient la version 1.0

#### Caster NTRIP (C23)

- Un caster NTRIP écrit en C23, de zéro, par le projet. C'est un programme indépendant.
- NTRIP versions 1 et 2, table des sources, comptes des bases (`source.auth`).
- Rechargement de la configuration à chaud, sur signal ou demandé par le hub.
- Point de montage virtuel `NEAR` (la base la plus proche du rover) : en service, publié
  d'origine dans la table des sources. Le choix entre plusieurs bases et le changement de base
  quand le rover se déplace ne sont essayés qu'à la demande.
- Accès par rover (droits par point de montage, plafond de sessions), éteint par défaut.
  Blocage progressif d'une adresse après plusieurs mots de passe faux, actif par défaut.
- TLS par port d'écoute, éteint par défaut.
- Relais d'un caster amont, éteint par défaut : une installation neuve ne se relie à aucun réseau
  extérieur.

#### Hub et back-office

- Bases : inscription par un opérateur ou en libre-service, vie de la base (validation, active,
  dégradée, quarantaine, archivée), position de référence, configuration du caster générée et
  rechargée.
- Stations : appairage d'une Station de RTK Community par un code, mises à jour proposées aux
  Stations, par lots.
- Rovers : sessions en direct et historique, carte, modération.
- Contrôle qualité en temps réel par fenêtres de 10 secondes, score de santé, alertes par webhook
  ou Telegram, métriques Prometheus.
- Moteur GNSS : PPP des bases, combinaison de flux SSR, post-traitement de fichiers.
- Relais transformateur : réécriture de la position de référence, filtrage des messages.
- Statistiques et export CSV.
- Comptes avec rôles, double authentification, mots de passe protégés par argon2.
- Tunnel WireGuard entre les bases et le caster.

#### Installation et exploitation

- Installation en une commande sur Debian 13 ARM64 (`deploy/install.sh`), avec une variante pour
  un serveur loué.
- Sauvegarde quotidienne de la base de données, et sauvegarde chiffrée chaque nuit ; script de
  restauration.
- Mises à jour du système et du hub demandées depuis le back-office et exécutées par la machine.

### À venir

Rien n'est daté. Ces travaux sont en cours ; ils arriveront dans une version suivante quand ils
seront prouvés.

- Le hub réécrit en C23. Il existe déjà en partie dans `c/`, mais n'est pas encore installé à la
  place du hub Rust.
- Hub C : les entrées qu'un caster amont relaie dans la table des sources ne deviennent plus des
  bases du réseau (réglage pour l'ancien comportement, **éteint par défaut**). Une base relayée
  absente de la table des sources depuis plus de 7 jours (durée réglable) sort des comptes, des
  alertes, de la disponibilité et de la carte, sans rien supprimer ; la page Bases la liste à part
  (archiver, rétablir) et l'accueil dit leur nombre à part. Les alertes d'une base archivée se
  ferment d'elles-mêmes, avec leur raison. Détails : `docs/hub-c/bases-absentes.md`.
- Hub C, cartes de Vigie (Bases, Accueil, Rovers, VBS) : le nom des bases s'écrit quand on zoome,
  sans chevauchement ; la carte des bases dessine aussi les régions du pays et, pour une région
  française, ses départements (fichiers déjà livrés, aucun contact extérieur). Nouveau réglage
  « Fond de carte OpenFreeMap » (Système › Données, administrateur, **éteint par défaut**) : allumé,
  un vrai fond de carte (routes, villes, relief) s'affiche sous les repères ; c'est le hub qui le
  lit chez OpenFreeMap et le garde en cache 30 jours, le navigateur ne contacte que le hub.
- Une rubrique « Adresses et sources » dans le back-office pour choisir où le hub cherche les
  mises à jour des Stations.
- Les profils de réseau : un petit fichier, à importer, qui décrit comment se relier à un réseau
  de casters. Ils seront éteints par défaut.
- Côté caster : le secours automatique entre deux serveurs (aujourd'hui éteint, en attente de
  décisions) et quelques compléments au TLS.
- Hub C : adoption de la moyenne PPP comme position de référence d'une base rendue fiable. Tout
  est écrit d'un seul coup ou rien ; la réponse dit « enregistrée, diffusion en attente » et le hub
  ne dit « diffusée et vérifiée » qu'après avoir relu la nouvelle position sur le flux des relais ;
  demandes répétées et simultanées sans doublon ; minimum de solutions fixé par l'administrateur
  (60 par défaut) ; le relais diffuse la nouvelle position sans coupure. Détails :
  `docs/hub-c/adoption-ppp.md`.
- Hub C23, page VBS de Vigie : l'état du service est observé et non plus supposé. La pastille ne
  dit plus « Allumé » parce que l'interrupteur est allumé : elle montre séparément le programme
  `vbsd` installé, les fichiers de référence écrits, `vbsd` connecté au caster, l'âge du rapport du
  moteur et une qualité des positions « non vérifiée ». Ce que le hub lit en plus du moteur est
  facultatif ; sans lui, Vigie écrit « non disponible avec ce moteur ». Bases témoins exclues du
  calcul (`VBS_WITNESSES`, vide par défaut). Voir `docs/integration-vbs-rtkc.md`.
- Hub C, traces des rovers (vie privée) : par défaut, le hub ne garde **plus aucune trace** des
  positions des rovers (avant : 24 heures) ; la position sert en direct, puis la session n'en
  garde qu'un arrondi à 0,1°. Nouveau réglage « Traces des rovers » (Système › Données,
  administrateur) pour en garder de 1 à 8784 heures, journalisé ; le couper ou raccourcir la durée
  efface aussitôt ce qui dépasse. `ROVER_TRACK_HOURS=0` est accepté et vaut « aucune trace ».
  **À savoir** : sans trace gardée, le détail d'une session, la carte de densité et l'âge des
  corrections n'ont plus de points ; pour retrouver l'ancien comportement, allumer le réglage à
  24 heures (et le dire dans la politique de confidentialité).
- Hub, effacement des traces des rovers : la purge automatique et l'effacement des données d'un
  rover, lancés en même temps, pouvaient se bloquer l'un l'autre ; la base annulait alors l'un des
  deux. Le second attend maintenant la fin du premier (migration 0187).
- Hub C23, carte de couverture VBS de Vigie : la date et l'âge du calcul sont affichés ; au-delà de
  `VBS_COVERAGE_STALE_H` heures (12 par défaut), un bandeau dit « calcul périmé ». Quand `vbsd` est
  absent ou le VBS éteint, la carte le dit et montre ses tuiles comme un ancien calcul, pas comme le
  service actuel (`GET /api/v1/vbs/coverage/assessment`, propre au hub C).
- Hub C23, carte de couverture VBS : les bases qui ont servi au calcul sont dessinées avec leur état
  actuel (active, muette, en quarantaine, archivée) ; une tuile « station virtuelle » dont aucune
  base du calcul n'est encore active n'est plus montrée couverte.
- Hub C23, carte de couverture VBS : une tuile à plus de `VBS_COVERAGE_MAX_KM` (28 km par défaut,
  portée du moteur en base simple) de toute base active est « hors couverture » ; l'infobulle donne
  la distance à la base active la plus proche.
- Hub C23, carte de couverture VBS : plus de station virtuelle proposée en pleine mer, d'après les
  fonds de carte déjà livrés avec le hub (Natural Earth) ; près des côtes, rien ne change.
- Hub C23, essai `make essai-vbs-decide` : vérifie de bout en bout les fichiers et options que le
  hub passe à `vbsd --decide` (génération appliquée, marque « inside-hull », superviseur sans
  génération, lien invalide) ; aucun changement de comportement.
- Hub C23, correctif : une base muette (aucune donnée depuis 5 minutes) n'affiche plus son ancien
  score de qualité comme s'il était actuel. Partout dans Vigie (Signal des bases, fiche de la base,
  Modération, Carte) son score devient « sans objet », avec « muette depuis … », la date de la
  dernière donnée et, à part, « dernier score connu N, au JJ/MM HH:MM ». L'API rend `score` null
  avec `score_etat`, la durée du silence et le dernier score ; la moyenne du réseau ne compte plus
  les bases muettes. Voir `docs/hub-c/score-base-muette.md`.
- Hub C, corrections SSR : nouveau réglage « âges par constellation » (administrateur, **éteint
  par défaut**). Allumé, le service SSR donne pour chaque source le nombre de satellites
  exploitables (orbite et horloge assez récentes) et les âges médian, p95 et maximum par
  constellation, dans l'API (`GET /api/v1/ssr/ages`) et dans Vigie. L'ancien chiffre s'appelle
  désormais « âge de la correction la plus récente » : il pouvait cacher des satellites périmés.
  Éteindre efface les relevés. Voir `docs/hub-c/ssr-observe.md`.
- Hub C, Ginan : nouveau réglage « lecture du flux de Ginan » (administrateur, **éteint par
  défaut** ; éteint, le hub ne s'y connecte pas). Allumé, le hub lit toutes les 30 s, comme un
  client, le flux que Ginan publie sur le caster du hub (15 s au plus, compte de service) : état
  observé (publie, périmé, muet, absent), satellites exploitables, âge de la correction la plus
  récente, types de messages. La page Ginan de Vigie montre séparément « Demandé » et « Observé »,
  et dit quand ils divergent, avec la cause et l'heure du début. Voir `docs/hub-c/ssr-observe.md`.
- Hub C, essais : une garde qui lance un essai (ou `make check` entier) sans aucun accès au
  réseau et le fait échouer s'il essaie de joindre une autre machine (`make check-sans-sortie`).
  Passée sur `make check` entier : aucune tentative de sortie.
- Hub C, fond de carte OpenFreeMap : le worker de MapLibre reçoit sa propre politique de sécurité
  (lecture sur le hub seulement). Avec la politique en mode bloquant, il ne pouvait lire aucune tuile
  et le fond restait vide sur toutes les cartes de Vigie.
- Hub C23, carte de couverture VBS : sur le fond OpenFreeMap, tuiles en voile léger (rues, villes et
  côtes lisibles dessous), bord fin de la couleur de la tuile, « hors couverture » en gris moyen ;
  ancien calcul plus pâle encore ; légende aux mêmes couleurs et opacités que la carte.
- Hub C23, vitesse des pages de Vigie (correctif, sans réglage) : les réponses JSON de l'API sont
  compressées (gzip) quand le navigateur l'accepte ; les statistiques du réseau lisent des cumuls du
  trafic par minute et par heure tenus par la base (migration 0186) au lieu de chaque ligne ; le
  compte de l'utilisateur est lu en même temps que les données de la page ; un petit réseau
  n'attend plus la liste entière des bases pour savoir qu'il est petit. Mêmes données affichées.
  Mesure avant et après : `docs/hub-c/vigie-vitesse-criteres.md`.
- Hub C, sortie du Rust : inventaire de ce qui dépend encore du hub Rust, avec les temps mesurés
  sur la CI (`docs/hub-c/sortie-du-rust.md`), et une garde dans `make check`
  (`make sans-rust-check`) qui prouve que les étapes de la tâche « Hub C contre hub Rust »
  (normes, essais, politique de sécurité de contenu) ne lancent plus aucun programme Rust : leurs
  comparaisons lisent les résultats figés du Rust. Deux comparaisons au bit près qui ne tournaient
  qu'à la main avec le Rust sont figées et entrent dans `make check`, avec les mêmes cas :
  le relais transformateur (`make compare-transform-fige`, 40 000 cas) et les calculs GNSS
  (`make compare-gnss-fige`, 45 380 cas). Les fichiers gzip abîmés de `compare-gnss` ont les mêmes
  octets quelle que soit la version de Python (avec Python 3.12, celui d'Ubuntu 24.04, l'en-tête
  différait et la comparaison figée s'arrêtait).
- Garde « sans sortie » des essais (`tools/sans_sortie.py`) : un refus de connexion est de nouveau
  immédiat quand le seul serveur DNS de la machine est en 127.0.0.0/8 (adresse source fixe dans
  l'espace de noms) ; avant, la connexion attendait 20 s et l'essai échouait sur certaines machines de la CI.
- Hub C, banc contre les relevés figés du hub Rust : de nouveau comparable dans la copie publique.
  Chaque différence due à la publication (ancien nom codé dans les courriels, sels de `source.auth`,
  en-têtes RINEX, texte du manuel…) ou voulue après le gel (migrations, score des bases muettes,
  OSNMA, VBS) est déclarée et dite à chaque passage ; un message VBS redevient celui du Rust
  (« Permission denied » pour un `vbsd` présent mais pas exécutable). Les jeux figés absents de la
  copie sont listés dans `tests/reference-rust/LISEZ-MOI` et les cibles qui en ont besoin échouent
  clairement.
- Hub C, essai des positions journalières des bases (`make essai-positions-bases`) : il passe
  aussi quand la machine est à l'heure de Paris. Ses requêtes calculent les dates en UTC, comme
  le hub ; avant, les jours semés avant un changement d'heure glissaient d'une heure (13 ou 15
  lignes au lieu de 14) et l'essai échouait. Le hub n'est pas changé.
- Hub C : alerte « sauvegardes seulement sur ce serveur » (`host:backup:offsite`, toujours
  allumée), dans la page Alertes de Vigie et l'API des alertes, quand aucune copie des sauvegardes
  n'est faite hors de la machine du hub, ou quand la dernière a plus de 72 h (seuil réglable,
  `BACKUP_OFFSITE_MAX_HOURS` dans `data/backup/backup.conf`). Le message dit quoi faire. Le script
  de sauvegarde chiffrée note la date de la dernière copie hors machine réussie et accepte un
  dossier de copie déclaré sur une autre machine (`BACKUP_DIR_OFFSITE=1`).
- Hub C, essai Vigie du grand réseau (`make essai-vigie-ui`) : la carte des rovers est comparée
  à la réponse même que la page a reçue du hub, et non à une relecture faite après coup. Le
  nombre de rovers fictifs du mode démonstration suit l'heure : la relecture pouvait différer
  d'un rover et l'essai échouait environ une fois sur deux. L'égalité reste exigée au rover près.
- Sauvegarde chiffrée du hub : l'archive contient aussi `data/caster-conf/` (ports du caster
  choisis dans Vigie) ; avant, un hub restauré repartait sur le port 2101 et une Station réglée
  sur 443 ne trouvait plus le caster. Un essai sauvegarde, efface et restaure le hub, puis vérifie
  qu'une Station simulée revient avec ses seuls anciens identifiants (jeton, autorité épinglée,
  clé de publication, port du caster) et qu'aucun secret n'est écrit en clair. La documentation
  dit ce que contient l'archive et qu'elle se garde comme un secret.
- Exercice de restauration : il vérifie que l'image essayée est celle du hub C et l'écrit dans
  son résultat ; la page de restauration dit que ses chiffres datent encore du hub Rust et ce
  qu'il faut pour rejouer l'exercice.
- Hub C, « Demander à l'assistant » (page Agents IA) : un avertissement dit, en français et en
  anglais, à quel fournisseur extérieur partent les données et lesquelles ; le bouton « Voir ce qui
  sera envoyé » montre la requête exacte sans rien envoyer. Correctif RGPD : avant chaque envoi, les
  adresses IP, courriels, propriétaires, identifiants matériels et coordonnées précises sont retirés
  du résumé et de la question, et les positions arrondies à 0,1°. L'assistant reste éteint tant
  qu'aucune clé n'est réglée. Détails : `docs/hub-c/assistant-ia.md`.
- Images Docker : les images de base des Dockerfile (Debian, nginx, Ubuntu, Rust) sont épinglées
  par empreinte, la version restant écrite à côté ; un contrôle de la CI refuse une image de base
  non épinglée. La publication d'une version produit un fichier d'empreintes SHA-256 de chaque
  artefact publié (`SHA256SUMS`, vérifiable par `sha256sum -c`). Détails : `docs/images-epinglees.md`.

### Limites connues

- **Le hub installé est la version Rust.** La version C23 (`c/`) est un travail en cours : des
  routes répondent encore « non converti ». Elle ne sert qu'aux essais.
- **La station virtuelle (VBS) ne s'installe pas depuis ce dépôt.** Elle dépend du service tiers
  `vbsd`, qui n'est pas fourni.
- **Essais sur le vrai matériel limités.** L'installation complète a été essayée sur un
  Raspberry Pi ARM64. Sur une autre machine, le script prévient mais ne bloque pas. Le script
  Windows ne sert qu'aux essais.
- **Le contrôle RTK entre bases voisines** suppose que la position déclarée de la base voisine
  est juste. Le cœur de calcul RTK réseau n'a été passé que sur des données simulées.
- **Une base reliée par `str2str` ne parle pas TLS** : son lien n'est chiffré que par le tunnel
  WireGuard.
- **Changer le secret des sessions (`JWT_SECRET`)** oblige chaque compte à refaire sa double
  authentification.
- **Le back-office ne traduit pas encore** trois raisons de coupure envoyées par le caster
  (`vbs_sortie`, `ppp_rtk`, `emergency_stop`).
- **Pas de support garanti.** Voir la rubrique « Aide » du README.
