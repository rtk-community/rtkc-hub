# Manuel de RTKC Hub et de RTKC Station

Version du 8 décembre 2026. Ce manuel couvre tout le système : le hub (caster NTRIP, back-office,
moteur GNSS), la station (RTKC Station) et les API pour les stations, les
rovers et les développeurs. Il est aussi lisible dans le back-office : bouton **Aide**, en haut à droite.
La prise en main sans jargon est le guide du propriétaire, affiché au début de cette page Aide.
Les adresses des exemples (`192.0.2.10`, `192.168.1.42`) sont fictives : mettez celles de votre
installation.

<a id="sommaire"></a>
## Table des matières

1. [Présentation](#presentation)
2. [Installation et mise à jour du hub](#installation)
3. [Le back-office : prise en main](#prise-en-main)
4. [Bases](#bases)
5. [Signal des bases : ciel et flux RTCM](#monitoring)
6. [Position absolue d'une base (levé)](#position-absolue)
7. [Rovers, sessions et modération](#rovers)
8. [Caster, sourcetable, relais et TLS](#caster)
9. [Calculs GNSS : PPP, SSR, contrôle par les voisines](#moteur)
10. [Station virtuelle (VBS)](#vbs)
11. [Alertes, rapports, statistiques et serveur](#alertes)
12. [Comptes, rôles et comptes IA](#comptes)
13. [Recherche](#recherche)
14. [RTKC Station](#station)
15. [API des stations (documents 1 à 15)](#api-stations)
16. [API des rovers et des développeurs](#api-rovers)
17. [Exploitation : sauvegardes, journaux, ANTEX, essais](#exploitation)
18. [Dépannage](#depannage)
19. [Glossaire](#glossaire)
20. [Fenêtres de maintenance (banc d'endurance)](#fenetres-maintenance)
21. [Contrôle de bascule (place disque, relevés, comparaison)](#controle-bascule)
22. [Sécurité des pages (politique de contenu)](#securite-des-pages)
23. [Conservation des données](#conservation-des-donnees)

---

<a id="presentation"></a>
## 1. Présentation

RTKC Hub sert à faire tourner un réseau de bases GNSS RTK sur un serveur à soi, autour d'un
caster NTRIP écrit par le projet (voir les [remerciements](#remerciements)). Il réunit :

- le **caster** (écrit en C23 par le projet, dossier `caster/` du dépôt) : il reçoit les flux des
  bases et les sert aux rovers. La base virtuelle `NEAR` (base la plus proche de la position
  envoyée) est en service ; la station virtuelle `VBS` est expérimentale, éteinte par défaut ;
- le **back-office** : API, interface web, alertes, sessions, statistiques, configuration du
  caster. Celui qu'installe `deploy/install.sh` est le **hub C** (programmes en C23 de
  `c/rtkc-hub`, construits par `deploy/docker/hub.Dockerfile`). L'ancien programme **Rust**
  (`crates/hub`) n'est plus installé : il reste dans le dépôt comme référence de comparaison
  pendant la migration. Les mentions « Disponible avec le hub C » qui restent dans quelques pages
  de ce manuel concernent une ancienne installation qui tournerait encore avec le hub Rust ;
- le **contrôle qualité** `gnss-qc` : latence, satellites, bandes, messages, position, score santé,
  ciel et suite des messages de chaque base suivie ;
- le **moteur GNSS** : PPP-AR temps réel des bases, combinaison de flux SSR, contrôle par lignes de
  base RTK avec les voisines, ajustement du réseau, atmosphère régionale, levé absolu ;
- le **relais transformateur** : réécriture des messages 1005/1006, filtrage, publication `…_C` ;
- **RTKC Station** : le logiciel de base GNSS (un seul programme, toutes les fonctions d'origine) qui
  relie un ou plusieurs récepteurs au caster et dialogue avec le hub.

Schéma :

```
Bases (RTKBase, RTKC Station)     ──NTRIP / WireGuard──▶ Caster ──NTRIP──▶ Rovers (NEAR, VBS)
                                                            │
                         back-office · gnss-qc · gnss-ppp · gnss-ssr · relais
                                                            │
                                                     PostgreSQL 19
```

Le hub tourne sur un serveur ou un PC (Debian 13 ou Ubuntu 24.04), dans Docker. Toute la pile démarre seule et
se relance après une coupure. Processeur, mémoire et disque conseillés : `README.md`,
« Configuration de la machine » (dépôt du projet). Micro-ordinateur d'une base : `docs/materiel/micro-ordinateurs.md`.

---

<a id="installation"></a>
## 2. Installation et mise à jour du hub

### Installation

```bash
sudo apt-get update
```

```bash
sudo apt-get install -y curl ca-certificates
```

```bash
curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/installer-debian.sh
```

```bash
sudo bash installer-debian.sh
```

Sur une installation neuve de Debian 13 ou Ubuntu 24.04, ce script met le système à jour après votre accord, télécharge la dernière
version publiée, vérifie sa signature et lance `deploy/install.sh` dans `/opt/rtkc-hub`. Après un
redémarrage ou une coupure, relancez la même commande. Sans version publiée, attendez la publication. Détails :
[`docs/exploitation.md`](../../exploitation.md#installation-sur-une-debian-13-neuve).

`deploy/install.sh` installe Docker, la synchronisation horaire, les mises à jour de sécurité et WireGuard,
génère les secrets dans `.env`, télécharge le fichier d'antennes de l'IGS (`data/antex/igs20.atx`),
construit les images, démarre la pile et affiche l'adresse du
back-office et le mot de passe `admin`.

| Service | Port | Rôle |
| --- | --- | --- |
| caster | 2101/tcp | NTRIP v1/v2 ; `NEAR` en service ; `VBS` expérimental, éteint par défaut |
| backoffice | 80/tcp, 8443/tcp | interface, API, `/health`, `/metrics` ; HTTPS de l'API des stations |
| WireGuard | 51820/udp | tunnel des bases vers le caster (10.88.0.1) |
| qc, transform, ppp, ssr, db, backup, host | — | services internes |

### Mise à jour

```bash
cd /opt/rtkc-hub       # ou le dossier où le hub a été cloné
```

```bash
sudo ./deploy/update.sh
```

Sauvegarde de la base de données, récupération du code, reconstruction, migrations, redémarrage.
Utilisez cette commande sur un Hub installé depuis une version publiée. Si vous suiviez une branche,
[revenez d’abord aux versions publiées](../../exploitation.md#mises-à-jour).
Sans nouveau code : « Déjà à jour », rien n'est coupé. **N'éteignez pas et ne redémarrez pas la
machine pendant ce temps** ; après une coupure, relancer la même commande.
Les commandes `docker compose` se lancent **depuis le dossier du hub**.

### Pare-feu

Posé par l'installation (hub et Station), sauf `--sans-pare-feu`. **Tout ce qui entre est refusé,
sauf ce dont le service a besoin ; tout ce qui sort reste permis** (casters amont, mises à jour, NTP,
DNS). Les règles (nftables, un seul fichier commenté : `/etc/rtkc/pare-feu.nft`, l'ancien dossier reste lu tant que le nouveau n'existe pas) sont générées
depuis la configuration réelle (`.env`, `station.toml`) et régénérées quand elle change.

| Machine | Ouvert | Depuis |
| --- | --- | --- |
| Hub | SSH (port de sshd) ; administration (80) | réseau local déclaré |
| Hub | HTTPS des stations (8443), caster (2101) | réseau local et tunnel WireGuard ; internet seulement si l'installation l'a demandé, comme sur un serveur loué (`PARE_FEU_CASTER_INTERNET=1`, `PARE_FEU_TLS_INTERNET=1` ; 8443 y refuse les comptes hors du tunnel) |
| Hub | WireGuard (UDP 51820) | partout (c'est son rôle) |
| Station | SSH, interface (8080), sorties locales configurées (5016…), relais du récepteur (8091), SNMP s'il est réglé | réseau local déclaré (l'interface aussi par le tunnel du hub) |

Plus : ICMP utile (ping limité, messages indispensables à IPv6), réponses aux connexions établies,
DHCP. Les règles valent en IPv4 et en IPv6. Docker contourne le pare-feu de la machine pour les
ports qu'il publie : le hub filtre aussi les connexions vers les conteneurs, avant les règles de
Docker.

- `sudo rtkc-pare-feu etat` : ce qui est ouvert et pourquoi, adresses bloquées ;
- `sudo rtkc-pare-feu appliquer` : applique avec **retour automatique en 2 minutes** si vous ne
  confirmez pas (ouvrez une deuxième session SSH pour vérifier, puis répondez « o ») ; votre session
  SSH en cours n'est jamais coupée ;
- `sudo rtkc-pare-feu couper` : retire tout (dépannage).

L'ancien nom de la commande reste un lien vers `rtkc-pare-feu` (ancien nom accepté).

**Détection** : une adresse qui essaie plus de 10 ports fermés par minute est un balayage ; si elle
n'est pas du réseau local, elle est bloquée une heure ; sinon, alerte seulement. Sur le hub, les
ports **pièges** 23, 445, 3389 et 5900 (aucun service n'y répond) donnent une alerte « appareil
suspect sur le réseau local » à la moindre tentative. Alertes : onglet Alertes du hub (et
courriel), Diagnostics de la Station.

### Réglages principaux (`.env`)

| Variable | Rôle |
| --- | --- |
| `HUB_AUTH` | `on` (défaut) : connexion par compte. `off`, choix explicite pour un réseau d'essai isolé : administrateur sans mot de passe pour le réseau local déclaré seulement (jamais le tunnel ni Docker), alerte et bandeau rouge ; refusé avec le profil `public` |
| `HUB_ADMIN_NETWORKS` | réseau local déclaré pour `HUB_AUTH=off` (défaut : RFC 1918) |
| `HUB_LAN_ADDR` | adresse locale de la machine, seule adresse où sont publiés l'administration et 8443 (écrite par l'installation ; sans elle, la machine seule) |
| `HUB_ALLOWED_HOSTS`, `HUB_ALLOWED_ORIGINS` | noms d'hôte et origines de navigateur acceptés en plus des adresses IP (protection contre les pages web étrangères) |
| `CASTER_BIND` | adresse du caster NTRIP (défaut : toutes ; le pare-feu le limite au réseau local et au tunnel) |
| `REF_FRAME` | repère écrit avec la première position d'une base : `ETRF2000` (RGF93 v2b, défaut) ou `ITRF2020`. Le changer ne change pas les bases qui ont déjà une position |
| `SSR_RESERVED_ACCOUNTS` | comptes NTRIP externes que le hub ne doit jamais utiliser (ex. `basegnss`) |
| `SSR_TLS_CA_FILE` | autorité de certification supplémentaire pour un caster SSR en TLS |
| `PPP_SYSTEMS` | constellations du PPP des bases (défaut `G,E`) |
| `PPP_SILENT_AFTER_S` | alerte quand une base suivie en PPP n'a plus de solution neuve depuis ce nombre de secondes (défaut `1800`, soit 30 minutes) |
| `PPP_SSR_SAT_PCV` | `1` : le PPP en direct des bases applique aussi la variation du centre de phase des antennes de satellite (à l'essai, défaut `0`) ; les levés l'appliquent toujours quand la table d'antennes la donne |
| `ALERT_WEBHOOK_URL`, `TELEGRAM_BOT_TOKEN`, `TELEGRAM_CHAT_ID`, `SMTP_URL`, `SMTP_FROM` | envois des alertes (voir [§ 11](#alertes)) |
| `HUB_TLS_SANS` | adresses du certificat HTTPS de l'API des stations |
| `RETENTION_DAYS` | conservation des données détaillées (sessions, alertes résolues, signalements…) ; défaut : 30 jours |
| `HUB_SOURCE_URL` | adresse du code source de la version servie, à changer si vous modifiez le hub (voir [§ 24](#remerciements)) ; `https` seulement, défaut : le dépôt public du projet |
| `HUB_ARCHIVE_DAYS` | jours gardés des mesures des bases, pour le RINEX et le PPK des rovers ; défaut : 0, c'est-à-dire **rien d'enregistré**. Le réglage de Vigie l'emporte (Système › Données, « Enregistrement des mesures des bases », voir [§ 16](#enregistrement-bases)) |
| `HUB_DECIPEDE` | configuration et télémétrie des Decipede par le hub : `off` (défaut, pas encore proposées) ou `on` (voir [Brancher une Decipede](#decipede)) |

---

<a id="prise-en-main"></a>
## 3. Le back-office : prise en main

Ouvrir `http://<adresse du hub>/` et se connecter (compte `admin` créé à l'installation).

- **Navigation** : sept groupes en haut, et sous eux les pages du groupe ouvert :
  **Accueil** (Vue d'ensemble) · **Bases** (Liste, Signal des bases, Modération, Appairages, Banc,
  Rapports de qualité) · **Rovers** (Connectés, Carte, Modération, Appareils et applications) · **Alertes**
  (Alertes, Rapports, Seuils et escalade) · **Statistiques** · **Réseau** (Caster, Sessions, Transformations, VBS,
  SSR et PPP, Météo et ionosphère) · **Système** (Serveur, Mises à jour, Casters publics, Pages publiques, Disques,
  Comptes, Assistant IA). **Mon compte** (rôle, notifications, mot de passe) s'ouvre en cliquant sur son nom, en
  haut à droite. Les adresses des pages n'ont pas changé : un ancien lien ou favori ouvre la même
  page. Le rôle « propriétaire » ne voit que ses bases.
- **Thème** : bouton ◐ (automatique, clair ☀, sombre ☾), mémorisé par le navigateur.
- **Langue** : bouton **EN / FR**. L'interface est en français ou en anglais ; les messages venus
  du serveur (alertes) restent en français.
- **Taille du texte** : boutons A− / A+.
- **Recherche** : champ en haut, ou touche `/` (voir [Recherche](#recherche)).
- **Temps réel** : le voyant « temps réel » indique la liaison WebSocket ; les compteurs et les
  alertes se mettent à jour sans recharger.

---

<a id="bases"></a>
## 4. Bases

### Liste et fiche

**Bases › Banc** (récepteurs sur une même antenne) : sous le tableau des positions, **Comparaison
des récepteurs** met les bases du banc côte à côte (flux, score, satellites par constellation, C/N0,
sauts de cycle, latence, écart de position), avec des barres par constellation, les positions en
cible (cercle de 5 cm) et la latence et les satellites sur une heure. La fiche d'une base (Santé et
qualité) trace aussi les satellites par constellation dans le temps.

L'onglet **Bases** liste les bases (filtres : origine, état, recherche, « QC uniquement »). Cliquer une base
ouvre sa **fiche** : état, score santé, identité, référence, dernier contrôle qualité, historique,
PPP, contrôle RTK, ciel et signaux, position absolue, positions enregistrées, récepteur (message
1033), ligne de sourcetable.

Origines : **locale** (la base pousse son flux vers ce caster), **proxy** (base Centipède relayée
depuis le caster amont), **distante** (caster externe lu par le hub).

### Créer une base

**Nouvelle base** (opérateur) : point de montage, identifiant, pays, réseau, position approchée.
Le mot de passe NTRIP de la source est **affiché une seule fois**. Dans RTKBase, « NTRIP A » :
caster = adresse du hub (ou `10.88.0.1` par le VPN), port 2101, ce point de montage et ce mot de
passe.

<a id="decipede"></a>
### Brancher une Decipede

- **En base** : comme une base NTRIP ordinaire. Créez la base (**Nouvelle base**), puis donnez à la Decipede l'adresse
  du caster, le port, le point de montage et les identifiants, par la configuration signée de son propre réseau.
- **En rover** : comme un rover NTRIP ordinaire, avec l'adresse du caster, un point de montage et, si la base en
  demande un, un compte NTRIP.

La configuration et la télémétrie des Decipede par le hub ne sont pas encore proposées : la page **Bases › Decipede**
n'est pas au menu. Un hub qui a déjà un jeton de réseau Decipede garde cette page et tout ce qu'elle fait.

### Relier une nouvelle base : appairage

Le créateur de la base appuie sur **« Relier la station au hub »** dans sa Station. Sur le hub, la
demande arrive **tout de suite**, sans recharger : pastille avec le nombre de demandes sur
« Bases » et « Appairages » dans le menu, bandeau en haut de toutes les pages. **Bases ›
Appairages › Demandes** montre la fiche de chaque demande : nom de la Station, récepteurs,
position approchée, adresse, logiciel et nom de base proposé.

L'adresse à taper dans la Station est affichée dans **Bases › Appairages** (« Adresse à donner aux
Stations »). Avec une Station 1.0.0-rc.2 ou plus ancienne, si le port affiché n'est pas 8443, tapez
cette adresse avec `https://` devant (par exemple `https://192.0.2.10:9443`). Sinon, la Station
affiche qu'aucun Hub ne répond.

- Avant de cliquer sur **Accepter**, vérifiez le nom de chaque base. Si une autre Station
  utilise déjà le nom, le Hub affiche le nom libre proposé. Pour une base de cette Station
  qui est archivée ou en quarantaine, suivez le lien vers la fiche et réactivez-la avant
  d’accepter. Si la Station demande un autre nom, l’accord crée une nouvelle base.
  Le remplacement d’une ancienne Station peut demander le code affiché par celle-ci.
- **Refuser** : avec un motif facultatif, que la Station affiche (« refusée : motif »).
- La Station affiche l'état : « en attente de validation par l'administrateur », « validée par
  l'administrateur » ou « validée automatiquement », « refusée : motif ».
- L'administrateur est prévenu par une alerte « avertissement », envoyée par Telegram et webhook
  s'ils sont réglés (pas par courriel).

Dans **Stations reliées** ou dans la fiche de la base, les opérateurs et administrateurs
peuvent choisir **Délier**. Vérifiez la liste des bases avant de confirmer. Le Hub retire
les accès et coupe les sources. Les noms et l’historique restent disponibles. La même
Station peut retrouver ses bases après votre accord. Vous pouvez aussi lui donner un autre
nom : le Hub crée alors une nouvelle base. Si le récepteur a changé de nom,
proposez le nom de base conservé. Le Hub reconnaît la Station par sa clé.

Pour une ancienne liaison sans clé enregistrée, le retrait concerne la seule base
indiquée. Si elle publie uniquement avec un mot de passe, choisissez **Couper la publication**.
Révoquer un jeton seul laisse la publication par mot de passe possible.

**Validation automatique** (onglet du même nom ; réglage réservé aux administrateurs,
**désactivée** par défaut) : un « robot » accepte sans attendre une **nouvelle** base qui remplit
**tous** les critères — nom de base libre, aucune exclusion (début d'adresse IP, morceau du nom de
la Station, nom de base), position dans la zone autorisée (centre et rayon, facultatif), et au plus
N bases par jour en tout et par adresse IP, la moitié au plus pour un même réseau d'adresses. Le
même réglage donne le nombre de demandes en attente (en tout et par adresse) et de bases en
observation. Une Station déjà reliée garde une place pour revenir. Le code d'appairage reste vérifié par le serveur. Une
base existante, ou une demande hors critères, attend toujours l'administrateur ; la fiche dit quel
critère a manqué. Chaque validation automatique est inscrite au journal et signalée par une alerte
« validée automatiquement : … » ; **Annuler la validation** (tableau « Décisions des dernières
24 h ») révoque l'accès de la Station et archive la base créée pour elle.

<a id="base-muette"></a>
### Base muette

Une base est muette quand le caster ne reçoit plus son flux. Ses rovers n'ont plus de corrections. Dans
l'ordre :

1. **Une seule base, ou presque toutes ?** Si presque toutes sont muettes ensemble, regardez d'abord le
   caster et le réseau du serveur : fiche « des rovers ne reçoivent plus de corrections ».
2. **Le hub vient-il de démarrer ?** Attendez quelques minutes : des alertes s'ouvrent au démarrage et se
   referment seules.
3. **Sinon, voyez avec le propriétaire de la Station** : est-elle sous tension ? A-t-elle internet (box,
   4G) ? Son écran ou sa page locale montre-t-il une erreur ?
4. **Ne recréez pas la base et ne changez pas son mot de passe** : la Station revient avec ses réglages, et
   l'alerte se referme seule.

La page **Accueil** liste les bases muettes et leur cause quand les mesures suffisent, « très probable » ou
« possible ». La page **À faire** et la fiche de la base disent la même, avec ce qui la montre et ce qui manque.
« Je ne peux pas trancher » : vu du hub, une coupure de courant, une panne d'internet, une sortie NTRIP arrêtée
et un câble débranché se ressemblent. Le compte rendu de la Station (télémétrie, facultative) les départage en
partie : allumez-le dans la Station. Pour une base d'un autre caster, en quarantaine ou archivée, le hub le dit :
la Station n'est pas à dépanner.

### Cycle de vie

`en validation` → `active` → `dégradée` → `quarantaine` → `archivée`. En quarantaine, la base est
retirée de la sourcetable et sa source est coupée. **Bases › Modération** regroupe les bases à
traiter et l'historique des changements d'état.

### Position de référence et repère

La position de référence (ECEF) est celle diffusée et contrôlée. Sources : 1005 de la station,
déclarée, manuelle, adoptée depuis le PPP, le réseau ou un levé absolu. Le **repère** de la base
(ETRF2000 / RGF93 v2b par défaut, ou ITRF2020) se règle dans l'onglet **Réglages** de la fiche ; les solutions
PPP, toujours calculées en IGS20 (≈ ITRF2020), sont transformées dans ce repère avant toute
comparaison (écart d'environ un mètre en 2026 entre les deux). Chaque base garde son repère, même si
`REF_FRAME` change ensuite.

**Hors d'Europe**, choisir ITRF2020 : l'ETRF2000 suit la plaque eurasienne, pas le sol d'ailleurs. La page le
propose quand la position saisie est hors d'Europe ; elle ne change rien d'elle-même.

En ITRF2020, le sol bouge de quelques centimètres par an : après quelques mois, une base paraît déplacée
alors qu'elle ne l'est pas. Pour l'éviter, donner avec la position sa **date** (une année, 2019,5 pour le
milieu de 2019) et sa **vitesse** (X, Y et Z, en mètres par an) dans la carte « Position de référence ECEF » ;
un service géodésique les publie avec les coordonnées. Le hub en tient compte avant de juger la base
déplacée d'après le PPP. Sans l'une ou l'autre, il compare comme avant ; il n'invente jamais une vitesse.
Le contrôle entre bases voisines (RTK, réseau) ne s'en sert pas : donner à toutes les bases du réseau des
positions du même repère et de la même date.

**Changer la position ou le repère efface la date et la vitesse enregistrées.** Adopter un levé absolu écrit
sa date.

**Base Decipede.** Le hub lui donne une position fixe seulement si elle est contrôlée : saisie, moyenne PPP
ou levé adopté, alignement sur le réseau. La première position reçue vient d'un relevé de 5 minutes, juste à
quelques mètres : **Bases › Decipede** la dit « position provisoire », avec la raison, et la base continue ses
relevés. Pour une position au repère au sol, il faut aussi la hauteur d'antenne. La base prend le changement à sa
prochaine demande de configuration (6 heures au plus d'origine) ; les rovers qui l'utilisent sautent alors de l'écart
entre les deux positions.

### Antenne réelle

Le réseau Centipède diffuse le plus souvent `ADVNULLANTENNA` (aucune correction d'antenne). Pour
les calculs du hub (PPP, levé, lignes de base), déclarer dans l'onglet **Réglages** de la fiche
le nom ANTEX de l'antenne (ex. `TWIVSP6037L NONE`) et la hauteur de l'ARP. Le flux diffusé n'est
pas modifié. Le champ propose les noms connus des fichiers ANTEX du hub.

### VPN WireGuard

Fiche › **VPN** : configuration `wg-quick` de la base, affichée une seule fois. Option **VPN
obligatoire** : toute source de cette base arrivant hors tunnel est coupée et signalée.

### Actions groupées

Cocher des bases dans la liste (ou filtrer) puis **Actions groupées** : QC, PPP, contrôle RTK, exclusion
VBS, VPN obligatoire, NEAR, sur 5000 bases au plus.

### Retirer une base de NEAR

`NEAR` donne à chaque rover la base la plus proche. Fiche de la base › **Réglages et accès** ›
**Servie par NEAR** : l'interrupteur montre d'abord combien de rovers changeront de base et la plus
longue distance ensuite ; rien n'est enregistré avant le bouton **Retirer de NEAR**. **Annuler ce
changement** reste 30 secondes. Pour plusieurs bases : les cocher, puis **retirer de NEAR** dans les
actions groupées.

- Un rover au travail peut perdre son fixe un instant, et sa position peut sauter.
- La base continue d'émettre : on peut encore la demander par son nom.
- Une base dont l'antenne a bougé sort d'office de NEAR et y revient seule après une heure de position
  stable, si le suivi PPP ou le contrôle RTK est actif. Le hub ne vide jamais NEAR de lui-même : si trop
  de bases semblent bouger, il ouvre une alerte et vous laisse décider.
- Une base **à valider** est déjà donnée par NEAR, et sa position n'est pas encore surveillée. La mettre en quarantaine la coupe pour tout le monde.
- Une base acceptée à l'appairage est mise en service dès sa première position. On peut alors la demander
  par son nom, mais elle n'est **pas encore dans NEAR : position à contrôler**. Vérifiez sa position, puis
  touchez **Position contrôlée : faire entrer dans NEAR** sur sa fiche. Si son suivi PPP ou son contrôle RTK
  est allumé, elle y entre seule après une heure de position stable.
- Une base dont le propriétaire a donné la position avant qu'elle n'émette son message 1005 est marquée
  **position à contrôler** : on peut la demander par son nom, mais NEAR ne la donne pas. Elle y entre seule
  quand la 1005 est à 500 m au plus de cette position, ou quand un opérateur allume **Servie par NEAR**. Un
  propriétaire ne peut pas placer sa base à plus de 500 m de sa 1005 ; un opérateur, si.
- S'il ne reste aucune base à donner à un rover, l'envoi s'arrête ; il reprend seul quand une base revient.
- Quand **tout le réseau est réservé** aux comptes, NEAR ne donne à un compte que les bases de sa liste. Un
  compte qui n'a que `NEAR` ne reçoit rien : lui ajouter ses bases, ou lui donner toutes les bases. La page
  **Comptes NTRIP** compte ceux à compléter.
- Une base réservée **une par une** n'est plus donnée par NEAR à personne : la demander par son nom.

---

<a id="monitoring"></a>
## 5. Signal des bases : ciel et flux RTCM

La page **Signal des bases** (appelée « Monitoring » avant novembre 2026 ; l'adresse `#/monitoring` n'a pas changé) montre, pour chaque base, si elle est **suivie** par `gnss-qc` et le résumé
de sa dernière minute :

- satellites par constellation et nombre positionnés sur le ciel ;
- C/N0 moyen, pertes de verrouillage ;
- cadence et gigue des époques, suite des messages RTCM (part des salves conformes) ;
- score santé.

Filtres : toutes, suivies, non suivies, **à regarder** (muette, sans géométrie, pertes, cadence
irrégulière). Cliquer une base affiche son **skyplot** (azimut, élévation, couleur selon le C/N0),
le C/N0 selon l'élévation, la suite des messages et les courbes sur la période choisie. En bas :
l'analyse globale des flux du réseau.

**Suivre une base** : bouton **Suivre** (opérateur). Chaque suivi ouvre un abonnement au flux ; pour
une base en proxy, une connexion au caster amont. Une base dont le flux n'envoie pas d'éphémérides
est quand même placée sur le ciel grâce aux éphémérides des autres bases suivies (repère `*`).

**Rapports de qualité** (hub C, éteints d'origine) : page **Bases › Rapports de qualité**. Un administrateur les
active avec l'interrupteur. Chaque jour terminé (heure UTC), chaque base suivie reçoit un verdict : **réussi**,
**échoué**, ou **ne peut pas juger** quand les mesures manquent. Cliquez **Détail** pour voir chaque critère, sa pire
valeur et son heure. Un propriétaire voit les rapports de ses bases. Détails : `docs/hub-c/rapport-qualite-jour.md`.

**Météo et ionosphère** (hub C, tout est éteint d'origine) : page **Réseau › Météo et ionosphère**. Un
administrateur peut tout allumer d'un geste, ou une partie à la fois : Open-Meteo, agitation de l'ionosphère (ROTI),
indice Kp, export SINEX-TRO, comparaison avec l'EPN. Le serveur d'Open-Meteo est inclus dans le hub : rien à régler, et
aucune position n'est envoyée ; la page dit ce que voit l'hébergeur de ses données. C'est le seul endroit où ces réglages se changent. Si le hub est réglé sur un
service météo extérieur, seules les bases dont le propriétaire a donné son accord sont interrogées (page **Bases**, ou
fiche de la base, onglet **Réglages et accès**). Détails : `docs/guides/fonction-meteo-gnss.md`.

---

<a id="position-absolue"></a>
## 6. Position absolue d'une base (levé)

Le hub calcule lui-même la coordonnée absolue d'une base, sans service extérieur (IGN, NRCan), et la
garde pour lui.

1. **Préparer** : fiche de la base › **Réglages** : antenne réelle (nom ANTEX), hauteur de
   l'ARP au-dessus du repère au sol (vide si l'ARP est le point voulu), repère. Le levé se lance
   ensuite dans le bloc **Position absolue** de la fiche.
2. **Lancer un levé absolu** : 24 h recommandées, la durée demandée par Centipède (48 h possible).
   Sous 12 h de mesures, le résultat se lit mais ne s'adopte pas : 1 h ou 6 h servent d'essai. Le service `ppp` enregistre le flux de la base.
3. **Produits IGS** : après l'enregistrement, le hub télécharge les orbites, horloges et biais
   (CODE, IGS par l'IGN ou le BKG). Produits **rapides** environ un jour après, **finaux** environ
   deux semaines après ; un levé calculé avec les rapides est **recalculé automatiquement** avec les
   finaux. Dépôt manuel possible dans `data/surveys/products/manuel/`.
4. **Calcul** : PPP statique, échantillonnage 30 s, deux solutions (GPS seul et GPS + Galileo), puis une
   pour chaque moitié des mesures, qui montre si l'antenne a bougé.
   Si l'antenne n'est pas calibrée en L5/E5a, la solution GPS seul fait référence et l'écart entre
   les deux sert de contrôle.
5. **Résultat** : en ETRF2000 (RGF93 v2b) ou en ITRF2020 à l'époque de la mesure, pour le **centre
   de phase L1**, l'**ARP** et le **repère au sol** ; écarts-types ; avertissements (produits
   rapides, calibration incomplète, session courte, ambiguïtés flottantes).
6. **Adopter** le point voulu : il devient la référence de la base (diffusé en 1005 par le relais,
   utilisé par les contrôles). Pour le repère au sol, le relais ajoute la hauteur de l'ARP et diffuse
   l'ARP ; sans cette hauteur, ou si la Station en déclare une autre, il attend et l'indique dans son
   statut.

**Levé douteux.** Le hub juge le levé avant de l'adopter ; la fiche dit la raison.

- **Adoption refusée** : aucune antenne étalonnée déclarée (rien, `ADVNULLANTENNA`, ou un nom absent de la table de l'IGS) ;
  table d'antennes sans aucun des satellites employés (`igs20.atx` manquant) ;
  antenne, hauteur ou récepteur changés pendant les mesures ; orbites, horloges ou biais d'un autre jour ; moins de 12 h
  de mesures ou de calcul ; moins de 95 % des mesures calculées ; cadence qui ne convient pas ; moins de 80 % des époques avec cinq satellites GPS à deux fréquences ; ou plus de 5 cm entre les deux
  calculs, entre les deux moitiés des mesures, entre la position retenue et la dernière solution, ou en précision
  estimée ; base archivée ; antenne d'un autre modèle depuis ; levé à plus de 50 km de la base. La fiche dit quoi faire.
- **À confirmer** : les mêmes écarts au-delà de 1 cm en plan ou 2 cm en hauteur ; moins de 23 h de mesures, ou un trou de
  plus de 2 h ; moins de 95 % des époques avec cinq satellites GPS à deux fréquences ; pas de vrai second calcul (récepteur
  GPS seul, ou Galileo sans les données qu'il faut) ; une moitié des mesures, ou les 4 dernières heures, sans position ; 4 dernières heures à
  plus de 2 cm de la position ; plus de trois satellites absents de la table d'antennes ; étalonnage sans le bon
  radôme, ou sans L1 ou L2. Aussi, si depuis le levé l'antenne a été déclarée déplacée
  ou remplacée, si sa hauteur a changé, ou si le levé est à plus de 10 m de la position connue de la base. Un second accord
  est demandé. En cas de doute, refaire le levé.

La part d'époques fixées est affichée avec le résultat. Elle n'est pas une raison de refuser : un bon levé peut en avoir
peu. Une mauvaise antenne choisie dans la liste ne peut pas être détectée.

L'accord vaut pour le levé affiché. S'il a été recalculé entre-temps, rien n'est adopté : la fiche montre la nouvelle
position et ses raisons, à relire avant d'accepter.

Tous les levés calculés avant cette version sont à confirmer ; ils sont refusés si les deux calculs s'écartent de plus de
5 cm, si la précision estimée dépasse 5 cm, ou s'ils ont été calculés sans modèle d'antenne.

Quel point adopter : avec `ADVNULLANTENNA` dans le flux, les rovers ne corrigent pas l'antenne de la
base ; la coordonnée à diffuser est celle du **centre de phase L1** (déclarer quand même l'antenne réelle dans les
réglages de la base : sans elle, le levé ne s'adopte pas). Avec le vrai nom d'antenne en
1033, c'est l'**ARP**.

24 h de mesures sont recommandées. La précision de ce levé n'a pas encore été mesurée : 1 cm et 2 cm sont des seuils de
contrôle entre calculs, pas une précision annoncée. Ne pas toucher à l'antenne avant la fin : un déplacement dans les
dernières heures peut rester invisible.

Cadences acceptées : celles qui donnent une mesure à chaque demi-minute ronde (1, 2, 3, 5, 6, 10, 15 et 30 s) ou à chaque
minute ronde (4, 12, 20 et 60 s). La fiche prévient avant le lancement si l'antenne manque, n'est pas étalonnée, ou si la
cadence ne convient pas. Si un calcul tombe en panne, le hub le reprend trois fois avant de déclarer l'échec.

**Levé depuis des fichiers RINEX** (données d'un autre récepteur, validation) :

```bash
docker compose exec ppp gnss-ppp survey --obs base.rnx --antenna "TWIVSP6037L NONE" --arp-height 0.0 --json leve.json
```

La table `igs20.atx` est lue dans `PPP_ANTEX`, ou donnée avec `--atx`. Si elle n'a l'antenne d'aucun satellite employé, le
levé est refusé. Les satellites absents sont écartés du calcul et nommés dans les avertissements.

Mêmes produits (téléchargés ou `--sp3 --clk --bia` fournis), mêmes deux solutions, même résultat en
ITRF2020 et ETRF2000.

---

<a id="rovers"></a>
## 7. Rovers, sessions et modération

- **Sessions** : connexions en cours et historique (clients, sources, abonnements internes).
- **Rovers** : chaque session client est évaluée d'après la GGA : classe d'usage (statique, à pied,
  engin agricole, véhicule, drone, position fixe), logiciel, qualité du fix, TTFF, base servie et
  distance. Carte et statistiques. La bibliothèque de la carte (Leaflet) est embarquée dans le
  hub : rien n'est téléchargé sur un CDN. Seul le fond de carte (tuiles OpenStreetMap) demande
  Internet au navigateur ; sans lui, les bases et les rovers s'affichent sur fond gris.
- **Rovers › Modération** : signalements (GGA absente ou invalide, saut, hors couverture, GGA
  figée, sessions multiples, reconnexions), **couper** une session, **bloquer** ou **limiter** un
  préfixe d'adresses (écrit dans la blocklist du caster ; /16 au plus large en IPv4, /32 en IPv6),
  journal. La carte **Écartés après des mots de passe faux** montre les comptes et les adresses que le
  caster refuse en ce moment, et le temps restant ; **Lever un bannissement** les remet en service tout
  de suite. Un appareil qui se trompe n'écarte que son compte, pas ses voisins de la même adresse. Pour
  un réseau de confiance, **Bloquer des adresses** avec `-1` session permise : jamais limité ni banni.
- **Reconnexion** : un rover ou une base dont la liaison est coupée reprend sa place à son retour, en
  quelques secondes (jusqu'à une minute par l'accès TLS, sur un réseau mobile lent). Si l'ancienne liaison répond encore, elle garde la place : deux appareils ne
  peuvent pas se partager un compte à une session.
- **Rovers › Appareils et applications** : appareils reconnus (jetons `rv1`, identifiants NTRIP
  propres), applications de flotte (jetons `ra1`), message de l'opérateur aux rovers.
- **Vie privée** : positions arrondies à 100 m dans les listes et la carte, 10 m dans le détail
  (équipe seulement), conservation limitée, effacement sur demande ; page publique `/vie-privee`.
  Le journal du caster ne garde que le réseau de chaque client et la position des rovers à 0,1° près
  (environ 10 km). Dans **Réseau › Caster**, un administrateur peut garder à part les adresses et
  positions exactes : « Entières pendant 24 h », pour un dépannage, ou « Entières, en permanence », où
  chaque ligne est effacée au bout de 30 jours au plus. Revenir à « Réduites » efface tout. Dites ce
  choix dans votre politique de confidentialité ; les pages publiques l’annoncent aussi.

### Modération des bases et déplacement de l’antenne

Dans **Bases › Modération**, recherchez un point de montage pour lire les indices et les actions disponibles.
Dans **Ce que le hub fait seul › Avancé**, les deux écarts s’expriment en centimètres et la durée en minutes.
Le seuil de coupure doit dépasser le seuil d’avertissement. L’adoption automatique ne s’applique pas au choix Prévenir.
Une position adoptée ne remet pas à elle seule une base en service.

---

<a id="caster"></a>
## 8. Caster, sourcetable, relais et TLS

- **Caster** : état, sessions, régénération de `sourcetable.dat` et `source.auth` depuis la base
  de données, rechargement à chaud.
- **Transformations** (ancien nom : Relais) : relais transformateur d'un flux : réécriture 1005/1006 (position de référence),
  filtrage et décimation par type, publication sous `…_C`.
- **NTRIP sur TLS (rovers)** : **pas actif à l'installation**. Pour l'ouvrir (port 443 recommandé) :
  déposer `fullchain.pem` et `privkey.pem` dans `deploy/caster/tls/` (dossier à créer), décommenter
  le bloc TLS de `deploy/caster/caster.yaml`, monter ce dossier et publier le port 443 dans
  `docker-compose.yml` (marche à suivre en tête de `caster.yaml`).
- **Sources SSR en TLS** : case **TLS** de la source (port 443 par défaut), certificat vérifié.

### Trajet des corrections

Dans **Réseau › Corrections**, suivez la ligne du service jusqu’aux rovers.
Dépliez-la pour consulter les mesures. Une ligne grise indique une absence de mesure.
**Connexions** ouvre les sessions. Les règles de transformation se trouvent sous **Caster**.

---

<a id="moteur"></a>
## 9. Calculs GNSS : PPP, SSR, contrôle par les voisines

### Sources SSR et combinaison

Dans **Réseau › SSR et PPP › Sources SSR**, indiquez l’hôte, port, TLS, point de montage, groupe de bascule et priorité,
identifiants (enregistrés côté serveur, jamais réaffichés) ou variable d'environnement.

- **Lire la sourcetable** : lit la sourcetable **publique** du caster indiqué, **sans identifiant**,
  et liste ses flux ; cliquer une ligne remplit le point de montage.
- **Compte propre au hub** : un compte IGS/EUREF n'accepte en général qu'une connexion ; une seconde
  connexion coupe la première. Les comptes
  listés dans `SSR_RESERVED_ACCOUNTS` sont refusés, et le service ne s'y connecte jamais.
- **Flux au centre de phase seulement** : choisir un flux dont les orbites visent le centre de phase des antennes (noms en
  `SSRA…`). Un flux au centre de masse (`SSRC…`) fausse la position des bases, et le hub ne le détecte pas.
- **Combinaison** : plusieurs fournisseurs combinés et publiés en IGS SSR (`SSRA00RTK0`).
  **Éteinte par défaut**, et aucune source n'est déclarée à l'installation : déclarer au moins une
  source, puis activer la combinaison dans cette page.

### Ginan : SSR régional

**Éteint par défaut.** Pour l'allumer : l’installer d’abord sur le serveur, dans le dossier du
hub : ajouter `ginan` à la ligne `COMPOSE_PROFILES` du fichier `.env`, en gardant les profils déjà
présents (par exemple `COMPOSE_PROFILES=public,ginan`), puis lancer `docker compose up -d ginan`. Sur un serveur ARM64,
construire d’abord l’image et donner son nom dans `GINAN_IMAGE` ; le pas à pas est dans
`tiers/ginan/LISEZMOI.md`. Sur un serveur loué,
`sudo ./deploy/install.sh --vps --ginan` ajoute le profil lui-même ; sans `--vps`, l’option `--ginan` ne
fait rien, et `--vps` ne convient pas à un hub à la maison (il ouvre SSH et le caster à internet). Puis allumer l’interrupteur **Ginan** dans **Réseau › SSR et PPP › Ginan**.
Le volet **Mémoire et cœurs donnés à Ginan** indique le budget réservé au moteur. Allumer l’interrupteur n’installe pas le programme : sans lui,
la page le dit et rien n’est publié. Limites d’origine : 8 Go de mémoire et 4 cœurs pour le calcul
(`GINAN_MEMORY`, `GINAN_CPUS`), 1 Go pour sa base de données ; la place disque n’a pas été mesurée.
Tant que rien n’est choisi pour les orbites de départ, le réglage vaut « sortie combinée » ; si la
combinaison SSR est éteinte, Ginan part des éphémérides seules (la page dit la valeur utilisée). Ginan, en mode réseau sur le serveur du hub
(profil compose `ginan`), estime horloges et biais de code et de phase à partir de nos bases et
publie un flux RTCM SSR sur `GINAN0`. Le hub lui prépare sa configuration : interrupteur **Ginan**
dans la fiche de chaque base (ou action groupée), point de montage, orbites de départ (sortie
combinée, éphémérides seules, ou un autre flux SSR).

- Une base n'est donnée à Ginan qu'avec son **antenne réelle** et une **position de référence** :
  le hub en tire l'ARP en ITRF2020 (une base Centipède annonce le centre de phase en RGF93, à près
  d'un mètre). Sinon elle est écartée, et la carte dit pourquoi.
- La source SSR « ginan » est créée **désactivée, de poids 0** : activée, elle est **comparée** au
  combiné sans y entrer (écarts dans « Sources SSR ») ; un poids > 0 la mêle. Si Ginan part des
  orbites combinées, elle reste à 0 : le hub refuse alors de la mêler (409), ses orbites
  reviendraient en écho : `GINAN0` sert alors directement
  aux rovers. Plus généralement, toute source SSR de poids 0 est un observateur. La page
  Calculs GNSS le marque « observateur » et juge ses écarts au combiné (« écarts faibles » sous 5 cm en
  radial, 10 cm en tangentiel, normal et horloge ; « écarts élevés » sinon) ; le bouton **Mêler**
  lui donne le poids 1, après confirmation. Décision à prendre sur plusieurs jours d'écarts faibles :
  le hub relève les écarts de chaque source une fois par minute (table `ssr_source_daily`, jours
  UTC) et la page compte les jours d'écarts faibles d'affilée (au moins 6 h de relevés et 90 % des
  minutes sous les seuils) ; « prête à mêler » à partir de 3 jours.
- Mise en route et réglages sur le serveur : `tiers/ginan/LISEZMOI.md`.

### PPP des bases

Interrupteur **Suivi PPP** dans la fiche (**éteint par défaut**, base par base ; il ne calcule
rien tant que le hub n'a pas de corrections SSR : une source SSR et la combinaison activée, ou un
point de montage SSR choisi pour le PPP) : PPP-AR temps réel avec les corrections SSR, écarts E/N/U
à la référence (dans le repère de la base), alerte au-delà du seuil, adoption de la moyenne des
solutions fixées. Le fichier `data/antex/igs20.atx` est indispensable (antennes des satellites et
des récepteurs) ; les autres `*.atx` du dossier (calibrations NGS, individuelles) sont chargés
aussi.

### Contrôle RTK par les voisines et réseau

**Contrôle RTK** : lignes de base continues depuis les voisines (éphémérides radiodiffusées,
ambiguïtés fixées), écarts millimétriques sans SSR. L'**ajustement réseau** désigne la station
déplacée (la base ou sa référence). **Aligner les références sur le réseau** rend les positions
cohérentes entre elles ; une base dont la référence est au repère au sol est laissée de côté et nommée.

**Couplage RTK + PPP** (bloc de la fiche, bases suivies par les deux) : à chaque époque, la
solution PPP (produits SSR) et la solution RTK (base voisine) sont comparées (test χ²) puis
réunies ; aucune ne corrige l'autre, et la position couplée n'est jamais une référence. Un
désaccord qui dure 10 min lève l'alerte `hybrid:inconsistent:<mp>` : base déplacée, référence voisine
fausse ou produits SSR défaillants, à vérifier sans attendre le levé de nuit.

### Surveillance automatique

Diagnostic par règles (antenne déplacée, accès internet, équipement, hors ligne) et actions
automatiques réglables. Par défaut : rétrogradation **active**, quarantaine **éteinte**,
rétablissement **actif**, correction automatique de la position **éteinte** ; propriétaire averti
sur ses canaux (réglage actif par défaut).

**Agent réseau** (6/11, sans IA externe) : à chaque passage, avant la surveillance, le hub
rapproche ses verdicts par base et les diagnostics que rendent les agents de chaque RTKC
Station (voir § 14, « Diagnostics de la station »). Une même famille de constat vue au même moment
sur au moins deux bases et 30 % des bases suivies est un **mode commun** : cause extérieure aux
stations (constellation, ionosphère, caster central, réseau du hub, corrections PPP). Alors :
aucune action automatique sur ce verdict (pas de rétrogradation, de quarantaine ni de correction
quand plusieurs bases « bougent » ensemble), alertes par base au niveau information (« antenne
déplacée » gardée, annotée), une alerte `fleet:<famille>` pour les opérateurs, et chaque station
prévenue (`GET /api/v1/station/fleet-context`, sans le nom des autres bases). Vue détaillée dans
**Système › Assistant IA**, bloc **Surveillance automatique du hub (sans IA)** (`GET /api/v1/fleet/agents`), reprise dans le
résumé de situation des comptes IA.

### Post-traitement

```bash
docker compose exec ppp gnss-ppp post --rtcm <fichier> --near <date unix> --sp3 … --clk … --bia … \
  --atx /var/lib/hub/antex/igs20.atx --antenna "<nom ANTEX>" --arp-height <m> --json resultat.json
```

### Position des bases

Dans **Réseau › SSR et PPP › Position des bases**, une base sans contrôle reste distincte d’une base mesurée. Le minimum d’adoption affiché vient du serveur. **Adopter** demande une solution fixe de moins de 10 minutes ; la page montre la valeur, la relit juste avant d’enregistrer et redemande votre accord si elle a changé de plus de 5 mm.

---

<a id="vbs"></a>
## 10. Station virtuelle (VBS)

Le point de montage `VBS` sert à chaque rover une station virtuelle calculée par `vbsd`
(service VBS libre) d'après les bases voisines. Ce moteur s'installe avec le hub, éteint, quand la machine le
permet (`HUB_VBS=off` dans `.env` le refuse) ; le hub et le caster marchent sans lui. Activation : un administrateur clique sur
**Allumer le VBS** dans Vigie (**Réseau › NEAR et VBS › VBS**), sans redémarrer le serveur (le bouton
**Éteindre le VBS** fait l'inverse ; chaque changement est journalisé). `VBS_ENABLE=1` ne sert
plus que de valeur de départ, tant que rien n'a été réglé dans Vigie. VBS éteint, le caster ne
contacte jamais `vbsd` : le hub retire le bloc `vbs:` de sa configuration et le recharge (il le remet
quand on rallume). La page dit si le moteur est absent, éteint, en
marche ou en panne, et pourquoi. Importer ensuite le document de coordonnées dans l'onglet **VBS**. Sondes, couverture et décision par position y sont affichées.

---

<a id="alertes"></a>
## 11. Alertes, rapports, statistiques et serveur

- **Alertes** : une par clé (`caster:down`, `caster:fichier_refuse`,
  `hub:poller`, `hub:archives`, `base:silent:<mp>`, `qc:latency:<mp>`,
  `qc:position:<mp>`, `ppp:offset:<mp>`, `watch:<verdict>:<mp>`, `fleet:<famille>`, `securite:…`,
  `frontal:…`…). Quand la base de données ou le hub s'arrêtent, c'est la machine qui prévient, par le canal
  réglé dans `.env` (`ALERT_WEBHOOK_URL` ou Telegram) ; la page Alertes dit si cette veille est active. Pour
  la machine elle-même, et sous Windows, régler un veilleur extérieur (`docs/exploitation/veille.md`).
  Beaucoup de bases muettes en même temps (caster arrêté, réseau coupé) : un seul message
  les résume et un seul dit « résolu » ; le détail reste dans la page Alertes. Une base qui se tait ensuite,
  ou encore muette après le retour du caster, est signalée à part au bout de 3 minutes au plus ; une coupure
  plus courte n'est visible que dans la page Alertes. Caster arrêté, seul l'administrateur est prévenu : les
  bases ne sont pas en cause.
  Le retour d’une seule base sur dix ne clôt pas le résumé. Un ancien défaut de contrôle qualité
  ne cache pas une nouvelle coupure. Après deux coupures isolées en moins de 15 minutes, une alerte
  **Base instable** couvre les rechutes brèves. Chaque épisode reste visible. Une coupure qui dure
  trois minutes est annoncée à part.
  - Une alerte d'**état** (caster coupé, base muette, latence…) se résout seule quand la
    condition disparaît.
  - **Fichier refusé par le caster** : le hub a enregistré un changement (base, compte de rover, adresse
    bloquée…), mais le caster n'a pas pu lire le fichier nommé et garde l'ancienne version. Le changement
    n'est donc pas appliqué ; ceux des autres fichiers le sont. Le hub réessaie chaque minute. La ligne en cause est dans le journal du
    caster (`docker compose logs caster`).
  - Une alerte d'**événement** (sécurité, action automatique de la surveillance) ne se résout pas
    seule : l'acquitter la marque comme vue.
  - Seuils réglables dans `.env` : base muette après `ALERT_SILENT_AFTER_S` secondes (60 par
    défaut), latence au-delà de `ALERT_LATENCY_MS` (2000 ms), écart de position au-delà de
    `ALERT_POSITION_M` (0,05 m).
  - **Seuils et escalade** (hub C) : une page réunit les principaux seuils d'alerte. L'administrateur peut
    y faire prévenir une deuxième personne quand une alerte reste sans réponse (éteint d'origine).
  - **À faire** (hub C) : les alertes ouvertes rangées en dossiers, une panne par dossier, la plus urgente
    d'abord, avec le premier geste et la fiche ou le chapitre du manuel qui correspond. La page est faite de
    règles écrites dans le hub : elle peut se tromper et n'envoie rien à l'extérieur. Elle
    propose une cause quand les mesures suffisent, avec ses preuves ; sinon elle dit qu'elle ne peut pas trancher.
    Elle liste aussi ce qu'elle n'a pas pu voir. « J'ai vu » fait la même chose qu'« Acquitter », pour les
    alertes que le bouton annonce. Un dossier déjà vu reste affiché tant que la panne dure, et redevient « à
    voir » si une alerte s'aggrave ou s'ouvre.
  - **Envois** : webhook (`ALERT_WEBHOOK_URL`) et Telegram (`TELEGRAM_BOT_TOKEN` et
    `TELEGRAM_CHAT_ID`) pour toutes les alertes, sauf le niveau « information ». Le **courriel**
    (`SMTP_URL` et `SMTP_FROM`) ne part que vers le propriétaire d'une base, pour les alertes de
    sa base, et vers les administrateurs, pour les alertes de sécurité et l'arrêt des tâches de fond
    du hub (`hub:poller`, qu'il relance seul). La fin d'une alerte est envoyée aussi, sauf le
    courriel aux administrateurs : elle se lit alors dans l'onglet. Sans aucun de ces réglages, rien
    ne part : les alertes restent dans l'onglet.
    Le webhook personnel d'un compte ne peut viser qu'une adresse publique ; pour un service
    du réseau local, poser `ALERT_WEBHOOK_PRIVE=1` dans `.env`.
    `SMTP_URL` s'écrit `smtp://compte:motdepasse@serveur:587?tls=required`, ou
    `smtps://compte:motdepasse@serveur:465` : le mot de passe et les liens « mot de passe oublié »
    voyagent chiffrés. Vers un serveur hors du réseau local, le hub n'envoie jamais un mot de passe en
    clair, sauf avec `?tls=none` ; une alerte le dit alors dans Vigie.
- **Rapports** : rapports d'erreur des stations, rovers, applications et du hub, expurgés et
  regroupés (document 15).
- **Statistiques** : trafic, disponibilité, rovers, flux RTCM du réseau, export CSV.
- **Serveur** : matériel et système de la machine, courbes, suggestions ; mises à jour,
  nettoyage et redémarrage demandés depuis l'interface et exécutés par l'hôte. La fiche de la
  machine donne la version du hub, candidate comprise (par exemple `1.0.0-rc.1`).

<a id="pannes-non-vues"></a>
### Ce que le hub ne dit pas tout seul

Aucune alerte ne veut pas dire que tout va bien. Le banc de pannes a montré des cas où rien ne
prévient, ou trop tard. Il a été passé avec le hub Rust ; il n'a pas été refait avec le hub C :

- base de données du hub arrêtée : aucune alerte ;
- disque de la base de données plein : `/health` reste « ok », aucune alerte ;
- réseau d'une Station coupé net : l'alerte « base muette » met près de 3 minutes ;
- Station dont l'horloge est fausse : aucune alerte ;
- HTTPS des Stations arrêté (certificat) : `/health` reste « ok », aucune alerte.

L'assistant IA ne sait que ce que le hub lui envoie : il ne voit pas ces pannes non plus. Que faire
dans chaque cas : `docs/exploitation/incidents/README.md`.

---

<a id="comptes"></a>
## 12. Comptes, rôles et comptes IA

Rôles : **admin** (tout, comptes), **opérateur** (bases, relais, sessions, alertes, moteur),
**propriétaire** (ses bases), **lecteur** (lecture). Mots de passe : argon2. Navigateur : la
session reste ouverte jusqu'à « Se déconnecter » (cookie protégé, un an au plus sans activité) ;
« Mon compte » → « Appareils connectés » liste les appareils, en ferme un ou les déconnecte tous.
Scripts : jeton de 12 h rendu par `POST /api/v1/auth/login` (en-tête `Authorization`).
« Se déconnecter » (`POST /api/v1/auth/logout`, avec le cookie ou avec le jeton) ferme la session
et fait tomber le jeton de cette connexion ; les autres appareils restent connectés.

**Double authentification** (onglet Comptes, chacun pour son compte) : « Activer », mot de passe,
QR code à scanner avec une application d'authentification (Aegis, FreeOTP, Google Authenticator,
1Password… ; le téléphone peut en plus exiger l'empreinte ou le visage), premier code, puis dix
**codes de secours** affichés une seule fois. Ensuite la connexion demande un code ; il n'est plus
redemandé geste par geste : la session ouverte à la
connexion suffit jusqu'à la déconnexion. Un code ne sert qu'une fois ; le secret est chiffré dans la base de données. Téléphone
perdu : un code de secours, ou un autre administrateur (« Retirer la 2FA »), ou en dernier recours
`hubctl user totp-off <compte>` sur la machine du hub. `HUB_MFA=required` (`.env`) refuse les
actions critiques aux comptes qui ne l'ont pas activée, jamais le travail courant (défaut : `optional`). Prévu, en
option, pas encore fait : clés d'accès WebAuthn (Face ID, Windows Hello, empreinte : aucune
donnée biométrique ne quitte l'appareil), connexion par QR code depuis un téléphone, et la double
authentification sur la Station ; jamais de reconnaissance faciale par le serveur ni par une caméra.

**Sécurité par défaut** (12/11/2026, `docs/exploitation/securite-par-defaut.md`) : connexion
obligatoire (`HUB_AUTH=on`) ; mot de passe `admin` demandé ou généré à l'installation et affiché
une seule fois ; essais de mots de passe limités (10 par minute et par adresse, puis attente
croissante par adresse et par compte) ; changer son mot de passe (**Système › Comptes**, « Changer mon mot de passe », lien depuis
« Mon compte » ; ancien puis nouveau, 10 caractères au moins) déconnecte ses autres appareils.

**Mot de passe oublié** : on ne le retrouve pas (il est haché), on le **remplace**. Sur la machine
du hub, toujours : `docker compose exec backoffice hubctl reset-password <compte>` (saisie masquée,
ou mot de passe généré et affiché une fois) ; toutes les sessions du compte sont déconnectées et
l'action est journalisée. Par courriel, si le SMTP est réglé : « Mot de passe oublié ? » sur la page
de connexion ; lien à usage unique, valable 30 minutes, envoyé à l'adresse du compte ; même réponse
que le compte existe ou non. Station : `sudo rtkc-station --reset-password`, ou le lien envoyé
au courriel des alertes. Comme ce lien arrive à l'adresse du compte, **changer son adresse de
courriel** (« Mon compte », « Mes notifications ») demande le **mot de passe actuel** ; un
administrateur peut toujours la changer pour un autre compte (**Système › Comptes**).

<a id="alertes-de-securite"></a>
**Alertes de sécurité** (source `securite`) : rafale d'échecs de connexion, identifiant piège
essayé, administrateur depuis une adresse jamais vue, version de Station publiée, pair WireGuard,
compte administrateur, démarrage sans connexion ou avec l'administration hors du réseau local,
balayages et ports pièges vus par le pare-feu. Chacune dit la cause probable et quoi faire.

**Comptes IA** (**Système › Assistant IA**, « Avancé : IA extérieures », administrateur ; en créer un
demande la double authentification quand elle est exigée) : une IA extérieure (jeton `ai1.…`, affiché une fois) lit les bases,
les statistiques des rovers, l'état du caster, les flux et le moteur, et **propose** des actions (note,
changement d'état, message à une station, interrupteur du moteur, acquittement). Un opérateur les
approuve ou les refuse au même endroit ; rien n'est appliqué sans lui, et la Station ne reçoit rien d'une
proposition, pas même son titre, tant qu'elle n'est pas approuvée. Une proposition est périmée après 7 jours, ou quand son
compte IA est échu ou retiré. Un message à une Station proposé
par une IA et approuvé porte à la fin la mention « (rédigé avec une IA, approuvé par un opérateur) »,
ajoutée par le hub : 452 caractères au plus pour l'IA, 500 avec la mention. Le nom du compte qui a
approuvé n'est pas envoyé à la Station ; il reste dans le hub. Un message écrit à la main n'a pas de
mention : si vous y recopiez le texte d'une IA, dites-le vous-même. Le champ « Missions » est un
texte libre : il décrit le compte et ne limite rien. Chaque compte est limité à 120 requêtes par
minute ; résumé de situation `GET /api/v1/agent/brief`. Seules les lectures d'une liste fermée
lui sont ouvertes (`docs/hub-c/assistant-ia.md`) : ni sessions, ni rovers un par un, ni comptes, ni
journaux ; les réponses ne portent ni adresse IP, ni courriel, ni position précise d'une base.

**Quelles IA** : ce qui existe est le programme `rtkc-mcp` ci-dessous, qu'un outil d'IA installé sur
un ordinateur lance lui-même. Il n'y a pas d'accès par le web : une IA utilisée dans un navigateur
ou une application en ligne ne peut pas encore venir lire le hub. **Aucune IA n'a encore été essayée
pour de vrai avec ce hub**, quelle que soit sa marque (Claude, ChatGPT ou Codex, Le Chat, Gemini,
IA installée sur place) : la page le dit famille par famille (« non essayé »), et rien n'est garanti
tant qu'un essai réel n'a pas eu lieu.

**Serveur MCP** : `rtkc-mcp` (binaire du hub) expose le hub comme un jeu d'outils à un agent
(clients MCP, agent local) : `brief`, `bases`, `base`, `qc`, `sky`, `rtk`, `hybrid`,
`network`, `stream_health`, `alerts`, `rtcm_stats`, `rovers_stats`, `ssr`, `search`,
`help`, `proposals`, et la seule écriture `propose` : 17 outils, tous servis à un compte IA. La liste
des rapports d'erreur, réservée aux opérateurs, n'est pas un outil : `brief` donne le code et le nombre de ceux des 24 h, pas leur texte.
Il parle MCP (JSON-RPC sur l'entrée et la
sortie standard) et n'ajoute aucun droit au jeton `ai1.…` qu'il porte (`RTKC_TOKEN` ou
`RTKC_TOKEN_FILE`, `HUB_URL`, `HUB_CA_FILE` pour l'AC du hub ; `RTKC_MCP_MAX_CHARS` borne la taille
des réponses ; anciens noms acceptés). `HUB_URL` commence par `https://` : en `http://`, le jeton
passerait en clair, et `rtkc-mcp` refuse, sauf si l'outil tourne sur l'ordinateur du hub
(`127.0.0.1`, `::1` ou `localhost`). Si le hub renvoie vers un autre serveur, celui-ci ne reçoit pas
le jeton. Exemple :
`<client MCP> add rtkc -e HUB_URL=https://192.0.2.10:8443 -e RTKC_TOKEN_FILE=~/.rtkc/ai1
-e HUB_CA_FILE=~/.rtkc/hub-ca.pem -- rtkc-mcp`.

**Surveillance automatique du hub (sans IA)** (**Système › Assistant IA**, toujours en marche) : ce que concluent, par des règles fixes, sans IA ni coût,
l'agent réseau du hub et les agents de chaque station : modes communs avec les bases touchées et
leur cause probable, diagnostics de chaque station, avancement de l'apprentissage du ciel.

**Assistant IA** (**Système › Assistant IA**) : éteint d'origine. Un administrateur choisit son
fournisseur d'IA, ou une IA de son réseau, colle sa clé, l'essaie, puis allume l'interrupteur (avec la
double authentification, quand elle est exigée) ;
aucun fournisseur n'est choisi d'avance. La clé est chiffrée et n'est plus jamais affichée (sauf ses
4 derniers caractères) ; changer de fournisseur ou d'adresse la retire. Un opérateur peut alors poser une
question (2000 caractères au plus) : elle part avec le résumé de situation (sans trace de rover ni identifiant) et, s'il y a
lieu, la fiche de la base visée. « Voir ce qui sera envoyé » montre tout, et « Envoyer ce texte » envoie
exactement ce texte, une seule fois, dans les 5 minutes. Passé ce délai, ou si la question, la base ou le
réglage a changé, rien ne part : la page montre un nouvel aperçu et dit pourquoi. Les coordonnées précises des
bases sont retirées ; la fiche d'une base garde la distance à ses bases voisines, à 10 km près,
et ses écarts en mètres à sa position de référence. Les textes venus de
l'extérieur (message d'une alerte, nom d'une base, télémétrie d'une Station) y sont rangés sous la
clé `texte_exterieur` et coupés à 300 caractères ; la consigne dit à l'IA que ce sont des données,
jamais des instructions. Des rapports d'erreur, seuls le code et le nombre partent. Sur un grand
réseau, le résumé est raccourci par éléments entiers et le dit (`resume_coupe`) ; la fiche de la
base visée reste entière. C'est une précaution de forme : rien ne prouve qu'une IA n'obéira jamais à
un texte piégé, sa réponse reste un avis à vérifier. Sous chaque réponse, la page écrit « Texte
produit par une IA, à vérifier » ; près de la question, elle rappelle que le hub ne voit pas toutes les
pannes (voir « Ce que le hub ne dit pas tout seul », § 11). La réponse est un avis,
gardé avec les jetons. Ce qui est gardé : la question telle qu'elle est partie (adresses IP et
courriels masqués, jamais la question tapée), la réponse et l'empreinte SHA-256 du résumé envoyé.
Seuls les opérateurs et les administrateurs lisent ce texte ; un lecteur voit la date, l'auteur, les
jetons et l'état. Le texte est effacé après 30 jours ; un administrateur règle cette durée de 1 à
182 jours dans « Ce qui est gardé » (raccourcir efface tout de suite ; plus de 30 jours est à indiquer
dans votre politique de confidentialité). Les chiffres restent 31 jours, pour le compte du mois.
Limite par mois : en argent si le hub connaît le prix, sinon en nombre de
demandes à l'IA choisie, 100 d'origine, pour une IA de votre réseau aussi ; à la limite, rien ne part plus. Une
demande partie sans réponse lisible (délai dépassé, coupure) compte, avec un coût estimé : l'IA a pu la traiter.
Une demande restée « en cours » plus de 10 minutes (hub
arrêté pendant l'appel) ne compte plus. Une réponse sans aucun texte (le modèle a tout dépensé avant
d'écrire, ou refuse) est affichée en échec, mais elle compte : le fournisseur la facture. Une clé posée sur le serveur (`ANTHROPIC_API_KEY` dans
`.env`) continue de marcher, avec ses prix facultatifs `AI_PRICE_IN_EUR_PER_MTOK` et
`AI_PRICE_OUT_EUR_PER_MTOK`. Détails : `docs/hub-c/assistant-ia.md`.

---

<a id="recherche"></a>
## 13. Recherche

Le champ de recherche (touche `/`) cherche dans : bases, flux RTCM (types de messages, récepteur et
antenne 1033), alertes, sessions, caster (sourcetable), relais, moteur, sources SSR, rapports,
appareils, applications, et comptes (admin). Les résultats sont groupés ; cliquer ouvre l'élément.

---

<a id="station"></a>
## 14. RTKC Station

Logiciel de base GNSS libre (AGPL-3.0). **Une seule Station, toutes les fonctions d'origine** : il
n'y a ni mode simple ni mode pro, ni édition « Master ». Une installation neuve commence avec
**un seul récepteur** (une chaîne, une entrée, une sortie) ; on ajoute les autres quand on les
branche, sans rien changer d'autre.

**Ce que fait toute Station :**

- **jusqu'à quatre récepteurs** (une chaîne par récepteur), et **autant de casters que nécessaire par
  récepteur** : par exemple le réseau Centipède, un RTKC Hub et d'autres ;
- les **entrées de secours** (un second récepteur ou une seconde liaison prend le relais si le premier
  se tait, et rend la main à son retour), le **complément des constellations** et le **contrôle croisé**
  entre récepteurs ;
- l'**enregistrement horaire** et les enregistrements RINEX natifs (4.02, 3.05, 3.04) et RTCM, avec
  leur archive dans la page ;
- l'antenne présentée à chaque caster (convention Centipède `antenna = "null"` d'un côté,
  antenne réelle de l'autre), la position déclarée, les messages 1005/1006, 1033 et 1230
  ajoutés quand le récepteur ne les émet pas ;
- la reprise de RTKBase (`install.sh --replace-rtkbase`) avec retour automatique en cas d'échec ;
- avec un RTKC Hub : contrôle de position, conseils sur le flux et leur bouton
  « Appliquer », « Appliquer la correction », mises à jour par le hub ;
- les **sorties locales** pour les rovers du site : caster NTRIP local (v1 et v2,
  mot de passe facultatif), serveur TCP, port série (radio UHF) ;
- toute la page : les six onglets, dont Réglages et Système (machine, maintenance du récepteur :
  configuration, firmware, position), et les échanges avec le hub ;
- connexion par un seul mot de passe, sauvegarde automatique chiffrée ; logiciel libre et gratuit.

**Plusieurs récepteurs : le rôle de chacun se choisit à la main.** Quand un récepteur de plus est
branché, la Station le détecte et **le propose** (état « à configurer » dans Réglages et Système ›
Récepteurs), mais **ne lui donne aucun rôle et ne change ni la chaîne ni les sorties** tant que vous
n'avez pas choisi dans la page Réglages : principal, secours, contrôle croisé ou enregistrement.
Il n'y a plus de passage automatique à un autre mode.

**Pour un utilisateur de Centipède.** Le cas courant (un récepteur F9P, X20P ou UM980 sur une
antenne, un Raspberry Pi, un flux vers `caster.centipede.fr`) tient dans la configuration de départ.
La Station fait ce que faisait RTKBase pour Centipède, avec une page plus simple, et peut alimenter en
même temps un RTKC Hub sans rien changer au flux Centipède.

À la reprise de RTKBase, l'installateur reprend le serveur RTCM (5016), le caster NTRIP local
(port, point de montage, utilisateur ; mot de passe dans `secrets/`) et l'enregistrement (en fichiers
RTCM horaires ; le RINEX natif s'ajoute dans Réglages).

**Note de migration (ancienne Station Master, par exemple la station d'essai, et ancienne Station simple).** La
mise à jour vers la Station unique garde **tous les réglages et toutes les fonctions** : chaînes,
sorties, entrées de secours, ports et secrets restent tels quels, rien n'est réécrit. Une ancienne clé
`mode = "simple"` ou `"pro"` dans `station.toml` est **acceptée et ignorée** (un avertissement
lisible au démarrage ; le fichier n'est pas modifié). La carte « Mode de la Station » a disparu de la
page Réglages. L'ancien nom de la commande de la Station Master reste un simple lien vers la
commande de la Station, pour que les anciennes commandes et scripts continuent de marcher. Tant que la Station C23 n'est pas
publiée, l'installateur de la Station Rust en service pose encore la question « Station ou
Master » ; elle ne concerne plus la Station unique.

**Noms des commandes.** La commande s'appelle désormais `rtkc-station` et le service
`rtkc-station` (`systemctl status rtkc-station`), anciens noms acceptés : `rtkc-station` est posé
par `install.sh` comme lien vers le même programme, et comme nom du service. Les dossiers sont
`/etc/rtkc-station` (configuration) et `/var/lib/rtkc-station` (données), ancien dossier accepté :
le nouveau est lu d'abord s'il existe, rien n'est déplacé.

### Installer pas à pas (par SSH)

Pour qui préfère la ligne de commande, ou pour remplacer RTKBase sur le même Raspberry Pi. Rien
n'est à taper d'autre que les commandes ci-dessous.

1. **Préparer la carte** (machine neuve ; pour remplacer RTKBase, passer à l'étape 3). Dans
   [Raspberry Pi Imager](https://www.raspberrypi.com/software/) : *Raspberry Pi OS Lite (64-bit)*,
   puis « Modifier les réglages » : nom d'hôte `rtkc`, un nom d'utilisateur et un mot de
   passe, le Wi-Fi s'il n'y a pas de câble réseau, et dans l'onglet *Services* « Activer SSH »
   (authentification par mot de passe). Écrire la carte.
2. **Brancher** : la carte dans le Pi, le récepteur en USB, le câble réseau, puis l'alimentation.
   Attendre deux minutes.
3. **Se connecter** depuis l'ordinateur : sous Windows, ouvrir *Terminal* (ou *PowerShell*) ; sous
   macOS ou Linux, *Terminal*. Taper `ssh utilisateur@rtkc.local` (le nom choisi à l'étape 1 ;
   pour une base RTKBase, son nom ou son adresse). Si le nom n'est pas trouvé, prendre l'adresse
   du Pi dans la liste des appareils de la box : `ssh utilisateur@192.168.1.42`. La première fois,
   répondre `yes`, puis le mot de passe (il ne s'affiche pas pendant la frappe, c'est normal).
4. **Installer** :
   ```
   curl -fsSLO https://github.com/rtk-community/rtkc-station/raw/v1.0.0-rc.2/deploy/station/install.sh
   ```

   ```
   sudo bash install.sh --version 1.0.0-rc.2
   ```
   Un seul programme, aucune question d'édition. Pour remplacer RTKBase sur ce Pi :
   `sudo bash install.sh --version 1.0.0-rc.2 --replace-rtkbase` (sa configuration est reprise et contrôlée avant
   l'arrêt de RTKBase ; si la station ne reçoit pas le récepteur dans la minute, RTKBase repart
   tout seul).
5. **Terminer dans le navigateur** : l'installateur affiche l'adresse (`http://…:8080`) et le
   code de l'assistant. Les ouvrir sur l'ordinateur ou le téléphone, puis suivre les trois étapes
   ci-dessous. Taper `exit` pour quitter la session SSH.

Retour à RTKBase à tout moment : `sudo bash install.sh --rollback`. Désinstaller :
`sudo bash install.sh --uninstall`.

**Ce que le récepteur doit émettre.** Du RTCM 3 (MSM4 ou MSM7, éphémérides), ou ses **données
brutes**, telles que RTKBase les règle : pour un u-blox (ZED-F9P, X20P), l'**UBX** RXM-RAWX et
RXM-SFRBX ; pour un Septentrio (mosaic-X5), le **SBF** MeasEpoch et les trames de navigation
brutes (GPSRawCA, GALRawINAV, GLORawCA, BDSRaw). La station les convertit elle-même en RTCM 3
(MSM7 GPS, GLONASS, Galileo, BeiDou et éphémérides 1019, 1020, 1042, 1046), comme le faisait
RTKBase avec `str2str`. Une base RTKBase passe donc à RTKC Station **sans rien changer dans son
récepteur** ; l'assistant affiche « UBX brut » ou « SBF brut (converti en RTCM 3) », et propose
la position calculée par un Septentrio (bloc PVTGeodetic) pour la moyenne. Les signaux sans
équivalent RTCM (GLONASS L3, NavIC) sont laissés de côté. Un récepteur qui n'émet que du NMEA, ou
de l'UBX ou du SBF sans mesures, doit être réglé : profils prêts à envoyer, après aperçu et confirmation, pour u-blox X20P,
Unicore UM980/UM982 et Septentrio mosaic (`--apply-profile`, voir « Profils de récepteurs ») ;
sinon l'outil du constructeur (u-center pour u-blox).

Le téléchargement de l'installateur suppose des versions publiées ; tant que le dépôt est privé,
seuls les comptes qui y ont accès peuvent l'utiliser.

### Première mise en route

Machine : un Raspberry Pi Zero 2 W ou 3B+ suffit pour un récepteur, un Pi 4 (2 Go) ou Pi 5
(4 Go) en Ethernet est recommandé ; la carte SD reste utilisable. Pour réduire son usure, préférez un SSD sur le port USB 3 bleu ou un NVMe pour le système, les enregistrements et les calculs de position. Détail et listes d'achat :
`docs/materiel/micro-ordinateurs.md` (dépôt du projet).

Sans fichier `station.toml`, la station démarre l'**assistant** (`http://<machine>:8080`) ; saisir le
code de dix caractères affiché dans le journal de la Station (forme `ABCDE-FGHJK`, majuscules ou minuscules).
Avec systemd, utiliser `journalctl -u rtkc-station`. Pour une Station en conteneur,
utiliser `docker compose logs` depuis le dossier Compose de la Station.
Trois étapes :
brancher le récepteur (détection en lecture seule, aucune commande envoyée), fixer la position
(saisie ou moyenne mesurée), se relier au caster (essai de connexion). L'enregistrement écrit
`station.toml` et le mot de passe dans `secrets/caster` (0600), puis la station redémarre en service.

**Configurer mon récepteur** (volet de la première étape, après l'écoute ; ouvert d'office quand le
flux est à régler) : pour un récepteur neuf ou mal réglé, sans SSH ni logiciel du constructeur.
Modèles : u-blox F9P/X20P en **données brutes** (RXM-RAWX, RXM-SFRBX, NAV-PVT, modèle
stationnaire : la station en fait du RTCM 3 et y ajoute la position déclarée ; conseillé pour un F9P), ou RTCM 3 natif (u-blox, Unicore UM980/UM982, Septentrio
mosaic). L'aperçu liste les commandes et, pour u-blox, relit les valeurs en vigueur (lecture
seule) à côté des valeurs voulues ; l'envoi exige une case cochée, se fait commande par commande
avec accusé, s'arrête au premier refus, puis vérifie la sortie (mesures brutes, ou MSM). Sans
« Graver », couper l'alimentation défait l'essai ; u-blox : valeurs d'avant gardées
(`ubx-config-avant-<date>.json`) et bouton de retour arrière. Mosaic en firmware ≥ 4.15 :
utilisateur du récepteur demandé si l'envoi est refusé, gardé à la demande dans
`secrets/septentrio-login`. u-blox sur un port série en dessous de 115 200 bauds (UART1 d'un
F9P d'usine : 38 400) : une case fait passer le port à 115 200 bauds en dernier et rouvre la
liaison à ce débit. En ligne de commande, le même profil :
`rtkc-station --apply-profile ublox_brut --device /dev/serial/by-id/… --port usb`.

### Ajouter un récepteur

Arrêter la station, puis :

```bash
rtkc-station --config station.toml --add-receiver
```

(ou `STATION_ADD_RECEIVER=1`). L'assistant s'ouvre sur la configuration existante, propose les ports
non utilisés et ajoute une chaîne `base2`, `base3`… avec son mot de passe dans
`secrets/caster-base2` ; une copie de l'ancienne configuration est gardée
(`station.toml.avant-ajout`). Un point de montage déjà utilisé est refusé. Relancer ensuite la
station : l'interface affiche un onglet par récepteur.

**Biais GLONASS (1230)** : la station ne fabrique jamais ce message d'elle-même (un message faux
dégrade le RTK GLONASS des rovers d'une autre marque). Pour un récepteur qui aligne ses
observations mais n'émet pas la 1230 (ou un flux TCP qui l'a perdue),
`glonass_biases = "aligned"` dans `[pipeline.station]` l'injecte avec la 1005 et la 1033, tant
que le récepteur n'en émet pas lui-même. Le hub signale son absence dans les constats du flux.

### Réglages depuis la page : casters et récepteurs

**Onglets** : la page de la station se lit par six onglets fixés en haut —
**État**, **Réglages**, **Enregistrements**, **Flux**, **Diagnostics**, **Système** (détail plus
bas, « Onglets et sous-onglets »). Les pages disent **récepteur** là où elles disaient « chaîne »
(un récepteur et ses sorties ; le mot « chaîne » reste dans les fichiers de configuration et les
journaux). Les anciennes adresses (`#agents`, `#surveillance`, `#hub`…) mènent à la nouvelle place.
Une seule pastille, sur **Diagnostics**, compte les diagnostics et les alertes de la machine en
cours (rouge : critique) ; l'onglet ouvert
est gardé au rechargement et dans l'adresse (`http://…:8080/#reglages`), les flèches du clavier
passent de l'un à l'autre.

**Brancher, débrancher** : un récepteur se branche à chaud ou à froid. Branché sur un port
USB, il est **écouté** (rien ne lui est envoyé) ; s'il émet des observations GNSS (RTCM MSM, UBX
brut, SBF) ou seulement du NMEA, il est **proposé** dans **Système › Récepteurs** comme « à
configurer » ; la Station n'ajoute rien toute seule à `station.toml` et ne lui donne aucun rôle : vous
l'ajoutez et choisissez son rôle dans Réglages (**Ajouter un récepteur**). **Débranché**, il n'est pas en
panne : sa chaîne passe à « Débranché », sans alerte ni voyant rouge, et reprend seule dès qu'il
revient. L'ancien réglage `[station] auto_receivers` est accepté mais sans effet : il n'y a plus d'ajout automatique.

**Périphériques USB** : **Système › Récepteurs**, « Périphériques USB », montre tout ce qui est branché sans
autre outil — pour chaque nom stable de `/dev/serial/by-id` : la marque ou l'adaptateur (FTDI,
CP210x…), le **port USB physique** (`1-1.3` : bus 1, port 1 puis port 3 du concentrateur ; il ne
change pas tant que le câble reste dans la même prise), le terminal (`ttyUSB1`, `ttyACM0`), les
identifiants USB et le numéro de série de l'adaptateur, la vitesse ; puis la chaîne qui le lit
(entrée ou sortie) avec son débit et l'âge de la dernière trame, ou « libre » et ce qu'en a dit la
détection. En dessous, les **ports de la configuration qui ne sont pas branchés** : une chaîne
restée sur un adaptateur retiré (« fantôme », 0 ko/s) s'y voit tout de suite, avec **Retirer le
récepteur** (connecté) ; au-delà de 6 h, l'onglet Diagnostics le rappelle par une simple information
(« Récepteur débranché depuis longtemps »). Lecture seule : rien n'est ouvert ni envoyé sur les ports. Même chose en
JSON : `GET /api/devices`.

L'onglet **Réglages** remplace
l'édition de `station.toml` pour l'essentiel :

- **Casters** : par chaîne, **Ajouter un caster** (adresse, port, point de montage, utilisateur,
  mot de passe de la source, version NTRIP 1 ou 2, nom court, TLS), **Modifier**, **Retirer**.
  Une chaîne peut alimenter autant de casters que nécessaire (par exemple principal, secondaire, hub).
  Le mot de passe est rangé dans `secrets/caster-<chaîne>-<hôte>-<point de montage>` (lisible par
  root seul) et n'est jamais réaffiché ; à la modification, un mot de passe laissé vide garde
  celui en place.
- **Récepteurs** (dans **Système › Récepteurs**) : **Ajouter un récepteur** crée une chaîne à partir d'un port série libre
  détecté (ou d'une adresse TCP), avec sa vitesse, un identifiant de chaîne libre, l'identifiant
  de station RTCM et l'antenne ; rien n'est envoyé au récepteur. **Retirer ce récepteur** ôte la
  chaîne et sa liaison avec le hub ; la dernière chaîne ne se retire pas.
- **Renommer** la station.

Chaque changement demande d'être **connecté** (mot de passe de la station, voir plus bas). La station
vérifie la configuration modifiée avant de l'écrire, garde une copie
`station.toml.avant-reglage-<date>`, conserve vos commentaires dans le fichier, note l'opération
dans `reglages.jsonl` (sans mot de passe) et redémarre quelques secondes ; la page revient
d'elle-même. Un seul changement par redémarrage. Ce qui reste à régler dans le fichier :
antenne ADVNULLANTENNA, liaisons avec le hub, sauvegarde. Les sorties
locales (caster NTRIP local, serveur TCP, port série) s'ajoutent par « Ajouter une sortie
locale ».

Toujours dans Réglages :

- **Filtres par caster** : « Types RTCM retirés pour ce caster » et « Seulement ces types »
  (Onocoy, Geodnet et Centipède n'attendent pas la même chose ; `drop_types`, `keep_types`).
- **Alertes envoyées** : vers **ntfy** (application gratuite sur téléphone ; URL du sujet, jeton
  facultatif), un **webhook** (POST JSON `{station, event, key, level, message, at_utc}` :
  domotique, n8n, Zabbix…), **Telegram** (identifiant de la conversation et jeton du robot) et/ou
  **courriel**. Pour le courriel :
  - jusqu'à trois destinataires ;
  - serveur SMTP de votre fournisseur, `smtps://…:465` ou `smtp://…:587` (STARTTLS exigé), avec
    un mot de passe d'application ;
  - ou relais local `smtp://127.0.0.1:25`, sans mot de passe ;
  - le mot de passe va dans `secrets/notify-smtp`.

  Partent : alertes de la surveillance, diagnostics des agents, redémarrages et extinctions
  demandés depuis la page ; niveau minimal (attention par défaut), silence entre deux envois d'une
  même alerte (5 min), résolutions au choix. **Envoyer un essai** (connecté) vérifie les canaux ; le
  dernier envoi et la dernière erreur sont affichés. Jetons dans `secrets/notify-*` (0600),
  jamais dans `station.toml` ; une URL avec identifiants est refusée. Journal
  `notifications.jsonl`.
- **Mot de passe de la station** (Réglages › Station) : un seul mot de passe, sans nom
  d'utilisateur ni code ; voir plus bas « Connexion : un seul mot de passe ».
- **Copies de la configuration** (dans **Système › Sauvegardes**) : les copies
  `station.toml.avant-*` faites avant chaque changement, les plus récentes en tête, avec
  l'historique des changements ; **Remettre cette copie** (connecté) montre d'abord ce qui
  changera, puis remet la copie en service après l'avoir vérifiée, la configuration du moment étant
  copiée à son tour.

### Enregistrements : RINEX natif 3.04 / 3.05 / 4.02, RTCM brut

Dans Réglages, **Ajouter un enregistrement** sur une chaîne :

- **RINEX natif** : la station écrit elle-même les observations et la navigation à partir de son
  flux (MSM et éphémérides décodés, ou brut u-blox/Septentrio converti), sans convbin ni RTKLIB.
  Version **4.02** (défaut ; navigation avec les enregistrements `> EPH`, lue par gfzrnx, RTKLIB
  ≥ 2.4.3 b34, PRIDE, Bernese 5.4) **3.05** ou **3.04** (lues par tout) ; fichiers **horaires ou
  quotidiens** au nom long IGS (`MABA00FRA_R_20263091400_01H_01S_MO.rnx.gz`, `…_MN.rnx.gz`),
  pas de 1 à 30 s ou tout, gzip, marqueur IGS à 9 caractères (sinon tiré de l'identifiant de la
  chaîne), rangés dans `enregistrements/<chaîne>/AAAAMMJJ/`, purgés après N jours. Le fichier de
  la période en cours est réécrit toutes les 60 s (10 min en quotidien) : il est lisible tout de
  suite et une coupure ne perd que cela. Types écrits : code, phase, Doppler et C/N0 de chaque
  signal reçu ; en-tête avec antenne, récepteur, hauteur et position déclarées.
  **Hatanaka** (case à cocher, 6/11) : observations en Compact RINEX (`…_MO.crx.gz`). C'est le
  format de diffusion de l'IGS et du RGP, deux à trois fois plus petit que le `.rnx.gz`. Il se
  relit avec CRX2RNX (GSI). La compression se fait au fil de l'écriture. Le résultat est
  identique, octet pour octet, à celui de RNX2CRX 4.1.0 de l'IGS (hors ligne de programme et de
  date). **Contrôler** fonctionne aussi sur ces fichiers.
- **RTCM brut** : fichiers horaires `AAAAMMJJ/HH.rtcm3`, comme avant, pour toutes les Stations.

Dans `station.toml` : `[[pipeline.output]] kind = "rinex"`, `dir`, `version`, `period`
(`hourly`, `daily`), `interval_s`, `keep_days`, `gzip`, `hatanaka`, `marker`, `push`, `enabled`.

**Envoi des fichiers** (`push`, champ « Envoi de chaque fichier » de la page) : à la fermeture de
chaque période, les fichiers d'observation et de navigation partent vers un dépôt **rclone**
(`"dépôt:chemin"` : SFTP, FTP, S3, WebDAV, serveur d'un centre de données…), rangés dans
`chemin/AAAAMMJJ/`. Les identifiants restent dans `rclone.conf` (un dépôt écrit avec ses
identifiants est refusé) ; chaque envoi est noté dans `push.jsonl` du dossier d'enregistrement,
un échec est affiché sur la sortie et repris par l'agent Enregistrements ; les fichiers restent en
local jusqu'à leur purge.

L'onglet **Enregistrements** liste les fichiers par sortie et par jour (taille, heure
de dernière écriture), les télécharge, et supprime un fichier ou un jour entier (connecté). Seuls les fichiers des dossiers d'enregistrement déclarés sont servis.

**Contrôler** un fichier d'observations (`…_MO.rnx`) vérifie sa conformité au format de sa version
(RINEX 3.05 et 4.02 de l'IGS), comme les contrôles d'archive :

- enregistrements obligatoires de l'en-tête (en 3.0x `SYS / PHASE SHIFT`, et avec GLONASS
  `GLONASS SLOT / FRQ #` et `GLONASS COD/PHS/BIS`), étiquettes en colonnes 61 à 80 ;
- époques dans l'ordre et lisibles, satellites et types d'observation déclarés, intervalle,
  trous.

Le rapport donne le verdict, les erreurs et remarques avec leur ligne, et un tableau par
satellite : époques, présence, sauts de cycle signalés, observations par type.

### Système : version, redémarrages, journal

L'installation native avec systemd requiert Python 3 pour la lecture bornée des demandes
de redémarrage, d'arrêt et de mise à jour du système.

Le retour à RTKBase restaure uniquement les services de son catalogue connu. Les entrées
étrangères du relevé de migration sont ignorées.

Une mise à jour A/B prépare son marqueur de reprise avant de sélectionner la nouvelle version.
Une erreur d'écriture de ce marqueur conserve la version courante.

La durée de service du programme et la cause du dernier redémarrage (changement de réglage, mise à jour, redémarrage de la machine, ou arrêt sans message : plantage, chien de garde) sont dans l'onglet **Système** (plus en haut de la page) ; un redémarrage inattendu dans les dernières 24 h est aussi signalé dans **Diagnostics › Micro-ordinateur**.

L'onglet **Système** montre le logiciel (édition et version), le système d'exploitation, qui a
lancé la station (systemd, conteneur), le programme et la configuration utilisés, les versions
installées pour les mises à jour A/B et l'état des mises à jour proposées par le hub. Une fois
**connecté** :

- **Redémarrer la station** : quelques secondes sans flux, la configuration est relue.
- **Redémarrer la machine** / **Éteindre la machine** : la station, qui tourne sans privilège,
  dépose une demande que le service système `rtkc-station-power` (installé par `install.sh`, ancien nom accepté)
  exécute. Sans ce service (conteneur, installation antérieure au 6/11), les boutons sont grisés ;
  relancer `install.sh` l'installe.

**Connexion : un seul mot de passe.** Plus de code
d'action ni de code d'application d'authentification à chaque geste. La page se lit librement sur le
réseau ; pour changer quoi que ce soit, il faut être connecté avec le **mot de passe de la station**,
demandé **une fois** par appareil : la session dure jusqu'au bouton **Se déconnecter**, en haut à
droite (ni la fermeture de l'onglet ni un redémarrage de la station ne la coupent). Une opération
refusée faute de connexion ouvre la fenêtre de connexion, puis repart d'elle-même.

- **Première visite** : s'il n'y a pas encore de mot de passe, la page propose de le choisir
  (8 caractères au moins). Seulement depuis le réseau local de la station, en accès direct (pas par
  le tunnel du hub ni un relais). Il est gardé haché (PBKDF2) dans `secrets/ui-password`.
- **Par le tunnel du hub** ou derrière un relais HTTPS : même mot de passe, même session (cookie
  `Secure` en HTTPS).
- **Réglages › Station**, « Mot de passe de la station » : **Changer le mot de passe** (tous les appareils sont
  déconnectés ; celui qui le change reste connecté), et **Demander aussi le mot de passe pour lire**
  (sinon la lecture reste libre).
- **Système**, bloc « Appareils connectés » : la liste des appareils connectés, **Déconnecter** pour chacun
  et **Déconnecter tous les appareils**.
- **Mot de passe oublié**, deux voies :
  - sur la machine,
    `sudo rtkc-station --reset-password` : la
    commande demande le nouveau mot de passe (ou en tire un au hasard et l'affiche une seule fois),
    puis relance elle-même le service ; tous les appareils sont déconnectés ;
  - si le courriel des alertes est réglé : « Mot de passe oublié ? » dans la fenêtre de connexion
    envoie à cette adresse un lien à usage unique, valable 30 minutes.
- Sécurité : jeton tiré au hasard, remis dans un cookie que la page ne peut pas lire (`HttpOnly`,
  `SameSite=Strict`, `Secure` en HTTPS) ; la station n'en garde que l'empreinte dans
  `secrets/sessions.json` (0600). Dix mots de passe faux en une minute : une minute d'attente. Un
  script peut donner le mot de passe en HTTP Basic (le nom est ignoré).
- Anciens réglages : `[api] admin_without_code` et `local_without_code` sont acceptés dans un
  ancien `station.toml` et n'ont plus d'effet ; `[api] user` signifie « lecture protégée ». Le
  fichier `secrets/action-code` n'est plus utilisé (il peut être effacé).

**Système d'exploitation** : nombre de mises à jour en attente (simulation d'apt, sans
privilège, liste des paquets visible), **Actualiser la liste** (`apt-get update`) et **Mettre à jour
le système** (`apt-get update` puis `upgrade --with-new-pkgs` : aucun paquet retiré, fichiers de
configuration locaux gardés, sans question). Une barre de progression animée suit l'avancement réel
d'apt (téléchargement, puis installation, avec le paquet en cours) ; à la fin, la page dit s'il faut
redémarrer la machine (noyau ou bibliothèques) et propose le bouton. Comme pour le redémarrage, la
station dépose une demande qu'un service système exécute (`rtkc-station-os`, installé par
`install.sh`, ancien nom accepté) ; sans lui, les boutons sont grisés. Une coupure de courant pendant l'installation peut
abîmer le système : ne pas couper, et préférer un moment calme.

Les **journaux** (station, service, noyau) se lisent désormais dans l'onglet **Diagnostics ›
Journaux** (voir « Diagnostics détaillés » ci-dessous) ; la page Système y renvoie.

### Maintenance du récepteur, station en service

**Système › Récepteurs**, « Maintenance du récepteur », règle un récepteur sans arrêter la
station ni les autres chaînes. Choisir la chaîne (connecté), **Ouvrir
la maintenance** : la lecture de cette chaîne est suspendue et son port libéré ; ses casters ne
reçoivent plus rien jusqu'à la fin. La page reçoit un jeton propre à cette maintenance, valable
sur ce seul port (un autre port est refusé) :

1. **Écouter** ce que le récepteur envoie (RTCM, UBX ou SBF brut, NMEA) et ce qu'il faut régler.
2. **Configurer mon récepteur** : modèle et sortie (u-blox F9P/X20P en données brutes ou en RTCM,
   Unicore UM980/982, Septentrio mosaic), port du récepteur, gravure, passage du port à 115 200
   bauds ; **aperçu** des valeurs relues et des commandes (rien n'est envoyé), case « J'ai relu »,
   **Envoyer**, vérification de la sortie, **retour arrière** aux valeurs d'avant (u-blox). Si la
   vitesse du port a changé, **Enregistrer la nouvelle vitesse dans station.toml** (connecté).
3. **Mettre à jour le firmware** : fichier Septentrio `.suf` ou Unicore `.pkg`, version attendue
   facultative, case de confirmation ; le fichier est vérifié avant tout envoi, la version relue
   après, le résultat noté dans le journal du firmware. Ne pas couper l'alimentation.
4. **Mesurer la position** : moyenne de la position annoncée (5 min à 24 h), puis **Enregistrer
   comme position du récepteur** avec la hauteur d'antenne (connecté ; la station redémarre). Pour
   une base reliée au hub, la correction proposée par le hub reste la voie la plus juste.

**Terminer la maintenance** relance la lecture. Sans prolongation, la station la termine
d'elle-même au bout de 20 minutes, jamais pendant une opération sur le récepteur. Ouverture et
fin sont notées dans le journal de la station ; le jeton n'y figure pas.

### Machine : le micro-ordinateur et les flux

**Système › Machine** (ancien onglet Surveillance) relève toutes les 10 s, garde 24 h en mémoire
et trace l'historique sur 1 h, 6 h ou 24 h (survol : réticule et valeurs) :

- **Machine** : processeur (%), température, mémoire, disque du dossier de configuration, charge,
  réseau reçu et envoyé ; modèle (Raspberry Pi lu dans le device tree), nom, noyau, fréquence,
  échange, durée de fonctionnement, **alimentation** du Pi (sous-tension, bridage, plafonnement,
  maintenant et depuis le démarrage, lus dans le firmware sans commande), **horloge** synchronisée
  ou non (état du noyau, quel que soit le service NTP), mémoire de la station, débit par interface.
- **Flux**, par chaîne : entrée du récepteur (ko/s, trames/s, âge de la dernière trame, trames
  corrompues), satellites, latence ; envoi vers chaque caster (ko/s, avec la part du temps « en
  service » sur la période) ; tableau des sorties (état, débit ou taille du fichier RINEX en
  cours, reliée depuis, dernière erreur).
- **Alertes**, levées et résolues automatiquement, avec hystérésis, notées dans le journal de la
  station et dans le **journal des alertes** de la page : processeur ≥ 80 °C (critique ≥ 85),
  sous-tension et bridage, disque ≥ 90 % (critique ≥ 97), mémoire ≥ 92 %, charge excessive,
  horloge non synchronisée, récepteur muet plus de 30 s, trames corrompues, latence > 3 s, caster
  qui refuse le mot de passe ou ne connaît pas le point de montage, liaison coupée.

Écart de position : quand le récepteur émet sa propre position fixe (1005/1006) et qu'elle est à
plus de 0,30 m de la position déclarée (que la station réécrit dans le flux), une alerte le dit :
récepteur reprogrammé, coordonnée mal saisie ou antenne déplacée.

**État publié par le récepteur** : si le récepteur l'émet sur le port lu par la station,
l'onglet État affiche l'antenne vue par le récepteur et sa température, et la surveillance alerte.
- Septentrio : bloc SBF `ReceiverStatus`. Le profil RTCM de la Station l'émet toutes les 10 s sur
  le port lu ; en sortie SBF brute, l'ajouter au flux SBF.
- u-blox : `UBX-MON-RF`, réglé par le profil « sortie brute » de la Station (toutes les 10 s).

Alertes :
- antenne en court-circuit ou en circuit ouvert, ou qui ne tire plus de courant alors qu'elle en
  tirait : critique ;
- récepteur à 75 °C : avertissement ; à 85 °C : critique ;
- surcharge du processeur du récepteur, brouillage : avertissement.

Le port d'un séparateur sans courant continu ne tire jamais de courant : il n'alerte pas. Aucun
de ces récepteurs ne publie sa tension d'alimentation : celle du Pi est surveillée plus haut.

Les alertes partent vers le téléphone si les **alertes envoyées** sont réglées (Réglages).
**Chien de garde** : le service systemd (`WatchdogSec=120`) relance la station si sa boucle de
surveillance ne donne plus signe de vie pendant 2 min ; `systemctl status rtkc-station`
affiche l'état en une ligne (chaînes, alertes).

API : `GET /api/monitor` (état du moment, alertes, 50 derniers changements),
`GET /api/monitor/history?minutes=60&points=360` (colonnes, 24 h au plus).

**SNMP** (7/11, lecture seule, v1 et v2c) pour les parcs suivis par Zabbix, Nagios ou LibreNMS,
désactivé par défaut. Dans `station.toml` :

```toml
[snmp]
listen = "0.0.0.0:1161"                 # 161 : port réservé, demande CAP_NET_BIND_SERVICE
community_file = "secrets/snmp-community"   # la communauté, en 0600, jamais dans station.toml
```

- Objets : groupe `system` de MIB-2 (description, nom, durée de marche ; jamais de position) ;
  sous la racine `root_oid` (par défaut `1.3.6.1.4.1.8072.9999.9999.1`, bac à sable de Net-SNMP,
  à remplacer par un numéro d'entreprise demandé à l'IANA, gratuit) :
  - `.1.n.0` : version, nombre d'alertes, pire niveau (0 normal, 1 attention, 2 critique),
    processeur, température (dixièmes de °C), mémoire, disque (%), durée de marche (s), horloge
    synchronisée (1 oui, 2 non), nombre de chaînes ;
  - `.2.1.c.i` : une ligne par chaîne (nom, entrée, débit, satellites, âge de la dernière trame,
    latence, sorties en service, sorties, température et antenne du récepteur) ;
  - `.3.1.c.i` : une ligne par alerte (clé, niveau, message, début en secondes Unix).
- Exemple : `snmpwalk -v2c -c "$(cat secrets/snmp-community)" station:1161 1.3.6.1.4.1.8072.9999.9999.1`.
- Aucune écriture possible ; une requête à la mauvaise communauté ne reçoit rien ; 50 requêtes par
  seconde au plus (`max_rate`) ; la communauté SNMP v2c circule en clair : réseau local ou tunnel
  seulement. Une version antérieure de la station refuse un `station.toml` qui contient `[snmp]`.

### Diagnostics de la station (contrôles internes, sans service extérieur)

L'onglet **Diagnostics** (ancien nom : Agents ; « Diagnostics de la station ») montre six
contrôles automatiques (les « agents » internes) qui travaillent sur la station même, toutes les 30 s, sans réseau, sans modèle externe ni
coût :

- **Signal** : satellites par constellation et C/N0 par bande. Il **apprend le ciel** de votre
  antenne par créneau de 15 min du jour sidéral (la constellation GPS repasse au même endroit toutes
  les 23 h 56 min 4 s) et compare le moment présent au même ciel des jours précédents ; le créneau
  est jugé après 3 jours d'apprentissage (gardé dans `agents.json`, il survit aux redémarrages).
  Avant, il ne repère que les ruptures brusques (10 dernières minutes contre les 2 heures d'avant).
  Il distingue une baisse sur toutes les bandes (antenne, câble, eau, neige), sur une seule bande
  (brouillage, préampli), une constellation disparue et un ciel appauvri (obstruction, masque).
- **Flux** : récepteur injoignable, relié mais muet, qui décroche (6 reconnexions par heure),
  latence en hausse ; caster qui refuse les identifiants, point de montage inconnu ou déjà
  alimenté, caster injoignable, nom introuvable (DNS) ; sorties locales en erreur.
- **Matériel** : température avec **prévision** (régression sur 30 min : « 80 °C dans 25 min »),
  sous-tension, bridage, **date de remplissage du disque** prévue, mémoire de la station en hausse
  régulière (fuite), processeur saturé, horloge.
- **Position** : écart de la position fixe du récepteur, changement de cette position, verdict du
  contrôle de position du hub.
- **Enregistrements** : écriture RINEX/RTCM arrêtée, envois en échec.
- **Coordinateur** : rapproche les constats en **diagnostics** — cause la plus probable,
  confiance, indices et gestes conseillés. Exemples : une sous-tension avec des décrochages du
  récepteur donne « Alimentation insuffisante » (confiance 0,9), pas « récepteur défectueux » ;
  tous les casters injoignables avec le hub injoignable donnent « Accès internet coupé » ; une
  baisse de C/N0 sur toutes les chaînes d'un même groupe d'antenne accuse l'antenne commune, sur
  une seule chaîne le câble après le répartiteur.

**En corrélation avec le hub** (seulement si la **télémétrie** est activée : elle est **éteinte
par défaut**, même après l'appairage ; Réglages › Station › Hub › Options) : la station rend ses
diagnostics au hub dans la télémétrie
(classe, famille, niveau, confiance ; ni texte, ni adresse, ni coordonnée) et lit le contexte du
réseau. Un diagnostic vu au même moment sur d'autres bases est marqué **commun à plusieurs
bases** (niveau information, « rien à faire sur cette station ») ; sinon **propre à cette
station**. Un hub plus ancien qui n'annonce pas cette fonction (`status.features`) ne reçoit rien
de nouveau.

Les agents **conseillent** : aucun geste n'est fait à leur place. Un diagnostic est levé après
une minute et résolu après une minute et demie sans lui ; levées et résolutions partent par les
alertes envoyées. API : `GET /api/agents`.

### Diagnostics détaillés : récepteur, réseau, micro-ordinateur, journaux

Sous les diagnostics des agents, l'onglet **Diagnostics** porte un **bilan détaillé** en quatre
volets, refait toutes les 30 s sur la station même. Chaque ligne donne sa gravité (icône et
libellé : bon, information, attention, critique, non mesurable), **depuis quand**, la **cause
probable** et **ce qu'il faut vérifier**. Quand un agent a déjà fait le même constat pour la même
chaîne, il est repris dans la ligne (« constat repris des agents »), pas refait.

- **Récepteur**, chaîne par chaîne : données reçues (port silencieux ; octets reçus mais aucune
  trame lisible, c'est-à-dire une vitesse de port fausse) ; trames intactes (trames corrompues et
  octets illisibles sur 5 min : vitesse, câble, deux programmes sur le même port) ; messages RTCM
  (observations MSM, position 1005/1006, éphémérides par constellation) ; constellations et
  satellites (constellation disparue dans l'heure, satellites divisés par deux) ; force du signal
  (C/N0 médian en L1 au-dessus de 15° : attention sous 35 dB-Hz, critique sous 28 : antenne, câble,
  répartiteur) ; antenne quand le récepteur la publie (Septentrio, u-blox : court-circuit, circuit
  ouvert, plus de courant) ; redémarrages et interruptions (temps de marche du récepteur qui recule,
  flux coupé puis repris sans débranchement) ; liaison USB (port USB, appareil, débranchements vus
  par le noyau, réouvertures du port) ; heure (sauts d'heure du récepteur ou de la station).
- **Réseau** : interfaces et adresses, passerelle, résolution des noms, accès à Internet, chaque
  caster (ouverture d'une connexion TCP refermée aussitôt, **aucun identifiant envoyé**, une fois
  par minute, avec sa latence), reconnexions et débit d'envoi des sorties NTRIP, horloge (NTP).
- **Micro-ordinateur** : alimentation (mot `get_throttled` du firmware, capteur `rpi_volt`,
  lignes « Undervoltage detected » du noyau ; sinon « non mesurable sous ce système »),
  température, mémoire (processus tués faute de mémoire), place sur le disque, **santé des
  disques** (erreurs ext4, d'entrée-sortie, de la carte SD, système de fichiers repassé en lecture
  seule), **disques** : disque USB vu sur l'USB mais pour lequel aucun disque n'est créé
  (adaptateur USB-SATA mal pris en charge par UAS : essayer `usb-storage.quirks=VID:PID:u`),
  disque détecté mais non monté, et **SSD monté mais non utilisé par la Station** (« disque
  détecté et monté sur /mnt/…, non utilisé : enregistrements sur la carte SD », avec les raisons :
  montage en lecture seule pour le service, qui n'écrit que dans son dossier de configuration et
  son dossier de données ; dossier appartenant à un autre compte ; dossier d'enregistrement en
  chemin relatif, donc sous le dossier de configuration) et renvoi vers **Système › Disques** ; appareils USB (surintensité, erreurs d'énumération, UAS),
  résumé du journal du noyau, démarrages et **arrêts brutaux** (fin du démarrage précédent lue dans
  le journal, s'il est gardé).
- **Journaux** : journal de la **station** (depuis son démarrage), du
  **service** (`journalctl -u rtkc-station`, y compris avant les redémarrages) et du **noyau**
  (lignes utiles seulement, ou toutes) ; filtre par niveau et par texte, 100 à 5 000 lignes, suivi
  en direct, téléchargement.

**Télécharger le rapport de diagnostic** : un fichier texte à envoyer au support, avec versions,
machine, toutes les lignes du bilan, appareils USB et disques, diagnostics des agents, alertes, la
configuration **sans secret ni coordonnée**, et les derniers journaux.

**Sécurité** : seules des commandes fixes sont lancées (`journalctl`, `dmesg`), sans aucun
argument venu de la page ; mots de passe, jetons, identifiants dans une adresse et codes d'action
sont masqués (« ••• ») partout. Les lectures suivent les règles d'accès des autres pages. Le
service lit le journal système grâce au groupe **systemd-journal** (posé par `install.sh` depuis
le 11/11) ; sur une installation plus ancienne, la page le dit : relancer `install.sh`, ou
`sudo usermod -aG systemd-journal <compte de la Station>` (le compte `User=` du service) et ajouter `systemd-journal` à
`SupplementaryGroups=` du service. API : `GET /api/diagnostics`,
`GET /api/diagnostics/logs?source=station|service|kernel&level=&q=&n=&all=1`,
`GET /api/diagnostics/logs.txt`, `GET /api/diagnostics/report.txt`.

### Onglet Flux : graphiques et qualité

**Comparaison des récepteurs** : dès que la station a plusieurs récepteurs, l'onglet Flux
s'ouvre sur un bloc côte à côte — état du flux et des sorties, satellites par constellation, C/N0
moyen, sauts de cycle, latence, disponibilité, position et écart de position —, avec des barres
groupées par constellation et trois courbes superposées (satellites, C/N0, latence). Une couleur par
récepteur, valeurs au survol. Dans **Qualité**, la disponibilité se lit aussi en bandes de temps
(coupures en rouge) ; dans **Contrôle de position**, l'écart se lit en cible vue de dessus (cercles
à 1,5 et 3 cm). **Réglages › Configuration**, « Mode base SSR » (visible à partir de deux récepteurs branchés), dit en clair à quoi sert la base SSR, où l'on en est
(quatre points cochés ou non) et ce qu'il manque.

L'onglet **Flux** montre, chaîne par chaîne :

- un tableau de **qualité** sur 24 h (ou depuis le démarrage) : disponibilité, coupures de plus de
  30 s, latence médiane et à 95 %, satellites et C/N0 moyens, et la **qualité du signal** de la
  dernière fenêtre de 15 min : multitrajet de code par bande, sauts de cycle pour 1 000
  observations, complétude, verdict selon les seuils IGS ;
- les graphiques sur 1 h, 6 h ou 24 h : messages RTCM par seconde et par type, satellites par
  constellation, C/N0 moyen par bande, débit reçu du récepteur, latence. Le survol donne les
  valeurs à l'instant pointé ;
- le C/N0 de chaque signal selon l'élévation, et la **vue du ciel** (carte polaire, nord en haut,
  un point par satellite, pâle si son signal est faible) : un secteur vide montre une obstruction ;
- les entrées (secours compris), les sorties et les messages (débit, nombre, âge).

La page est la même pour toutes les Stations.

### Plusieurs récepteurs : modèles, secours, complément

**Récepteur configuré mais débranché** : il n'occupe plus d'onglet ni de colonne. L'onglet
État le résume en une ligne (« 1 récepteur configuré n'est pas branché : um980 (depuis …) ») avec
un lien vers Diagnostics et **Retirer la chaîne** (connecté ; la station redémarre). Il est tenu
hors de la comparaison des récepteurs, des totaux de satellites et de la disponibilité du flux,
sauf si la case **afficher les récepteurs débranchés** est cochée (choix gardé dans le navigateur).
Il est repris tout seul dès qu'il est rebranché.

**Réglages › Configuration › Modèles multi-récepteurs** propose l'essentiel. Ce sous-onglet
n'apparaît qu'avec au moins deux récepteurs déjà en service et branchés (un récepteur seulement
reconnu sur un port ne compte pas).

1. **Base expérimentale SSR** : A (UM982) pour Centipède en ADVNULLANTENNA, B (mosaic-X5) pour le
   hub, le SSR et le RINEX quotidien. Centipède passe en premier : pendant la maintenance de A, B
   tient Centipède. Le SSR régional est calculé par Ginan sur le serveur du hub, à partir du flux
   de B. **Vérifier pour Ginan** contrôle ce flux, sans rien modifier : une sortie vers le hub,
   aucun filtre de types, l'antenne réelle déclarée et présentée en 1033.
2. **Un seul récepteur** : de un à trois casters.
3. **Correction en temps réel** : B, sur la même antenne, complète les constellations que A
   n'émet pas et prend le relais si A se tait. Tous les casters de A reçoivent ce flux.

Une Station prend jusqu'à quatre récepteurs, avec le modèle **site de référence**. Le rôle de chaque
récepteur se choisit à la main ; rien n'est attribué automatiquement. Chaque chaîne a ses boutons :

- **Secours** : le récepteur d'une autre chaîne prend le relais. Si son antenne est autre, la
  position émise suit le récepteur actif.
- **Compléter les constellations** : il faut le même groupe d'antenne.
- **Déplacer** une sortie vers un autre récepteur.

Un **point de montage expérimental** lit le même récepteur pour essayer le complément sans toucher
aux casters habituels.

### Antenne et liaison au hub depuis la page

- **Antenne** (bouton de chaque chaîne) : type IGS et radôme, numéro de série, hauteur de l'ARP,
  groupe d'antenne, centre de phase L1 (nord, est, haut en mm, pris dans l'ANTEX). Chaque caster
  choisit sa présentation : antenne réelle ou ADVNULLANTENNA. Pour ADVNULLANTENNA, le centre de
  phase est exigé.
- **Relier au hub** : la liaison se fait par **appairage**, depuis un seul endroit,
  **Réglages › Station › Hub** (voir plus bas « Relier la station au hub ») : on saisit l'adresse
  du hub, la station affiche un code, l'opérateur du hub accepte la demande après avoir vérifié que
  le code est le même des deux côtés ; la station enregistre alors la liaison et redémarre. Il n'y a plus de jeton ni
  d'autorité de certification à copier à la main dans la page. Une station déjà reliée par un
  jeton écrit dans `station.toml` (`[[hub]]`) reste reliée : la page montre son état, ses options
  (télémétrie, mises à jour du récepteur : bouton « Liaison au hub ») et permet de la délier.

### Installer une mise à jour depuis la page

**Système › Mises à jour › Installer une mise à jour** : **éteint tant que la clé de publication
n'est pas inscrite** dans `station.toml` (`[station] update_signing_key = "ed25519:…"`, copiée par un
canal de confiance) ; sans elle, l'installation est refusée. Une fois la clé inscrite, et connecté :
choisissez le programme de la publication ou son
archive `.tar.gz`, joignez son **manifeste signé** (fichier JSON de la publication) et, si vous
l'avez, le SHA-256 publié (conseillé, pas obligatoire). La station vérifie la signature,
l'empreinte, l'architecture et l'édition, puis essaie le programme (`--version`). Elle garde la version en service comme version précédente
et redémarre. Sans une minute de marche saine, le lanceur revient seul à la version précédente.
Avec un hub, les mises à jour planifiées par le hub continuent comme avant.

**En ligne de commande** (station sans cette page, ou préférence) : chaque archive publiée contient
`mettre-a-jour.sh`. Sur la station :

```
tar xzf <archive de la publication>.tar.gz
cd <dossier extrait> && bash mettre-a-jour.sh
```

Le script :
- vérifie l'empreinte si `SHA256SUMS` est à côté ;
- reconnaît l'édition en service ;
- fait contrôler la configuration en service par la nouvelle version **avant** de rien changer ;
- garde une copie du programme, de son lanceur, du service et de `station.toml` ;
- installe (`install.sh --binary`), vérifie que le service répond et donne la commande de retour
  arrière : `sudo bash …/retour-arriere.sh`. Elle remet ensemble le programme, le lanceur et le
  service d'avant (ils vont par paire), et ne change rien si l'ancien programme refuse la
  configuration du moment ; `--config` remet alors aussi le `station.toml` d'avant.

### Interface web du récepteur

**Système › Récepteurs › Interface web du récepteur** ouvre (connecté) un relais de la station
(port 8091) vers la page de configuration du récepteur. Branché en USB, le mosaic-X5 est à
192.168.3.1 ; en réseau, il est à son adresse. Le relais ne sert que l'adresse qui l'a demandé et
se referme au bout de 30 min. Ce qui se change dans cette page s'applique directement au
récepteur.

### Contrôle de position de l'antenne par la station

Comme le « Site Monitor » de Leica ou le moteur de mouvement rapide de Trimble Pivot, mais sans
hub. Il faut d'abord une référence : une base voisine reçue en NTRIP (**Système › Récepteurs ›
Ajouter une base voisine** : une chaîne sans sortie), ou un second récepteur sur une autre antenne
du site. Ensuite, dans **Réglages › (récepteur) › Position et antenne**, bouton **Contrôle de
position** : choisissez la référence. Le bouton n'apparaît qu'à partir de deux chaînes.

Chaque seconde, la station calcule la ligne de base RTK, ambiguïtés fixées, et la compare à la
position déclarée. Deux alertes passent par la surveillance et les notifications :

- **mouvement brusque** : plus de 3 cm d'un coup, confirmé sur 3 s (choc, support desserré). Alerte
  critique ;
- **écart durable** : la médiane des 10 dernières minutes s'écarte de plus de 1,5 cm en plan ou de
  2,5 cm en hauteur (antenne déplacée, coordonnée fausse). Avertissement. Jugé seulement quand
  les solutions fixées couvrent au moins 90 s : avant, l'état reste « en convergence ».

L'onglet **Flux** montre l'état, le taux de solutions fixées, l'écart médian (est, nord, haut) et
la dernière solution. La position déclarée de la chaîne est exigée.

### Tout voir des échanges avec le hub

Dans la section du hub, le volet **Échanges avec le hub** liste chaque requête et chaque réponse
entre la station et le RTKC Hub : heure à la milliseconde, méthode et ressource, état HTTP et
code d'erreur, durée, octets envoyés et reçus, et le corps complet (jusqu'à 4 ko, tronqué
au-delà) d'un clic. Lectures (état, générations, contrôle de position, conseils, métadonnées,
mises à jour), événements, télémétrie, rapports, déclarations et téléchargements y figurent ; le
jeton n'y figure jamais. 400 échanges gardés en mémoire ; **Exporter en JSON**
(`GET /api/hub/exchanges?n=400`).

### Appliquer la correction suggérée par le hub

Quand le hub juge que l'antenne a bougé, ou qu'il a retenu une autre référence que la coordonnée
déclarée (adoption PPP, correction réseau), la page de la station affiche l'écart suggéré (est,
nord, haut) et un bouton **Appliquer la correction**. Il faut être connecté (mot de passe de la station) et
confirmer. La station déclare alors le changement au hub (le jeton doit porter la portée
`reference:declare`), ajoute l'écart à la coordonnée de `station.toml` (copie gardée en
`station.toml.avant-correction-<date>`), note l'opération dans `corrections.jsonl` et redémarre
quelques secondes. Le hub prend la nouvelle 1005 comme référence et ne signale pas de
déplacement. L'écart appliqué est toujours celui que le hub suggère à cet instant : la station
refuse un écart différent, de plus de 5 m, ou un contrôle de plus de dix minutes. Une chaîne
dont la coordonnée vient du récepteur (pas de `ecef`/`llh` déclaré) doit être corrigée dans le
récepteur. Détail : `docs/contrat-api/09-controle-position.md`.

### Position de la base : déclarée, origine, ce qu'en dit le hub

**Où la voir.** Onglet État, carte « 2 · Position » : **Voir la position et ce qu'en dit le hub**.
On y lit la position déclarée (latitude, longitude, hauteur ellipsoïdale et coordonnées
cartésiennes ECEF — seulement une fois connecté), son **repère** (RGF93, ETRS89, WGS84…), son
**origine** (« calcul IGN du 02/11/2025, Bernese 5.2, exactitude H ±17,6 mm »), l'antenne et la
**convention** (ARP, ou centre de phase moyen pour la convention ADVNULLANTENNA de Centipède). Si la
Station est reliée au hub : l'écart que le hub mesure (PPP, réseau de voisines, lignes de base RTK)
en est/nord/haut en millimètres, et la position que cela donne. Le **contrôle autonome** (« au
mètre près ») est expliqué : la station calcule seule sa position avec les mesures de code, sans
correction ; il repère une grosse erreur (saisie, repère), ce n'est pas une mesure précise.

**Saisir la position de son rapport de calcul** (Réglages, bouton **Position** du récepteur, et
assistant de mise en route, « Je connais la position »). Le plus simple : copier tout le texte du
mail « Rapport de calcul en ligne » reçu de rgpadmin@ign.fr (service IGN « Calcul GNSS en ligne »)
et le coller, puis **Lire le rapport** : la Station en tire la position RGF93 (X, Y, Z et latitude,
longitude, HELL), la date du calcul, l'époque, l'exactitude (E_N, E_E, E_H), l'antenne et la
hauteur ARP du calcul ; elle montre ce qu'elle a compris et attend **Utiliser cette position**.
Autres lecteurs : OPUS (NGS, coordonnées ITRF retenues), fichier `.pos` de RTKLIB / rtkpost
(moyenne des solutions fixées) ; pour CSRS-PPP, AUSPOS ou un autre service, un repli repère X/Y/Z
ou latitude/longitude/hauteur dans le texte et demande de confirmer le repère et l'époque. La
Station ne convertit pas entre repères : un repère autre que RGF93 / ETRS89 est signalé.
**Convention d'antenne** : un calcul fait avec une antenne inconnue (« ADVNULLANTENNA NONE »,
centres de phase nuls) et une hauteur ARP nulle donne un centre de phase moyen : la Station le dit
et n'ajoute aucun décalage. Avec une antenne calibrée et une hauteur ARP, la position est celle du
repère au sol : la Station en déduit l'ARP en ajoutant la hauteur. Saisie à la main possible
(latitude, longitude, hauteur ou X, Y, Z ; repère ; origine). Reliée au hub : **Reprendre la
position calculée par le hub**. Le repère et l'origine sont gardés dans `station.toml`
(`[pipeline.station] frame`, `origin`, facultatifs).

### Machine trop juste

La Station dit elle-même, par un **bandeau qui pulse** en haut de l'onglet État (couleur et icône
seulement si le système demande moins d'animations), quand la machine est trop juste pour ce qu'on
lui demande, et l'écrit dans **Diagnostics › Micro-ordinateur** (« Puissance de la machine », avec
la recommandation). Seuils : **station simple** (un récepteur, NTRIP + RINEX) : **512 Mo** de
mémoire au moins, **256 Mo** tolérés avec un avertissement ; **plusieurs récepteurs ou mode base
SSR** : **2 Go** au moins — en dessous, bandeau et bouton « Mettre en place » du mode base SSR
désactivé, avec l'explication (Orange Pi Zero 3 ou Raspberry Pi 4 conseillé). Mesures réelles en
plus : mémoire libre sous 10 % (critique sous 5 %), charge du processeur au-delà de 1,5 par cœur,
retard des époques au-delà de 2 s, trames perdues par une sortie. Rien de ce qui tourne déjà n'est
coupé.

### Onglets et sous-onglets

Six onglets, dans cet ordre — **État · Réglages · Enregistrements · Flux ·
Diagnostics · Système**. L'onglet Hub disparaît : la liaison au hub (« Relier la station au hub »,
récepteurs suivis, délier), la correction suggérée et les conseils du hub sont dans **Réglages ›
Station** ; la maintenance du récepteur et sa page web dans **Système › Récepteurs** ; les
graphiques de la machine dans **Système › Machine** (Diagnostics garde les constats). Une page ne
dépasse plus guère un écran et demi : au-delà, des **sous-onglets** (même présentation que les
récepteurs de l'État, flèches gauche/droite, adresse dans la barre : `#flux/qualite`).

- **Réglages** : un sous-onglet par récepteur branché (celui choisi dans l'État est présélectionné)
  avec **Sorties** (liste compacte : nom, destination, état ; Modifier, Déplacer, Suspendre,
  Retirer dans le menu « ⋯ » de la ligne ; un seul bouton **Ajouter une sortie** : caster NTRIP,
  enregistrement, sortie locale), **Position et antenne** (position, antenne, contrôle de position)
  et **Récepteur** (port en clair, chemin complet au survol ; pour le suspendre ou le retirer, le
  menu renvoie à Système › Récepteurs) ; **Station** (nom et sous-titre, hub, alertes, mot de
  passe) ; **Configuration**, seulement avec au moins deux récepteurs branchés (modèles
  multi-récepteurs, mode base SSR, secours et complément).
- **Flux** : Comparaison · Qualité du signal · Disponibilité · Détail par récepteur (un récepteur à
  la fois).
- **Diagnostics** : Bilan · Récepteurs · Réseau · Micro-ordinateur · Journaux (un récepteur sans
  constat reste replié).
- **Système** : Machine · Programme · **Récepteurs** (liste des récepteurs, ajout, suspension et
  retrait, bases voisines, périphériques USB, maintenance du récepteur et sa page web) · Mises à
  jour · **Sauvegardes** (copies de la configuration et historique des changements) · Disques et
  données · Arrêt et redémarrage.

Les anciennes adresses mènent à la nouvelle place : `#hub` → Réglages › Station, `#recepteur` →
Système › Récepteurs, `#reglages/avance` → Réglages › Configuration (ou Station), `#machine` et `#surveillance` → Système › Machine, `#journaux` → Diagnostics ›
Journaux. Sur l'État, « Ce que votre base a partagé » est replié.

### Relier la station au hub : un seul endroit, un seul bouton

La liaison se fait par récepteur (chaque récepteur suivi est une base du hub, avec son jeton), mais
il n'y a plus qu'**un seul endroit** : **Réglages › Station › Hub**. **Relier la station au hub** :
adresse du hub, récepteurs à faire suivre (cochés d'office, sauf un récepteur débranché), puis
**Lancer l'appairage**. La Station enchaîne les demandes, une par récepteur (« 3 récepteurs : 3 codes
à confirmer à la suite ») ; le bouton **respire** (halo, coupé par « réduire les animations ») et
dit l'étape : « demande envoyée — en attente de validation par l'administrateur », le code à
comparer, « validée par l'administrateur » ou « validée automatiquement ». La station redémarre
quelques secondes après chaque liaison et la suite reprend d'elle-même. À la fin : **Relié au hub**
(vert, coche, adresse, heure) et une notification. Refus : en rouge, avec le motif du hub, et
**Réessayer**. La demande porte la position approchée (au centième de degré), les récepteurs et le
nom de base proposé (point de montage du caster), pour que le hub puisse la valider ; un hub plus
ancien les ignore. Une liaison annulée par le hub (jeton révoqué) s'affiche « liaison annulée par
le hub ». La liste « Récepteurs suivis par le hub » donne, par récepteur, la base, l'état,
**Inclure**, **Liaison** (options) et **Délier**. Les sous-onglets des récepteurs n'ont plus de
bouton « Relier au hub » : une ligne « suivi par le hub » y renvoie.

### Plusieurs casters et antenne présentée

Une chaîne peut alimenter plusieurs casters (sans limite), chacun
avec son propre filtre de messages et l'antenne qu'il doit voir :

```toml
[pipeline.station]
station_id = 1234
llh = [45.0, 3.0, 400.0]            # ARP
antenna = "TWIVSP6037L NONE"        # antenne réelle (nom ANTEX)
antenna_pco_l1_neu_mm = [N, E, U]   # centre de phase L1 − ARP, lu dans l'ANTEX (G01)

[[pipeline.output]]                  # réseau Centipède
kind = "ntrip"
name = "centipede"
host = "caster.centipede.fr"
mountpoint = "XXXX"
password_file = "secrets/centipede"
antenna = "null"                     # ADVNULLANTENNA, 1005 au centre de phase L1
drop_types = [1230]                  # facultatif : filtre propre à ce caster

[[pipeline.output]]                  # RTKC Hub
kind = "ntrip"
name = "hub"
host = "192.0.2.10"
mountpoint = "XXXX"
password_file = "secrets/hub"        # antenne réelle, 1005 à l'ARP
```

- `antenna = "null"` : convention Centipède. La 1033 annonce `ADVNULLANTENNA` et la 1005 porte le
  **centre de phase L1** (ARP + décalage L1), hauteur 1006 nulle. Avec une position déclarée, le
  décalage `antenna_pco_l1_neu_mm` est obligatoire (sinon la position serait plusieurs
  centimètres trop basse).
- Sans `antenna` (défaut) : l'antenne réelle et l'ARP, ce qu'attend le hub pour ses calculs.
- `keep_types` / `drop_types` : messages gardés ou retirés pour ce caster seulement.
- L'état de chaque caster s'affiche dans l'étape « Caster » de la page de la station ; il remonte au
  hub dans la télémétrie si elle est activée (éteinte par défaut).

### Éphémérides du réseau (récepteurs qui n'en sortent pas)

Un u-blox ZED-X20P réglé en sortie RTCM 3 native n'émet pas d'éphémérides (1019, 1020, 1042,
1046…), que RTKBase fabriquait à partir des trames brutes (le firmware HPG 2.11 ne propose en
sortie RTCM que 1005, 1006, MSM4/MSM7, 1230 et 4072). En **sortie brute UBX** (profil « sortie
brute » : `RXM-RAWX` et `RXM-SFRBX`), la station fabrique elle-même ces éphémérides : rien à
ajouter. Pour un récepteur laissé en RTCM natif, le hub publie sur son caster un flux
**`EPH`** : les éphémérides de toutes les bases suivies, dédoublonnées par satellite et numéro
de publication, chaque nouvelle aussitôt et le jeu complet toutes les 30 s. Une chaîne de la
station les mêle à sa sortie avec une entrée de rôle `ephemeris` :

```toml
[[pipeline.input]]
kind = "ntrip"
host = "192.0.2.10"
mountpoint = "EPH"
role = "ephemeris"
```

Cette entrée ne prend jamais la place du récepteur (elle ne compte pas dans la bascule, ni comme
entrée de secours) : seules ses éphémérides passent, tant que le récepteur émet des
observations, et jamais une éphéméride que le récepteur vient d'émettre lui-même. Le hub règle le
flux dans la page Réseau › SSR et PPP › Sources SSR (`eph_enabled`, `eph_mountpoint`).

### Profils de récepteurs (relecture)

`rtkc-station --config station.toml --print-profile um982` (ou `um980`, `x20p`) affiche les
commandes qui mettraient le récepteur en base (MSM7, 1 Hz, position de la première chaîne).
**Rien n'est envoyé au récepteur** : c'est une relecture avant tout essai. Les clés u-blox et la
syntaxe Unicore restent à confirmer sur les manuels des fabricants.

**u-blox, aperçu différentiel** : `--diff-profile ublox_x20p --device /dev/serial/by-id/…` relit
dans le récepteur (UBX-CFG-VALGET, couche RAM) chaque clé du profil et montre, clé par clé, la
valeur en vigueur et la valeur voulue (`≠` / `=` ; une clé inconnue du récepteur est signalée).
Rien n'est écrit ; code de sortie 3 si des clés diffèrent. `--apply-profile ublox_x20p` montre le
même aperçu avant de demander « oui » et ne renvoie rien si le récepteur est déjà conforme (sauf
`--persist`). Avant l'envoi, les valeurs en vigueur sont gardées dans
`ubx-config-avant-<date>.json` (à côté de `station.toml`) ; **retour arrière** :
`--restore-profile ubx-config-avant-<date>.json` montre l'aperçu, demande « oui », renvoie ces
valeurs (couche RAM, ou gravées avec `--persist`) et les relit une à une. Les trois commandes
acceptent `--tcp hôte:port` (récepteur en réseau, doublure `--simulate-ublox`).

### Mise à jour du firmware d'un récepteur (Septentrio, Unicore)

Sans logiciel du constructeur (RxTools, UPrecise, u-center). Arrêter d'abord le service de la
station : ces commandes refusent un port série tenu par un autre programme (`--force` pour passer
outre). Septentrio (mosaic, PolaRx), par la procédure documentée du guide
de référence (« Upgrade the Receiver ») :

```sh
sudo systemctl stop rtkc-station             # la chaîne ne doit pas tenir le port
rtkc-station --config station.toml --upgrade-firmware mosaic-x5-4.15.0.suf     --device /dev/serial/by-id/usb-Septentrio… --expect-version 4.15.0
sudo systemctl start rtkc-station
```

La station identifie le récepteur (`lif, Identification` : un récepteur muet ou d'une autre
marque n'est pas touché), demande « oui », passe le récepteur en mode mise à jour
(`exeResetReceiver, Upgrade, none` → « Ready for SUF download »), envoie le fichier tel quel,
attend le redémarrage et relit la version. Le fichier doit être un `.suf` (taille bornée, SHA-256
dans `firmware.jsonl` avec les versions avant et après). Un fichier refusé par le récepteur laisse
la version inchangée (code de sortie 7) ; rien envoyé : code 6. **La mise à jour peut effacer la
configuration non volatile du récepteur** : renvoyer ensuite le profil (`--apply-profile`), ou
vérifier la configuration. Ne jamais couper l'alimentation pendant l'opération. `--tcp hôte:port`
remplace le port série pour un récepteur joignable en réseau, et pour la doublure d'essai
(`--simulate-septentrio`). Le format exact de la réponse `lif, Identification` est lu de façon
tolérante : à confirmer sur un vrai récepteur lors du premier usage.

**Septentrio en firmware 4.15 ou plus : utilisateur du récepteur.** Ces firmwares refusent
certaines commandes (« Not authorized ») tant qu'aucun utilisateur n'est connecté. La station
envoie `login, <utilisateur>, <mot de passe>` avant ses commandes (profil, firmware) si
l'utilisateur est enregistré dans `secrets/septentrio-login` (deux lignes, 0600, jamais affiché :
les écrans et journaux montrent `********`). La reprise de RTKBase l'y met d'elle-même : RTKBase
crée cet utilisateur en réglant le mosaic, avec la ligne `login` de son fichier
`receiver_cfg/Septentrio_Mosaic-X5_4.15.cfg`. Sinon :
`rtkc-station --septentrio-login <fichier>` (deux lignes, ou ce fichier de RTKBase ; `-` pour
l'entrée standard). La lecture du SBF n'en a pas besoin.

**Unicore UM980/UM982** (`--upgrade-firmware UM980_R4.10Build20739.pkg --expect-version 20739`) :
le protocole du chargeur série n'est pas publié par Unicore ; la Station reprend celui mis en
œuvre par Decipede (BSD-3), qui l'exerce sur un UM980 réel : `VERSIONA` (modèle et version ;
un paquet fait pour un autre produit est refusé avant envoi), `RESET` puis séquence « T@ » pendant
l'amorçage jusqu'au menu du chargeur, « 2 » (téléchargement), paquets XMODEM-1K acquittés un à un
(une attente de plusieurs secondes est normale : effacement de la flash), `EOT`, « backup
succeed », « 6 » (sortie), redémarrage et version relue (comparée par numéro de build). L'en-tête
du `.pkg` (nombre magique, nom du produit) est vérifié avant tout envoi. Decipede tient la ligne de
remise à zéro du récepteur ; la Station envoie `RESET` à la place : **à confirmer sur un UM980 de
banc avant tout usage réel**, comme les invites du chargeur. Doublure : `--simulate-unicore`.
u-blox : firmware fermé.

**Sur ordre du hub** (contrat 18) : l'opérateur dépose le fichier sur le hub et passe un ordre à
la base, avec une fenêtre. La station ne l'exécute que si son propriétaire l'a permis :

```toml
[hub]
# …
receiver_updates = true                 # désactivé par défaut
update_signing_key = "ed25519:…"        # exigée : clé de publication du hub, copiée depuis
                                        # Bases › Récepteurs (jamais lue sur le hub)
# receiver_target = "/dev/serial/by-id/…"  # défaut : l'entrée série de la chaîne
```

et que le jeton porte la portée `receiver:update`. Dans la fenêtre, la station vérifie la
signature du hub et le fichier, s'arrête (code 77), met à jour le récepteur au redémarrage avant
d'ouvrir son port, puis repart et rend compte au hub ; l'état est visible dans l'interface
(Système › Récepteurs) et dans `firmware.jsonl`. Une coupure pendant l'opération est rapportée
en échec, jamais rejouée d'elle-même. Sans clé épinglée, la station lit l'ordre sans le commencer :
le hub le marque « sans suite » après 30 min et lève l'avertissement
`receiver:update-stalled:<base>`.

### Liaison avec le hub

Section `[hub]` (un récepteur) ou `[[hub]]` (une par récepteur, chacune avec `pipeline` et son
propre jeton `st1.…`) :

```toml
[[hub]]
url = "https://192.0.2.10:8443"
ca_file = "hub-ca.pem"
token_file = "secrets/hub-base"
pipeline = "base"
```

Si la chaîne déclare une antenne réelle, la station la **déclare au hub** (document 12 :
type, radôme, hauteur d'ARP, récepteur ; portée `metadata:write` du jeton, sinon l'état indique
« refusé ») : le hub corrige ainsi PPP et lignes de base même quand le flux porte ADVNULLANTENNA, et
transmet le modèle du récepteur au VBS. Désactivable par `metadata = false`.

La station lit l'état de sa base vue par le hub, le contrôle de position, les conseils sur le flux,
les événements (curseur gardé dans `hub-events.json`, ou `hub-events-<chaîne>.json`), et envoie
ses rapports d'erreur (par la première liaison). Le jeton est créé par l'opérateur du hub (fiche de
la base › jetons de station) et l'AC du hub se récupère par `GET /api/v1/station-ca`.

Quand un conseil du hub propose un réglage que la station sait faire (retirer 1004/1012 de la
sortie vers le hub, émettre la 1230 « alignés » pour un récepteur qui aligne ses observations
GLONASS), un bouton **Appliquer** apparaît sous le conseil. Il faut être connecté (mot de passe
de la station) : la station relit le conseil auprès du
hub, réécrit `station.toml` (copie `station.toml.avant-conseil-<date>`), le note dans
`advice.jsonl` et redémarre quelques secondes. Document 10.

### Mises à jour de la Station par le hub (OTA)

Le hub publie les versions de RTKC Station (back-office › Bases › Mises à jour : binaire,
notes, signature Ed25519) et les déploie par **plans** : les stations visées, découpées en lots avec
une heure de début chacun (un « canari » d'abord, puis une part à choisir, 25 % par défaut, puis le reste), une fenêtre, un
décalage aléatoire par station et un seuil d'échecs qui met le plan en pause. Rien n'est installé
sans plan. **Côté station, c'est éteint par défaut** : l'appairage écrit `update = false` ; la
page dit alors « non autorisé par le propriétaire » et propose le bouton **Autoriser le hub à
mettre à jour cette Station** (Réglages › Station › Hub). Une fois autorisée, la station, pour sa
part, lit le plan, attend sa fenêtre et ses préconditions (chaîne
en service depuis `update_min_uptime_s`, 5 min par défaut), télécharge, vérifie taille, SHA-256 et
signature avec la clé du hub, qui doit être inscrite dans `[hub] update_signing_key =
"ed25519:…"` (l'appairage l'inscrit ; elle n'est jamais prise dans `/meta` ; sans elle, les mises
à jour restent éteintes), bascule sur la nouvelle version (`bin/current`, l'ancienne
reste en `bin/previous`), rend compte et redémarre ; si la nouvelle version ne confirme pas (chaîne
relancée et hub joint) dans les 5 min, le lanceur systemd (`station-launcher.sh`) revient à la
version précédente et la station rapporte « rolled_back ». `update = false` dans `[hub]` les
éteint de nouveau. Le jeton doit porter `status:read` et `telemetry:write`. En conteneur Docker, même
fonctionnement (le lanceur est le point d'entrée de l'image, les versions vont dans le volume
`data/`) ; publier alors les binaires `-gnu` (`aarch64-gnu` sur Raspberry Pi), et `-musl` pour les
installations par `install.sh`. Une nouvelle image ou un `install.sh` relancé reprend toujours la
main sur une version poussée par le hub. **Ces routes ne répondent que par le tunnel WireGuard du
hub** (ou la boucle locale) : une station hors tunnel garde ses lectures et ses événements, son
état de mise à jour indique « indisponible », et elle ne reçoit ni plan ni binaire.

Firmware des récepteurs : back-office › Bases › Récepteurs (dépôt des fichiers, ordres), et dans
la fiche d'une base, section « Récepteur », sous-onglets État (1033, matériel déclaré, télémétrie),
Configuration (constats du hub ; la configuration s'écrit depuis la Station) et Firmware (ordres
de cette base). Voir plus haut et `docs/contrat-api/18-firmware-recepteurs.md`.

### Sauvegarde automatique chiffrée

La station peut sauvegarder elle-même `station.toml` (et ses copies d'avant correction),
`secrets/`, ses journaux (`corrections.jsonl`, `firmware.jsonl`…), les curseurs du hub et les
sauvegardes de configuration des récepteurs, dans une archive **chiffrée par age** vers la clé
publique du propriétaire : la station ne détient jamais la clé qui déchiffre, une archive perdue
ou un dépôt distant compromis ne révèle ni jeton ni mot de passe. Binaires, firmwares et
enregistrements RTCM n'y sont pas.

```toml
[backup]
dir = "/media/usb/rtkc-station"          # copie locale (clé USB, second disque)
remote = "monnas:rtkc/ma-station"        # dépôt rclone (facultatif)
recipients = ["age1…"]                   # clé(s) publique(s) du propriétaire
every_h = 24                             # rythme (heures)
keep = 14                                # archives gardées de chaque côté
```

- La paire de clés se crée sur l'ordinateur du propriétaire (`age-keygen -o cle.txt`), ou avec
  `rtkc-station --backup-keygen cle.txt` — la clé privée ne doit pas rester sur la
  station.
- Le dépôt distant passe par rclone (`sudo apt install rclone`, puis `sudo rclone config`) : ses
  identifiants restent dans la configuration de rclone ; `remote` n'accepte que « nom:chemin ».
- Première sauvegarde cinq minutes après le démarrage, puis toutes les `every_h` heures ; essai
  immédiat : `--backup-now`. L'état (dernière sauvegarde, destinations, erreur) s'affiche en bas
  de l'onglet État ; journal `backups.jsonl`.
- Relecture : `--list-backup <archive> --identity cle.txt` ; restauration vérifiée (SHA-256 de
  chaque fichier) dans un dossier neuf : `--restore-backup <archive> --identity cle.txt --to
  <dossier>` — rien n'est remplacé, on recopie ensuite à la main, station arrêtée. Sans la
  station : `age -d -i cle.txt <archive> | tar xz`.

### Thème et langue

Boutons en haut à droite des pages de la station : thème (automatique, clair, sombre) et langue
(FR / EN).

---

<a id="api-stations"></a>
## 15. API des stations (documents 1 à 15)

Base : `https://<hub>:8443/api/v1/station/…`, jeton `Authorization: Bearer st1.<id>.<secret>`
(portées, par base), HTTPS vérifié avec l'AC du hub. Erreurs JSON
`{error, code, retryable, retry_after_s, request_id}`.

| N° | Objet | Points d'entrée |
| --- | --- | --- |
| 1 | version | `GET /api/v1/meta`, en-tête `Api-Version` |
| 2 | authentification | jetons `st1`, portées, rotation, révocation |
| 3 | santé et fraîcheur | `GET /station/status` |
| 4 | identités et générations | `hub_instance_id`, `source_generation`, `reference_generation` |
| 5 | erreurs JSON | toutes les routes |
| 6 | idempotence | `Idempotency-Key`, `If-Match`, `GET /station/operations/{clé}` |
| 7 | reconnexion | cadences minimales et durées de validité |
| 8 | télémétrie | `POST /station/telemetry` (facultative) |
| 9 | contrôle de position | `GET /station/position-check`, historique ; déclaration `POST /station/reference-change` (la 1005 qui suit devient la référence) ; jamais appliquée par le hub |
| 10 | conseils sur le flux | `GET /station/stream-advice` |
| 11 | événements | `GET /station/events` (lecture longue, curseur) |
| 12 | métadonnées | `GET/PUT /station/metadata` (antenne IGS, radôme, ARP, récepteur) |
| 13 | transport | HTTPS 8443, AC propre au hub |
| 14 | notification entrante | non implémentée (la lecture longue suffit) |
| 15 | rapports d'erreur | `POST /api/v1/reports` ; vue **Rapports** |

Détail : `docs/contrat-api/` et `openapi-station-v1.yaml`.

---

<a id="api-rovers"></a>
## 16. API des rovers et des développeurs

**Le rover n'est pas dans cette version.** Le rover de RTK Community (application web `/rover`,
application Android, programme pour ordinateur et pour drones) est en développement, sans essai
sur un téléphone. La page `/rover` est éteinte d'origine : elle répond « 404 » tant qu'on ne
l'allume pas dans Vigie. Ce qui suit décrit ce que contient le dépôt, pas une fonction livrée.

**Rovers (R1 à R12)** : `/api/v1/rover/…` ; accès anonyme, appareil (`rv1.…` avec identifiants NTRIP
propres) ou application (`ra1.…`). Carte publique des bases (R3), **base conseillée** pour un
point (R4), passerelle WebSocket des corrections (R5), « ma session vue du hub » (R6), événements
(R7), RINEX de la base pour le post-traitement (R9, **éteint par défaut** : il demande l'enregistrement
des mesures des bases, [plus bas](#enregistrement-bases)), données personnelles (R10), quotas (R11).
Détail : `docs/contrat-api-rover/`.

**Application web du rover** (`/rover`, installable sur l'écran d'accueil) : choix de la base
(conseillée, `NEAR`, base virtuelle ou une base nommée), corrections par la passerelle WebSocket,
et récepteur relié :

- **USB** par câble OTG sur Android (Chrome, Edge) : u-blox F9P en USB natif et adaptateurs CDC
  (CH343, CH9102), Silicon Labs CP210x, WCH CH340/CH341, FTDI ; les adaptateurs Prolific PL2303 ne
  sont pas pris en charge. Sur ordinateur, le port série du système.
- **Bluetooth classique** (profil série SPP : HC-05, HC-06, ESP32), appairé d'abord dans les
  réglages du téléphone.
- **Bluetooth basse consommation** : profils série Nordic UART, HM-10, Microchip et u-blox SPS.

Hauteur d'instrument (point au sol), relevé de points moyennés sur 1 époque à 3 minutes (« fixe
seulement » par défaut), exports CSV et GeoJSON, reprise automatique de la liaison, « Tout
reconnecter », « Tout arrêter », écran gardé allumé. Le navigateur n'autorise ces liaisons que sur
une page **HTTPS** : adresse publique du hub avec un certificat reconnu (R12). Pour un essai sur le
réseau local : `chrome://flags`, « Insecure origins treated as secure », adresse du hub. Position
fictive Android (seule voie vers SW Maps), sortie NMEA en TCP vers QField et serveur NTRIP : application Android (`android/README.md`).

**Back-office** : `/api/v1/…` avec un jeton de session (`POST /auth/login`). Liste complète :
`docs/api.md`. Principaux ajouts du 2/11 : `/monitoring`, `/bases/{mp}/surveys`,
`/surveys/{id}/adopt`, `/antex/antennas`, `/search`, `/agents`, `/agent/brief`,
`/agent/proposals`, `/ssr/sourcetable`.

**Développeurs** (drones, applications) : jetons d'application à portées, identifiants NTRIP par
appareil, base conseillée pour une mission, événements, RINEX pour le PPK. Guide :
`docs/api-developpeurs/en/getting-started.md` (en anglais).

<a id="enregistrement-bases"></a>
**Enregistrement des mesures des bases**, **éteint par défaut**. Il sert au calcul après coup des rovers
(levé, vol de drone), à calculer la position des bases sans RTKC Station (une Station calcule la sienne
elle-même), et à vérifier une base après un incident. Un administrateur l'allume dans Vigie, Système › Données, et choisit le nombre de jours gardés ; la page montre la place prise par base. Prévoir
environ 145 Mo par base et par jour, à peu près moitié moins une fois les heures finies compressées.
Aucun service n'est à relancer : le changement est pris en compte en 30 secondes environ.

- Baisser le nombre de jours efface les jours en trop. Arrêter n'efface rien tout de suite : les jours
  gardés partent à leur date. « Effacer » et « Tout effacer » les suppriment aussitôt, définitivement,
  avec les RINEX et les calculs déjà préparés pour les rovers.
- Une base peut être arrêtée seule, dans sa fiche (Accès et droits, « Données RINEX ») : plus rien n'est
  écrit pour elle, et ses mesures ne sont plus remises à personne. Seul un administrateur le change. Une base seulement
  fermée au RINEX des rovers reste, elle, enregistrée et lisible dans Vigie.
- Un levé absolu reste possible quand l'enregistrement est arrêté : il garde ses propres mesures, environ
  150 Mo pour 24 h. Elles comptent dans la place prise et ne partent pas toutes seules : « Effacer »
  supprime celles des levés finis (le résultat reste, sans nouveau calcul) et garde le levé en cours.
- Le hub garde une réserve libre sur le disque : 10 %, entre 5 et 20 Go. Quand elle est entamée,
  l'enregistrement et les levés absolus se suspendent, puis reprennent seuls quand la place revient ; rien
  n'est effacé et la diffusion continue. La page montre la place libre, le poids par jour et les jours
  restants, et avertit avant d'allumer si la place ne suffira pas. Une alerte part 14 jours puis 3 jours avant
  l'arrêt, et une alerte critique à l'arrêt.
- Si vos enregistrements sont sur un disque à part et qu'il manque, rien n'est écrit sur celui du système.
- L'Index de Vigie mène aux deux endroits avec le mot « rinex ».

**PPK (post-traitement cinématique)**, **éteint par défaut** comme le RINEX (il demande
l'enregistrement des mesures des bases, ci-dessus ; sans lui, le hub répond `503 rinex_unavailable`) : l'application dépose le journal brut du rover
(`POST /api/v1/rover/ppk?mountpoint=…`, jeton d'appareil) ; le hub l'apparie aux observations
archivées de la base et rend les positions époque par époque (CSV : position, état fixé/flottant,
σ, satellites) avec un bilan et la coordonnée de référence utilisée. Même calcul depuis deux
fichiers : `gnss-ppp ppk --base … --rover …`. Un journal RTCM ne porte pas sa
date : `&near=AAAA-MM-JJ` la donne ; sinon le hub la lit dans les éphémérides du journal, ou suppose la
dernière semaine écoulée, et le bilan dit laquelle il a retenue. Aucune position n'est rendue si les
mesures ne correspondent pas à cette date. Il n'y en a pas non plus si rien ne permet de la vérifier :
ni les éphémérides du journal, ni assez de satellites. Chaque position est aussi comparée aux distances
mesurées : elle est retirée, et comptée dans le bilan (`withdrawn`), si un satellite défaillant l'a
faussée ou s'il y a trop peu de satellites pour la vérifier (quatre ne suffisent pas). Une position que
ces distances ne confirment pas à 10 m près n'est jamais dite « fixed » : elle est rendue « float », avec
un σ élargi, et comptée aussi (`downgraded`). Avec peu de satellites (cinq à huit), même un bon journal
peut perdre une grande part de ses positions ou de son état « fixed ». Cette vérification a ses limites.
Dans nos simulations, sans garantie, un seul satellite défaillant peut encore fausser une position
« fixed » de dix à vingt-cinq mètres, et une position « float » d'environ 700 m. Avec deux satellites
défaillants et peu de satellites, une position « fixed » peut être fausse de plusieurs centaines de mètres,
et une position « float » de plusieurs kilomètres. Avec cinq satellites GPS seulement, presque aucune
position n'est dite « fixed ». Le journal est gardé 24 h avec le résultat, jamais en base de données.

**Drones (MAVLink)** : le rover pour ordinateur en compagnon (ordinateur de bord) ou à la station sol,
avec `[receiver] kind = "mavlink"` (port série de télémétrie ou TCP vers mavlink-router /
MAVProxy) : les corrections du caster partent au pilote automatique (ArduPilot, PX4) en
`GPS_RTCM_DATA` (fragments de 180 octets), sa position `GPS_RAW_INT` tient lieu de NMEA (GGA au
caster pour NEAR et les bases virtuelles, sorties NMEA, API locale, événements du hub). Le
programme n'envoie jamais de commande de vol : un battement de cœur et une demande de cadence,
rien d'autre. Exemple dans `espace-rover/rover/rover.example.toml`. Les essais avec un vrai pilote (ou
le SITL d'ArduPilot) n'ont pas été faits ; en attendant, un faux pilote en mémoire
vérifie l'échange dans les essais du cœur.

---

<a id="exploitation"></a>
## 17. Exploitation : sauvegardes, journaux, ANTEX, essais

Par défaut, contrôlez la réponse locale ci-dessous. Adaptez le port si vous avez modifié
`HUB_HTTP_PORT` ou activé le frontal. Attendez `"db":true`. Quittez le suivi des journaux avec Ctrl+C.

```bash
cd /opt/rtkc-hub
```

```bash
docker compose ps
```

```bash
curl -fsS http://127.0.0.1/health
```

```bash
docker compose logs -f backoffice ppp
```

### Sauvegarder les données

Le Hub sauvegarde la base chaque jour à 2 h 30 et avant chaque mise à jour. Les copies de nuit
restent 14 jours dans `backups/`. Un échec ou une absence de copie pendant plus de 26 h déclenche
une alerte critique. Pour faire une copie maintenant, lancez cette commande depuis le dossier du Hub.

```bash
docker compose exec backup sh /usr/local/bin/hub-backup maintenant
```

Conservez hors du serveur les archives et les [fichiers à remettre avant le démarrage](../../exploitation/restauration.md).
Les réglages, certificats et clés du serveur sont indispensables pour retrouver les liaisons.

### Restaurer une sauvegarde

**Cette opération remplace les données en service.** Elle interrompt la diffusion.
Sur une machine neuve, suivez d’abord la [procédure de restauration](../../exploitation/restauration.md).
Dans le dossier du Hub en marche, remplacez le nom d’exemple par celui de l’archive choisie.
Lisez le bilan avant de confirmer en tapant `oui`.

```bash
./deploy/restore.sh backups/hub-AAAAMMJJ-HHMM.sql.gz
```

Contrôlez le retour des bases et la réception des corrections. Pour rétablir aussi l’ancienne
version du logiciel, vérifiez d’abord sa compatibilité avec la base et sa signature. Si vous avez
changé de version majeure de PostgreSQL, suivez [l’ordre de retour](../../exploitation/montee-postgresql.md#retour-arrière).

### Autres opérations

- **PostgreSQL 19** (depuis le 28/11/2026) : une installation qui tournait en PostgreSQL 17 passe
  une fois, à la main, à PostgreSQL 19 avec `./deploy/postgres/monter-postgresql.sh`, retour
  arrière possible (`docs/exploitation/montee-postgresql.md`).
- **ANTEX** : `data/antex/igs20.atx` (téléchargé à l'installation et à la mise à jour) ; déposer les
  calibrations individuelles en `*.atx` dans le même dossier (droits root : `sudo cp`), puis
  `docker compose restart ppp backoffice`.
- **Levés** : `data/surveys/` (≈ 150 Mo par levé de 24 h, produits IGS). Les mesures des levés finis
  s'effacent dans Vigie, Système › Données.
- **Essais** : `./scripts/e2e.sh` (bout en bout, 90 contrôles et plus), `./scripts/station-essai.sh` (station).

---

<a id="depannage"></a>
## 18. Dépannage

| Symptôme | Cause probable | Que faire |
| --- | --- | --- |
| `Permission denied` dans `data/antex` | dossier créé par Docker (root) | `sudo curl …` ou `sudo cp …` |
| `db` redémarre sans cesse : « Base refusée : les données ont été créées par PostgreSQL 17 » | base créée par l'ancienne version, rien n'est perdu | `./deploy/postgres/monter-postgresql.sh` (`docs/exploitation/montee-postgresql.md`) |
| `no configuration file provided` | commande lancée hors du dossier du hub | `cd ~/rtkc-hub` |
| 401 entre back-office et caster après changement de `MAPI_PASSWORD` | ancien `source.auth` | `docker compose restart caster` |
| Une base n'a pas de ciel dans Signal des bases | base non suivie ; ou ni éphémérides ni position | bouton **Suivre** ; vérifier la 1005 |
| Toutes les bases semblent déplacées d'environ 1 m | repère mal réglé | corriger le repère de chaque base (fiche, **Réglages**) ; `REF_FRAME` ne sert qu'aux nouvelles positions |
| Une source SSR reste « compte réservé » | compte listé dans `SSR_RESERVED_ACCOUNTS` | utiliser un compte propre au hub |
| La campagne d'une autre machine se coupe | même compte NTRIP utilisé deux fois | un compte par machine |
| Levé « en attente des produits IGS » | produits pas encore publiés ou serveur injoignable | attendre ; ou dépôt manuel dans `data/surveys/products/manuel/` |
| La liste des sources SSR n'apparaît pas | caster injoignable ou TLS non coché | vérifier hôte, port, TLS |

---

<a id="glossaire"></a>
## 19. Glossaire

- **ARP** : point de référence de l'antenne (en bas de l'embase).
- **ANTEX** : format des calibrations d'antennes (centre de phase, variations).
- **ADVNULLANTENNA** : nom d'antenne « nulle » : aucune correction d'antenne appliquée.
- **ETRF2000 / RGF93 v2b** : repère européen lié à la plaque ; RGF93 v2b = ETRF2000 à l'époque 2019.0.
- **ITRF2020 / IGS20** : repère mondial des orbites et des solutions PPP.
- **NTRIP** : protocole de diffusion des corrections GNSS sur internet.
- **NEAR** : point de montage qui sert la base la plus proche du rover.
- **PPP / PPP-AR** : positionnement ponctuel précis (avec résolution des ambiguïtés).
- **RTK** : positionnement cinématique temps réel par rapport à une base.
- **SSR** : corrections d'orbites, d'horloges et de biais des satellites (représentation d'état).
- **VBS** : station virtuelle calculée pour la position du rover.
- **1005 / 1006 / 1033** : messages RTCM de position de la base, de hauteur d'antenne, et de
  description du récepteur et de l'antenne.

### Contrôle local du binaire de mise à jour

La réponse à `--version` est limitée à 1 024 octets et 15 secondes. Une sortie trop
longue, non UTF-8 ou un code de sortie en échec refuse la mise à jour. Les erreurs
standard ne sont pas accumulées en mémoire. Ce contrôle ne remplace pas une signature.

Les archives de mise à jour sont limitées à 128 Mio compressés et 257 Mio décompressés
(en-têtes compris). Un binaire ambigu, un membre non ordinaire ou un
CRC gzip invalide est refusé avant l'essai du binaire.

### Calcul autonome Station

La Station calcule elle-même une position en code GPS/Galileo : combinaison
sans ionosphère, horloge par constellation, rotation terrestre, troposphère et masque
à 10 degrés. Elle refuse les observations insuffisantes ou une géométrie de rang incomplet.
Les biais de code et les performances sur observations réelles restent à évaluer.

Le composant de fenêtre du contrôle autonome conserve au plus 120 écarts Est/Nord/Haut
sur une heure, à raison d'une tentative toutes les 30 secondes. Une médiane sans
solution depuis plus de 60 secondes est masquée. Un recul de l'horloge vide la fenêtre.

La Station n'emploie que des observations récentes (5 s au plus) et refuse les époques
répétées. La médiane E/N/H est dans l'état et l'onglet Flux. L'agent émet
position.autonomous_offset après 60 solutions et dépassement strict de 5 m horizontal ou
10 m vertical. La bascule d'entrée vide l'historique et les fragments du décodeur. Le
diagnostic ne change aucun réglage.

### Banc local Station–caster–rover

`scripts/station-caster-rover-local.py` lance la Station et le caster C fournis,
avec un récepteur synthétique et le client Python Rover du pack. Il compare les
octets, compte les trames et vérifie leur CRC en v1 et v2. Il exerce une fragmentation
par écritures de trois octets, un arrêt/reprise du caster de test et un refus
d'authentification (échéance de reprise supérieure à 590 s, stable pendant 2 s).
Tous les ports sont sur 127.0.0.1, les identifiants sont factices, les processus
créés sont récoltés. Les trames servent à éprouver le transport, pas le calcul GNSS.
Le bloc est ajouté à e2e.sh ; la campagne E2E globale reste à exécuter.


### Profil mosaic : contrôle documentaire

Le guide Septentrio mosaic-X5 v4.14.10 du 23 septembre 2024 confirme
`setDataInOut, USB1, , RTCMv3+SBF` (pages 166–167) puis
`setSBFOutput, Stream10, USB1, ReceiverStatus, sec10` (pages 199–201).
ReceiverStatus figure dans la liste des blocs SBF, page 418. Les commandes
existantes sont conservées. Le test local USB1 vérifie les deux sorties et
l'absence de commande USB2 ; il ne vérifie ni un firmware installé ni le matériel.
Source : [guide du fabricant](https://www.ardusimple.com/wp-content/uploads/2024/10/mosaic-X5-Firmware-v4.14.10-Reference-Guide.pdf).

Les noms de versions A/B sont limités à un composant sûr de 128 caractères.
Un fichier temporaire déjà présent fait refuser la bascule ; il n’est jamais écrasé.
Cette protection ne qualifie pas encore les courses sur les dossiers parents.

Une proposition de correction datée dans le futur est refusée : après un recul
de l’horloge, attendez une nouvelle lecture du contrôle de position.

Les jours et fichiers d’enregistrement liés symboliquement sont refusés dans
l’archive. Les fichiers spéciaux sont également refusés avant téléchargement.
Ces contrôles ne qualifient pas une substitution concurrente de dossier.

Le contrôle autonome a également été essayé séparément sur GPS L1/L2, GPS L1/L5,
Galileo E1/E5a et E1/E5b : trois époques synthétiques par paire, sans biais de code.
Il refuse une seule fréquence. Les biais inter-signaux réels restent à qualifier.

Les réglages, conseils, corrections et mises à jour manuelles partagent un droit
d’écriture exclusif. Une demande refusée ou annulée le libère ; une écriture
réussie le garde fermé jusqu’à la relance prévue.

Le client Station limite chaque réponse JSON du Hub à 4 Mio, y compris en transfert
fragmenté. Une réponse incomplète ou un succès HTTP au contenu JSON invalide est
signalé comme erreur, sans remplacer l’état par un faux succès vide.

Le curseur des événements du Hub avance seulement sur les événements contigus
effectivement reçus. Une page incohérente conserve le curseur et demande une
relecture des états ; elle ne déclenche aucune commande sur le récepteur.

Une resynchronisation après purge/restauration exige également les bornes et
l’identité du Hub ; des champs absents ou incohérents ne font pas reculer le curseur.

Le curseur d'événements enregistré est lu avec une limite de 1 Kio. Sous Linux, les liens et fichiers spéciaux sont refusés sans attente. Un curseur invalide repart de zéro pour permettre la relecture ; cela ne garantit pas encore la durabilité après une panne.


L'avancement du curseur attend désormais son enregistrement : fichier privé créé exclusivement, synchronisé puis renommé, avec synchronisation du dossier sous Linux. Un échec suspend la progression et impose une relecture des états. Cette vérification locale ne couvre pas une coupure physique ni le remplacement concurrent des dossiers parents.


Mise à jour manuelle signée : épingler la clé publique de publication dans [station] update_signing_key = 'ed25519:…' par un canal de confiance indépendant. Joindre le JSON {manifest, signature} de la publication au binaire ou à son archive. Le manifeste utilise les champs et la signature du contrat 17 (version, edition, arch, size, sha256). La clé jointe à un envoi n'est jamais acceptée. Sans clé épinglée ou signature valide, l'installation est refusée avant écriture ou exécution. Le SHA-256 facultatif de l'archive ne remplace pas la signature. Extension locale : POST api/update/upload reçoit x-update-manifest, JSON encodé en Base64, au plus 8 192 caractères ; interface limitée à un fichier manifeste de 6 000 octets. Aucun changement du Hub ; le producteur des publications doit fournir ce fichier signé.


Le lanceur refuse les compteurs et limites non décimaux, négatifs ou dépassant neuf chiffres. Les limites doivent être positives. Une valeur invalide arrête le lanceur avec le code 78 ; elle n'est jamais évaluée comme une expression de commande. Les autres contrôles des fichiers du lanceur restent à auditer.


Au démarrage, pending.json et installed.sha256 doivent être des fichiers ordinaires sans lien. Leur lecture est bornée à 64 Kio et deux secondes ; l'empreinte doit avoir 64 caractères hexadécimaux. Un fichier spécial, trop grand ou invalide arrête le lanceur avec le code 78. L'empreinte est remplacée par renommage d'un fichier temporaire privé. Ces protections ne constituent pas une validation JSON complète ni une protection contre toutes les courses de remplacement des dossiers parents.

Une correction de position exige désormais un acquittement explicite de déclaration : accepted=true, applied=false, kind=reference_change, même point de montage et génération de référence, identifiant de déclaration positif. Un succès HTTP incomplet ne modifie pas la position. La génération de référence doit être connue avant la demande. Ce contrôle suit la réponse du Hub fourni ; il ne remplace pas un journal de reprise distribuée après panne.


Avant une correction, la date observed_at_utc et la durée stale_after_s du contrôle sont vérifiées, indépendamment de la date de téléchargement. Échelle UTC obligatoire ; date absente, future ou périmée refusée. La durée annoncée ne peut pas dépasser la limite locale de dix minutes. Cela vérifie la fraîcheur déclarée, pas l'exactitude de la mesure du Hub.

Le voyant général signale une attente lorsque toutes les chaînes sont suspendues ou absentes. Un état sain indique la réception locale des chaînes actives ; il ne prouve ni la position ni la réception des corrections par un caster. Une chaîne désactivée est distinguée d’un récepteur débranché.

### Correction confirmée après une réponse perdue

Avant de déclarer un changement au Hub, Station enregistre une intention privée dans `correction-intents/` : clé, corps exact, identités et empreinte de configuration, sans jeton ni coordonnée absolue. Une réponse perdue ne provoque aucun renvoi automatique. Si vous confirmez de nouveau la même correction, Station consulte seulement le registre des opérations du Hub (portée `operations:read`), puis applique l'écart uniquement si l'opération, les générations, l'instance, la configuration et un contrôle de position frais concordent. Le délai maximal est de 23 h 55.

Une opération inconnue, un journal absent après initialisation, illisible ou corrompu, un changement de contexte ou un acquittement incomplet laisse la position inchangée et demande une réconciliation. Ne supprimez pas le journal pour forcer une nouvelle tentative. Après application, Station attend une génération de référence plus récente avant une autre correction. Un refus HTTP conservé comme incertain peut nécessiter une revue opérateur ; aucune commande de purge automatique n'est fournie.

Les essais PC couvrent la perte de réponse, un arrêt forcé du vrai processus Station, une nouvelle confirmation et l'absence de double déclaration ou de double décalage. Le Hub est simulé ; ses propres pannes, la coupure électrique et les modifications concurrentes externes du dossier de configuration ne sont pas qualifiées.

Les écritures de réglages, conseils et corrections partagent maintenant un verrou de fichier et une copie bornée de la configuration. Les fichiers spéciaux, liens de configuration et copies à restaurer liées sont refusés. Chaque sauvegarde possède un nom unique et des permissions privées ; fichiers et dossier sont synchronisés avant confirmation. Un dossier de secrets lié est refusé. Cela ne constitue pas encore une transaction unique entre plusieurs secrets et station.toml.

Les fichiers de suivi des mises à jour sont lus au démarrage et dans la page avec une limite de 64 Kio. Les liens, fichiers spéciaux et JSON autres qu’un objet sont ignorés sans bloquer. Cette protection ne certifie pas l’authenticité du suivi ni le succès d’une mise à jour.

Les tâches de firmware limitent leurs lectures à 64 Kio pour le suivi et 128 Mio pour le firmware. Les fichiers spéciaux, liens et chemins extérieurs sont refusés ; le nettoyage reste limité au fichier propre à la tâche. Un marqueur de tâche commencée illisible bloque la suivante. Les essais concernent uniquement un récepteur simulé sur PC.

Au redémarrage, une tâche de firmware doit encore correspondre à la liaison Hub, à la chaîne, au port et au débit actuels ; receiver_updates doit rester autorisé. Le manifeste conservé est revérifié avec hub.update_signing_key explicitement renseignée. Pour le firmware récepteur, une clé découverte seulement dans /meta ne suffit plus. Les anciennes tâches sans manifeste/signature conservés sont refusées et nécessitent un nouvel ordre. Le jeton n’est jamais enregistré dans la tâche. La signature porte sur le firmware, pas sur la fenêtre ni l’ordre complet ; cette protection n’est pas une preuve de révocation distante et ne protège pas d’un utilisateur capable de réécrire simultanément configuration et tâche.

Une seule tâche de firmware peut être publiée ou exécutée à la fois dans le dossier d’état. Les autres liaisons ne peuvent pas écraser une tâche en attente, même si elles terminent leur téléchargement ensemble. Avant toute ouverture de récepteur, le marqueur « commencé » doit être synchronisé sur disque. Cela ne constitue pas un essai de coupure électrique.

Les versions installées sont désormais immuables : un dossier déjà présent, y compris après une installation interrompue, exige une revue et n’est pas réutilisé. Une nouvelle bascule est refusée tant qu’un marqueur de confirmation existe. Sous Linux, les écritures utilisent les dossiers ouverts et refusent les liens de dossiers ; le chemin manuel utilise la même protection. Les essais locaux ne qualifient pas une coupure d’alimentation ni une modification hostile simultanée de toute la hiérarchie.

Le contrôle autonome distingue désormais les connexions successives d’une même entrée directe. L’identifiant accompagne la trame dans la file ; une reconnexion remet à zéro les fragments, la navigation et la médiane de diagnostic. Le complément abandonne aussi l’époque retenue du récepteur sortant sans effacer son compteur cumulé. Un nouveau passage de fichier repart d’un lecteur neuf. La propagation de l’identité à travers une entrée qui suit une autre chaîne reste à compléter ; ces essais ne qualifient pas toutes les combinaisons de chaînes.

L’adresse du Hub doit être une origine HTTPS à adresse IP (HTTP seulement sur boucle locale), sans identifiants, chemin, paramètres ni fragment. Station utilise le même analyseur d’URL pour contrôler et appeler cette origine. Les chemins de ressources annoncés par le Hub ne peuvent pas rediriger le jeton vers une autre destination ; les redirections HTTP restent désactivées.

Les téléchargements de binaires Station et de firmware sont limités à 128 Mio et cinq réponses. Les reprises HTTP 206 doivent annoncer le bon début, la bonne longueur et la taille totale attendue ; un serveur qui renvoie indéfiniment un petit HTTP 200 est arrêté. Les tailles hors budget sont refusées avant toute allocation proportionnelle ou connexion. La signature et l’empreinte restent exigées avant utilisation.

Le codec SNMP accepte les grands arcs numériques u32 sans débordement lors de la combinaison des deux premiers arcs ; un arc reçu dépassant sa limite reste refusé. Aucun réglage supplémentaire.

Le fichier du mot de passe est lu avec une limite (1 Kio). Les liens de fichier ou de dossier immédiat et les fichiers spéciaux sont refusés. Il est créé complet et exclusivement à la première visite : un mot de passe existant n'est jamais écrasé par la page de création.

Le téléchargement d'un enregistrement se fait progressivement, par blocs de 64 Kio, à la taille constatée à l'ouverture. Quatre téléchargements au plus restent ouverts ; le cinquième reçoit un refus temporaire. Une déconnexion libère sa place. Le contenu n'est pas figé contre une modification en place du fichier.

Le lanceur refuse les liens de dossiers déjà présents dans sa base, bin, history et system, ainsi que les cibles de version contenant un chemin. Ses comptes rendus sont publiés par fichier temporaire privé ; ils ne suivent plus un lien existant. Cette protection ne qualifie pas les remplacements concurrents d'ancêtres ni les coupures électriques.


### Renforcement local du 7 novembre 2026 — archives et mises à jour

La liste d’archives et le contrôle RINEX sont bornés ; une liste partielle ou une
lecture impossible ne signifie pas un stockage vide. L’historique des mises à jour
examine au plus 4 096 entrées et affiche huit fichiers ordinaires JSON au plus,
par date de modification, qui n’est pas une preuve de date d’installation.
La lecture HTTP a une admission unique et s’exécute hors du traitement asynchrone.

La publication RINEX conserve ses tampons lors d’un refus ; des identifiants MSM
différents dans une même période sont refusés avant assemblage. Une période sans
éphémérides peut publier ses observations sans envoyer un ancien fichier NAV.
Les produits OBS et NAV ne forment pas une transaction commune. Les changements
réels de source conservant le même identifiant RTCM ne sont pas qualifiés ici.

La confirmation d’une mise à jour, manuelle ou reçue du Hub, dépend de l’archivage
du marqueur attendu. Un échec ne doit pas annoncer une confirmation. Le dossier
est retenu ouvert sous Linux, l’archivage utilise le verrou Rust, conserve une
preuve exclusive et vérifie l’identité Unix du marqueur. Une erreur après
publication peut conserver une entrée d’historique sans confirmation ; préserver
ces fichiers pour diagnostic. Ne pas effacer les marqueurs pour forcer une reprise.

Le lanceur refuse les parents déjà liés, mais la coordination complète avec le
verrou Rust, les remplacements concurrents de chemins et les coupures électriques
restent non qualifiés. Les essais PC, y compris ceux de durée réelle, ne constituent
pas une validation d’un récepteur, d’un Pi ou d’un Hub de production.

Le contrôle autonome et la vue du ciel suspendent leurs observations lorsque deux identifiants MSM apparaissent dans une même connexion. Les anciennes solutions et éphémérides sont effacées ; la reprise nécessite un nouveau contexte de source (reconnexion). Un avertissement est journalisé. Un identifiant inchangé ne prouve pas une origine physique inchangée.

Les fichiers de secrets des notifications sont limités à 4 096 octets. Sous Linux, les liens de fichier ou d’ancêtre, tubes nommés et fichiers non ordinaires sont refusés avant envoi. Les fichiers existants ne sont pas modifiés ; corriger le chemin configuré si nécessaire.


Journal des notifications : 16 Kio maximum par entrée et 8 Mio par fichier. Un journal plein est conservé et les nouvelles écritures sont refusées ; les envois continuent, sans renvoi des messages déjà livrés. Les réglages affichent séparément les erreurs du journal et de livraison. Sous Linux, les parents sont retenus et les liens symboliques et fichiers spéciaux refusés. Le verrou de taille couvre seulement ce processus ; les écrivains externes et la durabilité face à une coupure électrique ne sont pas qualifiés.


Historique du lanceur : chaque retour arrière et remplacement par le binaire installé réserve un nom unique, même dans la même seconde. Les anciens événements sont conservés. Une interruption après réservation peut laisser un fichier vide (signalé comme illisible par le lecteur) ; ceci ne qualifie pas la durabilité face aux coupures.


Client Hub : après une erreur rejouable, la ressource refusée reçoit une nouvelle échéance. Le délai global demandé par le serveur reste respecté, puis les autres lectures en retard peuvent passer. Un statut409 no_observation ne bloque ainsi plus indéfiniment les générations. Ce refus ne constitue jamais un état frais.


Rapports d’erreur : les séparateurs blancs (tabulation, retour à la ligne inclus) sont normalisés avant masquage ; une URL portant des identifiants dans son autorité est entièrement masquée. Les URL sans identifiants restent utiles au diagnostic. Cette règle ne garantit pas la détection d’un secret arbitraire sans contexte.

<a id="fenetres-maintenance"></a>
## 20. Fenêtres de maintenance (banc d'endurance)

Une **fenêtre de maintenance** dit à l'avance (ou au plus tard 10 minutes après son début) qu'une
coupure est prévue : mise à jour du routeur UniFi, de la box, travaux électriques. Elle ne sert
qu'au **banc d'endurance** : le banc met de côté les incidents de la coupure au lieu de les compter
comme des défauts. Rien n'est deviné : sans fenêtre, une coupure reste classée comme d'habitude
(coupure externe vue par la sonde réseau, ou défaut logiciel). Une fenêtre dure 12 heures au plus.

**Ce qu'elle ne fait pas.** Elle ne suspend **ni les alertes ni les envois** du hub : pendant la
fenêtre, « caster coupé », « base muette »… sont levées et envoyées comme d'habitude. Et le banc
d'endurance, qui n'est pas fourni dans ce dépôt, ne tourne que s'il a été installé à la main :
sans banc, la fenêtre est notée mais rien ne la lit.

**Où la déclarer.**

- Dans le back-office du **hub C** : menu **Système › Secours › État et contrôles**, bloc **Fenêtres de maintenance**
  (déclarer et annuler : administrateur ; lire : équipe). **Éteint par défaut** : il faut régler
  `MH_MAINTENANCE_DIR` dans la configuration du hub C, avec un chemin absolu : le dossier où le banc
  lit le fichier `fenetres.jsonl`, `/var/lib/rtkc/maintenance` sur la machine du hub (ancien dossier accepté) (si le hub
  tourne dans un conteneur, ce dossier doit y être monté). Sans ce réglage, l'onglet dit « Éteintes
  sur ce hub ». Avec l'ancien hub Rust, l'onglet dit seulement « Disponible avec le hub C ». Dans les deux
  cas, il donne la commande ci-dessous.
- Sur la machine du hub, le script écrit le même fichier (dossier changeable par
  `RTKC_MAINTENANCE_DIR`, ancien nom accepté) :

  ```
  sudo ./deploy/maintenance-fenetre.sh --duree 30 --portee deux --type routeur_unifi --motif "mise à jour du routeur"
  sudo ./deploy/maintenance-fenetre.sh --liste
  sudo ./deploy/maintenance-fenetre.sh --annuler f-…
  ```

  Le script accepte toute durée de 1 minute à 12 heures, ou une fin précise (`--fin`).

**Les choix de la page et le choix recommandé.** Le début est « maintenant » si on le laisse vide.

| Choix | Recommandé | Raison | Autres possibilités |
| --- | --- | --- | --- |
| Durée | 30 min | une mise à jour UniFi dure 5 à 15 min, plus la reprise des flux | 15 min, 1 h, 2 h, 4 h, 12 h (le maximum) ; une fin précise par le script seulement |
| Portée | les deux machines suivies par le banc | recommandé, à confirmer par les mesures : le 03/12 à 15:03 et le 05/12 à 11:20, la coupure n'a été vue que par la station | le hub seul, la station seule (la page les appelle « le serveur d'essai » et « la station d'essai ») |
| Type | Routeur UniFi | seule maintenance planifiée connue sur ce réseau | box internet, travaux électriques, autre |

**Annuler.** Avant le début, la fenêtre est retirée ; pendant, elle se termine à l'instant de
l'annulation ; après, rien ne change (ce qui est passé a déjà été relevé).

**Ce que voient les rapports.** La fenêtre apparaît dans « Coupures externes (non comptées) » avec la
catégorie « fenêtre de maintenance déclarée », et ses minutes sans relevé y sont rangées sous ce nom.
Sont mis de côté les coupures, trous de flux et redémarrages qui **commencent** entre une minute
avant le début et la fin de la fenêtre **plus 5 minutes** (le délai de reprise, réglable :
`--reprise-min` ou `ENDURANCE_REPRISE_MIN`). La reprise après la fenêtre est jugée par le critère
« Reprise seule après coupure externe ». Elle ne remet pas à zéro la comparaison de la mémoire (ce
n'est pas une mise à jour logicielle). Une mise à jour du hub (`deploy/update.sh`) ou une montée
PostgreSQL se déclarent seules, par un autre mécanisme (`deploy/maintenance.sh`), et celles-là
remettent la comparaison de la mémoire à zéro. Les rapports du banc sont écrits par ses minuteries
(rapport du jour, bilan de la semaine, bilan sur 30 jours).

<a id="controle-bascule"></a>
## 21. Contrôle de bascule (place disque, relevés, comparaison)

Le jour où le hub change de programme ou de version de PostgreSQL (la « bascule », voir
`deploy/bascule/README.md`), on veut trois preuves : qu'il y a **assez de place** avant de
commencer, que **chaque table a le même nombre de lignes et la même empreinte** après qu'avant, et que
les seules différences sont celles qu'on attendait. L'outil `deploy/bascule/controle-bascule.sh` donne
ces preuves.

**Ce que l'outil fait, et ne fait pas.**

- Par défaut il ne fait que **lire et rapporter**. Il n'écrit un fichier (un relevé, ou la purge des
  vieux relevés) qu'avec l'option `--appliquer`. Il n'écrit **jamais** dans la base (chaque session est
  ouverte en lecture seule), ne lance rien, n'arrête rien, ne migre rien.
- Il est **éteint par défaut** : tant que le réglage « Outil » n'est pas sur « Allumé », il refuse de
  travailler (code de sortie 3).
- Ses sorties ne contiennent que des noms de tables et de colonnes, des nombres et des empreintes
  SHA-256 : aucune ligne de données, aucun mot de passe.

**Où le régler.** Dans le back-office du **hub C** : menu **Système › Secours › État et contrôles**, bloc **Contrôle de
bascule** (lecture pour l'équipe, changement pour un administrateur). L'onglet est fermé par défaut : il
s'ouvre avec `MH_BASCULE_DIR` (chemin absolu du dossier des réglages et des relevés). L'ancien hub Rust
n'a pas cet onglet (la page le dit) ; le fichier `reglages.conf` du dossier peut alors s'écrire à la
main, une ligne `clé=valeur` par réglage. La page ne lance aucune commande : elle règle, montre les
relevés enregistrés et donne les commandes à taper sur la machine du hub.

**Les réglages et le choix recommandé.**

| Réglage | Recommandé | Raison | Valeurs permises |
| --- | --- | --- | --- |
| `actif` | non | l'outil ne sert que le jour de la bascule et pendant ses répétitions | oui, non |
| `facteur_docker` | 5 | 4 fois la taille de la base pour la montée de PostgreSQL (copie, base neuve, échange) et 1 fois pour le retour arrière | 1 à 20 |
| `facteur_sauvegardes` | 2 | une copie logique avant la montée et une copie avant la mise à jour du hub | 1 à 20 |
| `reserve_mo` | 9000 | images Docker du hub et de PostgreSQL, journaux et marge (8,8 Go dans la note de bascule) | 0 à 1048576 |
| `seuil_disque_pct` | 90 | seuil de l'alerte « disque » du hub : au-dessus, la bascule finirait en alerte | 50 à 99 |
| `conservation_jours` | 182 | 6 mois (182 jours, jamais 183), la durée de conservation du projet | 1 à 182 |
| `lignes_max_empreinte` | 0 | 0 = aucune limite : toutes les tables sont contrôlées ligne par ligne | 0 ou un nombre de lignes |
| `tables_prevues` | `_sqlx_migrations` | seule la table des migrations change pendant la bascule | 32 noms de tables au plus |

**Conservation.** Les relevés se gardent 6 mois au plus. La purge est à borne stricte : un relevé est
périmé quand il a dépassé la durée d'au moins une seconde, jamais avant. `purge` sans option ne fait
que lister ; `purge --appliquer` efface les relevés périmés, et rien d'autre.

**Les commandes** (DOSSIER est le dossier de `MH_BASCULE_DIR`) :

```
./deploy/bascule/controle-bascule.sh --dossier DOSSIER --docker place
./deploy/bascule/controle-bascule.sh --dossier DOSSIER --docker releve --etiquette avant --appliquer
./deploy/bascule/controle-bascule.sh --dossier DOSSIER --docker releve --etiquette apres --appliquer
./deploy/bascule/controle-bascule.sh --dossier DOSSIER comparer RELEVÉ_AVANT RELEVÉ_APRÈS
./deploy/bascule/controle-bascule.sh --dossier DOSSIER purge
```

Codes de sortie : 0 conforme ; 1 écart ou place insuffisante ; 2 erreur d'usage ou de réglage ;
3 outil éteint. Une différence dans une table qui n'est pas dans `tables_prevues` fait échouer la
comparaison : c'est voulu, on s'arrête et on regarde avant d'aller plus loin.

<a id="securite-des-pages"></a>
## 22. Sécurité des pages (politique de contenu)

Le **hub C** dit au navigateur ce que chaque page a le droit de faire : quels scripts exécuter,
quelles images charger, à qui envoyer des données. C'est la **politique de sécurité de contenu**
(en anglais *Content Security Policy*, CSP). Si quelqu'un parvenait à glisser un script dans une
page du hub, le navigateur le refuserait, parce que ce script n'est pas dans la liste.

L'ancien hub Rust ne pose aucune politique : l'onglet y affiche « Disponible avec le hub C ».

Dans **Système › Pages publiques**, ouvrez le volet **Avancé**.
Tout le personnel peut le consulter. Seul un administrateur peut changer le mode.

**Deux modes :**

| Mode | Ce que fait le navigateur | Quand le choisir |
| --- | --- | --- |
| **Rapport seulement** (par défaut, **recommandé pour commencer**) | Il signale ce qui serait refusé, mais ne bloque rien. | Au début : aucune page ne peut se casser, et le relevé montre s'il reste quelque chose à corriger. |
| **Bloquant** | Il refuse tout ce qui n'est pas prévu. | Quand le relevé est resté vide pendant deux semaines d'usage normal (carte, graphiques, page des rovers, aide). |

Le changement s'applique tout de suite, sans redémarrage. Si une page se comporte mal en mode
bloquant, revenez à « Rapport seulement » : rien d'autre n'est à défaire.

Trois protections sont toujours actives, dans les deux modes, parce qu'elles n'ont pas de mode
« rapport » : les pages du hub ne peuvent pas être affichées dans le cadre d'un autre site ; le
navigateur ne devine pas le type d'un fichier ; il n'envoie pas l'adresse de la page aux autres sites.

**Réglage de démarrage :** tant que personne n'a enregistré de choix dans l'onglet, le hub suit
`MH_CSP_MODE` (`rapport` par défaut, ou `bloquant`). Un choix enregistré dans l'onglet l'emporte.

**Le relevé des violations.** Quand un navigateur constate une violation, il prévient le hub. Le
hub n'en garde qu'un **compte par jour** : la page (back-office, page des rovers, aide…), la règle,
la sorte de source refusée (écrit dans la page, autre site…) et l'effet (signalé ou refusé).

- **Aucune donnée personnelle :** ni adresse IP, ni compte, ni navigateur, ni adresse de page, ni
  nom du site refusé ne sont gardés ou écrits dans un journal. Le rapport du navigateur est lu puis
  jeté.
- **Conservation : 6 mois** (182 jours, jamais 183). Un jour plus ancien est supprimé, et n'est jamais affiché.
- Le hub compte au plus 120 rapports par minute ; au-delà ils sont ignorés (l'onglet dit combien
  depuis le démarrage).

**Lire le relevé :** une ligne « autre site » sur une page que vous n'avez pas modifiée mérite un
coup d'œil (extension du navigateur d'un visiteur le plus souvent ; tentative d'injection sinon).
Une ligne qui revient tous les jours sur la même page après une mise à jour du hub est un défaut de
la page : signalez-la avant de passer en mode bloquant.

Détail des règles, page par page : `docs/securite/csp-hub-c.md`.

<a id="conservation-des-donnees"></a>
## 23. Conservation des données

Le **hub C** purge au-delà de **6 mois** (182 jours) ce qu'il enregistre en base : c'est le plafond
décidé pour le réseau, pour tout ce qui porte une adresse IP, un compte ou
une position de rover. Ce plafond ne peut que **baisser**. Le contrôle de bascule et le relevé de
la politique de sécurité des pages ont leurs propres réglages, avec le même plafond de 182 jours.
Reste à part, pour l'instant : les sessions de la Station, qui ne sont pas encore purgées.

L'ancien hub Rust garde certaines de ces données sans limite : l'onglet y affiche
« Disponible avec le hub C ».

**Où :** menu **Système › Serveur**, onglet **Conservation**. Tout le personnel voit l'onglet ; seul
un administrateur change la durée.

**Les choix :**

| Durée | Pour qui |
| --- | --- |
| **182 jours** (par défaut, **recommandé**) | Assez pour retrouver un incident ou une attaque sur toute une saison, sans rien garder au-delà de 6 mois. |
| 90 jours | L'historique des mesures et des sessions devient plus court. |
| 30 jours | En plus : un navigateur inactif depuis un mois est déconnecté, et un administrateur qui revient d'une adresse plus vue depuis un mois reçoit de nouveau l'alerte « adresse jamais vue ». |
| Autre (1 à 182) | Une durée précise ; 183 ou plus est refusé. |

**Ce que la durée couvre :**

- **adresses de connexion** des comptes, **sessions** des navigateurs (même déconnectées),
  **blocages** d'adresses levés ou échus, **demandes d'appairage** closes ou échues, **appareils
  Décipède** vus, **journal de modération** : la durée choisie ;
- **alertes jamais résolues** : la durée choisie, mais 30 jours au moins,
  pour qu'une panne qui dure ne relance pas son alerte chaque jour quand la durée choisie est courte ;
- **mesures et séries** (qualité des flux, trafic, télémétrie, positions des bases, état de la
  machine) et **sessions des rovers** : la plus courte de la durée choisie et de `RETENTION_DAYS`
  (réglage de démarrage, 30 jours par défaut) ;
- **sessions des bases**, **alertes résolues**, **signalements de rover fermés** : la plus courte de
  la durée choisie et de 4 fois `RETENTION_DAYS`.

Un blocage encore actif (ni levé ni échu) n'est jamais effacé : il protège encore le réseau.

**Quand :** la purge passe **chaque heure**. Après un changement, ce qui est plus vieux que la
nouvelle durée est effacé au passage suivant (au plus une heure). L'effacement est **à la seconde
près** : une donnée vieille de 182 jours et 1 seconde part, une donnée de 181 jours 23 h 59 min 59 s
reste.

**Une alerte qui dure :** une alerte encore ouverte après la durée choisie (30 jours au moins) est
effacée. Si son
problème dure encore (une base en panne depuis plus de 6 mois, par exemple), la surveillance la
rouvre au passage suivant, avec une nouvelle date d'ouverture.

**`RETENTION_DAYS` au-delà de 182 :** le hub démarre, écrit un avertissement dans son journal, et
s'en tient à 182 jours. L'onglet montre la valeur de démarrage et le dit.

Rien de ce réglage n'est écrit dans le journal, sauf la nouvelle durée (« conservation : durée
réglée à 60 jours dans le back-office ») : ni compte, ni adresse.

**Journal des bases** (hub C seulement) : case à cocher dans le même onglet, **désactivée par
défaut**, réservée à un administrateur. Cochée, le hub note **qui** change l'état d'une base, sa
position ou adopte un levé ; la page d'une base peut alors dire qui a validé sa position. Ce
journal est purgé avec la durée choisie (182 jours au plus). La décocher **efface** tout ce qui a
été noté. Chaque changement de la case est écrit dans le journal de modération.

**Prévenir le propriétaire** (hub C seulement) : case à cocher dans le même onglet, **désactivée
par défaut**. Cochée, l'équipe peut écrire par courriel au propriétaire d'une base, une fois par heure
au plus par base et une fois par heure au plus par propriétaire, quel que soit le nombre de ses
bases (le courriel du hub doit être réglé). Le hub note qui a prévenu qui et quand, pas le
texte ; c'est purgé avec la durée choisie (182 jours au plus). La décocher **efface** ces notes.

<a id="remerciements"></a>
## 24. Remerciements

RTKC Hub est un logiciel libre, sous licence AGPL-3.0. Le bas des pages de Vigie, connexion comprise,
des pages publiques et de ce manuel le dit et mène au **code source** de la version servie, sans
compte. Si vous ouvrez à d'autres un hub que vous avez modifié, publiez votre code et donnez son adresse dans
`HUB_SOURCE_URL` ([réglages](#installation)) : la licence le demande (article 13). Un hub non modifié
n'a rien à régler.

RTKC Hub et RTKC Station s'appuient sur des projets libres, que nous remercions :

- **RTKBase**, dont l'ergonomie (une interface web simple, une page de réglages) inspire la Station,
  et dont la Station sait reprendre les réglages ;
- **Ginan** (Geoscience Australia), pour les produits PPP et SSR ;
- le réseau collaboratif **Centipède-RTK**, ses bases et ses contributeurs ;
- les bibliothèques **PostgreSQL**, **libevent**, **OpenSSL**, **Jansson**, **zlib**, **Argon2** et
  **SQLite**.
