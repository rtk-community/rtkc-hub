# Serveur du hub (VPS) : dimensionnement et déploiement (6 novembre 2026)

Décision du propriétaire (6/11, 13 h 15) : « centralise tout dans le hub et dimensionner le VPS ».
Tout le calcul se fait sur **un serveur x86 loué (VPS)**, qui sert toute la région :

- caster, back-office, PostgreSQL, contrôle qualité et archive des flux ;
- PPP et contrôle RTK de chaque base, ajustement réseau, mouvement rapide ;
- combinaison SSR, atmosphère régionale, VBS ;
- **Ginan en mode réseau** (SSR régional : horloges, biais de code et de phase, atmosphère), dans
  son conteneur, avec ses propres limites.

Les bases ne calculent rien : une carte de 1 à 2 Go suffit, même pour la base SSR à deux
récepteurs. Ce choix remplace les cartes de 16 Go par base et la machine Ginan à la maison
([`materiel/micro-ordinateurs.md`](materiel/micro-ordinateurs.md)).

## 1. Ce que le hub consomme : mesures

`scripts/charge-hub.sh` lance le hub complet en version optimisée et N bases simulées à 1 Hz.

**Configuration mesurée :**
- GPS, Galileo, GLONASS, BeiDou, MSM7, trois signaux par satellite pour GPS et Galileo ;
- chaque base suivie comme en exploitation pleine : contrôle qualité, archive RTCM, PPP à 1 s
  avec la combinaison SSR, contrôle RTK depuis deux voisines, ajustement réseau, atmosphère.

**Méthode :**
- après 5 à 6 min de mise en route, relevé sur 5 min du temps processeur et de la mémoire de
  chaque service, et de la croissance du disque ;
- machine d'essai : x86 virtuelle à 2 vCPU ;
- les doublures des bases tournent sur la même machine : leur coût est relevé à part et retiré.

| | 10 bases | 30 bases |
| --- | --- | --- |
| Suivi à la fin | 20 liaisons RTK sur 20 fixées, 10 PPP fixés | 60 liaisons RTK sur 60 fixées, 30 PPP fixés |
| `gnss-ppp` (PPP, RTK, réseau, couplage) | 0,063 cœur | 0,250 cœur |
| PostgreSQL | 0,010 cœur | 0,024 cœur, 174 Mo |
| `gnss-qc`, caster, back-office, `gnss-ssr` | 0,010 cœur | 0,022 cœur, 92 Mo |
| **Hub entier** | **0,083 cœur** | **0,30 cœur, 315 Mo** |
| Par base | 0,008 cœur | 0,010 cœur, 10 Mo |
| Base de données | + 0,28 Go/jour | + 0,51 Go/jour |
| Archive RTCM | + 1,49 Go/jour | + 4,35 Go/jour |

La mémoire est comptée en PSS : la mémoire partagée de PostgreSQL n'est comptée qu'une fois. La
mesure à 10 bases l'additionnait processus par processus, d'où un chiffre surestimé, retiré du
tableau.

**Lecture :**
- **Processeur** : environ 0,01 cœur par base, un peu plus que proportionnel (le PPP pèse plus
  quand les bases sont nombreuses). Par extrapolation, à vérifier au-delà de 30 :
  - 100 bases : 1 à 1,5 cœur ;
  - 300 bases : 4 cœurs environ.
- **Mémoire** : le hub reste sous 1 Go jusqu'à une centaine de bases. Il faut compter 1 à 2 Go
  pour PostgreSQL, qui garde son cache.
- **Disque** : c'est l'archive RTCM qui compte. Elle prend **≈ 145 Mo par base et par jour** à
  1 Hz en quatre constellations. Elle sert au post-traitement des rovers, au portail RINEX et au
  banc Ginan, et sa durée de conservation (Vigie, Système › Données, ou `HUB_ARCHIVE_DAYS`) décide de la taille du disque.
  Depuis le 6/11, les heures closes sont compressées (`HH.rtcm3.gz`, `HUB_ARCHIVE_GZIP=1` par
  défaut) : environ deux fois moins de place sur un flux simulé, à confirmer sur les flux réels.
  Sans la compression, puis avec :
  - 30 bases × 7 jours ≈ 30 Go, puis ≈ 15 Go ;
  - 30 bases × 30 jours ≈ 130 Go, puis ≈ 65 Go.

  La base de données croît d'environ 17 Mo par base et par jour, et sa rétention
  (`retention_days`, 30 jours) la borne.
