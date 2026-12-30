# Réglages du caster (Réseau › Caster, hub C)

Décision du propriétaire du 16/12/2026 : la page Réseau › Caster de l'interface Vigie montre et
change pour de vrai les réglages de la maquette. **Propre au hub C** : aucune ligne de Rust, aucune
migration. Les choix vivent dans la table `settings`, clé `caster:reglages` (JSON) ; le moment du
dernier rechargement réussi du caster dans la clé `caster:dernier_rechargement`.

Un réglage que le hub ne sait pas appliquer est montré avec le design de la maquette, mais
**éteint** (« Fonction éteinte » ou choix « Éteint »), avec sa vraie raison. Rien n'est inventé.

## API

- `GET /api/v1/caster/settings` (personnel) : les champs d'avant (fichiers, adresses, `current`,
  `recommended`, `editable`), plus :
  - `settings` : un objet par réglage : `key`, `tab` (onglet de la page), `current`,
    `recommended`, `source` (d'où vient la valeur), `editable`, `reason` (code de la raison quand il
    est éteint), `applies` (quand le changement prend effet), `choices` (`value`, `available`,
    `reason`) et, selon le réglage, `variable`, `written_at`, `file`, `action` ;
  - `diff` : réglages différents du choix recommandé ; `to_apply` : ceux que « Prendre les choix
    recommandés » changera (différents et modifiables) ;
  - `reloaded_at` : dernier rechargement réussi du caster (`null` s'il n'y en a pas encore eu) ;
  - `settings_unreadable` : le réglage enregistré est illisible (les valeurs par défaut servent) ;
  - `journal` : les 50 derniers changements (moment, compte, réglage, avant, après).
