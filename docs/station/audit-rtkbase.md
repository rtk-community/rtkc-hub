# Audit : Station de RTK Community face à RTKBase (5/11/2026)

Demande du propriétaire (5/11, 16:22) : « créer Station de RTK Community, la station NTRIP client,
modèle RTKBase en beaucoup plus abouti, multi-récepteurs, back-office à la pointe autant que
Hub de RTK Community ». Constat du même jour sur la station d'essai après la bascule : le moteur marche (STN1 et
STN2 alimentés), mais la page web n'offre **aucun réglage**. RTKBase, lui, se règle entièrement
depuis le navigateur. Cet audit compare point par point et fixe l'ordre des lots.

Référence RTKBase : version 2.6 (Stefal), telle qu'installée sur la station d'essai avant la bascule
(`settings.conf` importé par `--import-rtkbase`, mots de passe non lus).

## 1. Ce que RTKBase offre et ce que la station a

| Fonction RTKBase | RTKBase | Station de RTK Community aujourd'hui | Écart |
|---|---|---|---|
| **Réglage du récepteur** (port, vitesse, format) depuis le web | Oui, onglet Settings | Assistant web au premier démarrage seulement ; `--add-receiver` en ligne de commande | **Rien en service** |
| **Détection et configuration du récepteur** (scripts u-blox, Septentrio, Unicore) | Oui, bouton | « Configurer mon récepteur » : aperçu, accusé, vérification, retour arrière (plus sûr que RTKBase) — mais dans l'assistant seulement | À exposer en service |
| **Casters NTRIP A, B, C** (hôte, port, point de montage, mot de passe, version) | Oui, formulaires et interrupteurs | Jusqu'à 3 par chaîne dans `station.toml`, TLS, filtres par caster, antenne ADVNULLANTENNA, bascule de secours | **Aucun formulaire** |
| **Serveur TCP local** (rtcm_svr) pour les rovers du site | Oui | Les deux éditions (5/11) | Fait |
| **Caster NTRIP local** (rovers du site sans Internet) | Oui (2.5+) | Les deux éditions, v1 et v2 (5/11) | Fait |
| **Sortie RTCM série** | Oui | Les deux éditions (5/11) | Fait |
| **Enregistrement des données brutes**, archive, **RINEX** (convbin) | Oui, avec purge | Fichiers RTCM horaires (Master seulement), pas de RINEX, pas de page d'archive | Manque |
| **Interrupteurs des services** (démarrer, arrêter chaque sortie) | Oui | Non : tout ou rien par `systemctl` | Manque |
| **Position de la base** (saisie, ou moyenne) | Oui | Assistant seulement ; correction par le hub en service | À exposer en service |
| **Antenne, hauteur, nom** | Oui | `station.toml` | À exposer |
| **Page d'état** : constellations, barres SNR, carte | Oui (carte Leaflet) | Vue polaire, barres par constellation, faits, types RTCM ; **pas de carte** | Carte à ajouter |
| **Mot de passe de l'interface** | Oui, connexion | Lecture ouverte sur le réseau local ; écritures par code d'action ou TOTP | Connexion facultative à ajouter |
| **Système** : mise à jour, redémarrage, extinction, journaux | Oui | Mises à jour pilotées par le hub (contrat 17) ; pas de bouton, pas de journaux dans la page | Manque |
| **Multi-récepteurs** | Non (une base par Pi) | Oui : une chaîne par récepteur, onglets, groupe d'antenne, comparaison croisée | Avance |
| **Lien avec un hub** (conseils, contrôle de position, événements, télémétrie, rapports) | Non | Oui | Avance |
| **Sauvegarde chiffrée** | Non | Oui (age, locale et distante) | Avance |
| **Conversion brut → RTCM** (UBX RAWX, SBF) | Via str2str | Native, avec éphémérides | Égal ou mieux |
| **Double authentification** | Non | TOTP | Avance |
| **Anglais, thème sombre** | Partiel | Oui | Égal |

