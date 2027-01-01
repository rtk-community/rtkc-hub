# Guide du propriétaire

Ce texte est pour la personne qui surveille le hub, sans être développeur. Les mots techniques sont expliqués à la première rencontre. Le détail pour les développeurs reste dans le manuel technique : bouton **Aide**, en haut à droite.

Le **hub** est l'ordinateur (un serveur ou un PC) qui reçoit les antennes fixes et envoie les corrections aux appareils mobiles. Le **back-office** est l'écran dans le navigateur. Le **caster** est le standard : il reçoit les bases et les redistribue. **NTRIP** est le langage utilisé pour transporter ces corrections. **RTK** est le mode qui donne une position au centimètre grâce à une base proche.

<a id="guide-connexion"></a>
## Se connecter

Ouvrir l'adresse indiquée à la fin de l'installation (sur un serveur, c'est en général le port 80 de la machine ; sur un PC Windows, le port 8080). La page s'appelle **RTKC Hub** (ou le nom choisi par l'administrateur), avec la phrase « Back-office du caster NTRIP, réseau Centipède RTK ».

1. **Nom d'utilisateur**. Au premier démarrage, le compte s'appelle `admin`.
2. **Mot de passe**. Il est affiché une seule fois, à la fin de l'installation, et il est aussi écrit dans le fichier `.env` de la machine. Le noter alors, le ranger hors de l'ordinateur, puis le changer dès la première connexion (menu **Comptes**). Ce guide n'en contient pas.
3. Bouton **Se connecter**.

Si le mot de passe est bon mais qu'un champ **Code de double authentification** apparaît, le compte est protégé par une application sur le téléphone (un code à 6 chiffres, ou un code de secours noté au moment de l'activation). Sans ce code, on ne rentre pas.

« Identifiant ou mot de passe incorrect » : recommencer. Le hub ne limite pas les tentatives : un échec n'impose aucune attente.

Pour sortir : **Se déconnecter**, en haut. Le menu **Comptes** permet de changer son mot de passe.

<a id="guide-menus"></a>
## Les pages

Le menu est en haut de la page. Il porte ces noms :

- **Mon compte** (en cliquant sur son nom, en haut à droite) : la session en cours.
- **Vue d'ensemble** : l'état du moment.
- **Signal des bases** (dans Bases) : le ciel et la qualité de chaque base.
- **Bases** : les antennes fixes.
- **Sessions** : qui est connecté, bases ou mobiles.
- **Rovers** : les appareils mobiles, et la qualité de leur position.
- **Alertes** : ce qui ne va pas.
- **Rapports** : les rapports d'erreur remontés par les stations, les rovers et les applications.
- **SSR et PPP** (dans Réseau) : le calcul PPP et les flux SSR (voir plus bas).
- **Système**, puis l'onglet **Serveur** : la machine elle-même, les services, les sauvegardes.

D'autres entrées (Banc, Carte, Statistiques, Transformations, VBS, Caster, Comptes, Assistant IA) servent aux réglages. Un compte au rôle **propriétaire** ne voit que ses propres bases, pas tout le réseau.

<a id="guide-apercu"></a>
## La vue d'ensemble

En haut, le **caster** est soit **joignable** (vert), soit **injoignable** (rouge). Injoignable : les mobiles ne reçoivent plus de corrections.

À côté : le nombre de bases, de rovers, et le débit envoyé vers les clients. Plus bas, les **dernières alertes ouvertes**. Le lien **Toutes les alertes** mène à la page Alertes.

<a id="guide-bases"></a>
## Les bases : note et satellites

Une **base** est une antenne qui ne bouge pas. Elle envoie ses mesures au caster. Son nom court s'appelle le **point de montage** (dans les écrans techniques : mountpoint). C'est le nom qu'on retrouve dans le mobile.

Page **Bases** : la liste. Cliquer une ligne ouvre la fiche.

La **note de qualité**, ou score santé, va de 0 à 100. Elle résume les dernières secondes du flux, pas la position du mobile :

- des données arrivent ;
- elles ne sont pas trop en retard (la **latence**, en millisecondes : le retard entre le satellite et l'écran) ;
- les messages utiles sont présents (position de l'antenne, modèle de récepteur) ;
- il y a assez de **satellites** (les satellites GPS, Galileo, GLONASS, BeiDou vus par l'antenne ; la note de cette part est pleine vers 24) ;
- plusieurs **bandes** (plusieurs fréquences par constellation, ce qui rend la mesure plus solide) ;
- la position mesurée colle à la position de référence, si une référence a été enregistrée.

Page **Signal des bases** : le même ciel, dessiné. Un point est un satellite. La couleur suit la force du signal, le **C/N0**, en dB-Hz : plus le nombre est haut, plus le signal est propre. Un satellite bas sur l'horizon est souvent plus faible.

Une note qui chute d'un coup, ou beaucoup moins de satellites que d'habitude : antenne, câble, ciel masqué (arbre, mur), ou base éteinte. Ce n'est pas, à soi seul, une panne du hub.

<a id="guide-rovers"></a>
## Rovers et sessions

Un **rover** est l'appareil qui se déplace (canne de levé, tracteur, véhicule). Il se connecte au caster, reçoit une base, et envoie sa position dans une phrase appelée **GGA**.

### Connecter le premier rover

1. Dans **Rovers → Connectés**, quand la liste est vide, choisissez **Copier les réglages**. Dans le client NTRIP du rover, reportez l'adresse du caster et son port (2101 par défaut). Si l'adresse manque, consultez le bilan d'installation. Activez TLS si la fiche l'indique.
2. Choisissez **NEAR** et activez l'envoi de votre position **GGA** pour recevoir une base proche. Pour utiliser une base précise, entrez son nom de point de montage. Au moins une base doit émettre.
3. D'origine, laissez le nom d'utilisateur et le mot de passe vides. Toute personne pouvant joindre le caster peut alors se connecter. À la maison, le port 2101 reste fermé à Internet tant que vous ne l'ouvrez pas. Pour restreindre l'accès ou créer un compte si nécessaire, allez dans **Rovers → Comptes NTRIP**.
4. Connectez le rover puis vérifiez qu'il apparaît dans **Connectés** et reçoit des corrections.

### Suivre les sessions

Page **Sessions** :

- **En cours** ou **Historique** ;
- type **client** : un rover ; type **source** : une base qui envoie.

Page **Rovers**, onglet **Connectés** :

- **RTK fixe** : la position est verrouillée, au centimètre. C'est l'état souhaité.
- **Flottant** : le calcul n'est pas encore verrouillé. Attendre, ou la base est trop loin, le ciel trop pauvre, ou les corrections manquent.
- **% fixe** : la part du temps passé en fixe pendant cette connexion.
- **TTFF** (time to first fix) : le temps pour obtenir le premier fixe.
- **Base servie** : la base réellement envoyée au rover.

Aucun rover connecté est normal s'il n'y a personne sur le terrain.

<a id="guide-alertes"></a>
## Les alertes

Page **Alertes**. Deux boutons : **Ouvertes** et **Résolues**.

Le niveau :

- **critique** : à regarder tout de suite (caster arrêté, base muette, position qui a bougé) ;
- **avertissement** : dégradé, pas encore bloquant ;
- **info** : pour mémoire.

Beaucoup d'alertes se ferment seules quand la situation revient. Le bouton **Acquitter** veut dire « je l'ai vue » : elle reste dans l'historique, elle n'est plus à traiter. Acquitter ne répare pas la base.

Le menu affiche un compteur à côté d'**Alertes** tant qu'il en reste d'ouvertes.

La page **À faire** range ces alertes : une panne, un dossier, le plus urgent d'abord, avec le premier geste et le passage à lire. Elle propose une cause quand les mesures suffisent, sinon elle dit qu'elle ne peut pas trancher ; elle peut se tromper. Elle liste aussi ce qu'elle n'a pas pu voir.

<a id="guide-moteur"></a>
## PPP et SSR

Page **Réseau › SSR et PPP**.

Le **SSR** (State Space Representation) est un flux de corrections d'orbite et d'horloge des satellites, publié sur le caster comme une base. Il sert quand on calcule une position sans s'appuyer seulement sur une antenne voisine.

Le **PPP** (Precise Point Positioning) est ce calcul : le hub reprend les mesures d'une base et les corrections SSR, puis compare le résultat à la position de référence de la base. L'écart, en centimètres, dit si l'antenne est toujours où on croit. Ce n'est pas la position du rover.

**PPP-AR** : la variante qui fixe les ambiguïtés (le verrouillage, comme le « fixe » du rover). **Flottante** : pas encore verrouillée.

Le suivi PPP s'active base par base, dans la fiche de la base, pas pour tout le réseau d'un coup. Tant qu'aucune base n'est suivie, le service peut être en marche et ne rien calculer : c'est normal.

<a id="guide-serveur"></a>
## La page Serveur

Ouvrez une des quatre mesures pour lire son évolution sur 24 heures. Les interruptions du relevé
laissent un blanc. Un point d’interrogation indique une mesure inconnue. Les services arrêtés
figurent en tête de liste. Les opérations de nettoyage et de redémarrage demandent confirmation.

Menu **Système**, onglet **Serveur**.

On y voit le processeur, la température, la mémoire, le disque et le réseau de la machine. Une pastille verte est dans la zone habituelle, orange approche d'une limite, rouge la dépasse (processeur très chargé, carte chaude, disque presque plein).

Le tableau **Conteneurs** est la liste des services du hub (base de données, caster, back-office, contrôle qualité, PPP, SSR, et les autres). **En marche** et sain est vert. Un conteneur qui tourne mais dont le contrôle échoue (**unhealthy**) est orange. Un conteneur arrêté est rouge. La colonne **Redémarrages** doit rester stable : un nombre qui grimpe sans cesse veut dire que le service tombe et repart.

Si la page dit « Agent serveur non configuré », la machine ne remonte pas ses mesures. C'est un réglage d'installation (`HOST_AGENT_TOKEN`), pas une panne des bases. Le demander à la personne qui a installé le hub.

Les boutons de mise à jour et de redémarrage demandent une confirmation. Ne pas redémarrer la machine pour une seule alerte de base.

<a id="guide-sauvegardes"></a>
## Les sauvegardes

Le hub copie sa base de données tout seul :

- chaque nuit à 02:30, un fichier `hub-` suivi de la date, dans le dossier `backups` de la machine, gardé 14 jours ;
- un fichier `hub-avant-maj` juste avant une mise à jour.

Ce ne sont pas des pages du menu. Sur **Serveur**, un conseil apparaît si la copie chiffrée (une deuxième copie, illisible sans la clé du propriétaire) n'est pas en place.

À recopier aussi hors de la carte SD, de temps en temps : le dossier `backups`, le fichier `.env` (il contient les mots de passe : ne pas l'envoyer, ne pas le mettre dans un dossier partagé), le dossier `data/tls` et la clé de signature des mises à jour des stations. Sans ces deux derniers, il faudrait refaire les certificats et les clés de toutes les stations.

Restaurer une sauvegarde remplace la base actuelle. C'est un geste de la personne qui maintient la machine, pas un bouton de tous les jours.

<a id="guide-rouge"></a>
## Si un service est rouge

1. Noter l'heure, le nom du service, et si le **caster** de la vue d'ensemble est **injoignable**.
2. Un seul rover en flottant, avec le caster vert et les bases notées correctement : regarder le ciel et la distance à la base avant de toucher au hub.
3. Plusieurs services rouges, ou la base de données absente : les corrections peuvent s'être arrêtées. Ne pas enchaîner les redémarrages. Laisser la page Serveur ouverte (la colonne Redémarrages) et prévenir la personne qui a accès à la machine.
4. Un service qui redémarre en boucle (le nombre augmente pendant qu'on regarde) : ne pas lancer une mise à jour par-dessus. Attendre le diagnostic.
5. Après un retour au vert, vérifier qu'une base connue a de nouveau une note, et qu'un rover de test repasse en **RTK fixe**.