- `PUT /api/v1/caster/settings` (**administrateur seulement**, avec la double authentification si
  la règle l'exige) : un objet avec les réglages à changer. 400 si une valeur n'est pas permise, 403
  pour un choix éteint (`feature_disabled`), 403 `mfa_self_required` si un administrateur sans
  double authentification demande « Comptes sans 2e facteur » = `staff` (il ne pourrait plus changer
  ce réglage ni aucun autre ; rien n'est gardé de la demande), 409 si les fichiers TLS manquent ou si caster.yaml n'a
  pas pu être écrit. Chaque changement est inscrit au journal de modération
  (`caster_setting`, avant et après).
- `POST /api/v1/caster/hot-reload` (opérateur) : « Recharger sans couper ». Le caster relit ses
  fichiers, sans que le hub les régénère. Une publication inachevée bloque cette demande
  (HTTP 502). Utiliser alors `POST /api/v1/caster/reload` (« Régénérer la sourcetable »)
  pour vérifier les quatre fichiers et réparer le lot. Les deux opérations enregistrent
  l’heure du dernier rechargement réussi.

## Les réglages, et ce qu'ils changent vraiment

| Réglage | Valeurs | Qui l'applique, et quand |
| --- | --- | --- |
| Mots de passe des sources | `sha512`… | Variable `CASTER_AUTH_HASH` du hub : montré, non modifiable depuis la page. |
| Ports d'écoute | `2101`, `443`, `both` | Le hub réécrit le **bloc balisé** de caster.yaml. Le caster le lit **à son prochain redémarrage** (le rechargement à chaud ne rouvre pas les ports). `443` et `both` sont refusés sans `fullchain.pem` et `privkey.pem` dans `HUB_CASTER_TLS_DIR`. Fichier lisible mais pas inscriptible par le hub : valeur montrée, réglage éteint (`caster_yaml_readonly`). |
| Certificat du port chiffré | `file`, `auto` | `file` : le hub lit la date de fin de `fullchain.pem`. Sans certificat installé, `current` vaut `null` et `file` est éteint (`tls_files_missing`) : la page ne coche rien. `auto` (certificat automatique) est **éteint** : le certificat de production n'est pas permis (AGENTS.md § 5). |
| Versions NTRIP acceptées | `all`, `2.0` | **Éteint** : aucune clé connue de la configuration du caster ne règle les versions. Le caster accepte NTRIP 1.0 et 2.0 (manuel du hub). |
| Mots de passe faux | `never`, `progressive`, `block_15min_10` | Le hub, **tout de suite**, pour la connexion aux **comptes du hub** (page de connexion). `progressive` : règle d'origine (5 essais libres, puis attente qui double, de 30 s à 15 min). `block_15min_10` : verrou de 15 min au 10e échec. `never` : aucun verrou. Le frein de 10 essais par minute et par adresse reste toujours. Les mots de passe NTRIP des rovers et des bases sont vérifiés par le caster : ce réglage ne les touche pas (voir « Connexions et mots de passe faux au caster »). |
| Comptes sans 2e facteur | `optional`, `staff` | Le hub, **tout de suite**. `staff` : la double authentification est exigée des administrateurs, pour les actions critiques seulement (comme `HUB_MFA=required`, mais pour eux seulement). Le réglage enregistré l'emporte sur `HUB_MFA` ; si `HUB_MFA=required`, cette valeur est montrée et reste la règle tant qu'aucun choix n'est enregistré. |
| Source muette | `30`, `60` (secondes) | La collecte (`mh-poller`), à son passage suivant (chaque minute) : délai de l'alerte « aucune source connectée » d'une base locale. Le réglage enregistré l'emporte sur `ALERT_SILENT_AFTER_S`. Par défaut, le hub **signale** sans couper (voir la ligne suivante). |
| Source muette : que faire | `signal`, `cut` | `signal` (défaut, recommandé) : rien n'est coupé. `cut` : mh-poller coupe (API d'administration du caster, `/drop`) la session d'une source locale dont les octets reçus n'ont pas bougé depuis le délai ci-dessus, compté depuis que le hub la voit, à chaque relevé des sessions (toutes les 5 s). **Éteint** (`owner_consent_required`) tant que le hub n'est pas lancé avec `HUB_CASTER_COUPURE_AUTO=1` : coupe des flux réels, accord du propriétaire (AGENTS.md § 5). Sans la variable, mh-poller ne coupe jamais, même si `cut` est gardé en base. Jamais pour une base en quarantaine, en validation ou archivée (seulement `active` et `degraded`), ni pendant une fenêtre de maintenance en cours (`MH_MAINTENANCE_DIR` ; fichier illisible : aucune coupure ; le délai repart de zéro pendant la fenêtre, donc une source restée muette n'est coupée qu’un délai complet après sa fin), ni deux fois en moins d'une minute pour le même point de montage. Chaque coupure va au journal de modération (`caster_silent_cut`, sans compte : point de montage, session, secondes sans données, réponse du caster) et dans l'onglet « Journal ». |
| Adresses et positions des rovers dans le journal | `off`, `24h`, `always` | `off` (défaut, recommandé) : le journal du caster ne garde rien de précis. `24h` : le caster écrit à part les adresses entières et les positions exactes, pour un dépannage, puis le réglage revient à `off`. `always` : de même, jusqu'au prochain changement, chaque ligne 30 jours au plus (voir « Journal du caster et vie privée »). Le caster l'applique dans la minute ; une valeur inconnue vaut `off`. Éteint (`caster_restart_needed`) tant que le caster n'a pas redémarré avec le caster.yaml de cette version. |
| Signal GPS L2 P(Y) des bases UM980 | `off`, `on` | Laisser éteint sauf si des rovers sont gênés par une base UM980. Sur les bases identifiées par le message 1033, le caster peut retirer P(Y) des messages GPS MSM4 à MSM7 sans déconnecter les rovers. Les satellites GPS sans L2C ne donnent alors plus de L2. Les autres gardent le L2C. Sans observation L2C dans le message, le flux reste intact et l’état RTCM de la base indique `gps_l2py = kept_no_l2c` si 2W est annoncé. Le Hub écrit `gps_l2py_correction: true` et rétablit le choix dans la minute après redémarrage. À partir du numéro `gps_l2py_fixed_build` de `deploy/caster/caster.yaml`, le retrait cesse. Zéro signifie qu’aucun seuil n’est connu. Avec le compte de service configuré, les archives et le contrôle qualité gardent le signal. Les autres casters alimentés directement par la Station ne changent pas. **Pas encore essayé avec un vrai récepteur.** |

### Qui reçoit le signal GPS L2 P(Y) ?

Le caster seul part avec une liste vide, `original_stream_accounts: []`. La configuration
livrée avec le Hub contient `original_stream_accounts: [hub-services]`. Le mot de passe de
service est réglé par `NTRIP_SERVICE_PASSWORD`. Sur une installation mise à jour, vérifier que
le fichier effectivement chargé contient bien cette liste et que le compte existe dans
`rover.auth` avant d’activer le retrait. Une lecture anonyme d’une base ouverte reçoit le
même flux qu’un rover. Une base réservée reste soumise à ses droits d’accès.