Bilan : le moteur et la sécurité dépassent RTKBase ; **le back-office est en retard sur tout ce
qui se règle à la main**. C'est le reproche du propriétaire, et il est fondé.

## 2. Ce que « à la pointe autant que Hub de RTK Community » impose

Le hub a : des pages par objet (stations, points de montage, rovers), des journaux d'événements
lisibles, des actions confirmées avec trace, des conseils expliqués, l'historique des changements,
l'anglais. La station doit offrir la même tenue, à l'échelle d'un Pi :

- **tout réglage depuis la page**, avec aperçu de ce qui va changer et copie d'avant ;
- **un journal des changements** (qui, quand, quoi, copie) et le retour à une copie ;
- **un état par objet** : chaque récepteur, chaque caster, chaque enregistrement ;
- **des actions sans ligne de commande** : suspendre une chaîne, relancer, mettre à jour,
  redémarrer le Pi, télécharger les journaux ;
- **deux éditions, mêmes réglages** : Station (modèle RTKBase, en mieux) et Master (secours,
  serveur TCP, fichiers, vue détaillée) ; décision du propriétaire, § 4.

## 3. Lots, dans l'ordre

### S1 — Réglages (en cours, 5/11)
Page « Réglages » dans la station en service, toutes éditions, protégée par le code d'action
(ou TOTP) :
- casters : ajouter, modifier, retirer (hôte, port, point de montage, utilisateur, mot de passe
  → `secrets/` en 0600, version, TLS, nom) ;
- récepteurs : ajouter une chaîne depuis un port détecté ou une adresse TCP, retirer une chaîne
  (et sa liaison hub) ;
- nom de la station ;
- `station.toml` réécrit **en gardant les commentaires** (toml_edit), vérifié avant écriture,
  copie `station.toml.avant-reglage-<date>`, journal `reglages.jsonl`, relance automatique.

### S2 — En service comme au premier démarrage (maintenance du récepteur faite le 5/11 soir ; reste : suspendre/reprendre, caster local, carte)
- suspendre / reprendre une chaîne ou un caster sans le retirer (`enabled = false`) ;
- « Configurer mon récepteur » et position (saisie ou moyenne) depuis Réglages, chaîne arrêtée le
  temps de l'opération ;
- caster NTRIP local pour les rovers du site (serveur TCP : Master) ;
- carte de la position sur la page d'état (fonds IGN/OSM, comme le rover) ;
- état par caster (octets, dernier envoi, refus) sur la page simple.

### S3 — Enregistrements, RINEX natif, système (faits le 5/11 soir sauf Hatanaka et TOTP depuis la page)
Demande du propriétaire (5/11, 16:45) : « support RINEX 3 et RINEX 4.02 natif, NTRIP v1/v2, TLS,
la communication avec le hub je veux tout voir, à la pointe de la techno moderne ».
- enregistrement brut ou RTCM par chaîne, purge, page d'archive (liste, taille, téléchargement,
  suppression) ;
