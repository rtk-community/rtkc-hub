# Installer le hub à la maison

Le hub peut tourner chez vous, sur un PC, derrière votre box internet. Cette
page ne dit que ce que le dépôt permet d'affirmer. Pour un service ouvert au public, le dépôt
recommande plutôt un serveur loué : [Installer le hub sur un VPS](installer-hub-vps.md).

## 1. Le matériel

| | Petit réseau (100 bases) | Nominal (1 500 bases) | Optimal |
| --- | --- | --- | --- |
| Processeur (x86, 64 bits) | 4 cœurs | 8 cœurs | 16 cœurs réels |
| Mémoire | 8 Go | 32 Go | 64 Go |
| Disque | SSD de 250 Go | SSD NVMe de 1 To | SSD NVMe de 4 To |

Ce qui est mesuré, et ce qui est seulement calculé : [README, configuration de la machine](../../README.md#configuration-de-la-machine).
Le Raspberry Pi est réservé à la Station : il n'est pas prévu pour le hub.

Règles du dépôt :

- **câble réseau** plutôt que Wi-Fi ;
- **un SSD** pour le hub, jamais une carte mémoire : sa base de données écrit sans arrêt ;
- une **horloge** fiable (accès à l'heure par internet garanti) ;
- un **onduleur** : quand le hub s'arrête, tout le réseau s'arrête.

## 2. Pas à pas

1. **Préparez la machine** avec une installation neuve de **Debian 13** ou **Ubuntu 24.04** en 64 bits.

2. **Réservez l'adresse locale** de la machine dans votre box (« réservation DHCP » ou « bail
   statique »). Le hub publie son écran d'administration sur cette adresse : elle ne doit pas
   changer.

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
   sudo bash installer-debian.sh
   ```

   Le serveur météo est téléchargé en dernier, météo éteinte. Pour ne pas le télécharger :
   `sudo HUB_METEO=off bash installer-debian.sh`. Le moteur de la station virtuelle (VBS) est ensuite compilé, éteint lui
   aussi, si la machine a au moins 1,8 Go de mémoire ; `HUB_VBS=off` le refuse de la même façon.

5. **Choisissez le mot de passe `admin`** quand il est demandé (10 caractères au moins ; vide =
   tiré au hasard et affiché **une seule fois** à la fin : notez-le).

6. **Confirmez le pare-feu** : ouvrez une deuxième session SSH sans fermer la première, puis
   répondez « o ». Sans réponse en 2 minutes, le pare-feu est retiré tout seul.

7. **Attendez** : plusieurs minutes la première fois (construction des programmes sur place ;
   durée non mesurée).

8. **Ouvrez le back-office** depuis un ordinateur de la maison, à l'adresse affichée à la fin
   (par exemple `http://192.0.2.10/`). Il n'est joignable que depuis le réseau local.

Source : `deploy/install.sh`, `.env.example` (`HUB_LAN_ADDR`, `HUB_HTTP_PORT`),
`docs/manuel/fr/manuel.md` § 2.

**Sur un PC Windows**, le script `deploy/install.ps1` installe la même pile avec Docker Desktop,
mais il est fait **pour essayer**, pas pour le service : le back-office y est sur le port 8080 et
WireGuard y est désactivé. Source : `deploy/install.ps1` (en-tête).

## 3. Ce qui est ouvert, et à qui

Le pare-feu posé par le script refuse tout ce qui entre, sauf :

| Port | Pour quoi | Depuis |
| --- | --- | --- |
| SSH | administrer la machine | réseau local |
| 80 | écran d'administration | réseau local seulement |
| 8443 | HTTPS des Stations | réseau local et tunnel WireGuard |
| 2101 | caster NTRIP | réseau local et tunnel ; internet seulement si vous le demandez |
| UDP 51820 | tunnel WireGuard | partout (c'est son rôle) |

Pour voir ce qui est ouvert, et pourquoi :

```bash
sudo rtkc-pare-feu etat
```

Source : `docs/manuel/fr/manuel.md` § 2 (Pare-feu), `deploy/pare-feu/rtkc-pare-feu`.

## 4. La box : ouvrir des ports

Tant que vos bases et vos rovers sont **dans la maison**, il n'y a rien à ouvrir sur la box.

Pour des **Stations éloignées** (le cas courant) : elles passent par le tunnel chiffré
WireGuard, actif par défaut.

1. Donnez à votre box un **nom** joignable depuis internet, et écrivez-le dans le fichier `.env`
   du hub : `WG_ENDPOINT=hub.exemple.fr:51820`.
2. Dans la box, **redirigez le port UDP 51820** vers l'adresse locale du hub.
3. Relancez : `docker compose up -d backoffice`.

Pour servir des **rovers sur internet** en HTTPS (port 443), suivez
[`docs/exploitation/mise-en-service-casters-publics.md`](../exploitation/mise-en-service-casters-publics.md)
avec `--cas maison`. Dans la box :

1. réservation DHCP de la machine (étape 2 plus haut) ;
2. redirection de **TCP 443** et **TCP 80** vers l'adresse locale du hub (et **TCP 2101**
   seulement si vous voulez aussi le NTRIP en clair) ;
3. **pas de « DMZ »** (elle exposerait toute la machine), **pas d'UPnP** pour ces ports ;
4. si la box utilise déjà le port 80 ou 443 pour son administration à distance, retirez-le-lui.

Beaucoup de box ne savent pas joindre leur propre adresse depuis la maison : un contrôle lancé de
chez vous peut voir les ports fermés à tort. Seul un contrôle **depuis l'extérieur** fait foi (un
portable relié à la 4G d'un téléphone, pas à la box).

Demandez **l'accord de la personne responsable** avant toute ouverture réelle sur la box, tout nom de
domaine et tout certificat de production.

Source : `docs/exploitation.md` (Tunnel WireGuard), `.env.example` (`WG_ENDPOINT`),
`docs/exploitation/mise-en-service-casters-publics.md` § 3.b et § 5, `AGENTS.md` § 5.

## 5. L'adresse de la box qui change

- **Adresse partagée (CGNAT).** Regardez l'adresse publique sur la page d'état de la box. Si elle
  commence par `100.64` à `100.127`, elle est **partagée** avec d'autres clients de l'opérateur :
  **aucune redirection de port ne marchera**. Demandez à l'opérateur une adresse IPv4 dédiée
  (souvent gratuite sur demande), ou choisissez un VPS.
- **Adresse qui change.** Le dépôt conseille une **adresse fixe** (option chez certains
  opérateurs). Avec une adresse qui change malgré tout, le nom doit suivre l'adresse (« DNS
  dynamique ») : c'est **hors de la procédure du dépôt**, qui ne fournit rien pour cela.