Le caster vérifie le mot de passe et les droits des comptes déclarés, même sur une base
publique. Le nom annoncé seul ne donne aucun droit. La liste est relue au rechargement.
Retirer un compte de la liste arrête sa dérogation dès la trame suivante, sans interrompre
sa connexion si elle est toujours admise.

Dans ce tableau, « original » signifie sans retrait supplémentaire du signal 10. Les filtres
demandés par l’exploitant restent en vigueur. Sans filtre, les octets archivés sont ceux de la
source. L’option éteinte, aucune lecture ne perd ce signal par ce réglage.

| Lecture | Chemin avec le retrait allumé |
|---|---|
| Contrôle qualité et archives horaires (`mh-qc`), inspection et vérification après adoption | Original du caster local avec le compte de service. Les archives sont écrites à partir de la même lecture que le contrôle. |
| PPP et RTK en direct (`ppp_live.c`), base suivie et voisines | Original avec le compte de service. Les calculs différés lisent les fichiers enregistrés. Le flux de corrections SSR est distinct des observations GPS. |
| VBS (`deploy/vbsd/entrypoint.sh`) | Le moteur lit les bases avec le compte de service. Le caster ne retire pas le signal d’une sortie VBS. |
| Ginan et observation du calcul | Les lectures du caster local passent par le compte de service. Ginan attend un mot de passe alphanumérique comme celui produit par l’installation. |
| Relais de transformation (`transform_main.c`) | Lecture originale par le service, puis modifications prévues par le relais et publication sur sa propre sortie. |
| Sondes de service | Original par défaut sur le chemin interne. Sur le chemin public ou avec un compte explicite, le résultat est celui de l’abonné concerné. |
| Rover direct, NEAR, passerelle WebSocket et rovers simulés | Flux réduit si la base et la trame sont concernées. NEAR conserve sa sélection et ses trames de position. |
| Sources distantes, liens amont et enregistrement manuel (`record`) | Le caster visé et le compte fourni déterminent le flux. Le Hub ne transmet pas son compte de service aux bases distantes. |

Un module WebAssembly peut conserver un état entre deux trames. Il reçoit donc la trame
une seule fois avant la séparation des flux. Une trame supprimée par le module est supprimée
pour tous. Une trame modifiée par le module devient l’entrée commune. La réduction GPS est
ensuite calculée au plus une fois par trame pour l’ensemble des rovers. Le filtre `rtcm_filter`
et les conversions MSM sont appliqués à la version destinée à l’abonné, avec un cache de
conversion distinct par version. Les flux bruts restent inchangés.

## Connexions et mots de passe faux au caster

Ces limites protègent le caster sans gêner un réseau mobile, où des centaines de rovers partagent une
adresse, ni une box qui héberge plusieurs bases.

| Limite livrée | Valeur | Où la changer |
| --- | --- | --- |
| Connexions ouvertes d'une même adresse (un /64 en IPv6) | 1 000 ; `0` : sans limite | `HUB_CASTER_MAX_PER_ADDRESS` dans `.env`, puis `docker compose up -d caster` |
| Rovers servis par le VBS en même temps, pour une adresse (VBS public) ou un compte (VBS avec comptes) | 16 ; `0` : sans limite | `vbs_connections_per_client` de `deploy/caster/caster.yaml` |
| Tuiles VBS nouvelles, pour la même adresse ou le même compte | 12 d'un coup, puis une toutes les 10 s ; `0` : sans limite | `vbs_new_tiles_per_client` et `vbs_new_tile_delay` du même fichier |
| Mots de passe faux avant d'écarter un **compte** depuis une adresse | 5 en une minute, pour 1 min, puis 2, 4… jusqu'à 1 h | `ban_failures`, `ban_window`, `ban_duration`, `ban_max_duration` de `deploy/caster/caster.yaml` |
| Mots de passe faux avant de bannir l'**adresse entière** | 200 en une minute | `ban_address_failures` du même fichier |

- **Le nombre de places VBS est limité.** Au-delà, un nouveau rover reçoit la base la plus proche et
  réessaie le VBS après une minute ; un rover déjà servi garde sa tuile et n'est jamais coupé. Quand le VBS
  est public, tous les rovers d'une même adresse (opérateur mobile, passerelle web du hub) se partagent
  16 places, qu'ils envoient un compte ou non. Quand il demande un compte, chaque compte a les siennes.