- **Réseau** : environ 1,7 ko/s reçus par base (≈ 14 kbit/s), soit 1,4 Mbit/s pour 100 bases ;
  autant vers chaque rover servi. Le quota de trafic d'un VPS (≈ 20 To par mois) est hors
  d'atteinte.

## 2. Ce que Ginan consommera : estimation, à mesurer sur le VPS

Ginan n'a pas pu tourner ici : il lui faut les produits IGS et des flux réels, inaccessibles
depuis la machine d'essai. Ordres de grandeur retenus :

- **mode réseau à 1 Hz** sur 20 à 50 stations (nos bases et 5 à 10 stations RGP/EUREF) :
  2 à 4 cœurs occupés durablement, plusieurs Go de mémoire ;
- **plus de 8 Go** de mémoire pour 80 à 250 stations.

Il faut y ajouter **MongoDB** (service `ginan-mongo`, borné à 1 cœur et 1 Go) : dans Ginan
4.1.4, la publication SSR passe par lui (le filtre y écrit les précurseurs des corrections,
l'émetteur NTRIP les relit) ; sans lui, le flux publié reste vide (constat du 7/11, lecture des
sources de Ginan).

Ginan est donc, de loin, ce qui dimensionne le serveur. On le borne dans son conteneur
(`GINAN_CPUS`, `GINAN_MEMORY` : 4 cœurs et 8 Go par défaut) pour que le hub, qui sert les flux en
temps réel, ne manque jamais de rien.

## 3. Recommandation

| Réseau | Serveur | Disque | Exemple d'offre (novembre 2026, à revérifier) |
| --- | --- | --- | --- |
| **Démarrage** : jusqu'à 50 bases, Ginan sur 20 à 30 stations | **8 vCPU, 16 Go** (vCPU partagés) | 160 Go NVMe, archive gardée 14 jours ; ou plus grand disque pour 30 jours | Hetzner CX43 (8 vCPU partagés, 16 Go, 160 Go) ≈ 16 €/mois ; Contabo Cloud VPS M (6 vCPU, 16 Go, 400 Go NVMe) ≈ 15 $/mois |
| **Réseau régional** : jusqu'à 150 bases, Ginan sur 50 à 80 stations | **16 vCPU, 32 Go** | 320 Go + volume pour l'archive | Hetzner CX53 (16 vCPU partagés, 32 Go, 320 Go) ≈ 30 €/mois |
| **Au-delà**, ou si les vCPU partagés freinent Ginan | vCPU dédiés, ou deux serveurs (hub d'un côté, Ginan de l'autre) | selon l'archive | Hetzner CCX (dédiés), nettement plus chers depuis juin 2026 |

**Partagés ou dédiés.** Le hub supporte les vCPU partagés : il occupe moins d'un cœur et ses
boucles à 1 Hz tolèrent un retard passager. Ginan peut en souffrir. Le **vol de temps** (`steal`
dans `top`, ou `vmstat`) le dira : au-delà de 10 % en continu, passer en vCPU dédiés, ou mettre
Ginan sur un second serveur.

**Coût, comparé aux cartes de 16 Go.** Un serveur de démarrage d'environ 16 € par mois sert
toutes les bases : pour 30 bases, environ 0,5 € par base et par mois. Une carte de 16 Go coûtait
330 à 600 € par base (Raspberry Pi 5 16 Go à 385 $ depuis le 2 novembre 2026). Les prix des VPS
ont aussi monté en 2026, et certaines offres bon marché sont parfois indisponibles : vérifier au
moment de commander.

**Choix pratique.** Un VPS se redimensionne en quelques minutes. Commencer par le palier
« démarrage », relancer `scripts/charge-hub.sh` sur le serveur lui-même (sur une base vide à
part), observer Ginan une semaine, puis ajuster.

## 4. Déploiement