- **Adresse locale.** Elle est tenue fixe par la réservation DHCP (étape 2).

Source : `docs/exploitation/mise-en-service-casters-publics.md` § 1 et § 2.

## 6. Les coupures de courant

Ce que le dépôt prévoit :

- **Chien de garde** : sur une installation sans `--vps`, le script règle le système pour que la
  machine **redémarre seule** si elle se fige.
- **Redémarrage des services** : chaque service du hub est réglé pour repartir de lui-même
  (`restart: unless-stopped`), et Docker démarre avec la machine.
- **Onduleur** : recommandé pour le hub. Quand le hub tombe, ce sont les flux de tout le réseau
  qui s'arrêtent.
- **Horloge** : un module RTC avec pile garde l'heure juste avant que la machine retrouve
  internet. L'heure compte : le script installe la synchronisation horaire, « indispensable pour
  mesurer la latence des flux ».
- **Copies** : la base de données est copiée chaque nuit à 02:30 dans le dossier `backups`
  (gardées 14 jours). Recopiez de temps en temps, **hors de la machine** : `backups`, le fichier
  `.env` (il contient des secrets : jamais dans un dossier partagé), `data/tls` et la clé de
  signature des mises à jour des Stations.

Ce que le dépôt **ne précise pas** : le comportement du hub après une coupure franche en pleine
écriture, et la durée d'autonomie d'onduleur à prévoir.

Source : `deploy/install.sh` (chien de garde, synchronisation horaire), `docker-compose.yml`,
`docs/materiel/micro-ordinateurs.md`, `docs/manuel/fr/guide-proprietaire.md` (Les sauvegardes).

## 7. Ce qui est éteint par défaut

- **Caster ouvert à internet** : le port 2101 reste limité au réseau local et au tunnel tant que
  `PARE_FEU_CASTER_INTERNET=1` n'est pas dans `.env`.
- **Frontal public** (HTTPS sur 443, certificat).
- **Ginan**, **station virtuelle VBS** (`VBS_ENABLE=0`).
- **Enregistrement des mesures des bases** : sans lui, pas de fichiers RINEX ni de post-traitement
  pour les rovers. Il s'allume dans Vigie, Système › Données.
- **Firmware des récepteurs à distance** (`HUB_RECEIVER_FIRMWARE`).
- **Configuration des Decipede par le hub** (`HUB_DECIPEDE`) : une Decipede se branche comme une base NTRIP ordinaire.
- **Copie chiffrée** : inactive sans `data/backup/recipients.txt`.
- **Envois d'alertes** (courriel, Telegram, webhook) et **« Demander à l’assistant IA »** (sans clé
  d'API).
- **Validation automatique des nouvelles Stations**.
- Les fonctions des guides [page d'état publique](fonction-page-etat-publique.md),
  [météo GNSS](fonction-meteo-gnss.md) et [comptes des rovers](fonction-comptes-rovers.md).

Source : `deploy/pare-feu/rtkc-pare-feu`, `.env.example`, `docker-compose.yml`,
`deploy/install.sh`, `docs/exploitation.md`, `docs/manuel/fr/manuel.md` § 4.