- Un appareil qui répète un mauvais mot de passe n'écarte que son compte : les autres appareils de la
  même adresse restent servis.
- Le hub et ses services (passerelle web des rovers, API d'administration, contrôle qualité, VBS) ne sont
  ni limités en connexions ni bannis, et des places leur restent réservées quand le caster est plein : un huitième du
  total, 2 048 au plus. Les dernières (16 au plus) ne servent qu'à l'API d'administration, que les rovers
  de la passerelle web ne privent donc jamais. Le conteneur du caster relève lui-même les adresses du
  réseau de Docker à chaque démarrage. La passerelle de ce réseau n'en fait pas partie : selon
  l'installation de Docker, elle peut représenter des clients de l'extérieur.
- **Rovers › Modération** montre qui est écarté en ce moment et permet de lever un bannissement. La liste
  est lue dans le caster, jamais enregistrée ; la levée va au journal de modération. La page montre
  500 lignes au plus, dont une moitié gardée aux comptes.
- **Adresse sans limite** : « Bloquer des adresses » avec `-1` session permise. Une adresse ou un réseau
  ainsi déclaré n'est ni limité ni banni en entier (réseau d'une entreprise, opérateur mobile). Un
  nombre au-dessus de 0 remplace la limite d'origine pour ce réseau. `docker compose restart caster`
  oublie aussi tous les bannissements.

## Journal du caster et vie privée

Le journal du caster (`docker compose logs caster`) nomme les comptes et les bases, avec l'heure. De chaque
client il ne garde que le **réseau** (/24 en IPv4, /48 en IPv6, jamais le port), et d'un rover la position à
**0,1° près** (environ 10 km), sans les distances aux bases, qui permettraient de la retrouver
(`log_private: true` dans `deploy/caster/caster.yaml`). Le Hub y garde son adresse entière.

- **Ce que Docker garde** : 5 fichiers de 10 Mo au plus (`x-logging` de `docker-compose.yml`). C'est une
  limite de taille, pas de durée : sur un petit réseau, des lignes peuvent rester des mois. Recréer le
  conteneur (`docker compose up -d --force-recreate caster`) efface tout ce journal, donc aussi les lignes plus
  précises des versions d'avant : faites-le une fois après la mise à jour si l'image n'a pas changé d'elle-même.
- **Garder plus** est un choix de l'administrateur, dans **Réseau › Caster** : le caster écrit alors les
  adresses entières et les positions exactes à part, jamais dans la sortie de Docker, dans des fichiers
  réservés à son compte. Pour les lire :
  `docker compose exec caster sh -c 'cat /etc/rtkc/generated/journal-detaille.log*'`.
- Le choix va au journal de modération, avec le compte. Les pages publiques « Vie privée » et « Rover »
  l'annoncent, avec sa durée ; **dites-le aussi dans votre politique de confidentialité**.
- **Changer de choix efface ce qui a été gardé**, même si le caster est arrêté : le Hub efface aussi les
  fichiers.

| | « Entières pendant 24 h » | « Entières, en permanence » |
| --- | --- | --- |
| Fin | revient tout seul à « Réduites » au bout de 24 h | reste jusqu'au prochain changement |
| Une ligne est gardée | 24 h au plus | 27 à 28 jours |
| Place sur le disque | 16 Mio, puis plus rien ne s'écrit | 256 Mio, puis les plus vieilles lignes partent |
| Caster ou conteneur redémarré | effacé, un fichier neuf commence dans la minute | gardé, l'écriture continue |

En permanence :

- Sur un réseau très chargé, les 256 Mio peuvent se remplir avant 27 jours : les lignes durent alors moins.
- Si le caster **et** le Hub restent arrêtés, rien ne s'efface pendant ce temps ; ce qui a dépassé la durée
  part dès que l'un des deux redémarre.
- **La durée suppose une horloge juste** (heure réglée par le réseau) :
  - si l'horloge recule de plus de deux jours, l'âge des lignes n'est plus sûr : tout ce journal est effacé ;
  - si elle recule de moins, cela peut ne pas se voir : une ligne reste alors 30 jours au plus ;
  - si elle avance, des lignes sont effacées trop tôt ;
  - si le serveur reste éteint et repart avec une date déjà passée, le temps de l'arrêt n'est pas compté :
    rien ne permet de le voir, et des lignes restent d'autant plus longtemps. De même si l'horloge recule
    un peu, plusieurs fois.