Le hub se déploie déjà en conteneurs (`docker-compose.yml` : `db`, `caster`, `backoffice`,
`host`, `qc`, `transform`, `ppp`, `ssr`, `backup`). Les images x86_64 sont construites par
la CI, sauf celle de `vbsd`. Le service `vbsd` (station virtuelle) est construit et lancé sur le serveur
en fin d'installation, éteint, sauf `HUB_VBS=off` ; le code de son moteur n'est pas dans ce dépôt, la recette
le télécharge à la construction : voir [`guides/installer-vbs.md`](guides/installer-vbs.md).

1. **Serveur et hub** : Debian 13, puis les commandes du [README](../README.md#installation-rapide)
   avec `--vps` : `sudo bash installer-debian.sh --vps` (ajouter `--ginan` pour Ginan, 7/11). Il met
   Debian à jour, vérifie la dernière version publiée et lance `deploy/install.sh --vps`, qui
   installe Docker et le greffon compose, construit et démarre la pile, et
   en mode `--vps` :
   - pare-feu de l'hôte (nftables, table propre au hub, service `rtkc-hub-pare-feu`) : n'ouvre
     à la machine que SSH et WireGuard (51820/udp), pour les stations qui passent par le tunnel
     (`vpn_required`). Les ports SSH viennent de `sshd -T`, des ports où sshd écoute vraiment, de
     `ssh.socket` et de la session en cours ; si `sshd -T` échoue, **pas de pare-feu** (revue
     un agent du 7/11). Les règles sont d'abord posées **pour 3 minutes** : ouvrir alors une
     **nouvelle** session SSH, sans fermer la première, et répondre « o ». Sans confirmation
     (ou sans terminal), elles sont retirées et le service n'est pas activé. Les ports publiés
     par Docker sont filtrés aussi : le caster (2101, `PARE_FEU_CASTER_INTERNET=1`) et l'HTTPS des
     Stations (8443, `PARE_FEU_TLS_INTERNET=1`) sont ouverts à internet, l'administration jamais ;
   - SSH par clé seulement avec `--ssh-cles-seules`, **si une clé est déjà déposée** (sinon un
     avertissement, pour ne pas s'enfermer dehors) ; à faire une fois le pare-feu confirmé ;
   - ni chien de garde matériel ni swap (machine virtuelle), adresse publique pour WireGuard ;
   - `--ginan` : profil compose `ginan` dans `.env`, avertissement si moins de 12 Go de mémoire ;
   - **administration jamais publique en clair** : `HUB_HTTP_BIND=127.0.0.1:8080` (Docker publie
     ses ports en contournant le pare-feu de l'hôte : sans cela, la page de connexion serait
     ouverte sur internet en HTTP). Accès par un tunnel SSH (`ssh -L 8080:127.0.0.1:8080
     serveur`, puis `http://127.0.0.1:8080/`), ou par WireGuard. Le port 8443 (HTTPS des stations)
     reste ouvert, mais `HUB_TLS_ADMIN=vpn` y refuse la connexion des comptes, `/metrics` et toute
     route d'administration hors du tunnel WireGuard et de la boucle locale (403) : depuis internet,
     seules les stations, les Decipede (si le hub a un jeton de réseau) et les routes publiques y répondent. Le pare-feu ne l'ouvre
     à internet que si ces deux réglages sont dans `.env`, sans voir ce que le hub en marche a lu : à la
     main, ajouter `HUB_TLS_ADMIN=vpn`, lancer `docker compose up -d backoffice`, puis seulement ajouter
     `PARE_FEU_TLS_INTERNET=1` et relancer le pare-feu ; pour le garder fermé (Stations par le
     tunnel seulement), mettre `PARE_FEU_TLS_INTERNET=0` ;
   - `--nom-ntrip=NOM --nom-api=NOM --courriel-acme=ADRESSE` : **frontal public** (contrat des
     rovers R12, profil compose `public`, `deploy/frontal/`). Prérequis : deux noms DNS (par
     exemple `caster.exemple.fr` et `api.exemple.fr`) qui pointent déjà sur le serveur.
     - 443 : aiguillage par le nom demandé (SNI), sans déchiffrer. `--nom-api` → API des rovers et
       pages publiques (`/rover`, `/vie-privee`, `/aide`), HTTPS terminé par le frontal, HSTS ;
       tout autre nom, ou une adresse IP → NTRIP en TLS (NTRIP 1 et 2), terminé par le frontal,
       flux TCP brut vers le caster. Les bases et rovers en clair gardent le port 2101.
     - 80 : défis Let's Encrypt (service `certbot`, renouvellement deux fois par jour, pris en
       compte par le frontal sans redémarrage), `426 https_required` pour l'API, redirection vers
       HTTPS pour les pages. Avant le premier certificat, un certificat provisoire autosigné.
     - L'administration, l'API des stations et les métriques ne sont **jamais** servies par le
       frontal (404). L'adresse du client passe par le protocole PROXY puis `X-Forwarded-For`,
       écrasé par le frontal ; le back-office ne croit que l'adresse fixe du frontal
       (`HUB_TRUSTED_PROXIES` = `<FRONTAL_SUBNET_PREFIX>.2`, réseau `frontal`
       `<préfixe>.0/29` ; sans la variable, `172.31.254.2` et `172.31.254.0/29`). Aucun journal
       d'accès (R10).
     - Le caster voit le vrai client NTRIP en TLS : le frontal lui envoie une ligne PROXY
       (protocole v1) sur un écouteur dédié (2104, jamais publié, patch caster 0010), qu'il
       n'accepte que du frontal (`trusted_http_proxy`) ; quotas, blocages de la modération et
       journaux portent donc sur le client, pas sur le frontal.
     - Le back-office lit le certificat servi sur 443 pour chaque nom (`HUB_FRONTAL_CHECK`) et
       lève une alerte `frontal:cert:<nom>` à moins de 21 jours de l'échéance (critique à 7), ou si
       le certificat provisoire est encore servi une heure après le démarrage ; `frontal:down` si
       le frontal ne répond pas.
     - Banc local sans Docker : `sudo python3 deploy/frontal/banc-frontal.py` (nginx avec le module
       stream ; 18 vérifications : aiguillage, routes publiques seulement, adresse non usurpable,
       NTRIP 1 en TLS, ligne PROXY vers le caster, ACME, rechargement du certificat).
2. **Hub** : réglages dans `.env` puis `docker compose up -d` après chaque changement.
   - TLS (`HUB_TLS_*`) et double authentification des comptes.
   - Jours de mesures gardés choisis selon le disque (§1) : Vigie, Système › Données, ou `HUB_ARCHIVE_DAYS`.
   - Sauvegardes chiffrées (`deploy/backup.sh`, clé age gardée hors du serveur) vers un dépôt
     distant.
3. **Ginan** (étape 2 du plan) : profil compose `ginan` (`COMPOSE_PROFILES=ginan`), services
   `ginan` (image officielle `gnssanalysis/ginan:v4.1.4` en x86 ; arm64 : `deploy/ginan/Dockerfile`)
   et `ginan-mongo`, bornés. Mode d'emploi : [`deploy/ginan/README.md`](../deploy/ginan/README.md).
   - Le hub écrit sa partie de la configuration (`gnss-ssr`, volume `ginan-config`, lu en lecture
     seule par Ginan) : flux à lire, bases données à Ginan (antenne réelle, ARP en ITRF2020 tiré de
     la référence validée : la 1005 d'une base Centipède donne le centre de phase en RGF93, à près
     d'un mètre), point de montage où publier, compte de la source (`secret.yaml`, 0600, mot de
     passe généré par le hub). La partie fixe est `deploy/ginan/reseau.yaml`.
   - Ginan **lit** les flux des bases sur le caster, comme un rover, et les éphémérides du réseau
     et les orbites SSR de départ (sortie combinée par défaut).
   - Il **publie** son flux SSR (RTCM 1059/1060, 1242/1243, 1265/1267) sur `GINAN0` en NTRIP 2 ;
     le caster le déclare dans la sourcetable et source.auth dès que Ginan est activé.
   - La source SSR « ginan » est déclarée **désactivée, de poids 0** : activée ainsi, elle est
     comparée au combiné sans y entrer (observateur) ; un poids > 0 la mêle. Si Ginan part des
     orbites combinées, la garder à 0 (écho signalé) et servir `GINAN0` aux rovers directement.
   - Aucun accès de Ginan à PostgreSQL ni aux données du hub.
4. **Venir d'un hub existant** (le hub d'essai, ou un autre serveur) : trois choses sont
   épinglées par les stations et doivent passer telles quelles, sinon chaque station est à
   reprendre à la main :
   - `data/tls/` : l'autorité de certification des stations (leur `ca_file`) et le certificat
     serveur ; vérifier le nom ou l'adresse du VPS dans `HUB_TLS_SANS`.
     L'installation et la mise à jour ajoutent le nom `PUBLIC_API_NAME` et les adresses de
     publication. Si le port des Stations est exposé, garder `HUB_TLS_ADMIN=vpn`
     avant toute ouverture externe (le certificat serveur est
     refait, l'AC reste la même) ;
   - `data/updates/signing.key*` : la clé de publication des versions et des firmwares, que les
     stations épinglent (`update_signing_key`). Une clé nouvelle se fait par **Changer de clé**
     (Bases › Mises à jour) sur l'ancien hub, jamais par une réinstallation : la déclaration
     signée par l'ancienne clé permettra aux stations de suivre (contrat 17, § 17.7 bis ; tant
     que la Station ne le fait pas, chaque station reçoit la nouvelle clé à la main) ;
   - `/etc/wireguard/hub-server.key` (clé privée du serveur, hors de `data/`, posée par
     `install.sh`) et `data/wireguard/` (sa clé publique et les pairs des stations) : sans la clé
     privée, l'installation en crée une autre et toutes les stations du tunnel décrochent. Le
     point d'accès change (`WG_ENDPOINT`), à reprendre dans la configuration WireGuard de chaque
     station.

   Ces éléments sont dans la sauvegarde chiffrée (`rtkc-hub-backup.sh`, clé WireGuard
   comprise depuis le 8/11) : la relire
   avec la clé age (`age -d -i clé.txt … | tar xz`) dans le dossier du hub sur le VPS **avant**
   le premier démarrage (sinon le hub crée une AC et une clé neuves), puis
   `./deploy/restore.sh backups/hub-….sql.gz` pour la base. La restauration donne au hub un
   nouvel identifiant d'instance : les stations se réconcilient d'elles-mêmes (document 4).
