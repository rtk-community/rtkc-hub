# Installer le hub sur un serveur loué (VPS)

Un **VPS** est une machine virtuelle louée au mois chez un hébergeur. Le dépôt recommande ce choix
pour le hub : tout le calcul se fait sur ce serveur, et les bases n'ont qu'à envoyer leur flux.

Ce guide suit le script d'installation `deploy/install.sh` avec l'option `--vps`.

## 1. Ce qu'il vous faut

- Un VPS **x86-64** avec une installation neuve de **Debian 13** ou **Ubuntu 24.04**.
- Un accès **SSH** à ce serveur (l'hébergeur vous le donne à la commande).
- L'**adresse publique** du serveur. Vérifiez chez l'hébergeur qu'elle est **fixe** : elle ne doit
  pas changer au redémarrage.
- Facultatif, pour servir les rovers en HTTPS : **deux noms** de domaine (par exemple
  `caster.exemple.fr` et `api.exemple.fr`) et une **adresse de courriel** de contact pour
  Let's Encrypt (voir l'étape 8).

Source : `deploy/install.sh` (en-tête), `docs/exploitation/mise-en-service-casters-publics.md` § 1.

## 2. Quelle taille de serveur

Les mesures du dépôt (machine d'essai à 2 processeurs virtuels) :

- pour 30 bases, le hub entier occupe environ **0,3 cœur** et **315 Mo** de mémoire ;
- il faut compter en plus **1 à 2 Go** de mémoire pour la base de données ;
- le **disque** dépend surtout de l'archive des flux (éteinte par défaut, voir plus bas) :
  environ 145 Mo par base et par jour, deux fois moins avec la compression.

Recommandation du dépôt **si vous voulez aussi Ginan** (calcul de corrections régionales) :

| Réseau | Serveur | Disque |
| --- | --- | --- |
| Démarrage : jusqu'à 50 bases | 8 processeurs virtuels, 16 Go | 160 Go |
| Réseau régional : jusqu'à 150 bases | 16 processeurs virtuels, 32 Go | 320 Go et un volume pour l'archive |

Sans Ginan, comptez **4 cœurs, 8 Go et 250 Go de SSD** jusqu'à 100 bases, et **8 cœurs, 32 Go et 1 To de NVMe** pour 1 500 bases
(objectif calculé, pas encore prouvé) :
[README, configuration de la machine](../../README.md#configuration-de-la-machine). Le script crée un
fichier d'échange (swap) de 2 Go si la machine a moins de 3,5 Go de mémoire, pour la
compilation.

Un VPS se redimensionne en quelques minutes : le dépôt conseille de commencer petit, d'observer,
puis d'ajuster. Exemples d'offres et prix (relevés de novembre 2026, à revérifier) :
[`docs/deploiement-vps.md`](../deploiement-vps.md) § 3.

Source : `docs/deploiement-vps.md` § 1 à 3, `deploy/install.sh` (étape 3).

### Réserver des places pour les bases et les rovers

Le profil public démarre avec un cœur et 256 Mio. Avant d'augmenter le nombre
de liaisons, vérifiez la mémoire et le processeur disponibles. Dans `.env`,
vous pouvez régler les quatre valeurs suivantes.

| Réglage | Valeur initiale | Effet |
| --- | --- | --- |
| `HUB_FRONTAL_CPUS` | `1` | Nombre entier de cœurs et de processus nginx, de 1 à 64 |
| `HUB_FRONTAL_MEMORY` | `256m` | Mémoire maximale du conteneur |
| `HUB_FRONTAL_CONNECTIONS` | `4096` | Connexions nginx par processus, de 256 à 65 472 |
| `HUB_FRONTAL_WEB` | vide | Connexions web simultanées pour tous les processus, par protocole |

Un flux NTRIP chiffré consomme quatre connexions nginx, en comptant les liaisons
internes. Gardez une marge pour le web, les fichiers et les arrivées simultanées.
Au démarrage, le frontal exige au moins 64 fichiers ouverts disponibles en plus
des connexions par processus. Compose fixe la limite à 65 536 par processus.

Par défaut, le web reçoit un seizième du nombre de connexions par processus,
soit 256 places HTTPS partagées entre l'API et les pages, et autant en HTTP.
Vous pouvez fixer ce plafond entre une place et un douzième de ce nombre.
Quand le quota est atteint, le frontal ferme les nouvelles liaisons web du
protocole concerné. Les connexions NTRIP ont leur propre destination.

Ces plafonds s'appliquent après l'aiguillage. Les connexions qui n'ont pas encore
fourni le nom demandé peuvent temporairement occuper des places. La lecture
initiale attend au plus cinq secondes. La capacité réelle dépend aussi de la
mémoire, de la répartition des connexions entre processus et du trafic.

### Heure des sauvegardes

Le Hub utilise `Europe/Paris` par défaut, y compris si votre ancien fichier `.env`
ne contient aucun fuseau. Pour choisir une autre zone, inscrivez par exemple
`HUB_TIMEZONE=America/Toronto` dans `.env`, sans guillemets. L'installation
conserve le fuseau du serveur. L'heure des conteneurs suit le réglage à leur
recréation. Les minuteries de maintenance et de sauvegarde chiffrée reçoivent
le fuseau à leur installation. Modifier seulement `.env` ne réécrit pas les
minuteries déjà installées.

La sauvegarde SQL vise 02 h 30 locales. Lors du saut d'une heure au printemps,
elle peut passer à 03 h 30. Si l'heure se répète, la copie complète du même
créneau est conservée. Le chiffrement programmé à 03 h 15 peut donc encore
prendre la copie précédente le jour du saut. Les archives RTCM gardent leurs
dates UTC, comme les calculs de conservation du Hub.

## 3. Pas à pas

1. **Déposez votre clé SSH** sur le serveur (recommandé). Sans clé, l'option qui interdit les
   mots de passe SSH ne s'appliquera pas.

2. **Connectez-vous** au serveur depuis votre ordinateur :

   ```bash
   ssh utilisateur@192.0.2.10
   ```

3. **Récupérez l’installateur.** Exécutez chaque commande séparément dans la même session SSH.
   En cas d’erreur, arrêtez-vous.

   ```bash
   sudo apt-get update
   ```

   ```bash
   sudo apt-get install -y curl ca-certificates
   ```

   ```bash
   curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/installer-debian.sh
   ```

4. **Installez la version publiée.** L’installateur vérifie la signature et l’empreinte de l’archive.
   Si aucune version compatible n’est publiée, attendez sa publication. Après une coupure,
   relancez la même commande.

   ```bash
   sudo bash installer-debian.sh --vps
   ```

   Options possibles, à ajouter à la même ligne :

   | Option | Effet |
   | --- | --- |
   | `--ssh-cles-seules` | SSH par clé seulement (seulement si une clé est déjà en place, sinon un avertissement) |
   | `--ginan` | démarre aussi Ginan (demande 16 Go de mémoire au palier de départ ; avertissement sous 12 Go) |
   | `--nom-ntrip=… --nom-api=… --courriel-acme=…` | frontal public en HTTPS (étape 8) ; les trois ensemble |
   | `--sans-pare-feu` | ne pose pas le pare-feu de la machine (déconseillé) |

5. **Choisissez le mot de passe du compte `admin`** quand le script le demande : 10 caractères au
   moins, saisis deux fois. Laissez vide pour qu'il soit tiré au hasard. Un mot de passe tiré au
   hasard est **affiché une seule fois**, à la fin : notez-le. Il est ensuite retiré du fichier
   de réglages `.env`.

6. **Confirmez le pare-feu.** Le script pose un pare-feu qui refuse tout ce qui entre, sauf le
   nécessaire. Pour ne pas vous enfermer dehors, il le retire tout seul au bout de **2 minutes**
   si vous ne confirmez pas. Ouvrez alors une **deuxième** session SSH (sans fermer la première) ;
   si elle marche, répondez « o » dans la première.

7. **Attendez la fin.** Le script construit les programmes sur place, puis démarre tout. Cela prend
   plusieurs minutes la première fois ; la durée exacte n'est **pas mesurée**. À la fin, il affiche l'état des services, l'adresse du caster
   (port 2101) et la façon d'ouvrir le back-office.

8. **Facultatif : servir les rovers en HTTPS.** Créez d'abord, chez le fournisseur de votre nom
   de domaine, deux enregistrements **A** qui pointent sur l'adresse publique du serveur. Puis :

   ```bash
   cd /opt/rtkc-hub
   ```

   ```bash
   sudo ./deploy/install.sh --vps --nom-ntrip=caster.exemple.fr --nom-api=api.exemple.fr --courriel-acme=contact@exemple.fr
   ```

   Le hub obtient alors un certificat Let's Encrypt (donner l'adresse de courriel vaut acceptation
   des conditions de Let's Encrypt). Les rovers se connectent en NTRIP chiffré sur le port 443, et
   l'application web du rover est servie à `https://api.exemple.fr/rover`. Une procédure plus
   prudente, avec un contrôle à blanc et un certificat d'essai d'abord, est dans
   [`docs/exploitation/mise-en-service-casters-publics.md`](../exploitation/mise-en-service-casters-publics.md).
   **Demandez l'accord de la personne responsable** pour toute mise en service réelle (nom de
   domaine, certificat de production).

Source : `deploy/install.sh`, `docs/deploiement-vps.md` § 4, `docs/manuel/fr/manuel.md` § 2.

## 4. Ouvrir le back-office

Sur un serveur loué, l'écran d'administration n'est **jamais publié sur internet**. Il n'écoute
que sur la machine elle-même (`127.0.0.1:8080`). Pour l'ouvrir, passez par un tunnel SSH :

1. Sur votre ordinateur :

   ```bash
   ssh -L 8080:127.0.0.1:8080 utilisateur@192.0.2.10
   ```

2. Laissez cette fenêtre ouverte, puis ouvrez `http://127.0.0.1:8080/` dans votre navigateur.
3. Connectez-vous avec `admin` et le mot de passe de l'étape 5.
4. Activez la **double authentification** de votre compte (menu Comptes).

Le port 8443 reste ouvert à internet pour les Stations, mais il refuse toute connexion de compte qui
ne vient pas du tunnel WireGuard.

Hub installé avant cette version : le pare-feu fermait ce port malgré l'annonce de l'installateur, et
une Station distante ne pouvait pas demander son appairage. Relancez `sudo ./deploy/install.sh --vps`,
ou vérifiez que `.env` contient `HUB_TLS_ADMIN=vpn` (sinon ajoutez-le, puis lancez
`docker compose up -d backoffice`), ajoutez ensuite `PARE_FEU_TLS_INTERNET=1`, et lancez dans le dossier du
hub `sudo python3 deploy/pare-feu/rtkc-pare-feu installer` (la mise à jour du hub ne remplace pas l'outil
déjà installé).

Mot de passe perdu : sur le serveur, dans le dossier du hub,
`docker compose exec backoffice hubctl reset-password admin`.

Source : `deploy/install.sh` (étape 4 ter et fin), `docs/deploiement-vps.md` § 4,
`docs/manuel/fr/manuel.md` § 12.

## 5. Le pare-feu de l'hébergeur

En plus du pare-feu posé par le script, la plupart des hébergeurs ont un pare-feu dans leur
console web. Autorisez en entrée :

| Port | Pour quoi | Depuis |
| --- | --- | --- |
| TCP 22 | SSH | de préférence vos seules adresses |
| TCP 443 et TCP 80 | rovers en HTTPS et certificat (seulement avec l'étape 8) | partout |
| TCP 2101 | NTRIP en clair (bases et rovers) | partout, si vous le voulez |
| TCP 8443 | HTTPS des Stations : appairage, réglages, télémétrie | partout |
| UDP 51820 | tunnel WireGuard des Stations | partout |

Tout le reste reste fermé. Sur un serveur loué, le script ouvre SSH de partout, le caster (2101) et
l'HTTPS des Stations (8443) à internet dans le pare-feu de la machine.

Source : `docs/exploitation/mise-en-service-casters-publics.md` § 3.a,
`deploy/pare-feu/rtkc-pare-feu` (règles du hub), `deploy/install.sh` (étape 4 ter).

## 6. Après l'installation

Ouvrez le dossier créé par l’installateur.

```bash
cd /opt/rtkc-hub
```

- **Mise à jour du hub** : dans le dossier du hub, `sudo ./deploy/update.sh`. Il fait d'abord une
  copie de la base de données, puis récupère le code, reconstruit et redémarre. Un hub installé
  depuis une version publiée passe à la dernière version publiée, jamais à `main`.
- **Copies de la base** : chaque nuit à 02:30, dans le dossier `backups`, gardées 14 jours.
- **Copie chiffrée** (recommandée) : créez une paire de clés `age` sur **votre** ordinateur, puis
  déposez la clé publique dans `data/backup/recipients.txt` sur le serveur. Mode d'emploi :
  [`docs/exploitation.md`](../exploitation.md), « Sauvegarde chiffrée ».
- **Venir d'un ancien hub** : trois choses doivent passer telles quelles (`data/tls/`, la clé de
  publication `data/updates/signing.key*`, la clé WireGuard), sinon chaque Station est à
  reprendre à la main : [`docs/deploiement-vps.md`](../deploiement-vps.md) § 4, point 4.
- **Relier les Stations** : voir Installer une Station.

Source : `deploy/update.sh`, `deploy/backup.sh`, `docs/exploitation.md` (Sauvegardes),
`docs/deploiement-vps.md` § 4.

## 7. Ce qui est éteint par défaut

Rien de ceci ne s'allume tout seul après l'installation :

- **Frontal public** (HTTPS sur 443, certificat) : seulement avec `--nom-ntrip`, `--nom-api` et
  `--courriel-acme`.
- **Ginan** : seulement avec `--ginan`, puis à activer aussi dans le hub (Réseau › SSR et PPP › Ginan).
- **SSH par clé seule** : seulement avec `--ssh-cles-seules`.
- **Enregistrement des mesures des bases** : sans lui, pas de fichiers RINEX ni de post-traitement
  pour les rovers. Il s'allume dans Vigie, Système › Données.
- **Station virtuelle VBS** (`VBS_ENABLE=0`).
- **Mise à jour à distance du firmware des récepteurs** (tant que `HUB_RECEIVER_FIRMWARE=on`
  n'est pas dans `.env`).
- **Configuration des Decipede par le hub** (`HUB_DECIPEDE`) : une Decipede se branche comme une base NTRIP ordinaire.
- **Copie chiffrée** : inactive tant que `data/backup/recipients.txt` n'existe pas.
- **Envois d'alertes** par courriel, Telegram ou webhook : vides tant que vous ne les réglez pas.
- **« Demander à l’assistant IA »** : inactif sans clé d'API.
- **Double authentification obligatoire** (`HUB_MFA=optional` par défaut).
- **Validation automatique des nouvelles Stations** : désactivée ; chaque demande attend un
  administrateur.
- Les fonctions décrites dans les guides [page d'état publique](fonction-page-etat-publique.md),
  [météo GNSS](fonction-meteo-gnss.md) et [comptes des rovers](fonction-comptes-rovers.md).

Source : `deploy/install.sh`, `.env.example`, `docker-compose.yml`, `docs/exploitation.md`
(API des stations), `docs/manuel/fr/manuel.md` § 2, § 4 et § 12.

## 8. Ce que le dépôt ne précise pas

- La durée de la construction sur un VPS.
- La taille minimale d'un VPS sans Ginan.
- Les mesures de Ginan sur un vrai serveur : elles restent à faire.
- Rien n'a encore été essayé avec un vrai nom de domaine, un vrai certificat Let's Encrypt ou le
  pare-feu d'un vrai hébergeur.

Source : `docs/deploiement-vps.md` § 2 et § 5,
`docs/exploitation/mise-en-service-casters-publics.md` § 7.