- La sauvegarde du Hub n'emporte pas ces fichiers. Elle emporte le réglage : restaurer une base où il était
  sur « en permanence » le rallume.
- Avant de revenir à une version plus ancienne du Hub, choisissez « Réduites » : elle ne connaît pas ces
  fichiers et ne les effacerait pas.

## Mémoire, clients lents et liaisons perdues

| Limite livrée (`deploy/caster/caster.yaml`) | Valeur | Ce qui se passe au-delà |
| --- | --- | --- |
| Requête entière, avant tout mot de passe (`http_request_max_size`) | 16 Kio | réponse 431 |
| Temps pour l'envoyer (`ntripsrv_default_read_timeout`) | 30 s | connexion fermée |
| Retard d'un client (`backlog_evbuffer`, après le tampon du système `backlog_socket`) | 16 Kio + 112 Kio | client fermé |
| Mémoire de toutes les connexions (`connections_memory_max`) | moitié de `HUB_CASTER_MEMORY` (256 Mio) | les requêtes inachevées, puis les clients les plus en retard sont fermés ; les nouvelles connexions sont refusées tant que la place n'est pas revenue |
| Réseau qui ne répond plus (`dead_peer_timeout`) | 2 minutes | connexion fermée |

### Un appareil qui revient après une coupure

`session_takeover: true` (livré) : quand un compte de rover est à son nombre de sessions permis, ou qu'un
point de montage est déjà alimenté, le caster interroge l'ancienne connexion avant de répondre.

- Elle ne répond plus pendant 4 secondes : elle est fermée (`link lost, place taken over by …` au
  journal) et l'appareil revenu prend sa place.
- Elle répond : elle garde sa place, et le nouvel appareil est refusé (403, ou 409 pour une base), en
  général en moins de deux secondes. Deux appareils qui partagent un compte à une session ne se chassent
  donc pas.
- Une base ne reprend un point de montage qu'avec son propre mot de passe ; avec le mot de passe commun
  (`*`), il faut aussi la même adresse.
- Derrière le frontal TLS (port 443), le caster voit le frontal, qui répond toujours : c'est lui qui ferme
  une liaison coupée, en 30 secondes en général, jusqu'à une minute sur un réseau mobile lent. Un appareil
  qui revient avant est refusé, et réessaie.

### À savoir

- Les connexions du hub et les bases ne sont jamais fermées pour libérer de la mémoire. Quand elle est
  presque pleine, les clients les plus en retard sont fermés et les nouveaux rovers refusés (503) ; la
  place qui reste est gardée aux bases.
- Ordre de grandeur : une connexion compte 8 Kio, ou 48 Kio si le caster fait lui-même le TLS. Avec
  256 Mio, environ 30 000 rovers, ou 5 000 en TLS dans le caster. Au-delà, augmenter `HUB_CASTER_MEMORY`.
- Un rover sans réseau pendant moins de deux minutes (tunnel, zone sans réseau) retrouve ses corrections sur
  la même connexion, si son retard tient dans les tampons ci-dessus. La reprise peut prendre à peu près
  autant de temps que la coupure : c'est le rythme des répétitions du système. Au-delà, sa connexion est
  fermée. **Un rover qui n'envoie rien ne le voit pas** : il doit se reconnecter de lui-même après 30 s
  sans données (`docs/contrat-api-rover/R11-cadences-reconnexion.md`). Par le frontal TLS (port 443), la
  fermeture vient plus tôt, après 30 secondes en général.
- Un rover lent (2G) qui reçoit encore ses corrections reste servi : c'est l'absence totale de réponse,
  ou un retard qui grandit sans fin, qui ferme une connexion.
- Le journal du caster le dit une fois par minute au plus : `connections memory over … MiB` (ou
  `close to`), et `connections memory almost full` quand des rovers sont refusés. Si la ligne revient
  souvent sans abus visible, augmenter `HUB_CASTER_MEMORY` dans `.env`, puis `docker compose up -d caster`.

## Variables du hub

- `HUB_CASTER_YAML` : chemin **absolu** de caster.yaml. Sans elle, le réglage des ports est éteint
  (raison `caster_yaml_unset`). Fichier absent ou illisible : `caster_yaml_unreadable`. Lisible
  mais fichier ou dossier pas inscriptible : `caster_yaml_readonly` (les ports en service sont
  montrés quand même).