- **RINEX natif** dans `gnss-codec` (pas de convbin) : observations **3.05** et **4.02**
  (en-têtes 4.x, codes d'observation RINEX 3, `SYS / PHASE SHIFT`, `GLONASS SLOT / FRQ #`),
  navigation 3.05 et **4.02** (enregistrements `EPH`, `STO`, `EOP`, `ION` du 4.x) écrits à partir
  du flux RTCM (MSM7 et éphémérides) ou du brut (UBX, SBF) ; fichiers horaires ou quotidiens,
  compression Hatanaka et gzip, nom IGS long (`XXXX00FRA_R_...`) ; vérifiés avec gfzrnx/anubis
  quand disponibles, sinon relecture par georinex. Recours cité par le propriétaire (5/11, 16:57)
  si la compétence manquait : **mRTKLIB** (fork récent de RTKLIB, plus à jour que RTKLIB-EX) en
  convertisseur à part ; gardé comme contrôle croisé externe, pas comme dépendance ;
- **la communication avec le hub, visible en entier** : page « Hub » avec chaque requête et
  réponse (horodatage, ressource, état, durée, taille), télémétrie envoyée, conseils reçus,
  événements, rapports, mises à jour ; export JSON ; rien d'expurgé sauf le jeton ;
- NTRIP v1 et v2 (déjà, par sortie) et TLS (déjà, avec AC privée) montrés et réglables par
  caster depuis Réglages (fait en S1) ; essai de connexion avant d'enregistrer ;
- page Système : version, mise à jour (vérifier, appliquer), redémarrer la station, redémarrer
  ou éteindre le Pi, journaux (`journalctl`, téléchargement), disque, température ;
- activation du TOTP depuis la page ; connexion facultative à l'interface ;
- journal des changements avec retour à une copie.

### Périmètre complet exigé (propriétaire, 5/11, 18:21 : « rien ne doit manquer »)
Gestion multi-récepteurs ; **surveillance du matériel du micro-ordinateur** (CPU, charge,
température, mémoire, disque, alimentation sous-tension / limitation du Pi, réseau, uptime) ;
**surveillance des flux** (par entrée : octets, époques, types, âge, satellites, pertes ; par
caster : octets, état, refus, reconnexions, latence ; historique sur 24 h avec graphiques) ;
**mise à jour du firmware** des récepteurs depuis la page (déjà en ligne de commande et par ordre
du hub, contrat 18 : à exposer) ; **page Système** (mise à jour de la station, redémarrage,
extinction, journaux, services) ; **enregistrements RINEX et RTCM** (fait). Ces points entrent
dans S2 et S3 ci-dessus ; la surveillance matériel et flux devient le lot **S2 bis** (fait le
5/11 soir) : page
« Surveillance » avec historique en mémoire (24 h, pas de 10 s) et graphiques, alertes affichées
(température > 80 °C, sous-tension, disque > 90 %, flux muet, caster refusé).

### « À la pointe » : ce qui dépassera RTKBase et le reste
- RINEX 4.02 natif (aucune station grand public ne l'écrit encore), MSM7 natif depuis le brut ;
- NTRIP v2 sur TLS avec AC privée, double authentification TOTP, sauvegarde chiffrée age ;
- contrôle de position par le hub (PPP, voisines) et correction en un clic ; conseils expliqués ;
- multi-récepteurs sur une antenne avec comparaison croisée ; secours automatique (Master) ;
- journal de tout ce qui a été changé, copie et retour ; journal complet des échanges avec le hub ;
- mises à jour signées par le hub, A/B avec retour arrière ; anglais, thème sombre, mobile.

### S4 — Relecture (Fable, 11/11)

## 4. Décisions demandées au propriétaire
1. **Une seule édition ?** Décision du propriétaire (5/11, 16:26) : **non, deux éditions**.
   Station = ce que faisait RTKBase, en mieux (un ou plusieurs récepteurs, trois casters par
   chaîne, tout réglable depuis la page) ; Master = en plus les entrées de secours, le serveur TCP,
   les fichiers, la vue détaillée. Les réglages sont les mêmes dans les deux.
2. **Caster NTRIP local** (S2) : décision du propriétaire (5/11, 20:54) : oui, avec serveur TCP et
   sortie série, dans les deux éditions. Fait le 5/11 soir.
3. **RINEX** (S3) : quotidien, horaire, et quelles constellations ; sert aux calculs IGN/RGP et
   au PPP.

## 5. Ce qui ne change pas
Contraintes en vigueur : rien n'est envoyé à un vrai récepteur sans accord et présence du
propriétaire ; aucun identifiant n'est affiché ni journalisé ; la station d'essai n'est modifié que par le
propriétaire ; une mise à jour groupée par jour.