5. **Bases** : chaque Station de RTK Community pointe vers le nouveau hub (Réglages → Hub : adresse, jeton,
   autorité de certification si besoin) ; la sortie hub de la chaîne SSR envoie le MSM7 complet,
   sans filtre de types.
6. **Contrôle** : la page Système du hub (charge, disque), les alertes. `scripts/charge-hub.sh`
   sert d'essai de recette du serveur.

## 5. Ce qui reste à faire

- Frontal public : premier certificat sur le vrai serveur (`ACME_STAGING=1` pour un premier
  essai), puis un rover (application, SW Maps) en NTRIP TLS sur 443 et la page `/rover` par le nom
  public ; passerelle WebSocket à vérifier à travers le frontal.

- Mesurer Ginan en mode réseau sur le VPS (processeur, mémoire, latence du flux SSR publié),
  puis corriger le §2 et le §3.
- Régler la configuration de Ginan en mode réseau sur des flux réels. Le côté hub est fait
  (7/11 : génération des fichiers, caster, source, profil compose, essai de bout en bout de la
  publication NTRIP 2) ; restent sur le serveur : `pea --dry-run`, la charge réelle, la qualité
  des horloges et des biais (PPP d'une base sur `GINAN0`), la charge océanique de nos bases
  (Onsala), le choix des orbites de départ.
- Mesurer le gain de la compression des heures closes de l'archive sur les flux réels : environ
  la moitié sur un flux simulé ; la compression est en service depuis le 6/11.

Sources des prix : relevés du 6/11/2026, à revérifier au moment de commander (comparatifs
Findstack et Bitdoze pour Hetzner et Contabo, annonce Raspberry Pi du 2/11/2026, revendeur
TinyTronics pour l'Orange Pi 5 Plus 16 Go).