- `HUB_CASTER_COUPURE_AUTO` : `1` permet de choisir la coupure automatique des sources muettes ;
  toute autre valeur, ou absente (défaut) : éteinte. À poser seulement avec l'accord du
  propriétaire, au déploiement (le hub et mh-poller la lisent).
- `HUB_CASTER_TLS_DIR` : dossier de `fullchain.pem` et `privkey.pem` vu par le caster
  (`/etc/rtkc/tls` par défaut). Chemin absolu simple, sinon `caster_tls_dir_invalid`. Le hub
  y lit seulement `fullchain.pem` ; de `privkey.pem`, il vérifie seulement qu'il existe, sans jamais le lire.

## Le bloc balisé de caster.yaml

Le hub ne touche qu'aux lignes entre ces deux balises, chacune seule sur sa ligne, une seule fois
dans le fichier :

```
# début : géré par le hub
…
# fin : géré par le hub
```

Balise absente ou en double : le hub n'écrit rien (raison `caster_yaml_markers_missing`). Écriture
sûre : fichier temporaire dans le même dossier, écrit en entier, `fsync`, puis renommé à la place de
l'ancien (le caster ne voit jamais un fichier à moitié écrit) ; la version d'avant est gardée à côté
sous le nom `caster.yaml.precedent` ; les droits du fichier sont gardés. Le reste du fichier reste
identique, octet pour octet.

Le bloc écrit contient : 2101 (rovers et bases, sans l'API d'administration) si demandé, 2103
(administration, réseau interne) et 2104 (TLS du frontal, ligne PROXY) toujours, et 2102 en TLS
avec les fichiers de `HUB_CASTER_TLS_DIR` si 443 est demandé (publié en « 443:2102 »).

**Montage** : comme le fichier est remplacé par un renommage, le hub doit voir le **dossier** qui
contient caster.yaml (pas un montage du seul fichier, que le renommage casserait), en lecture et
écriture.

Dans le `docker-compose.yml` du dépôt :

- le dossier `data/caster-conf/` de l'installation est monté en écriture chez le hub (service
  `backoffice`) et en lecture seule chez le caster, au même chemin `/etc/rtkc/caster-conf/` ;
- `HUB_CASTER_YAML` (hub) et `CASTER_CONF_YAML` (caster) nomment le **même** fichier de ce dossier,
  celui du caster choisi (`caster.yaml`, ou la configuration de l'autre caster du serveur d'essai) ;
- `deploy/caster/preparer-conf.sh`, lancé par `deploy/install.sh` et `deploy/update.sh`, crée le
  dossier (utilisateur 10001 du conteneur du hub, 755) et y pose une copie de chaque
  `deploy/caster/caster*.yaml` (sauf le fragment VBS) **seulement si elle n'existe pas** : une copie
  déjà là porte les choix du hub et n'est jamais écrasée ; les droits (10001, 644) sont remis à
  chaque passage ;
- à chaque démarrage, `deploy/caster/entrypoint.sh` prend le caster.yaml **du dépôt** et remplace
  son seul bloc balisé par celui de la copie : une mise à jour du dépôt (autres clés du caster)
  s'applique donc toujours, et seuls les ports viennent du hub. Copie absente (installation pas
  encore mise à jour), illisible, ou balises absentes ou en double dans l'un des deux fichiers :
  caster.yaml du dépôt tel quel (le journal du caster le dit). Une configuration sans balises
  (l'autre caster) n'est donc jamais touchée, et la page dit `caster_yaml_markers_missing`.

Pourquoi une copie et pas le fichier du dépôt : `deploy/caster/caster.yaml` est suivi par Git ;
l'écrire depuis le hub ferait échouer la prochaine mise à jour (`git pull`) ou perdrait le choix.
Pourquoi le seul bloc : le reste suit le dépôt. Un changement de ports s'applique au **redémarrage
du caster** (`docker compose restart caster`), pas au rechargement à chaud. Le dossier
`data/caster-conf/` n'est pas dans la sauvegarde de `deploy/backup.sh` : après une restauration, la
copie est reposée depuis le dépôt (ports d'origine) et le choix se refait sur la page.

## Publication des accès et de la table des sources

Le Hub lit les bases, les réservations, les comptes et les blocages dans une même transaction
PostgreSQL en lecture seule. Il prépare `sourcetable.dat`, `source.auth`, `blocklist` et
`rover.auth` avant tout remplacement. Une erreur de lecture des réservations garde ainsi
les exclusions `no-near` en service avec les anciens droits. Le verrou privé `sync.lock`
couvre la lecture, les écritures et le rechargement. Une demande manuelle attend aussi ce verrou.

Le dossier partagé doit permettre les liens physiques, le renommage et la synchronisation
du dossier. Les quatre noms désignent des fichiers ordinaires. Seuls les contenus qui changent
sont réécrits, avec des droits de création au plus égaux à 0640. Le Hub synchronise ces fichiers
temporaires, conserve un lien de secours vers chaque original et pose deux marqueurs privés,
`reload-pending` et `publication-incomplete`, avant le premier remplacement. Un échec pendant la préparation laisse les anciens
fichiers en place. En cas d'échec pendant la publication, le Hub tente de les restaurer en ordre
inverse et ne demande aucun rechargement. Si une restauration échoue, il le signale dans son
journal et conserve le lien de secours correspondant. Après une erreur de remplacement,
même si la restauration semble réussie, le Hub bloque le rechargement direct. Seule une
synchronisation complète retire `publication-incomplete`, après vérification des quatre fichiers
et synchronisation du dossier. Un marqueur illisible ou anormal bloque aussi le rechargement.

Une erreur de communication ou un refus explicite du caster, même avec HTTP 200, laisse la nouvelle
génération sur disque et le seul marqueur `reload-pending`. Le lot est cohérent et le
rechargement direct reste possible. L'heure du dernier succès reste inchangée.
Le prochain passage vérifie les quatre fichiers et retente le rechargement. Les anciennes réponses
JSON sans champ `result` restent acceptées. Le caster nomme les fichiers qu'il n'a pas pu relire
(`{"result": 1, "kept": ["sourcetable"]}`) : il garde les anciens, le Hub compte ce rechargement comme un
échec, le retente chaque minute et ouvre l'alerte `caster:fichier_refuse`, close dès que tout est relu.
Les autres fichiers, eux, sont en service : seule une action qui dépend du fichier nommé est annoncée « pas
encore appliquée », et jamais « caster injoignable ».

Les champs d'une fiche de base sont contrôlés à la saisie (100 caractères au plus, aucun caractère de
contrôle, position en bornes). Une valeur enregistrée avant ce contrôle est corrigée dans le fichier :
caractère de contrôle remplacé par une espace, texte coupé à 400 octets, position hors bornes écrite
0.0000, ligne STR illisible refaite depuis la fiche. Un mot de passe que le caster ne lirait pas en clair
est écrit sous forme d'empreinte.

Au démarrage, `start_without_bad_lines: true` (livré) fait ignorer au caster les seules lignes fautives
de ces fichiers, chacune annoncée dans son journal : les autres bases et comptes sont servis. Si une ligne
de `source.auth` est ignorée, le mot de passe commun (`*`) est suspendu, pour ne pas ouvrir le point de
montage de cette ligne. `caster --check` les refuse toujours.

Le renommage est atomique pour chaque fichier. Un arrêt brutal entre deux renommages ou une
lecture externe sans le verrou peut exposer deux générations différentes. Les processus du Hub
doivent partager le même dossier privé et conserver ses marqueurs lors d’une reprise. Après un
incident, relancer une synchronisation complète. Les fichiers de vbsd et la
mise à jour de `caster.yaml` sont traités à part.

### Restes d'un arrêt brutal

Un arrêt brutal pendant une publication peut laisser dans le dossier partagé des fichiers
temporaires `.tmp-<n>-<n>` et des secours `.avant-<n>-<n>`. Un secours garde l'ancienne version
d'un fichier, donc d'anciens mots de passe hachés. Le Hub les retire lui-même, sous le verrou
`sync.lock`, sans intervention :

- avant chaque publication, tous les temporaires : aucun n'a jamais été en service ;
- après une publication complète réussie, tous les secours. Tant qu'aucune publication complète
  n'a réussi, ils restent : après une restauration échouée, le secours est la seule copie de la
  génération précédente.

Seuls des fichiers ordinaires portant exactement l'un de ces deux noms (deux nombres en chiffres)
sont retirés. Un lien, un dossier ou un nom voisin n'est jamais touché. Chaque retrait est
inscrit au journal.

Une exception protège `caster.yaml`, que le Hub ne recrée pas : si `caster.yaml` manque et qu'un
secours porte la balise du bloc VBS, ce secours est peut-être son seul exemplaire. Il est
conservé et le journal le nomme (« caster.yaml absent : le secours … est conservé »). Il sera
retiré à la première publication complète qui suit le retour de `caster.yaml` (redémarrage du
caster, ou copie du secours sous ce nom par l'exploitant). Un secours illisible ou de plus
de 1 Mio est traité de la même façon.

Un reste qui ne peut pas être retiré ne bloque rien : le Hub prend un autre nom pour ses
propres fichiers de travail et l'écrit au journal.

## Essais

Depuis `c/rtkc-hub`, `make essai-publication-caster` vérifie les droits, la conservation de la
génération précédente en cas d'erreur de préparation et la reprise après un refus du caster.
Il reconstitue aussi l’état d’un lot interrompu avant et après le dernier remplacement,
vérifie que le rechargement direct reste bloqué et que seuls les fichiers divergents sont corrigés.
Il pose enfin des restes d'arrêt brutal, dont des secours aux noms que le Hub va prendre : ils
sont retirés, la publication réussit, les liens, dossiers et noms voisins restent intacts, et le
secours possible d'un `caster.yaml` absent est conservé jusqu'à son retour.
L'essai utilise une base jetable et un simulateur local.

`make check-castreg valgrind-castreg` (validation, remplacement du bloc, balises absentes ou en
double, écriture sûre et copie `.precedent`, date de fin d'un certificat fabriqué pendant l'essai,
jamais écrit avec sa clé), `make fuzz-castreg` (corps du PUT, recherche des balises, lecture du
bloc), `tools/essai_castreg.py` contre le vrai hub (droits, refus, écriture de caster.yaml, verrou
des mots de passe faux, double authentification exigée, délai de la collecte), et
`make essai-castreg-coupure` (hub, mh-poller et faux caster : coupure refusée sans la variable,
une seule coupure de la source muette avec la variable, jamais la base en quarantaine ni la source
qui reçoit, journal), et `scripts/test-hub-vigie-reseau.cjs` dans `make essai-vigie-ui` (la page
change un réglage, droits, états éteints ; chaque clic a une réponse visible dans la carte, à
l'écran : raison d'un choix éteint, « déjà en service », enregistrement et moment où il
s'applique, refus du hub ; aucun nom technique dans les textes, détails dans l'infobulle « i » ;
textes d'au moins 13 px ; choix toujours coché après la relecture des 30 s ; confirmations dans une
fenêtre de la page, jamais `window.confirm`, encore ouverte après 30 s ; case « Publier » gardée
entre deux rendus ; au téléphone, réponse dans la carte, à l'écran), et
`deploy/caster/test-conf-hub.sh` (fusion du bloc par l'entrypoint, `preparer-conf.sh`, même fichier
côté hub et côté caster dans `docker compose config`).

La sonde de santé du conteneur du caster (`deploy/docker/caster.Dockerfile`) vise l'écouteur interne
2103, ouvert dans les trois modes de ports. `tests/test_castreg.c` et `deploy/caster/test-conf-hub.sh`
relisent ce port dans l'image et vérifient qu'il est ouvert dans chaque mode. La sonde vérifie ensuite
(`deploy/caster/sonde.sh`) que chaque port du bloc `listen:` de la configuration effective est à
l'écoute, sans s'y connecter : un port public réglé mais resté fermé met le conteneur en panne, un port
fermé exprès non. En « 2101 et 443 », un 443 qui ne s'ouvre pas est donc signalé lui aussi.

### Calcul des fichiers des sources

Le hub C relit les droits à chaque publication et vérifie toujours les fichiers sur disque.
Il prépare les calculs des sources et des relais avant le verrou entre programmes.
Seul l'instantané pris sous ce verrou détermine les lignes publiées.
Pour repérer les bases qui ne diffusent que du SSR, il cherche la dernière mesure de
chaque base locale admissible dans l'heure écoulée.

Les empreintes déjà calculées sont gardées en mémoire, même si la publication doit être reprise.
Redémarrer le hub vide cette mémoire.
Aucune persistance supplémentaire. Un changement de nom, de compte ou de mot de passe
nettoyé provoque un nouveau calcul. La mémoire temporaire est libérée en fin de passage.
Les fichiers et le format des réglages restent identiques. Pour revenir en arrière,
il suffit de remettre l'image précédente.

Des appels simultanés du même processus peuvent partager une publication réussie
si leurs demandes précèdent l'ouverture de son instantané. Une demande forcée
effectue toujours son propre passage. Aucun délai de regroupement n'est ajouté.
