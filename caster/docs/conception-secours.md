# Conception : synchronisation de nœuds et secours automatique

État : **note de conception** (04/12/2026), **décisions du propriétaire au § 9** (05/12/2026 ;
§ 9.8 : 06/12/2026).
Aucun code. Elle prépare l'étape 9 (« synchronisation de nœuds ») et l'étape 11 (« secours
automatique », objectif 5) de [`conception.md`](conception.md) § 5. Les § 1 à 8 décrivent les
choix possibles ; le § 9 dit lesquels sont retenus, et lesquels sont seulement des valeurs par
défaut réglables.

## Résumé (à lire en premier)

**Le but.** Si la machine qui fait tourner le caster tombe (panne, coupure du site, incendie),
une seconde machine, **sur un autre site**, reprend le service tout de suite : les rovers
retrouvent leurs corrections sans que personne n'intervienne.

**Ce que la note propose.**

1. **Un seul chef pour les réglages : le hub.** Le hub (back-office, PostgreSQL) envoie les
   mêmes comptes, la même sourcetable, la même liste de blocage et les mêmes réglages aux deux
   casters. Les deux casters ne se parlent pas pour les réglages : il n'y a donc jamais de
   conflit entre eux. Chaque caster dit au hub quelle version des réglages il applique ; le
   back-office montre tout écart.
2. **Ce qui ne se partage jamais : les connexions en cours.** Une connexion TCP (et TLS) ne
   peut pas passer d'une machine à l'autre. Quand le caster principal tombe, chaque rover
   perd sa connexion et **se reconnecte** ; c'est cette reconnexion qu'il faut rendre rapide.
3. **Le secours est « chaud ».** La machine de secours tourne en permanence, avec les réglages à
   jour et les flux des bases déjà reçus (les Stations RTK Community envoient à deux casters ; les
   autres bases arrivent par relais depuis le principal). Elle est prête à servir à tout moment.
4. **Le hub décide de la bascule, mais pas seul.** Une panne n'est déclarée que si deux
   « observateurs » sur trois la voient (le hub, la machine de secours, un petit témoin placé
   ailleurs), plusieurs fois de suite, avec un vrai essai de rover (recevoir des corrections,
   pas seulement « la machine répond »). Cela évite de basculer sur une fausse alerte.
5. **La bascule passe par le nom DNS.** Le hub change l'adresse derrière le nom du caster
   (par exemple `caster.exemple.fr`), avec une durée de cache courte (30 s). Les rovers qui se
   reconnectent arrivent sur le secours. Une redirection NTRIP ne marche pas ici : le principal
   est en panne, il ne peut rien rediriger.
6. **Si les deux casters servent en même temps** (réseau coupé entre les sites : le
   « cerveau coupé en deux »), rien ne se corrompt : ils ne s'écrivent rien l'un chez l'autre.
   Mais ce n'est **pas sans gravité** : le principal coupé du hub ne reçoit plus les réglages
   (un compte retiré, un blocage ou une quarantaine ne s'y appliquent pas), et le secours peut
   manquer des bases qu'il recevait par relais. Parades retenues (§ 4.4, § 9.2 ligne 13) : une
   alerte dès la perte de contact avec le hub, et un principal qui se retire seulement quand il
   voit lui-même que le nom a changé **et** que le secours sert (se retirer : renvoyer ses
   rovers peu à peu vers le secours, sans en refuser aucun, § 9.6). L'échéance des réglages (24 h)
   alerte seulement : elle ne protège pas contre un compte retiré pendant la coupure.
7. **Retour à la normale sans à-coup** : jamais automatique. Il demande un clic de l'exploitant,
   possible seulement quand le principal a été stable un bon moment ; puis les rovers reviennent
   peu à peu, pas tous coupés d'un coup.

**Ce qu'il faut savoir honnêtement.** L'objectif « rovers de nouveau servis en moins de
10 secondes » n'est tenable que **pour un rover qui se reconnecte vite et relit le DNS**. Beaucoup
de récepteurs mettent eux-mêmes 10 à 60 s (ordre de grandeur **à vérifier**, non mesuré) à voir que la connexion est morte, et certains gardent
l'ancienne adresse en mémoire. La note propose donc de mesurer séparément « le caster de secours
est prêt et annoncé » (visé : 10 s au plus après la panne, détection comprise, § 4.6) et « un rover est de nouveau
servi » (dépend du rover ; mesuré sur des rovers simulés et, avec l'accord du propriétaire, sur de
vrais récepteurs). Le propriétaire doit trancher plusieurs points (§ 8), dont **où tourne le hub**
: s'il est sur le même site que le caster principal, une panne de ce site emporte aussi celui qui
devait décider de la bascule.

---

## 1. Mots employés

- **Nœud** : une machine qui fait tourner le caster.
- **Principal** : le nœud annoncé aux rovers en temps normal. **Secours** : l'autre nœud, sur
  un autre site, prêt à servir.
- **Bascule** : le moment où le secours devient le nœud annoncé. **Retour** : l'inverse.
- **Annoncer** : faire pointer le nom DNS du caster (celui que les utilisateurs tapent dans
  leur récepteur) vers l'adresse d'un nœud.
- **Témoin** : un petit programme de surveillance, sur un troisième lieu, qui ne sert aucun
  rover ; il ne fait que voter « principal vivant ou non ».
- **Révision de configuration** : le numéro de version des réglages (note des modules § 3).

## 2. Ce qui existe déjà et ce qui borne la note

- **Le caster ne dépend d'aucune base de données** ; le hub garde comptes et réglages dans
  PostgreSQL et les lui envoie, par fichiers ou par l'API Protobuf (`conception.md` § 4, note
  des modules § 3). C'est le fondement de toute la note : le caster est presque **sans état
  propre**, donc facile à doubler.
- **NATS sert seulement à publier** les événements du caster (note des modules § 2). Recevoir
  des ordres par NATS est explicitement écarté pour l'instant (« à rediscuter plus tard, avec
  signature des messages »). La note ne s'appuie donc **pas** sur NATS pour pousser des
  réglages ; elle s'en sert seulement pour que le hub **voie** ce qui se passe.
- **keepalived** est retenu seulement pour deux machines **d'un même site**. Il ne sert pas au
  secours de l'étape 11, dont la machine de secours peut être n'importe où dans le monde, et dont
  la bascule est pilotée par le hub (`outils-retenus.md`, décision du propriétaire, citée d'après
  le `deploy/failover/README.md` du hub ; cette note ne l'a pas relu, voir § 8, question 1).
- **L'ancien caster a une synchronisation de nœuds** : clés `node` (pairs : hôte, port, jeton,
  TLS, délai de reprise) et `syncer_auth`, route `POST /adm/api/v1/sync`, pages `nodes` et
  `livesources` (`contrats/caster-yaml.md`, `contrats/admin-api.md` § 3). D'après ses formats
  (la page `livesources` porte un nom d'hôte, un numéro `serial`, des `endpoints` et la liste des
  sources vivantes), elle sert **probablement** à dire à chaque nœud quelles bases sont vivantes
  chez les autres. Son comportement réel **n'a pas été observé** (pas de pair simulé au banc) :
  il faut l'observer en boîte noire avant d'en dire plus (§ 7, PR 9.1). Elle reste un contrat de
  compatibilité (objectif « remplacer sans effort »), **pas** le moteur du secours.
- **Relais amont** (`proxy` dans `caster.yaml`) : un caster sait déjà importer la sourcetable et
  les flux d'un autre caster. La note s'en sert pour garder le secours chaud (§ 4.2).

## 3. Synchronisation de nœuds (étape 9)

### 3.1 Qui pousse quoi

**Proposition : le hub est le seul à écrire, les casters ne font qu'appliquer.**

```
                 PostgreSQL
                     │
                   hub ───────── pousse la même révision ─────────┐
                     │                                            │
             (API Protobuf ou fichiers + rechargement)            │
                     ▼                                            ▼
             caster principal                              caster de secours
                     │   publient leurs événements (NATS)         │
                     └──────────────► hub ◄───────────────────────┘
              (révision appliquée, bases vivantes, bascules, refus…)
```

- Le hub envoie **une révision complète** (pas des morceaux) à chaque nœud, avec son numéro.
  Le caster l'applique d'un coup (comme un rechargement), ou la refuse entière et garde la
  précédente.
- Chaque caster publie la révision qu'il applique (`config.revision`, déjà au contrat des
  événements § 4.6) et la montre dans son API. Le hub compare : si un nœud est en retard, le
  back-office l'affiche et le hub renvoie.
- **Pas de conflit possible entre casters** : ils ne s'écrivent rien l'un chez l'autre. Le seul
  « conflit » est un nœud en retard, et il se règle en renvoyant la dernière révision.
- **Si le hub est en panne** : chaque caster garde sa dernière révision et continue de servir.
  On ne peut plus changer de réglage tant que le hub ne revient pas (c'est voulu : un seul
  endroit où l'on écrit).
- **Modifier un caster à la main** (fichier édité sur la machine, appel direct à l'API) : la
  prochaine révision du hub l'écrasera. Le caster le signale (révision locale différente de
  celle du hub). Faut-il le refuser carrément ? Question 4 du § 8.

Pourquoi pas NATS pour pousser : NATS est en publication seulement (note des modules § 2), et
un ordre reçu par NATS demanderait une signature des messages, qui n'existe pas encore. L'API
Protobuf, elle, est déjà prévue, authentifiée, sur un port d'administration à part en TLS. Si le
propriétaire veut un jour des ordres par NATS (décision déjà attendue, note des modules § 7.2),
la note peut être revue ; rien ici ne l'empêche.

### 3.2 Tableau : partagé ou non

| Donnée | Partagée ? | Comment | Pourquoi |
|---|---|---|---|
| Comptes rovers et bases (`*.auth`) | **Oui, identique** | poussés par le hub | un rover doit entrer pareil sur les deux nœuds |
| Sourcetable, filtres, `rtcm_filter`, NEAR, VBS | **Oui, identique** | poussés par le hub | mêmes points de montage, même service |
| `caster.yaml` : réglages du service | **Oui, identique** | poussés par le hub | même comportement |
| `caster.yaml` : réglages propres à la machine (adresses d'écoute, nom du nœud pour NATS, chemins, certificat TLS) | **Non, par nœud** | le hub garde une petite partie « par nœud » | chaque machine a ses adresses |
| Liste de blocage (`blocklist`) | **Oui, identique** | poussée par le hub | un abus bloqué l'est partout |
| Bannissements automatiques (après échecs de mot de passe) | **À trancher** (question 5) | proposé : compteurs locaux. Faire remonter les bannissements **longs** au hub reste **à concevoir** : l'événement `acces.ban` ne peut pas servir, il ne porte que l'empreinte HMAC de l'adresse, jamais l'adresse (`contrats/evenements.md` § 3). Pistes : une route de l'API Protobuf que le hub lit (adresses en clair réservées au hub, authentifiées, sur le port d'administration), ou le hub qui pousse l'empreinte et chaque caster qui compare à l'empreinte des adresses qu'il voit (cette seconde piste demanderait la même clé HMAC sur les deux nœuds : **écartée**, § 9.2 ligne 6, une clé par nœud) | partager chaque échec coûterait cher et ferait voyager des adresses IP pour rien |
| Quarantaine et arrêt d'urgence d'un flux | **Oui** | décidés dans le back-office, poussés aux deux nœuds par l'API Protobuf ; chaque nœud les garde dans son fichier d'état | sinon un flux suspect arrêté sur le principal reviendrait après la bascule |
| Révision de configuration | **Oui, le numéro** | donné par le hub ; chaque nœud dit lequel il applique | voir § 3.1 |
| Journal des révisions (retour arrière) | **Non, tenu par le hub** | le hub garde l'historique dans PostgreSQL ; un retour arrière est une nouvelle révision poussée aux deux | une seule histoire ; mêmes garde-fous que la note des modules § 3 |
| Clé HMAC des empreintes d'événements | **Non, une par nœud** (§ 9.2, ligne 6) | — | aucune clé secrète ne voyage ; en échange, un même rover a deux empreintes différentes avant et après la bascule : l'historique ClickHouse se coupe en deux, et c'est écrit dans le rapport de bascule |
| Secrets (jetons d'administration, identifiants des relais, clé TLS, clé HMAC, clés DNS) | **Non : un secret par usage et par site** (liste ci-dessous) | déposés sur chaque machine par l'installation, jamais dans le journal des révisions | note des modules § 3 : pas de secret dans les révisions ; un secret volé sur un site n'ouvre rien sur l'autre (§ 9.4) |
| Connexions en cours (rovers, bases) | **Jamais** | — | une connexion TCP/TLS ne se déplace pas ; le rover se reconnecte |
| État NEAR d'un rover (base servie, hystérésis) | **Jamais** | — | recalculé à la reconnexion, à partir de la GGA |
| Plafond de sessions par compte | **Non** (compteur local) | — | en marche normale, un seul nœud sert ; voir la limite ci-dessous |
| Historique des connexions, événements | **Non** entre casters | chaque nœud écrit dans ClickHouse avec son nom de nœud | le hub lit les deux ; rien à fusionner côté caster |

**Limite écrite : le plafond de sessions par compte.** Il est compté sur chaque nœud. Or le
secours accepte des rovers **en permanence** (§ 4.1) et un nom `secours.…` est publié (§ 4.5) :
un compte plafonné à N sessions peut donc en avoir **jusqu'à 2N en continu** (N sur chaque
nœud), pas seulement une de plus pendant une bascule. Le partager vraiment demanderait que les
deux casters se parlent à chaque connexion de rover, ce qui crée justement la dépendance que la
note veut éviter. Parades possibles, à choisir (question 5) : (a) accepter 2N et le compter
(métrique, alerte au hub qui voit les deux nœuds) ; (b) le secours, tant qu'il n'est pas
annoncé, n'accepte que la sonde et les comptes listés à part (pas de nom `secours.…` public) ;
(c) partager le plafond en deux (N/2 par nœud en temps normal, N sur le nœud annoncé seul
après une bascule) ; (d) le hub, qui reçoit les connexions des deux nœuds par NATS, coupe a
posteriori les sessions de trop (quelques secondes de retard).

**Un secret par usage et par site** (§ 9.4). Aucun secret n'est le même sur les deux sites,
et aucun ne sert à deux choses. Un identifiant de relais suit la même règle : celui dont le
secours se sert pour tirer un flux du principal n'est pas celui dont le principal se sert dans
l'autre sens. Le hub connaît ceux dont il se sert lui-même ; il ne les met
jamais dans une révision.

| Secret | Combien | Qui le détient | Ce qu'il permet, et rien d'autre |
|---|---|---|---|
| Jeton d'administration (API Protobuf) | un par nœud | le nœud et le hub | piloter **ce** nœud |
| Identifiant de relais | un par sens : « le secours lit le principal », « le principal lit le secours » | le nœud qui lit et le nœud lu | lire les flux, en lecture seule ; jamais un compte de rover ni d'administration |
| Compte de la sonde | un par observateur et par nœud sondé. Observateurs : le hub, le témoin, et chaque nœud qui sonde l'autre (le secours sonde le principal ; le principal sonde le secours avant de se retirer, § 4.4) | l'observateur et le nœud sondé | lire la liste fixe de points de montage (§ 4.3) |
| Clé privée TLS | une par nœud | le nœud seul | présenter le certificat de ce nœud (nom du caster et nom propre du nœud, § 4.7) |
| Droit du défi DNS (`_acme-challenge`) | un par nœud | le nœud seul | renouveler son certificat (§ 9.2, ligne 10) |
| Clé HMAC des empreintes | une par nœud (§ 9.2, ligne 6) | le nœud seul | calculer les empreintes de ses événements |
| Clé DNS du hub (TSIG) | une | le hub seul | changer le seul enregistrement du caster |
| Clé DNS d'urgence (TSIG) | une, distincte | **personne en ligne** : gardée hors ligne (§ 9.4) | la même chose, à la main, quand le hub est en panne |

Changer un secret se fait sur un site sans toucher l'autre. Les comptes des rovers et des
bases ne sont pas dans cette liste : ce sont des réglages, poussés à l'identique par le hub.

### 3.3 La synchronisation de l'ancien caster (`node`, `/sync`)

Elle est gardée pour la compatibilité (on remplace le binaire sans changer la configuration),
mais elle n'est **pas** le moyen de la bascule. Plan : l'observer en boîte noire avec deux
instances de l'ancien caster sur 127.0.0.1 (PR 9.1), écrire son contrat, puis la reprendre à
l'identique, éteinte sans les clés `node` et `syncer_auth`. Si l'observation montre qu'elle
sert à relayer à la demande une base vivante chez un pair, elle pourra servir aussi au secours
chaud (§ 4.2, option C) ; on le saura après l'observation, pas avant.

## 4. Secours automatique (étape 11, objectif 5)

### 4.1 La machine de secours

- Sur **un autre site** (autre bâtiment, autre fournisseur d'accès, idéalement autre ville).
- Même installation que le principal, même version du caster, réglages poussés par le hub
  (§ 3), son propre certificat TLS pour le même nom (voir risques, § 6).
- **Toujours allumée et prête** : elle reçoit les flux des bases (§ 4.2) et accepte les rovers
  même quand elle n'est pas annoncée. Cela permet de la vérifier en permanence par un vrai
  essai de rover : un secours dont on ne vérifie pas qu'il marche finit toujours par ne pas
  marcher le jour où on en a besoin.
- Le back-office affiche « **secours prêt** » ou « **secours pas prêt** » (révision en retard,
  bases manquantes, certificat bientôt expiré, sonde en échec, adresse réelle du secours absente
  de la révision appliquée par le principal, § 9.4), avec une alerte.

### 4.2 Les bases (sources) aussi doivent basculer

Les rovers ne servent à rien sans les flux des bases. Une base envoie son flux vers **une**
adresse (ligne `SOURCE` ou `POST` NTRIP). Trois façons d'avoir les flux sur le secours :

| | Comment | Bascule | Pour quelles bases |
|---|---|---|---|
| **A. Double envoi** | la base envoie son flux aux deux casters en même temps | rien à faire : le secours l'a déjà | les Stations RTK Community (nous les maîtrisons) et les récepteurs qui savent envoyer à deux casters |
| **B. Relais depuis le principal** | le secours importe les flux du principal par le relais amont (`proxy`) déjà existant | quand le principal tombe, le relais tombe aussi ; la base se reconnecte au nom DNS et arrive sur le secours | toutes les autres bases, sans rien changer chez elles |
| **C. Synchronisation de nœuds** | à voir après l'observation de `/sync` (§ 3.3) | — | — |

Proposé : **A pour nos Stations, B pour les autres**. Avec B, pendant les quelques secondes où la
base se reconnecte, les rovers du secours n'ont pas ce flux : NEAR les sert depuis la base
suivante, comme pour toute base coupée.

**Sens du relais : point de montage par point de montage.** C'est le hub qui pose chaque
relais. Pour un point de montage, le relais part **du nœud où la base est vraiment branchée**
(connexion directe de la base, pas un flux déjà relayé) vers l'autre nœud ; chaque nœud dit au
hub, pour chaque source, si elle est directe ou relayée. Ce n'est donc pas « du nœud annoncé vers
l'autre » : pendant une bascule ou un retour, certaines bases ont déjà changé de nœud et d'autres
non. Garde-fous : pour un même point de montage, jamais de relais dans les deux sens ; un nœud
ne relaie jamais un flux qu'il reçoit lui-même par relais ; une base en double envoi (A) n'a
aucun relais. Si une base attendue sur un nœud arrive **en direct sur l'autre** (adresse en dur,
cache DNS), le hub rétablit le relais **depuis le nœud où elle est, dès qu'il l'y voit**, sans
attendre, et la liste comme « restée sur l'autre nœud ». Le délai (2 min par défaut, réglable)
ne sert qu'à la déclarer « perdue » quand elle n'est revenue nulle part, avec une alerte. Cette règle vaut à la bascule, au retour (§ 4.7) et au redémarrage du hub (§ 9.4).

**Couverture du secours** (§ 9.4). Le hub compte les bases fraîches que le secours reçoit
**sans relais venant du principal**, zone par zone. Les bases B, qui n'arrivent au secours
qu'après le changement de DNS, sont comptées à part : « attendues après bascule ».

- **Qui dit « prévue » ou « vraie »** : le hub, d'après le vote du § 4.3 au moment de la
  demande, jamais l'exploitant. Le vote voit le principal en panne : bascule **vraie** (lancée
  par le mode automatique ou par le bouton). Le vote le voit vivant : bascule **prévue** (elle
  ne peut venir que du bouton).
- **Bascule prévue** : refusée sous la couverture minimale ; le bouton avertit et liste les
  points de montage qui disparaîtront. Elle suit l'ordre écrit ci-dessous.
- **Panne vraie** : on bascule quand même ; le back-office affiche les points de montage perdus
  et lève l'alerte « couverture insuffisante » (§ 4.8).
- **Secours qui ne marche qu'en partie.** Deux cas. *Secours en échec* (la sonde y échoue : port
  muet, ou aucun flux frais) : aucune bascule, ni automatique ni au bouton ; alerte. *Secours
  partiel* (la sonde réussit, mais révision en retard, bases manquantes, couverture sous le
  minimum, disque presque plein ou certificat bientôt expiré) : en panne vraie on bascule quand
  même, avec la liste de ce qui manque ; une bascule prévue est refusée.
- **Bouton « forcer »** : il fait passer une bascule **prévue** malgré une couverture
  insuffisante ou un secours partiel. Il affiche ce qui sera perdu, demande une seconde
  confirmation et une raison écrite, et tout est noté au journal. Il ne passe jamais outre un
  secours en échec, et le mode automatique ne s'en sert jamais.
- **Couverture minimale par défaut** (recommandé, réglable) : au moins une base fraîche reçue
  sans relais dans chaque zone où le principal en a une.

**Ordre d'une bascule prévue.** Chaque étape est notée au journal ; l'exploitant peut arrêter à
tout moment, et ce qui est déjà fait reste en place (les relais gardent tous les flux sur les
deux nœuds).

1. **Contrôles** : secours prêt, couverture suffisante (ou « forcer »).
2. **Le DNS est mis sur le secours.** Le hub attend ensuite que l'ancienne réponse ait expiré
   partout (la durée de cache, 30 s, plus une marge réglable) avant de toucher aux bases :
   une base coupée trop tôt reviendrait au principal.
3. **Bases B, une à une.** Pour chacune : (a) le secours coupe le relais qu'il tirait du
   principal pour ce point de montage ; (b) le principal fait `drop` de la base ; (c) la base se
   reconnecte au nom DNS, et le hub vérifie qu'elle arrive sur le secours **en direct**, avec
   une trame fraîche ; (d) alors seulement le principal relaie ce point de montage depuis le
   secours, pour les rovers qui sont encore chez lui. NEAR sert la base suivante pendant ces
   quelques secondes. Une base qui n'arrive pas à temps suit la règle du sens du relais
   ci-dessus (relais rétabli depuis là où elle est).
4. **Rovers restés sur le principal : drainés, mais en dernier.** Tant que les bases bougent,
   ils restent servis par le principal (en direct, puis par relais). Ensuite ils sont drainés
   peu à peu comme au § 4.7 (quelques pour cent par minute, tous coupés au moins une fois en 1 h par défaut) ;
   ils se reconnectent au nom DNS, donc au secours ; ceux qui ne relisent pas le nom reviennent
   au principal (§ 4.4). Le principal ne peut être arrêté pour
   maintenance qu'à la fin du drainage, après lecture du compte des rovers revenus (§ 4.4), ou plus tôt si l'exploitant choisit de couper le reste
   (confirmation, noté au journal). **C'est le hub qui donne l'ordre de drainer** : tant que le
   principal joint le hub, il ne se retire pas et ne draine pas de lui-même (§ 4.4). Le
   principal **ne refuse aucun rover du fait de ce drainage** (décision du propriétaire du
   05/12/2026 au soir, § 9.6) : un rover qui arrive encore chez lui est accepté, servi, puis
   drainé peu à peu comme les autres ; à la fin, il redevient
   un nœud non annoncé ordinaire, qui garde ses rovers et qui est sondé (§ 9.2, ligne 13).
   **L'ordre du hub ne dispense pas le principal de vérifier lui-même** : il ne draine
   que tant que le nom pointe vers une adresse préautorisée du secours **et**
   que sa propre sonde du secours réussit. Si le secours tombe pendant le drainage (1 h par
   défaut), le principal **arrête de drainer** et garde ses rovers, sans attendre
   le hub ; le hub alerte, et la suite est une bascule vers le principal (§ 4.7, dernier
   point).

### 4.3 Détecter la panne : qui décide

**Proposé : le hub décide, sur un vote à deux sur trois.**

- **Trois observateurs** : le hub, le caster de secours (qui surveille le principal), et un
  **témoin** sur un troisième lieu (petit programme, peut tourner sur n'importe quelle petite
  machine ; il ne sert aucun rover).
- **Ce que chacun vérifie toutes les 2 s** (une « sonde ») : deux choses, en parallèle, pour que
  le tour tienne en 2 s même avec trois bases ou plus.
  - *Le port répond* : une **nouvelle** connexion au port NTRIP, avec une demande de rover, doit
    recevoir une réponse NTRIP en moins de 2 s. **Un port muet compte comme une sonde ratée**
    (connexion refusée, pas de réponse, réponse incomplète), sans regarder les flux.
  - *Les flux sont frais* : l'observateur garde ouverte une session de rover d'essai sur
    **chaque** point de montage d'une liste fixe, et regarde l'âge de la dernière **trame RTCM
    valide (CRC juste)** : un flux est frais s'il en a reçu une depuis moins de 2 s (réglable).
    Les bases de la liste doivent donc émettre au moins une trame par seconde ; l'assistant le
    vérifie. Une session d'essai coupée est rouverte au tour suivant.

  « La machine répond au ping » ne suffit pas : un caster figé (processus bloqué, disque plein)
  accepte encore des connexions sans rien servir.
- **Panne déclarée** quand au moins **deux** observateurs voient **3 sondes ratées de suite**
  (environ 6 s). Un seul observateur qui ne voit plus le principal, c'est d'abord son propre
  réseau qui est suspect : pas de bascule.
- **Ce qui n'est pas une panne du caster** : une base qui manque (c'est NEAR qui s'en occupe),
  tous les flux muets alors que le secours ne les reçoit pas non plus (c'est le problème des
  bases, basculer n'y changerait rien). La sonde suit donc une **liste fixe** de points de
  montage (compte en lecture seule) : au moins trois bases de zones différentes, dont **au
  moins une en double envoi**. Sonde ratée : le port est muet, **ou** aucun flux de la liste
  n'est frais sur le principal alors que le secours en reçoit au moins un **sans relais**.
  Une base que le secours ne reçoit que par relais ne prouve rien : elle s'éteint sur le
  secours en même temps que le principal. **L'assistant refuse donc le mode automatique si la
  liste sondée ne contient aucune base en double envoi** (il reste le bouton).
- **Si le hub est lui-même en panne** : **pas de bascule automatique** (§ 9.2, ligne 2), une
  alerte par le témoin ; l'exploitant bascule par la **procédure manuelle** du § 9.4.
- **Anti-yoyo** : après une bascule, pas d'autre bascule automatique pendant 10 min ; au-delà de
  2 bascules en une heure, le mode automatique se suspend et attend l'exploitant.
- **Mode maintenance** : un bouton du back-office suspend la bascule automatique (mise à jour
  prévue du principal), avec une durée maximale, après quoi il se rallume seul.

### 4.4 Le « cerveau coupé en deux » (split-brain)

Cas : le principal marche, mais le réseau entre lui et les deux autres observateurs est coupé.
Le vote le croit en panne, le hub annonce le secours. Les deux nœuds servent en même temps.

Ce qui se passe avec la conception proposée :

- les rovers déjà connectés au principal continuent d'être servis (il marche) ;
- les rovers qui relisent le nom vont au secours, qui a les mêmes comptes et les mêmes flux ;
  les autres restent au principal, ou y reviennent ;
- **rien ne se corrompt** : aucun caster n'écrit chez l'autre, il n'y a pas de base de données
  partagée à protéger ;
- **mais ce n'est pas sans gravité** :
  - le principal, coupé du hub, ne reçoit plus les nouvelles révisions : un compte **retiré**
    (abonnement résilié, mot de passe volé) y entre encore, un ajout à la `blocklist` et une
    quarantaine ou un arrêt d'urgence décidés pendant la coupure ne s'y appliquent pas ;
  - avec l'option B du § 4.2, les bases relayées depuis le principal **manquent au secours**
    tant qu'elles restent branchées au principal (elles ne voient aucune coupure, donc ne se
    reconnectent pas) : les rovers du secours ont moins de bases, NEAR les sert plus loin ;
  - le plafond de sessions par compte (§ 3.2) et les bannissements ne sont pas vus de l'autre
    côté.

**Parades retenues** (§ 9.2, ligne 13 ; § 9.4) :

- **alerte dès la perte de contact avec le hub**, sur chaque caster ;
- **durée de validité des réglages** : 24 h. Passé ce délai le caster **continue de servir**
  (sinon une simple panne du hub éteindrait les deux casters) et alerte encore. Cette échéance
  ne protège donc **pas** contre un compte retiré, un blocage ou une quarantaine décidés pendant
  la coupure : risque accepté par le propriétaire (§ 9.4) ;
- **le principal se retire, mais pas parce qu'il est isolé.** Ne plus joindre le hub ni le
  témoin ne suffit pas : une double panne du hub et du témoin couperait le service pour rien.
  **Se retirer, c'est drainer, pas refuser** (décision du propriétaire du 05/12/2026 au soir,
  § 9.6) : un principal retiré accepte toujours les nouveaux rovers, les sert, puis les draine
  peu à peu vers le secours, comme les siens ; les bases et le compte de la sonde restent
  acceptés. *(Lecture.)* « Ne refuse pas » veut dire : pas de refus **du fait du retrait** ; un mot de passe
  faux, un blocage ou un plafond refusent comme d'habitude. Un rover qui ne relit pas le nom
  (adresse en dur, cache DNS long) est donc servi tant que le principal marche : il est drainé,
  revient, et est servi de nouveau. Précisions *(par défaut, réglables)* :
  - **rover arrivé pendant le retrait** : son heure de fin est tirée au hasard dans la durée du
    drainage, comptée depuis son arrivée (1 h par défaut : coupé au bout de 30 min en moyenne,
    1 h au plus). Un rover qui ne relit jamais le nom est donc coupé à peu près **deux fois par
    heure**, le temps de se reconnecter, tant que le retrait dure ;
  - **quand le retrait finit** : après une bascule prévue, à la fin de la durée du drainage (le
    hub le lève ; les rovers revenus restent alors sur le principal, sans être redrainés) ;
    dans un split-brain, quand le nom repointe vers le principal, quand la garde échoue, ou
    quand le hub le lève ;
  - **le caster compte les rovers « revenus après drainage »** et donne ce nombre au hub
    (lot 11.5 bis) ; le back-office l'affiche (lot 11.5), et montre ce
    nombre avant tout arrêt du principal pour maintenance : ces rovers-là n'auront plus de
    caster quand le principal s'arrêtera.

  **Le prix de cette décision** : le retrait ne vide plus le principal. Voir la fin de ce § 4.4.
  Le principal ne se retire que si **les deux** conditions sont vraies, et il les vérifie lui-même :
  1. le nom du caster, lu auprès des serveurs qui font autorité, pointe vers une adresse
     **préautorisée du secours** (§ 9.4) ;
  2. **sa propre sonde du secours réussit** à cette adresse (port qui répond, flux frais,
     § 4.3) : il ne renvoie pas ses rovers vers un secours qu'il n'a pas vu marcher.

  Si l'une manque (adresse inconnue, DNS illisible, secours muet), il continue de servir, ne
  draine rien et alerte. Dès que les deux sont vraies, il draine ses rovers peu à peu
  (§ 4.7) ; le retrait et le drainage s'arrêtent dès que l'une cesse de l'être.

  **Ce retrait décidé seul ne vaut que pour un principal coupé du hub.** Tant qu'il joint le
  hub, c'est le hub qui commande : quand commencer à drainer (bascule prévue, § 4.2, après les
  bases) et quand le retrait finit. **Les deux conditions ci-dessus restent exigées dans tous
  les cas**, ordre du hub ou non : un nœud ne draine que tant qu'il
  voit lui-même le nom pointer vers l'autre nœud et l'autre nœud marcher ; sinon il arrête de
  drainer et garde ses rovers. **Lever le retrait arrête aussi le drainage en cours** : les
  rovers encore sur le principal y restent servis. **Le hub lève le retrait** dès qu'il rejoint le principal
  après une coupure (une fois la dernière révision appliquée), et au plus tard **à l'ouverture
  d'un retour, avant le lot de rovers d'essai** : un principal encore retiré renverrait peu à peu
  vers le secours les rovers que le retour lui ramène. Un principal dont le retrait
  est levé redevient un nœud non annoncé ordinaire : il garde ses rovers et il est sondé ;
- **les bases B restent branchées au principal** : couper le relais que le secours en tire ne
  les fait pas se reconnecter. Tant que la liaison entre les sites est coupée, elles manquent
  au secours (couverture, § 4.2). Le principal retiré les garde ; c'est le hub, quand il le
  joint de nouveau, qui les déplace une à une (ordre du § 4.2) ou qui rétablit le relais depuis
  le principal ;
- quand le réseau revient, le hub renvoie la dernière révision au principal **avant** tout
  retour. **Cette révision coupe aussi les sessions déjà ouvertes** : celles d'un compte retiré
  ou d'une adresse bloquée sont fermées, un flux mis en quarantaine est arrêté, sans attendre
  que le rover se reconnecte (à écrire au lot 9.3, avec son essai).

En résumé : garder les casters sans état partagé rend le split-brain **réparable sans perte de
données**, mais pas inoffensif. **Le retrait n'en borne plus la durée** (conséquence de la décision du § 9.6) : il fait partir
en 1 h (par défaut) les rovers qui relisent le nom ; les autres reviennent, et les bases B
restent. **Les deux nœuds servent donc jusqu'au retour de la liaison.** Pendant toute la coupure,
les révocations restent ouvertes sur le principal, sans limite de durée : un compte retiré ou
bloqué entre-temps peut encore s'y connecter. Les parades sont l'alerte « split-brain probable »
du hub, et la révision renvoyée au retour de la liaison, qui ferme les sessions concernées. Si le
principal ne peut ni lire le nom ni sonder le secours (coupé de tout sauf de ses rovers), il ne
draine même pas.

### 4.5 Faire arriver les rovers sur le secours

| Moyen | Marche quand le principal est mort ? | Rapidité | Verdict |
|---|---|---|---|
| **DNS à durée courte** (le hub change l'adresse derrière le nom ; TTL 30 s) | oui | 0 à 30 s de cache, plus le cache des serveurs DNS intermédiaires et du récepteur (**à vérifier** : certains intermédiaires imposent une durée minimale) | **proposé** |
| **Redirection NTRIP / HTTP (`307` ou `302`, jamais `301`)** | **non** : le principal ne répond plus | — | inutile pour une panne ; NTRIP 1 ne la suit pas, beaucoup de récepteurs NTRIP 2 non plus. Mesuré le 06/12/2026 : aucun des logiciels de rover essayés ne la suit (§ 9.7). **Elle n'est plus employée nulle part** : le lot d'essai du retour se fait avec des rovers d'essai (§ 4.7, § 9.8) |
| **Adresse IP flottante (keepalived)** | oui, sur un même site seulement | < 3 s (**à vérifier**, non mesuré) | hors sujet ici (outils-retenus) ; utile en plus si le propriétaire met deux machines sur le site principal |
| **Même adresse annoncée de deux endroits (anycast, BGP)** | oui | quelques secondes (**à vérifier**) | demande un numéro de système autonome et un fournisseur qui l'accepte : hors de portée d'un petit réseau ; écarté |
| **Le rover connaît deux casters** (réglage « caster de secours » du récepteur ou de l'application) | oui | dès que le rover essaie le second | **en complément** : publier un second nom (`secours.…`) pour ceux dont le récepteur le permet |

**Le rover lui-même.** Quand le principal **plante** (processus arrêté), le système de la machine
ferme les connexions : le rover le voit tout de suite et se reconnecte. Quand la **machine ou
le site** tombe, rien ne prévient le rover : il ne le voit qu'au bout de son propre délai sans
données (souvent 10 à 60 s selon le récepteur : ordre de grandeur **à vérifier**, non mesuré). Puis il relit le DNS (s'il le fait : certains
récepteurs gardent l'adresse trouvée au démarrage). Ces délais ne dépendent pas du caster : la
note propose de les **mesurer** sur des récepteurs réels, avec l'accord du propriétaire
(question 8).

**Mise à jour du DNS.** Le hub change l'enregistrement par la méthode standard de mise à jour
dynamique (RFC 2136, signée par une clé TSIG), que savent faire la plupart des serveurs DNS ; ou
par l'interface de l'hébergeur du nom de domaine. Aucun serveur DNS n'est dans
`outils-retenus.md` : c'est une **question au propriétaire** (question 3), à comparer le moment
venu (serveur à soi, Knot DNS ou PowerDNS, contre l'hébergeur actuel du domaine). Point
d'attention : si le DNS du domaine est chez un hébergeur en ligne, la bascule dépend de lui
(règle « aucun service en ligne obligatoire » de `outils-retenus.md`).

### 4.6 Temps visé

Découpage proposé de l'objectif 5 (« 10 s au plus »), chaque morceau mesuré à part :

| Morceau | Visé | Qui le maîtrise |
|---|---|---|
| Détection (3 tours de sonde ratés, un tour toutes les 2 s, vus par 2 observateurs ; les points de montage sont suivis en parallèle, § 4.3) | ≤ 6 s si la connexion est refusée tout de suite (processus arrêté) ; ≤ 8 s si le port ne répond pas (la sonde attend 2 s) ou si les flux sont figés (un flux n'est périmé qu'après 2 s) | nous |
| Décision et changement du DNS | ≤ 2 s | nous |
| Secours prêt : il sert déjà, rien à démarrer | 0 s | nous |
| **Total « secours annoncé »** | **≤ 8 s** (connexion refusée), **≤ 10 s** (port sans réponse, site coupé, flux figés) | **nous : c'est cette mesure que la CI rejoue** |
| Rover qui voit la coupure | 0 s (plantage) à 60 s (site coupé) | le récepteur |
| Cache DNS | 0 à 30 s (TTL), plus si un intermédiaire l'allonge | réseau et récepteur |
| Reconnexion et première trame RTCM sur le secours | < 1 s visé | nous (mesuré au banc) |

**Trois chronomètres, jamais mélangés** (§ 9.4), tous comptés depuis l'instant de la panne :

| Chronomètre | Ce qu'il mesure | Où il est mesuré |
|---|---|---|
| 1. Secours annoncé | le nom du caster, **lu de l'extérieur** auprès des serveurs qui font autorité, donne l'adresse du secours | banc et CI (≤ 8 s connexion refusée, ≤ 10 s sinon ; ≤ 10 s promis) |
| 2. Première correction fraîche | un rover reconnecté reçoit une trame RTCM valide du secours | banc et CI, avec des rovers simulés aux délais réglés (0 s, 10 s, 60 s) |
| 3. Retour du fix RTK | le récepteur retrouve sa position précise | ne se voit pas du caster : récepteur simulé, ou vrai récepteur avec l'accord du propriétaire (§ 9.2, ligne 8) |

Proposé : réécrire l'objectif 5 en « **secours annoncé en 10 s au plus ; un rover qui se
reconnecte est servi en moins d'1 s par le secours** », et publier à côté les temps mesurés sur
de vrais récepteurs, sans les cacher. Question 7.

### 4.7 Retour à la normale

- **Jamais automatique.** Le retour demande un clic de l'exploitant (§ 9.2, ligne 9). Le bouton
  reste grisé tant que le principal n'a pas 10 min de sondes réussies (réglable), la dernière
  révision du hub et des flux frais suffisants.
- **Ordre du retour** (§ 9.4). Chaque étape est notée au journal ; l'exploitant peut arrêter à
  tout moment.
  1. **Lot de rovers d'essai de l'exploitant, avant de toucher au DNS** (décision du
     propriétaire du 06/12/2026, § 9.8 : il remplace le petit lot de vrais rovers redirigés).
     Le hub fait lancer un lot de **rovers d'essai** : des sessions de la sonde (§ 4.3), avec
     les comptes d'essai de l'exploitant, qui se connectent **directement au nom propre du
     nœud principal** (par exemple `principal.exemple.fr`), sans passer par le nom du caster.
     Le DNS reste sur le secours. **Aucun vrai rover n'est coupé ni redirigé.** Un rover
     d'essai a réussi s'il est accepté par le principal **puis** y reçoit une trame RTCM
     fraîche : c'est ce que le caster mesure (le fix RTK ne se voit pas du caster). Le lot
     réussit si **tous** les rovers d'essai réussissent dans le délai du lot (2 min par
     défaut, réglable), **et** s'ils sont au moins 5 (réglable), partis d'au moins 2
     observateurs sur 3 (règles du lot, plus bas).
  2. **Si le lot échoue : rien à défaire.** Aucun vrai rover n'a bougé ; le DNS et les bases
     sont inchangés. Le retour s'arrête, avec l'alerte « lot en échec ». Le back-office dit
     quel rover d'essai a échoué, depuis quel observateur, sur quel point de montage, et
     pourquoi (connexion refusée, compte refusé, aucune trame, trame trop vieille).
     L'exploitant peut refaire un lot quand il veut. Il n'y a plus de lot « non concluant ».
  3. **Si le lot réussit** : le DNS est remis au principal. Le hub attend que l'ancienne
     réponse ait expiré (durée de cache plus une marge, comme au § 4.2) avant l'étape 4.
  4. **Bases B ramenées, une à une.** Pour chacune : (a) **le principal coupe d'abord le
     relais** qu'il tirait du secours pour ce point de montage ; (b) le secours fait `drop` de
     la base ; (c) elle se reconnecte au nom DNS et le hub vérifie qu'elle arrive sur le
     principal **en direct**, avec une trame fraîche ; (d) alors seulement le secours relaie ce
     point de montage depuis le principal. NEAR sert la base suivante entre-temps.
  5. **Contrôle** : même contrôle de couverture qu'à la bascule (§ 4.2), sur le principal, sans
     compter les relais venant du secours. Une base qui n'est pas arrivée à temps **garde ou
     retrouve son relais depuis le nœud où elle est vraiment** (règle du sens du relais,
     § 4.2) ; elle est listée, et le retour continue si la couverture minimale est tenue.
  6. **Seulement ensuite** : les rovers restés sur le secours (sauf ceux du nom `secours.…`,
     § 9.4) sont drainés **peu à peu** (quelques pour cent par minute, par l'appel `drop`),
     sans pic de charge et sans que tous les utilisateurs perdent leur fix RTK au même instant.
     Il n'y a pas de « relais retourné d'un coup » : chaque relais a déjà été posé à l'étape 4
     ou 5, point de montage par point de montage.
     **Mesure pendant le drainage** (décision du propriétaire du 06/12/2026) : le principal
     compte les **nouvelles sessions de vrais rovers** qui lui arrivent pendant le drainage, et
     combien reçoivent une trame RTCM fraîche dans les 10 s ; le back-office l'affiche à côté
     du nombre de rovers drainés.
     - **Ce qui compte comme une arrivée** : une session **acceptée** (mot de passe juste), sur
       un point de montage dont le flux est frais sur le principal. **Les sessions de la sonde
       et des comptes d'essai sont exclues** (décision du propriétaire). Un rover refusé pour
       son mot de passe, ou qui demande une base en panne ou pas encore ramenée (étape 5),
       n'y entre pas non plus *(par défaut)*.
     - **La règle** : si moins de 90 % des 20 dernières arrivées reçoivent une trame fraîche
       dans les 10 s, le secours **arrête de drainer** et l'alerte « retour en difficulté »
       est levée ; les rovers déjà arrivés restent sur le principal. L'exploitant décide de
       reprendre ou de basculer.
     - **Avant 20 arrivées** (décision du propriétaire) : la règle porte sur les arrivées
       déjà comptées, **dès 5 arrivées** (avec 5 à 9 arrivées, une seule sans trame fraîche
       suffit donc à arrêter). Jusqu'à la 20ᵉ arrivée, le secours ramène les rovers **un par
       un** : il ne coupe le rover suivant que quand l'arrivée du précédent a été comptée
       sur le principal (trame fraîche reçue, ou 10 s passées sans), ou au bout de 30 s
       *(par défaut)* si aucune arrivée n'est vue (rover qui ne revient pas, ou qui garde
       l'adresse du secours). Ensuite seulement, le drainage passe au rythme normal
       (quelques pour cent par minute).
     - **Comment l'information passe du principal au secours** : 1) le principal tient les
       compteurs (arrivées comptées, celles qui ont reçu une trame fraîche dans les 10 s) ;
       2) le hub les lit par l'API Protobuf du principal (port d'administration en TLS, jeton
       du nœud, § 3.2), à chaque tour de sonde (2 s) ; 3) le hub applique la règle, affiche
       les chiffres et, pendant les 20 premières arrivées, dit au secours quand couper le
       rover suivant ; 4) le hub donne au secours, par son API Protobuf, **l'accord de
       drainer**, renouvelé à chaque tour. **Le secours ne draine que tant que cet accord est
       récent** (moins de 10 s *(par défaut)*) : si la mesure est mauvaise, si le hub ne lit
       plus les chiffres du principal, ou si le secours ne joint plus le hub, l'accord n'est
       plus renouvelé et le secours arrête de drainer de lui-même. Le principal ne parle
       jamais directement au secours : tout passe par le hub, comme la révision (§ 9.4).
     - Les réglages (90 %, 20 arrivées, 5 au moins, 10 s, 30 s, accord de 10 s) sont des
       réglages du hub (§ 9.1). Ce n'est pas une preuve préalable : la mesure se fait sur les premiers vrais
     rovers ramenés, et un rover qui n'arrive pas du tout (récepteur qui garde l'adresse du
     secours) n'y entre pas.
- **Règles du lot de rovers d'essai.**
  - **D'où ils partent** : des observateurs (§ 4.3) qui joignent le principal, au moins un
    rover d'essai par observateur *(par défaut)*. Il faut au moins 2 observateurs sur 3, comme
    pour le vote *(par défaut)*. Un observateur qui ne joint pas le principal est affiché ; il
    ne fait pas échouer le lot à lui seul (§ 4.3 : c'est d'abord son propre réseau qui est
    suspect) : ses rovers d'essai sortent du « tous » et du minimum de 5. **« Ne joint pas »**
    veut dire : aucune réponse du principal (délai dépassé, réseau injoignable) alors que les
    autres observateurs le joignent. Toute **réponse** du principal, refus de connexion TCP ou
    code d'erreur compris, compte comme un rover d'essai **en échec**.
  - **Ce qu'ils demandent** : les points de montage de la liste sondée (§ 4.3) dont le flux
    est frais sur le principal d'après la sonde (ceux que le bouton a comptés dans les « flux
    frais suffisants »), répartis entre les rovers d'essai ; en NTRIP 1 et en Ntrip/2.0, avec
    et sans TLS quand le caster sert les deux *(par défaut)*. Une base de la liste sans flux
    frais sur le principal (en panne des deux côtés, ou encore seulement sur le secours) n'est
    donc pas demandée : c'est le bouton (« flux frais suffisants ») et le contrôle de
    couverture de l'étape 5 qui en tiennent compte.
  - **Qui les lance, et la fin du lot.** Le hub demande le lot ; chaque observateur le joue
    avec sa sonde et rend son résultat au hub. **Le canal n'est pas encore décrit** : le
    témoin ne fait aujourd'hui que voter (§ 4.3) ; à écrire avec le lot 11.6. À la fin du
    lot, réussi ou non, les sessions d'essai du lot sont fermées. Un lot peut être refait
    tout de suite.
  - **Plafond de sessions** : la sonde tient déjà une session par point de montage sur ses
    comptes ; le lot en ajoute. Les comptes d'essai doivent permettre les deux à la fois ;
    l'assistant le vérifie *(par défaut)*, pour qu'un « compte refusé » ne fasse pas échouer le lot à tort.
  - **Pas de dérogation** *(par défaut)* : il n'y a pas de bouton pour continuer malgré un
    lot en échec (l'ancien « continuer avec seconde confirmation » disparaît avec le lot
    « non concluant »). On corrige, puis on refait un lot.
  - **Cible** : le **nom propre du nœud** principal (par exemple `principal.exemple.fr`),
    jamais le nom du caster (il pointe encore vers le secours) ni une adresse IP (le
    certificat ne correspondrait pas). Le certificat de chaque nœud couvre donc deux noms :
    celui du caster et le sien. Ce nom doit pointer vers une adresse connue du principal (§ 9.4).
  - **Comptes** : les comptes d'essai de l'exploitant ; par défaut ceux de la sonde *(lecture
    de la décision, par défaut)*. Leurs sessions n'entrent pas dans « revenus après drainage »
    (comme au lot 11.5 bis), ni dans les chiffres d'usage *(par défaut)*.
  - **Aucune redirection** : pendant un retour, aucun nœud ne répond `301`, `302`, `307` ni
    `308` à un rover. Il n'y a donc plus de jeton dans l'adresse, plus de règle pour
    reconnaître un rover à sa reconnexion, plus de rover « non reconnu », « arrivée probable »
    ou « redirection non suivie ».
- **Ce que le lot prouve, et ce qu'il ne prouve pas.** Le bouton exige déjà 10 min de sondes
  réussies du principal : le lot refait donc en partie ce que la sonde a prouvé. Ce qu'il
  ajoute : le **nom propre** du principal et son certificat, NTRIP 1 et Ntrip/2.0, avec et
  sans TLS, le tout au moment même du retour. Il ne prouve rien sur les vrais récepteurs, ni sur la charge. Ce risque est
  seulement **limité** par l'étape 6 : les vrais rovers reviennent **peu à peu**, le drainage
  s'arrête de lui-même si les arrivées sur le principal ne reçoivent plus de trames fraîches
  (mesure de l'étape 6), et l'exploitant peut l'arrêter à tout moment. Une panne qui ne touche
  que de vrais récepteurs n'est vue qu'après que les premiers ont été ramenés.
- **Le secours ne draine que s'il voit le principal marcher** (même règle que pour le retrait
  du principal, § 4.4) : il ne draine que tant que le nom du caster pointe vers une **adresse
  connue du principal** et que **sa propre sonde du principal réussit**. Dans tout autre cas
  (adresse inconnue, § 9.2 ligne 13 ; nom revenu sur le secours ; DNS illisible ; principal
  muet), il arrête : il ne renvoie pas ses rovers vers un caster en panne, ni loin de lui-même
  quand c'est lui qui est annoncé. Il arrête aussi quand l'accord de drainer du hub n'est
  plus récent (mesure de l'étape 6 mauvaise, ou hub injoignable). Le secours a donc besoin des **adresses
  connues du principal** (§ 9.4). **Même règle que pour le principal retiré** (§ 4.4, § 9.6,
  *par défaut*) : pendant ce drainage, le secours ne refuse pas les rovers qui lui reviennent ;
  il les sert et les draine de même (heure de fin tirée dans la durée du drainage depuis leur
  arrivée). Ce drainage finit à la fin de sa durée (1 h par défaut) : le secours redevient alors
  un nœud non annoncé ordinaire, qui garde les rovers revenus, comptés « revenus après
  drainage ».
- **Si le principal tombe pendant le retour**, le retour s'arrête là. Avant l'étape 3 (le DNS
  est encore sur le secours) : rien à défaire, aucun vrai rover n'a bougé. Après l'étape 3
  (le DNS est revenu au principal) : c'est une **panne vraie du nœud annoncé**, donc une
  bascule, par le vote ; le mode automatique la fait s'il est allumé. Le retour n'ouvre pas les
  10 min de calme de l'anti-yoyo, mais cette bascule compte dans la limite de 2 par heure. Les
  bases déjà ramenées suivent la règle du sens du relais (§ 4.2).
- **Si le secours annoncé tombe à son tour**, ramener les rovers au principal est une
  **bascule** (bouton « basculer maintenant » ou procédure manuelle du § 9.4), jamais ce retour.

### 4.8 Ce que voit l'exploitant dans le back-office

Une page « Secours » :

- l'état de chaque nœud : **annoncé**, **prêt**, **pas prêt** (avec la raison), **en panne**,
  **injoignable par le hub** ; la révision appliquée par chacun et celle du hub ;
- le vote en direct : ce que voient le hub, le secours et le témoin ;
- pour chaque nœud : rovers et bases connectés, flux reçus en double ou par relais ;
- l'historique des bascules : heure, cause (quelles sondes ont échoué, chez qui), durée de la
  panne, temps jusqu'à « secours annoncé », nombre de rovers revenus et en combien de temps ;
- les boutons : **basculer maintenant**, **revenir au principal**, **suspendre le mode
  automatique** (maintenance, avec une durée), chacun avec une confirmation, et noté dans le
  journal des révisions. « Basculer maintenant » dit si la bascule est **prévue** ou **vraie**
  (c'est le vote qui le dit, § 4.2) ; quand une bascule prévue est refusée, il propose
  **forcer** (seconde confirmation et raison écrite) ;
- les alertes : secours pas prêt, bascule faite, yoyo détecté (mode automatique suspendu),
  split-brain probable (le hub ne joint plus le nœud non annoncé, sans preuve qu'il soit arrêté :
  il peut encore servir des rovers ; un secours simplement tombé la lève donc aussi, avec
  « secours pas prêt » : c'est « probable ». Ou bien un nœud non annoncé, joint par le hub, se
  dit retiré ou draine alors qu'aucune bascule prévue ni aucun retour n'est en cours. Qu'un nœud
  non annoncé serve des rovers n'est **pas** une alerte : c'est l'état normal du secours sous le
  nom `secours.…` (ligne 5) et des rovers « revenus après drainage », que la page montre),
  **adresse changée sans bascule** (le nom pointe vers une adresse qui n'est connue d'aucun
  nœud, ou a changé sans bascule notée : clé DNS volée possible, § 9.4), **couverture
  insuffisante** (avec les points de montage perdus ou restés sur l'autre nœud), **lot en
  échec** (avec le rover d'essai qui a échoué, son observateur, son point de montage et la
  raison ; § 4.7, étape 2), **retour en difficulté** (drainage du secours arrêté par la mesure
  de l'étape 6 du § 4.7 : nombre d'arrivées sur le principal, part qui reçoit une trame
  fraîche dans les 10 s, nombre de rovers déjà drainés).

## 5. Options comparées et recommandation

| | **1. Actif-passif chaud, piloté par le hub, DNS court** | **2. Actif-actif : les deux nœuds annoncés en même temps** | **3. Adresse partagée (IP flottante, anycast) ou répartiteur devant** |
|---|---|---|---|
| Principe | un nœud annoncé, l'autre prêt et vérifié ; le hub change le DNS | le nom DNS donne les deux adresses ; le hub retire celle qui tombe | une seule adresse qui passe d'une machine à l'autre, ou un HAProxy devant les deux |
| Sites différents | oui | oui | IP flottante : **non** (même site) ; anycast : hors de portée ; HAProxy : il devient lui-même la machine qui peut tomber |
| Rapidité pour le rover | DNS + délai du rover | un rover qui essaie l'autre adresse repart tout de suite ; les autres, comme 1 | la meilleure (secondes) |
| Partage nécessaire | réglages seulement | réglages, **et** plafonds de sessions et bannissements à partager vraiment (les rovers sont répartis sur les deux en temps normal) | réglages seulement |
| Split-brain | sans perte de données, mais réglages en retard et bases relayées manquantes : dure jusqu'au retour de la liaison ; le drainage du principal fait partir les rovers qui relisent le nom, quand il voit le secours (§ 4.4) | c'est l'état normal : il faut tout partager | dépend de l'outil |
| Secours vérifié en continu | oui, par les sondes | oui, il sert des rovers | partiellement |
| Complexité | moyenne, surtout dans le hub | forte (partage de compteurs entre casters à chaque connexion) | faible sur un site, irréaliste entre sites |
| Outils nouveaux | un moyen de mettre à jour le DNS (question 3) | idem | keepalived (déjà retenu, même site) ou HAProxy (à comparer à nginx, étape 9) |

**Recommandation : option 1**, avec deux compléments : le second nom `secours.…` publié pour les
récepteurs qui savent se replier seuls, et keepalived **en plus** si le propriétaire met un jour
deux machines sur le site principal (panne d'une machine, pas du site). L'option 2 pourra être
revue plus tard si la charge demande deux nœuds actifs ; la conception proposée ne la ferme pas.

## 6. Risques

| Risque | Effet | Parade proposée |
|---|---|---|
| **Le hub est sur le même site que le principal** | une panne du site emporte le décideur : pas de bascule automatique | hub sur un autre site ; procédure manuelle de bascule sans le hub (§ 9.4) |
| Récepteurs qui gardent l'adresse DNS en mémoire, ou qui mettent longtemps à voir la coupure | rovers non servis bien au-delà de 10 s | mesurer sur de vrais récepteurs ; second nom `secours.…` ; consigne aux utilisateurs |
| Serveurs DNS intermédiaires qui allongent la durée de cache | bascule plus lente | TTL court dès maintenant ; mesurer ; ne rien promettre au-delà |
| Le retour ramène les vrais rovers **sans preuve préalable sur de vrais récepteurs** (le lot du retour se fait avec des rovers d'essai, § 9.8) | une panne qui ne touche que de vrais récepteurs (forme de requête, TLS, compte) n'est vue qu'après que les premiers ont été ramenés | drainage peu à peu ; mesure pendant le drainage qui l'arrête sous 90 % de trames fraîches, 20 premiers rovers ramenés un par un (§ 4.7, étape 6, accord du propriétaire) ; bouton d'arrêt ; mesure sur de vrais récepteurs (§ 8, question 8) |
| Bases tierces avec une adresse IP écrite en dur, ou qui ne se reconnectent pas seules | flux perdus après la bascule | inventaire des bases, double envoi quand c'est possible, consigne aux propriétaires de bases |
| Secours « pas prêt » sans qu'on le sache (révision en retard, certificat expiré, disque plein) | la bascule tombe dans le vide | sondes permanentes de bout en bout sur le secours, alerte « secours pas prêt » |
| Certificat TLS du nom sur le secours, alors qu'il n'est pas annoncé | TLS refusé après la bascule | certificat obtenu par chaque nœud, par une méthode qui ne demande pas d'être annoncé (défi DNS de l'ACME, § 9.2 ligne 10). La copie depuis le hub est **écartée par défaut** : elle ferait voyager une clé privée (§ 3.2) ; elle ne reviendrait que par une décision du propriétaire |
| Yoyo (bascules en boucle sur un réseau instable) | coupures répétées pour les rovers | vote à 2 sur 3, 3 sondes de suite, 10 min de calme, suspension après 2 bascules par heure |
| Relais des bases dans les deux sens | flux qui tourne en rond | relais posé par le hub, un seul sens **par point de montage**, depuis le nœud où la base est branchée (§ 4.2) ; un nœud refuse de relayer un flux qu'il reçoit par relais ; vérifié par un essai |
| **Secours dans un autre pays** (« n'importe où dans le monde ») | adresses IP et noms de compte (données personnelles) traités hors de l'Union européenne | choisir un site dans l'UE, ou examiner le cadre RGPD du pays (question 11) |
| Heure différente entre les deux nœuds | événements et historique mal classés | NTP sur les deux machines (vérifié par la sonde) |
| **Vol de la clé TSIG** (ou du jeton de l'hébergeur DNS) qui permet au hub de changer le nom | qui la vole peut **détourner le nom du caster** vers sa machine : rovers et bases lui envoient comptes, mots de passe (NTRIP 1 sans TLS) et positions | clé du hub limitée à ce seul enregistrement, changée régulièrement. Pour la procédure manuelle (§ 9.4) : une **seconde clé TSIG, distincte**, aux mêmes droits, révocable seule, **gardée hors ligne** (support débranché, en lieu sûr). La procédure dit seulement où la prendre. **Aucun automate ne la détient** : ni le hub, ni le témoin, ni le secours, ni aucun script. Risque accepté et écrit : une clé de plus à voler. Son usage est tracé par le journal du serveur DNS. Attention : chez un hébergeur, l'« accès d'urgence » est souvent le compte entier du domaine, bien plus large qu'un enregistrement. TLS conseillé aux utilisateurs ; alerte si l'adresse publiée change sans bascule notée |
| Secrets à déposer sur une seconde machine | une fuite de plus possible | un secret par usage et par site (§ 3.2) : une fuite sur un site n'ouvre rien sur l'autre ; dépôt par l'installation, jamais dans Git ni dans les révisions |

## 7. Plan en PRs prouvables

Chaque PR suit `AGENTS.md` § 3 et reste **éteinte par défaut** (sans ses clés, le caster se
comporte comme l'ancien caster). Tous les essais se font sur 127.0.0.1 ou dans des conteneurs ;
jamais sur les machines le serveur d'essai ou la station d'essai sans accord.

### Étape 9 (caster)

| PR | Contenu | Preuve |
|---|---|---|
| 9.1 | **Observer** la synchronisation de l'ancien caster : deux instances sur 127.0.0.1 avec `node` et `syncer_auth`, en boîte noire ; écrire `docs/contrats/noeuds.md` (ce que montrent `nodes`, `livesources`, `/sync`) | transcriptions du banc, nouveau scénario au banc |
| 9.2 | Reprendre `node` et `syncer_auth` à l'identique (si 9.1 montre que c'est utile) | banc identique à l'ancien caster sur le nouveau scénario |
| 9.3 | **Révision donnée par le hub** : le caster accepte un numéro de révision avec une révision complète (API Protobuf), l'applique d'un coup ou la refuse entière, le publie (`config.revision`) et le montre dans l'API ; métrique `caster_config_revision`. **Fait (05/12/2026)** : champ `revision_hub` de `appliquer_revision`, contrat `contrats/admin-protobuf.md` § 6.1 ; éteint tant que la requête ne porte pas ce champ. Fermer, à l'application d'une révision, les sessions ouvertes d'une adresse nouvellement bloquée (§ 4.4 ; celles d'un compte retiré l'étaient déjà) : **fait (06/12/2026)**, clé `blocklist_drop_on_reload`, éteinte par défaut (`contrats/auth.md` § 4.2) ; la liste de blocage ne s'applique pas à l'adresse du hub : liste `hub_addresses` (`contrats/auth.md` § 4.3, 06/12/2026) | essais unitaires ; `tests/admin_pb.py` (instance « révision-hub ») : deux casters sur 127.0.0.1 reçoivent la même révision ; une révision incohérente est refusée en bloc |
| 9.4 | Quarantaine et arrêt d'urgence reçus du hub, gardés dans le fichier d'état | essai : arrêt posé, caster redémarré, toujours arrêté ; même état sur les deux instances |
| 9.5 | Relais d'un caster vers l'autre (option B du § 4.2) : vérifier que le relais amont existant suffit ; refus d'un relais en boucle | essai : base sur A, rover sur B reçoit le flux ; boucle A↔B refusée et signalée |

### Étape 11 (caster et hub)

| PR | Dépôt | Contenu | Preuve |
|---|---|---|---|
| 11.1 | caster | **Santé** : route d'administration « prêt / pas prêt » (révision, bases vivantes, place disque, heure) | essais de chaque cas « pas prêt » |
| 11.2 | caster | **Sonde** écrite en C (dans `outils/`) : sourcetable, rover d'essai, première trame RTCM valide, temps mesuré | essais contre un caster sur 127.0.0.1, figé ou arrêté |
| 11.3 | caster | **Banc de pannes** sur 127.0.0.1 (liste ci-dessous) avec un « DNS d'essai » (fichier relu à chaque reconnexion par les rovers simulés) | les essais ci-dessous, rejoués par la CI |
| 11.4 | hub | **Décideur** : vote à 2 sur 3, anti-yoyo, mode maintenance, mise à jour du DNS, relais posés point de montage par point de montage (§ 4.2), bascule prévue (le hub ordonne le drainage et lève le retrait, § 4.4 : **demande 11.5 bis**, à faire avant cette partie), bouton « forcer » | essais du hub ; puis banc en conteneurs avec un vrai serveur DNS |
| 11.5 | hub | **Page « Secours »** du back-office (§ 4.8), avec le compte des rovers « revenus après drainage » (§ 4.4) | essais du hub |
| 11.5 bis | caster | **Retrait et garde du drainage**, avant le retour qui en dépend : adresses connues des deux nœuds, lecture du nom auprès des serveurs qui font autorité, sonde de l'autre nœud (le principal sonde le secours, le secours sonde le principal), drainage (sans jamais refuser un rover du fait du retrait, § 9.6) seulement tant que les deux contrôles passent ; compte des rovers « revenus après drainage », donné au hub (les sessions du compte de la sonde n'y entrent pas) | essais du tableau ci-dessous, avec un serveur DNS d'essai sur 127.0.0.1 |
| 11.6 | caster + hub | **Retour progressif** (demande 11.5 bis) : lot de rovers d'essai vers le nom propre du principal (§ 4.7), puis drainage du secours par `drop`, quelques pour cent par minute, avec la mesure pendant le drainage (§ 4.7, étape 6 : le principal compte les arrivées, le hub les lit par l'API Protobuf et renouvelle ou non l'accord de drainer du secours ; 20 premiers rovers ramenés un par un) | essais du lot (tableau ci-dessous) ; 1 000 rovers simulés reviennent sans pic et sans perte au-delà du drainage |
| 11.7 | caster | **Mesure de l'objectif 5** rejouée à chaque version, publiée avec les autres chiffres | CI |

### Essais de pannes prévus

Sur 127.0.0.1 d'abord (deux casters, une base simulée, des rovers simulés, la sonde), puis en
conteneurs pour ce qui demande deux réseaux (coupures, split-brain, vrai DNS) :

| Panne simulée | Comment | Attendu |
|---|---|---|
| Caster principal tué | `kill -9` | bascule ; secours annoncé ≤ 8 s ; rovers simulés servis < 1 s après reconnexion |
| Caster figé | `kill -STOP` (il accepte les connexions sans rien servir) | détecté par la sonde de bout en bout, bascule ; secours annoncé ≤ 10 s ; puis `kill -CONT` : **aucun** retour automatique, jamais ; le bouton « revenir » reste grisé pendant 10 min de sondes réussies, puis attend un clic (§ 9.2, ligne 9) |
| Port NTRIP muet | le principal n'accepte plus de connexion, ou accepte sans répondre | sonde ratée sans regarder les flux ; bascule |
| Perte d'une seule base sondée | une base de la liste coupée | **pas** de bascule |
| Machine ou site coupé | conteneur coupé du réseau (rien ne ferme les connexions) | bascule ; secours annoncé ≤ 10 s ; rovers simulés réglés avec un délai sans données (10 s, 60 s) : temps mesurés et publiés |
| Réseau lent ou qui perd des paquets | toxiproxy, tc netem (retenus, étape 9) | pas de bascule tant que les corrections passent ; bascule au-delà |
| Un seul observateur coupé | coupure entre le témoin et le principal seulement | **pas** de bascule |
| Split-brain | principal coupé du hub et du témoin, mais joignable par des rovers | deux nœuds servent ; aucune erreur ; alerte « split-brain probable » ; au retour du réseau, révision renvoyée avant tout retour |
| Hub en panne | hub arrêté | les deux casters continuent ; pas de bascule automatique ; procédure manuelle essayée ; au redémarrage, le hub adopte le DNS **si l'adresse est connue**, sans rien réécrire, puis pose chaque relais depuis le nœud où la base est branchée (§ 9.4) |
| Yoyo | principal coupé et rétabli toutes les 30 s | au plus 2 bascules, puis mode automatique suspendu et alerte |
| Secours en échec | secours arrêté, figé, ou sans aucun flux frais | alerte « secours pas prêt » ; **aucune** bascule, ni automatique, ni au bouton, ni par « forcer » |
| Secours partiel | la sonde réussit, mais révision en retard, base absente ou disque presque plein | alerte « secours pas prêt » avec la raison ; panne vraie : bascule quand même, ce qui manque est listé ; bascule prévue : refusée, « forcer » proposé |
| Couverture | une zone où le secours ne reçoit une base que par relais du principal | cette base est comptée « attendue après bascule », pas dans la couverture ; bascule prévue refusée, points de montage listés |
| Panne vraie, couverture insuffisante | principal tué alors que le secours manque de bases dans une zone | bascule quand même ; alerte « couverture insuffisante » ; points de montage perdus affichés |
| Bascule prévue | principal vivant, clic « basculer maintenant » | ordre du § 4.2 : DNS, attente du cache, puis pour chaque base B : relais coupé, `drop`, arrivée en direct sur le secours vérifiée, relais posé dans l'autre sens ; rovers du principal servis pendant tout ce temps, puis drainés au rythme réglé |
| Bascule prévue, base qui ne suit pas | une base B simulée qui revient toujours au principal (adresse en dur), une autre qui ne revient nulle part | la première : relais rétabli depuis le principal, listée « restée sur l'autre nœud » ; la seconde : listée « perdue », alerte ; jamais de relais dans les deux sens |
| Secours tué pendant le drainage d'une bascule prévue | bascule prévue, drainage du principal en cours, `kill -9` du secours | le principal arrête de drainer dès que sa sonde du secours échoue, sans ordre du hub, et garde les rovers qu'il a encore ; alerte. Les rovers déjà partis : ceux qui ont gardé l'adresse du principal y sont acceptés (§ 9.6) ; **limite** : ceux qui relisent le nom, qui pointe encore vers le secours tombé, n'ont plus de caster jusqu'à la bascule vers le principal. Cette bascule se fait au bouton ; par le vote (hub, principal, témoin : deux sur trois) seulement si le mode automatique est allumé et hors des 10 min de calme de l'anti-yoyo (§ 4.3) |
| Bouton « forcer » | bascule prévue refusée, puis forcée | seconde confirmation et raison exigées, notées au journal ; refusé si le secours est en échec ; jamais utilisé par le mode automatique |
| Mode automatique sans double envoi | liste sondée faite seulement de bases relayées | l'assistant refuse le mode automatique |
| Liste préautorisée | le nom pointe vers : une adresse du secours listée ; une adresse inconnue ; une ancienne adresse retirée de la liste | retrait seulement dans le premier cas ; sinon le principal sert, ne draine rien, alerte « adresse changée sans bascule » |
| Lecture DNS auprès des serveurs qui font autorité | un cache local donne l'adresse du secours alors que les serveurs qui font autorité donnent celle du principal ; puis serveurs muets ou réponse en erreur | pas de retrait dans les deux cas : le cache n'est pas cru, un échec n'est jamais une preuve |
| Retrait et drainage | nom sur une adresse listée, secours qui sert ; puis secours rendu muet ; puis nom remis sur le principal | retrait et drainage au rythme réglé seulement tant que le principal sonde lui-même le secours avec succès ; arrêt immédiat dans les deux autres cas ; les bases toujours acceptées. **Pendant le retrait** : un rover qui arrive est accepté, reçoit une trame fraîche, puis est drainé (heure de fin tirée dans la durée du drainage depuis son arrivée) ; un rover à adresse en dur revient, est servi de nouveau, et est compté « revenu après drainage » ; un rover au mot de passe faux reste refusé ; les sessions du compte de la sonde sont drainées comme les autres (la sonde se reconnecte au tour suivant), ne comptent pas dans « revenus après drainage », et une session de sonde coupée par le drainage n'est pas une sonde ratée (elle ne remet pas à zéro les 10 min de la ligne 9) |
| Lot de rovers d'essai | principal qui sert ; principal qui refuse le compte d'essai ; principal dont un flux sondé se fige pendant le lot ; principal muet ; certificat qui ne couvre pas le nom propre du nœud ; un observateur sur trois qui ne joint pas le principal ; deux sur trois ; une base sondée en panne des deux côtés | lot réussi seulement si tous les rovers d'essai (au moins 5) reçoivent une trame fraîche dans le délai ; sinon « lot en échec » avec la cause ; un seul observateur coupé (aucune réponse) : affiché, ses rovers d'essai sortent du compte, le lot peut réussir ; un principal qui refuse la connexion TCP d'un observateur : lot en échec ; deux coupés : lot en échec ; la base en panne n'est pas demandée et ne fait pas échouer le lot ; un flux qui se fige pendant le lot : lot en échec ; sessions du lot fermées à la fin ; cible : le nom propre du nœud ; aucun vrai rover coupé ; aucune réponse `301`, `302`, `307` ni `308` envoyée à un rover ; sessions d'essai comptées à part |
| Procédure manuelle | hub arrêté ; l'exploitant suit la procédure écrite, pas à pas, avec une clé d'essai | le nom pointe vers le secours, les contrôles à la main passent ; aucun automate ne détient la clé d'urgence (vérifié sur les fichiers déposés du hub, du témoin et des nœuds) |
| Hub redémarré, adresse inconnue | hub arrêté, nom changé vers une adresse qui n'est dans aucune liste, hub relancé | le hub n'adopte rien, ne pose aucun relais, ne draine rien ; alerte « adresse changée sans bascule » |
| Révocation au retour de la liaison | split-brain, compte retiré pendant la coupure, rover de ce compte connecté au principal | au retour, la révision renvoyée ferme sa session |
| Base qui se reconnecte | base simulée qui suit le DNS d'essai | flux de nouveau sur le secours ; NEAR sert la base suivante entre-temps |
| Retour | principal revenu, clic « revenir » | lot de rovers d'essai avant le DNS, puis bases B (le principal coupe d'abord son relais), puis rovers ramenés peu à peu (§ 4.7) ; aucun pic de connexions au-delà du rythme réglé |
| Retour, vrais rovers mal servis | lot de rovers d'essai réussi, puis, pendant le drainage, les vrais rovers ramenés ne reçoivent pas de trame fraîche (point de montage figé seulement pour eux, forme de requête refusée) ; puis, dans un autre essai, hub coupé du secours pendant le drainage | le drainage s'arrête dès que moins de 90 % des 20 dernières arrivées reçoivent une trame fraîche dans les 10 s ; alerte « retour en difficulté » ; les rovers déjà arrivés restent sur le principal. Les sessions de la sonde et des comptes d'essai, les rovers au mot de passe faux et ceux d'une base sans flux frais sur le principal n'entrent pas dans la mesure. Les 20 premiers rovers sont ramenés un par un ; dès 5 arrivées, une seule arrivée sans trame fraîche sur les 5 à 9 premières arrête le drainage. Hub coupé du secours : l'accord de drainer n'est plus renouvelé, le secours arrête de drainer dans les 10 s |
| Retour, lot en échec | un rover d'essai sur cinq ne reçoit pas de trame fraîche du principal | le retour s'arrête ; rien à défaire : aucun vrai rover n'a bougé ; la cause est affichée ; alerte « lot en échec » ; DNS et bases inchangés ; l'exploitant peut refaire un lot |
| Retour après une bascule prévue, principal jamais redémarré | bascule prévue, drainage fini, puis clic « revenir » | le lot de rovers d'essai réussit, puis le principal garde les rovers ramenés au lieu de les drainer : son retrait a été levé par le hub |
| Retour après un split-brain | principal retiré de lui-même pendant la coupure, liaison rétablie, puis clic « revenir » | le hub renvoie la révision, lève le retrait ; le lot de rovers d'essai réussit, et les rovers ramenés restent sur le principal |
| Principal tué pendant le retour | `kill -9` du principal : pendant le lot ; puis, dans un autre essai, pendant le drainage du secours | pendant le lot : le lot échoue, retour abandonné, aucun vrai rover n'a bougé ; pendant le drainage : le secours **cesse de drainer** dès que sa sonde du principal échoue, et la panne est traitée comme une bascule |
| Retour, base qui ne suit pas | une base B qui revient toujours au secours, une autre qui ne revient nulle part | la première : relais rétabli depuis le secours dès qu'elle y est vue, listée « restée sur l'autre nœud » ; la seconde : « perdue » après le délai, alerte ; le retour continue si la couverture minimale est tenue |

## 8. Questions à trancher par le propriétaire

1. **Note du hub** : cette note n'a pas relu `deploy/failover/README.md` du hub (consigne de ce
   lot : ne lire que ce dépôt). Est-elle d'accord avec lui ? Sinon, laquelle fait foi ?
2. **Où tourne le hub**, et **qui décide quand le hub est en panne** : pas de bascule (prudent),
   ou bascule décidée à deux par le secours et le témoin ? Et **où mettre le témoin** (troisième
   lieu : petit serveur loué, autre local) ?
3. **DNS** : qui gère le nom du caster aujourd'hui (hébergeur du domaine, serveur à vous) ? Le
   hub peut-il le changer automatiquement (mise à jour RFC 2136 ou interface de l'hébergeur) ?
   Un serveur DNS à soi serait un outil nouveau, à ajouter à `outils-retenus.md`.
4. **Réglages changés à la main sur un caster** : seulement signalés (puis écrasés par le hub),
   ou refusés ?
5. **Bannissements et plafond de sessions** : bannissements longs partagés par le hub (canal à
   concevoir, § 3.2) ou chaque nœud pour lui ? Comme le secours accepte des rovers en
   permanence, un compte plafonné à N sessions peut en avoir jusqu'à 2N : l'accepter (compté et
   signalé), réserver le secours non annoncé à la sonde, partager le plafond entre nœuds, ou
   faire couper les sessions de trop par le hub (§ 3.2, parades a à d) ?
6. **Clé HMAC des empreintes** : la même sur les deux nœuds (historique continu après une
   bascule, mais une clé secrète à transporter), ou une par nœud (historique coupé en deux) ?
7. **Objectif 5** : le réécrire en « secours annoncé en 10 s au plus ; rover qui se reconnecte
   servi en moins d'1 s », avec les temps de vrais récepteurs publiés à côté ?
8. **Mesure sur de vrais récepteurs** (délai de détection, cache DNS ; la redirection n'est
   plus employée, § 9.8) : avec quels récepteurs, et avec votre accord pour les brancher sur un caster d'essai ?
9. **Retour au principal** : toujours par un clic de l'exploitant (proposé), ou automatique
   après une période de stabilité ? Et la durée de cette période (10 min proposées) ?
10. **Certificat TLS sur le secours** : obtenu par le secours lui-même (défi DNS), ou copié
    depuis le hub ?
11. **Pays du site de secours** : dans l'Union européenne (le plus simple pour le RGPD) ou
    ailleurs ?
12. **Bases tierces** : accepter qu'elles basculent seulement par leur reconnexion au nom DNS
    (option B), et demander le double envoi seulement à nos Stations ?
13. **Split-brain** : durée de validité des réglages (laquelle ?) et ce que fait un caster dont
    les réglages ont expiré (refuser les nouvelles sessions, ou seulement alerter) ; le principal
    isolé se retire-t-il de lui-même (§ 4.4) ? *(Par défaut : § 9.2 ligne 13 ; tranché par le propriétaire pour ce que fait un principal retiré : § 9.6.)*

## 9. Décisions du propriétaire (05/12/2026, et § 9.8 : 06/12/2026)

Le propriétaire a tranché les questions 2 (en partie), 3 (en partie) et 9, puis la révocation
pendant une coupure (§ 9.4), puis, le soir, ce que fait un principal retiré (§ 9.6). Pour les autres, il a
demandé « les réglages les plus prudents, listés ici, à corriger s'ils gênent ». Ces lignes sont
marquées *(par défaut)*. **Prudent veut dire ici : ne jamais laisser les rovers sans caster
qui marche, et ne faire voyager aucun secret qui permette de détourner le service.**

### 9.1 Tout est réglable, rangé et expliqué (consigne du propriétaire)

- **Les lignes du § 9.2 sont de trois sortes**, et le back-office le montre :
  - **réglages du caster** (dans `caster --schema`, comme les autres clés de `caster.yaml`) :
    lignes 5 (accueil des rovers par le secours), 6 (clé HMAC par nœud), 13 (échéance,
    retrait, rythme et durée du drainage) ;
  - **réglages du hub** (lot 11.4) : lignes 2 (vote), 3 (adaptateur DNS), 4 (réglage changé à
    la main : le caster détecte l'écart de révision, le hub décide de l'écraser), 9 (conditions du bouton de retour), 10 (méthode du certificat), 12 ;
  - **décisions écrites**, qui ne sont pas des réglages : lignes 1, 7, 8, 11.
- **Les réglages ajoutés par les § 9.4 et 9.8** se rangent de même :
  - caster : adresses connues de chaque nœud (celles du secours sont sa liste préautorisée,
    ligne 13) ; nom propre du nœud ; âge maximal d'un flux frais pour la sonde (2 s) ;
  - hub : couverture minimale, liste des points de montage sondés, nombre de rovers d'essai du lot de
    retour (5 au moins, § 9.8), observateurs exigés pour le lot (2 sur 3), protocoles du lot
    (NTRIP 1 et Ntrip/2.0, avec et sans TLS), délai du lot (2 min), mesure pendant le
    drainage du retour (90 % de trames fraîches, sur les 20 dernières arrivées, dès 5
    arrivées, dans les 10 s ; 20 premiers rovers ramenés un par un, 30 s d'attente au plus
    entre deux ; accord de drainer valable 10 s ; § 4.7, étape 6), délai avant de
    dire une base « perdue » (2 min), marge d'attente après un changement de DNS ;
  - décisions écrites : procédure manuelle et sa clé DNS d'urgence gardée hors ligne,
    révocation pendant une coupure, les trois chronomètres de l'objectif 5, un secret par
    usage et par site (§ 3.2), qui dit « prévue » ou « vraie » (le vote, § 4.2).
- Les réglages marqués *(par défaut)* se changent dans le back-office. **Les choix du
  propriétaire** (lignes 2 et 9 : témoin loué, retour jamais automatique ; et § 9.6 : un
  principal retiré ne refuse pas les rovers, ce n'est **pas** un réglage) **ne se changent
  qu'avec son accord** : le back-office le rappelle et note qui a changé quoi.
- **Rangement** : dans le back-office, les réglages sont classés par **onglets et
  sous-onglets** (par exemple *Secours* → *Témoin*, *Nom de domaine*, *Retour*, *Sessions*,
  *Certificats*), chacun avec un titre clair et une phrase qui dit à quoi il sert.
- **Choix recommandé visible** : pour chaque réglage, l'option que nous recommandons est
  marquée (« recommandé »), avec sa raison en une phrase. Un bouton « Prendre les choix
  recommandés » remplit tout un onglet d'un coup. Les choix recommandés sont ceux du § 9.2.
- **Assistant de mise en place du secours** : il pose les questions dans l'ordre, en français
  simple, propose le choix recommandé et explique ce que change chaque option (coupure
  possible, secret qui voyage, coût). Règles :
  - **Chemin d'écriture** : celui du § 3.1. L'assistant produit **une nouvelle révision du
    hub**, notée au journal des révisions et poussée aux deux nœuds ; `caster --check` y sert
    de vérification côté caster. Il n'écrit jamais un fichier sur un seul caster.
  - **Aucun secret ne passe par lui** (§ 3.2, § 6) : il change le choix, puis renvoie vers le
    dépôt du secret par l'installation (clé TLS, clé DNS, clé HMAC). Rien de secret n'entre
    dans le journal des révisions.
  - **Combinaisons refusées** avant d'enregistrer : secours réservé à la sonde avec retrait
    d'un principal isolé ; bascule automatique décidée sans le hub (par le secours et le témoin)
    alors que le droit DNS est sur le hub seul ;
    certificat par défi HTTP sur un nœud non annoncé, ou par une clé DNS non limitée à
    `_acme-challenge` ; bascule automatique sans témoin.
  - **Pas pendant un incident** : pendant une bascule, un retour ou une coupure entre nœuds,
    l'assistant **et** les réglages de l'onglet *Secours* sont refusés ; les boutons du
    § 4.8 (« basculer maintenant » et son « forcer », « revenir au principal », « suspendre le
    mode automatique ») restent disponibles, avec confirmation et note au journal. En dehors d'un incident,
    chaque changement est confirmé et noté, comme les boutons du § 4.8.
- Le même principe vaut pour les autres réglages délicats du caster (conservation, plafonds,
  modules WebAssembly, TLS) : assistant quand le choix demande d'en comprendre les
  conséquences, formulaire rangé pour le reste.

### 9.2 Les décisions

| § 8 | Décision |
|---|---|
| 1 | *(par défaut)* Ni cette note ni `deploy/failover/README.md` du hub ne fait foi seule tant que leurs écarts n'ont pas été relevés ; en cas de conflit, c'est la décision écrite du propriétaire qui l'emporte. |
| 2 | **Témoin sur un petit serveur loué**, chez un hébergeur de l'Union européenne, séparé des deux casters (propriétaire). *(par défaut)* Le vote du § 4.3 est gardé (hub, secours et témoin). **Hub en panne : pas de bascule automatique**, le témoin alerte ; l'exploitant bascule par la **procédure manuelle** du § 9.4. Compromis écrit : si le hub et le principal tombent ensemble, seuls les rovers réglés sur `secours.…` sont servis jusqu'à cette procédure ; et si le hub tourne sur le site du principal, une seule panne de ce site empêche toute bascule automatique. L'assistant refuse donc la bascule automatique tant que l'emplacement du hub n'est pas renseigné, ou s'il est sur le site du principal. « Bascule décidée à deux par le secours et le témoin » reste un choix possible, mais l'assistant prévient qu'il oblige à placer un droit d'écriture DNS hors du hub (§ 6 ; ce ne peut **jamais** être la clé d'urgence, interdite à tout automate, § 9.4) et que personne ne pose alors les relais. **Encore ouvert : où tourne le hub.** |
| 3 | **Gestionnaire du nom de domaine : inconnu pour l'instant** (propriétaire). *(par défaut)* Changement du nom par mise à jour RFC 2136 avec une clé limitée au seul enregistrement du caster. L'interface d'un hébergeur reste possible, mais l'assistant prévient : c'est un service en ligne obligatoire (§ 4.5), et son jeton est souvent impossible à limiter à un enregistrement (§ 6). Aucun serveur DNS nouveau n'est ajouté. |
| 4 | *(par défaut)* Un réglage changé à la main sur un caster est signalé (événement et alerte), puis écrasé par le hub au rechargement suivant. |
| 5 | *(par défaut)* Chaque nœud tient ses propres bannissements. **Le secours accepte les rovers en permanence** (§ 4.1, parade a du § 3.2) : un compte peut alors dépasser son plafond de sessions, au plus 2N ; c'est compté, signalé et visible dans le back-office. On ne prend pas la parade b (« secours réservé à la sonde ») par défaut : combinée à un principal qui se retire, elle peut laisser les rovers sans aucun caster (relecture du 05/12), et elle casse le nom `secours.…` des § 4.5, 5 et 6. La sonde du témoin a son propre compte, dédié, en lecture seule, limité à une **liste fixe** de points de montage, dont au moins une base en double envoi (sinon l'assistant refuse le mode automatique). Sonde ratée : port NTRIP muet, ou **aucun** de ces flux frais sur le principal alors que le secours en reçoit au moins un sans relais (§ 4.3, § 9.4). |
| 6 | *(par défaut)* Une clé HMAC par nœud : aucune clé secrète n'a à voyager. L'historique est coupé en deux après une bascule, et c'est écrit dans le rapport de bascule. |
| 7 | *(par défaut)* L'objectif 5 devient : « secours annoncé en 10 s au plus ; rover qui se reconnecte servi en moins d'1 s ». Les temps de vrais récepteurs sont publiés à côté quand ils sont mesurés. |
| 8 | *(par défaut)* Aucun récepteur réel n'est branché pour l'instant. Chaque essai sur un vrai récepteur demandera l'accord du propriétaire, avec le récepteur et le caster d'essai nommés. |
| 9 | **Retour au principal par un clic de l'exploitant**, jamais automatique (propriétaire). *(par défaut)* Le bouton reste grisé tant que le principal n'a pas 10 min de sondes réussies, la dernière révision des réglages et des flux frais suffisants (§ 4.4, 4.7, 9.4). Le retour suit l'ordre du § 4.7 : lot de rovers d'essai avant de changer le DNS (§ 9.8 ; à l'origine un petit lot de rovers redirigés), puis bases B une à une avec leur relais, puis drainage. Après le retour, le secours continue d'accepter les rovers (ligne 5), ce qui garde le drainage progressif. Si le secours annoncé tombe à son tour, ramener les rovers au principal est une **bascule** (bouton ou procédure manuelle), jamais ce retour grisé. |
| 10 | *(par défaut)* Chaque nœud obtient son propre certificat par défi DNS, avec un droit limité à `_acme-challenge` (délégation par CNAME vers une zone dédiée), jamais un droit sur tout le domaine. Le défi HTTP ne marche pas pour un nœud non annoncé (§ 6). Si le gestionnaire DNS ne permet pas cette délégation, la question revient au propriétaire (copie du certificat par le hub sur canal chiffré, ou autre ; ce serait une exception écrite à « un secret par usage et par site », § 3.2) : **ouvert, dépend du point 3**. |
| 11 | *(par défaut)* Site de secours dans l'Union européenne. |
| 12 | *(par défaut)* Option B : les bases tierces basculent par leur reconnexion au nom DNS ; le double envoi n'est demandé qu'à nos Stations. Elles n'arrivent au secours qu'après le changement de DNS : le contrôle de couverture les compte comme « attendues après bascule » (§ 4.2, § 9.4). |
| 13 | *(par défaut, sauf « un principal retiré ne refuse aucun rover » : décision du propriétaire, § 9.6)* Alerte **dès** la perte de contact avec le hub. Les réglages reçus du hub valent 24 h ; expirés, le caster continue de servir (sinon une panne du hub éteindrait tout) et alerte encore. **Cette échéance ne protège pas contre un compte retiré ou une quarantaine décidés pendant la coupure** : c'est dit dans le back-office (risque accepté, § 9.4). Un principal ne se retire (il draine ses rovers peu à peu ; il n'en refuse aucun, § 9.6 ; les bases restent acceptées) **que s'il constate lui-même deux choses : le nom du caster pointe vers une adresse préautorisée du secours** (liste du § 9.4, écrite dans ses réglages), **et sa propre sonde du secours réussit à cette adresse** (port qui répond, flux frais, § 4.3). Il lit le nom auprès des serveurs qui font autorité, pas dans un cache ; un échec de résolution n'est jamais une preuve. Sans sonde réussie, ni retrait ni drainage : il ne renvoie pas ses rovers vers un secours qu'il n'a pas vu marcher. Cela vaut aussi quand c'est le hub qui a ordonné le drainage (bascule prévue) : si le secours tombe en cours de drainage, le principal arrête de drainer et garde ses rovers. Être isolé ne suffit pas : une double panne du hub et du témoin ne doit pas couper le service. **Adresse inconnue** : le principal ne se retire pas et ne draine rien, il continue de servir ; l'alerte « adresse changée sans bascule » le dit en clair (clé DNS volée possible, § 6, § 9.4). Au retour, le drainage du secours s'arrête lui aussi si le nom pointe vers une adresse inconnue. Avec une clé DNS volée, les rovers qui suivent le nom peuvent quand même partir vers l'attaquant (et y laisser leurs identifiants s'ils parlent NTRIP sans TLS) : l'alerte reste la parade. Le retrait **ne concerne que le principal qui était annoncé quand le nom a changé** (cerveau coupé en deux) ; il **cesse dès que le nom pointe de nouveau vers lui, dès que la garde échoue (nom illisible ou adresse inconnue, secours muet), à la fin de la durée du drainage après une bascule prévue, ou dès que le hub le lève** (liaison retrouvée, ou ouverture d'un retour, § 4.4). Ce retrait décidé seul ne vaut que pour un principal coupé du hub ; sinon c'est le hub qui commande le drainage (§ 4.2). Un ancien principal redémarré après une bascule n'est pas « retiré » : il se comporte comme le secours de la ligne 5 (il ne draine pas ; il est sondé en continu), pour que les 10 min de sondes réussies de la ligne 9 soient possibles. **Après une vraie perte d'annonce seulement** (bascule prévue, retour au principal, ou principal qui se retire), les sessions de rovers restantes sont drainées progressivement comme au § 4.7 (quelques pour cent par minute, heure de fin tirée au hasard, toutes coupées au moins une fois en 1 h par défaut, réglable ; un rover qui ne relit pas le nom revient, § 4.4), jamais coupées d'un coup. En temps normal, le secours qui accueille des rovers (ligne 5, nom `secours.…`) n'est pas concerné : il n'a jamais été annoncé sous le nom du caster. |

### 9.3 Suites relevées par la relecture du 05/12, à reprendre dans les § 4

- § 4.4, « coupe ses relais » : **repris**. Le § 4.4 dit maintenant que le principal ne se
  retire pas du seul fait d'être isolé, et que couper un relais ne déplace pas les bases.
- § 4.4, « ces parades en bornent la durée » : **repris**, puis **repris de nouveau au § 9.6** :
  depuis qu'un principal retiré ne refuse plus, rien ne borne la durée ; le split-brain dure
  jusqu'au retour de la liaison (§ 4.4, fin).
- Ligne 2 : tant que l'emplacement du hub n'est pas renseigné (question encore ouverte ; de même
  tant que le gestionnaire du nom de domaine ne l'est pas, ligne 3 : lecture du § 9.6), la
  bascule automatique reste refusée par l'assistant : la bascule se fait au bouton, ou par la
  procédure manuelle du § 9.4 si le hub est en panne.
- Ligne 10 : la délégation de `_acme-challenge` demande une zone dédiée qui accepte les mises à
  jour ; où elle vit (serveur à soi ou hébergeur) se décide avec la question 3.

### 9.4 Contre-expertise extérieure du 05/12, retenue

Une relecture extérieure du § 9 a relevé des points justes ; ils sont retenus ainsi.

| Point | Décision *(par défaut)* |
|---|---|
| Couverture du secours sans le principal | Le hub compte, zone par zone, les bases fraîches que le secours reçoit **sans aucun relais venant du principal** ; les bases B (ligne 12) sont comptées à part, « attendues après bascule », car elles n'arrivent qu'après le changement de DNS. **Bascule prévue** (principal encore vivant) : refusée sous la couverture minimale ; le bouton avertit et liste les points de montage qui disparaîtront. **Panne vraie** : on bascule quand même (un secours partiel vaut mieux qu'aucun caster) et le back-office affiche les points de montage perdus. Couverture minimale par défaut (**recommandé**, réglable) : au moins une base fraîche reçue sans relais dans chaque zone où le principal en a une. Pour une base indispensable, le double envoi ou sa reconnexion réelle au secours est essayé à l'avance (§ 4.2). |
| Bascule quand le hub est en panne | Une **procédure manuelle de secours, indépendante du hub**, est écrite et essayée. Elle dit **où prendre** la clé DNS d'urgence, sans la contenir : seconde clé TSIG distincte, limitée à l'enregistrement du caster, révocable seule, **gardée hors ligne** (support débranché, en lieu sûr) ; **interdite à tout automate, donc au hub, au témoin et au secours** ; usage tracé par le journal du serveur DNS (§ 6). Elle donne aussi les adresses préautorisées du secours et les contrôles à faire à la main (le secours sert, ses flux sont frais). Elle s'ajoute aux boutons du hub, qui ne servent à rien si le hub est tombé. **Au redémarrage du hub** : il relit le DNS. Il n'adopte l'adresse lue comme vérité **que si elle est connue** (dans la liste d'un des deux nœuds) ; il signale alors l'écart avec son dernier état, ne change pas le DNS sans un clic de l'exploitant, puis pose chaque relais **depuis le nœud où la base est vraiment branchée** (§ 4.2) et fait le contrôle de couverture. **Adresse inconnue** : il n'adopte rien, ne pose aucun relais, ne draine rien, et lève l'alerte « adresse changée sans bascule ». |
| Adresse DNS inattendue | Ligne 13 : retrait seulement vers une adresse préautorisée du secours. C'est une **liste** (IPv4 et IPv6, adresse actuelle et adresse prévue), réglage du caster. **Chaque nœud a la sienne, et chacun reçoit les deux** : le principal a besoin des adresses du secours (pour se retirer), le secours de celles du principal (drainage du retour, cible de la redirection, § 4.7 ; **cible de la redirection : abandonnée le 06/12/2026, § 9.8**). Elles ne s'échangent **que par la révision du hub**, jamais d'un nœud à l'autre : l'exploitant les saisit dans le back-office ; chaque nœud dit au hub ses adresses réelles (route de santé), le hub compare et alerte, mais n'ajoute jamais une adresse de lui-même. Tout changement d'adresse d'un nœud passe **d'abord** par une révision appliquée par l'autre ; « secours prêt » vérifie que l'adresse réelle du secours est dans la révision appliquée par le principal. **Les anciennes adresses sont retirées** : une adresse rendue à l'hébergeur peut être reprise par un inconnu. La révision qui confirme un déménagement retire l'ancienne adresse ; le back-office alerte sur toute adresse listée où le nœud ne répond plus à la sonde depuis 24 h. Le principal ne se retire que si, en plus, il sonde lui-même le secours avec succès (ligne 13). Si le principal isolé voit quand même une adresse inconnue, il continue de servir (prudent) ; l'alerte le dit en clair, avec la consigne : vérifier qui a changé le DNS (journal du serveur DNS), révoquer la clé en cause, remettre la bonne adresse, ne rien couper avant. Les secrets de relais et d'administration sont distincts par usage et par site (§ 3.2). |
| Retour au principal | Le bouton exige aussi des **flux frais et suffisants** sur le principal et une règle écrite pour chaque relais (§ 4.7). Ordre (§ 4.7) : 1) un **petit lot de rovers** Ntrip/2.0 est envoyé au principal par une redirection (une seule par rover, limitée dans le temps, vers le nom propre du nœud), **le DNS restant sur le secours** ; le lot réussit si 90 % des rovers arrivés au principal y reçoivent une trame fraîche (au moins 5 arrivées réelles) ; 2) si le lot échoue, retour en arrière guidé (le secours arrête de rediriger, puis le principal coupe) ; **points 1 et 2 remplacés le 06/12/2026 par un lot de rovers d'essai, § 9.8** ; 3) sinon, DNS remis au principal ; 4) bases B ramenées une à une : **le principal coupe d'abord son relais**, puis `drop` de la source sur le secours, puis arrivée vérifiée sur le principal **sans relais venant du secours**, puis relais posé du principal vers le secours ; 5) contrôle de couverture sur le principal ; une base qui n'arrive pas garde ou retrouve son relais depuis là où elle est ; 6) seulement ensuite, drainage, tant que le secours sonde lui-même le principal avec succès. Si le principal tombe en cours de retour, le retour s'arrête (§ 4.7). « Retrouve ses corrections » se mesure au caster : rover reconnecté au principal **puis** trame RTCM fraîche reçue (le fix RTK ne se voit pas du caster). L'exploitant peut arrêter à tout moment. Les rovers qui utilisent le nom `secours.…` restent sur le secours. En NTRIP 1 sans en-tête Host ni SNI, le secours ne sait pas quel nom le rover a tapé : ces rovers sont drainés comme les autres, et reviennent au secours s'ils visent `secours.…` (sans gravité). |
| Sonde du témoin | La sonde suit une **liste fixe** de points de montage (ligne 5 ; au moins trois bases de zones différentes, dont **au moins une en double envoi**, sinon l'assistant refuse le mode automatique) et vérifie leur fraîcheur en parallèle, sur des sessions gardées ouvertes (§ 4.3). Sonde ratée : **port NTRIP muet**, ou **aucun** de ces flux frais sur le principal alors que le secours en reçoit au moins un sans relais ; la perte d'une seule base ne vaut pas panne. Essais séparés : perte d'une base, panne du caster, perte d'un observateur (§ 4.3). |
| Mesures de l'objectif 5 | Trois chronomètres distincts : secours annoncé (vu de l'extérieur), première correction fraîche reçue, retour du fix RTK. Ce dernier demande un vrai récepteur : il est mesuré sur un récepteur simulé, ou sur un vrai avec l'accord du propriétaire (ligne 8). |
| Vues DNS divergentes, révocations pendant une coupure | Le back-office affiche séparément qui a le droit de publier, ce que le DNS annonce, et qui sert encore des rovers. **Révocation urgente d'un compte pendant que les deux sites ne se parlent plus** (décision du propriétaire, 05/12/2026) : pas de moyen spécial ; la coupure n'arrive sur l'autre site qu'au retour de la liaison. Risque accepté : le compte coupé peut encore entrer sur l'autre site pendant la coupure. Au retour de la liaison, la révision renvoyée **ferme aussi les sessions déjà ouvertes** de ce compte (§ 4.4). |

### 9.5 Seconde relecture du 05/12 : ce qui a été repris

Aucune décision nouvelle du propriétaire ici : ce sont des précisions *(par défaut)*, réglables
quand c'est un réglage.

| Point relevé | Où c'est écrit |
|---|---|
| Ordre d'une bascule prévue ; rovers du principal drainés en dernier | § 4.2 |
| Sens du relais choisi point de montage par point de montage, depuis le nœud où la base est branchée | § 4.2, § 4.7, § 9.4 |
| Redirection du petit lot : une fois, limitée dans le temps, Ntrip/2.0 seulement, nom propre du nœud, `307` ou `302`, jamais de `https` vers `http`, arrivée vérifiée par un jeton | § 4.7 ; **abandonnée le 06/12/2026, § 9.8** |
| Retour en arrière guidé : le secours arrête de rediriger, puis le principal coupe ; rovers jamais reconnectés | § 4.7 ; **sans objet depuis le 06/12/2026, § 9.8** |
| Retrait et drainage seulement si le principal sonde lui-même le secours ; anciennes adresses retirées | § 4.4, ligne 13, § 9.4 |
| Mode automatique refusé sans base en double envoi dans la liste sondée ; port muet = sonde ratée | § 4.3 |
| Clé DNS d'urgence hors ligne, interdite à tout automate | § 3.2, § 6, § 9.4 |
| Qui dit « prévue » ou « vraie » ; bouton « forcer » ; secours partiel | § 4.2, § 4.8 |
| Trois chronomètres ; sonde en parallèle | § 4.3, § 4.6 |
| Adresses connues des deux nœuds, échangées par la révision | § 9.4 |
| Seuil de réussite du lot (90 % des rovers arrivés, au moins 5) ; lot « non concluant » | § 4.7 ; **remplacé le 06/12/2026, § 9.8** |
| Retrait levé par le hub ; le hub commande le drainage quand il joint le principal ; la garde (nom et sonde de l'autre nœud) reste exigée dans tous les cas | § 4.2, § 4.4, ligne 13 |
| Le secours ne draine que s'il sonde le principal ; principal qui tombe pendant le retour | § 4.7 |
| Alertes « adresse changée sans bascule », « couverture insuffisante », « lot en échec » | § 4.8 |
| La révocation ferme aussi les sessions ouvertes au retour de la liaison | § 4.4, § 9.4 |
| Un secret par usage et par site | § 3.2 |
| Essais ajoutés | § 7 |

### 9.6 Décisions du 05/12/2026 au soir

| Sujet | Décision du propriétaire | Ce que cela change |
|---|---|---|
| Principal retiré | « Il accepte les nouveaux rovers puis les draine progressivement comme les siens. » | Il ne refuse donc aucun rover du fait du retrait. § 4.2, § 4.4, ligne 13, lot 11.5 bis, essais du § 7. **Le prix** (§ 4.4, fin) : le retrait ne vide plus le principal ; un split-brain dure jusqu'au retour de la liaison, et un compte retiré pendant la coupure peut encore entrer sur le principal. Un rover qui ne relit pas le nom est coupé environ deux fois par heure tant que le retrait dure. Lever le retrait reste utile avant un retour, pour que le principal garde les rovers du lot (depuis le § 9.8 : les rovers que le retour lui ramène). |
| Hub et DNS | « Réponse à venir, secours automatique désactivé d'ici là. » | Il s'agit des questions 2 et 3 du § 8 : où tourne le hub, qui gère le nom de domaine. *Lecture confirmée par le propriétaire le 06/12/2026* (« seulement le mode automatique, le bouton reste disponible ») : l'assistant refuse le mode automatique tant que l'emplacement du hub **et** le gestionnaire du nom ne sont pas renseignés ; c'est le **mode automatique** qui reste éteint (c'était déjà la règle du § 9.3 tant que l'emplacement du hub n'est pas renseigné). La bascule au bouton reste prévue par la note. Rien de l'étape 11 qui dépend du hub ou du DNS (lots 11.4, 11.5, 11.6) n'est commencé avant la réponse ; ce qui n'en dépend pas (sonde 11.2, banc de pannes 11.3, garde du drainage 11.5 bis) peut l'être, éteint par défaut. |

Réponses du propriétaire du 06/12/2026 aux questions restées ouvertes :

| Sujet | Décision du propriétaire | Ce que cela change |
|---|---|---|
| « Secours automatique désactivé » | « Seulement le mode automatique, le bouton reste disponible. » | La lecture faite ci-dessus est **confirmée** : seul le mode automatique reste éteint ; la bascule au bouton reste prévue. |
| Prix du retrait sans refus | « D'accord. » | Le prix écrit ci-dessus (ligne « Principal retiré », § 4.4) est **accepté** : le principal sert jusqu'au retour de la liaison. |
| Hub et DNS | « Pas encore décidé. » | Rien ne change : les lots 11.4, 11.5 et 11.6 attendent ; le mode automatique reste éteint. |
| Mesure sur Raspberry Pi | « Pas sur le serveur d'essai ; vrai Pi plus tard, sur un Pi d'essai que je fournirai. » | `docs/banc-charge.md` § 6 et § 7 : la mesure réelle attend ce Pi d'essai ; rien n'est lancé sur le serveur d'essai. |

Précisions de la dernière relecture de cette note, reprises ici (aucune décision nouvelle) :

- **Ordre des lots** : 11.5 bis (retrait et garde du drainage, côté caster) se fait **avant** 11.4
  pour ce qui est de la bascule prévue : le hub ne peut ordonner un drainage que si le caster
  sait le garder. Le reste de 11.4 (vote, DNS) n'en dépend pas. Écrit aussi dans le tableau du § 7.
- **Même règle pour le secours pendant un retour** (§ 4.7) : il ne refuse pas non plus les rovers
  qui lui reviennent pendant qu'il draine ; il les sert et les draine de même *(par défaut)*.
- **Questions 2 et 3 du § 8** (hub, DNS) : réponse à venir.
- **Une seule borne pour l'objectif 5** : « secours annoncé en 10 s au plus » dans ce qui est visé et mesuré (le tableau
  du § 4.6 écrit « ≤ 10 s », le texte disait « moins de 10 s »). La phrase du résumé qui cite
  l'objectif d'origine (« en moins de 10 secondes ») est laissée telle quelle : c'est une citation.
- **Secours tué pendant un drainage** : l'essai ne promet plus « aucun rover sans caster » ; il
  dit la limite (rover qui relit le nom pendant que le nom pointe vers le secours tombé) et la
  parade (le bouton ; le vote du hub, qui vaut aussi quand le nœud annoncé est le secours,
  seulement si le mode automatique est allumé).
- **Identifiant de relais** : un par sens, comme les autres secrets (§ 3.2).

### 9.7 Redirection du petit lot : ce que font les vrais logiciels (mesuré le 06/12/2026)

**Trace** : la redirection est abandonnée depuis le 06/12/2026 (§ 9.8). Les renvois au § 4.7
ci-dessous visent l'ancien texte du § 4.7.

Les § 4.5 et 4.7 demandaient d'essayer la redirection `307` ou `302` sur de vrais récepteurs. Les essais extérieurs l'ont mesuré sur de vrais **logiciels** de rovers (pas encore sur
des récepteurs matériels) : [`essais/exterieurs/compatibilite.md`](../essais/exterieurs/compatibilite.md)
§ 5, une ligne par logiciel, version, NTRIP 1 ou 2, en clair et en TLS. Un faux secours répond
`302` ou `307` vers le vrai caster ; on regarde pendant 30 s si le logiciel y arrive.

| Logiciel (versions essayées) | Suit la redirection ? | Ce qu'il fait |
|---|---|---|
| RTKLIB, NTRIP 1 : str2str (2.4.2 p13, 2.4.3 b34, EX 2.5.1) et rtkrcv (2.4.2 p13, EX 2.5.1 ; rtkrcv 2.4.3 b34 tombe en panne au démarrage : rien de mesuré) | **non** | il redemande au même caster toutes les 10 s, tant que dure l'essai (30 s) |
| `ntripclient` de BKG 1.51, NTRIP 1 et 2 | **non** | il redemande au même caster toutes les 12 s, tant que dure l'essai (30 s) |
| `gnssntripclient` de pygnssutils (1.1.9, 1.2.9, 1.3.2), NTRIP 1 et 2, clair et TLS | **non** | une seule demande, puis il s'arrête |
| curl 8.5.0 sans option | **non** | une seule demande, puis il s'arrête |
| curl 8.5.0 avec `-L` (témoin : un client qui suit) | **oui** | il arrive au caster visé et reçoit le flux ; il **garde le jeton** de l'adresse, mais **ne renvoie pas le compte** (`Authorization`) vers un autre port ou un autre nom, ce qui est le cas du secours |

`302` et `307` donnent le même résultat partout. Ce que cela change pour le § 4.7 :

- **Aucun des vrais logiciels de rover essayés ne suit la redirection.** Avec ces logiciels, le
  petit lot ne compterait aucune arrivée réelle, donc « lot non concluant » (règle des moins de
  5 arrivées réelles) : il ne prouverait rien sur le principal. Dans le détail du § 4.7 : BKG
  serait « redirection non suivie » ; pygnssutils et curl, « jamais reconnecté » ; RTKLIB est
  NTRIP 1, donc hors du lot. La phrase du § 4.5 « beaucoup de récepteurs NTRIP 2 non plus » est
  confirmée sur les trois logiciels NTRIP 2 essayés (BKG, pygnssutils, curl) : aucun ne suit.
- **Un rover redirigé reste servi** : RTKLIB et BKG reviennent au même caster toutes les 10 à
  12 s. La règle « une seule redirection par rover, puis il est servi par le secours » (§ 4.7)
  est donc nécessaire. Le rover perdrait alors 10 à 12 s de plus que sa reconnexion ordinaire
  (déduit, non essayé : le faux secours redirige toujours, aucun client n'a été servi à la
  deuxième demande). pygnssutils et curl,
  eux, s'arrêtent après la redirection : un rover de ce genre **ne revient pas seul** ; il faut
  le relancer.
- **Le seul client qui suit ne renvoie pas le compte.** Un rover qui suivrait comme curl
  arriverait au principal **sans identifiants** : sur un caster à comptes il y serait refusé
  (`401`). Le jeton de l'adresse, lui, est gardé : c'est bien par le jeton, pas par le compte,
  que l'arrivée doit être reconnue (déjà la règle du § 4.7). D'après le § 4.7 (« le jeton
  ne donne aucun droit »), ce rover serait refusé ; à trancher si l'on veut changer cela. Non
  essayé : la réponse `401` réelle.
- **Journal d'accès** : le caster n'écrit pas la partie `?jeton=…` de l'adresse (`GET /BASE1`
  seulement). Bon pour le secret du jeton ; un essai du secours ne peut pas y retrouver le jeton.
- **Limites de la mesure** : logiciels seulement, sur une machine d'essai, redirection envoyée par
  un faux secours (pas par le caster de l'étape 11, qui n'existe pas encore). Les récepteurs
  matériels (question 8 du § 8) restent à mesurer, avec l'accord du propriétaire.

**Question au propriétaire** (à ajouter à celles du § 8) : puisque aucun des logiciels essayés ne suit la
redirection, garde-t-on le petit lot redirigé (utile seulement pour des récepteurs qui la
suivraient, à trouver), ou le remplace-t-on par un lot de **rovers d'essai** de l'exploitant
(déjà prévu comme repli au § 4.7 : « continuer sur la seule foi des rovers d'essai ») ? Rien n'est changé dans
les § 4 tant que ce n'est pas tranché.

**Réponse du propriétaire (06/12/2026)** : des rovers d'essai de l'exploitant. Voir § 9.8.

### 9.8 Décision du 06/12/2026 : le lot du retour se fait avec des rovers d'essai

| Sujet | Décision du propriétaire | Ce que cela change |
|---|---|---|
| Petit lot du retour | « Remplace la redirection par des rovers d'essai de l'exploitant. » | Le lot de vrais rovers coupés puis redirigés (`307` ou `302`) est retiré. À sa place : un lot de rovers d'essai, lancés depuis les observateurs avec les comptes d'essai de l'exploitant, vers le nom propre du principal (§ 4.7, étapes 1 et 2). |

Ce qui est repris dans la note :

- **§ 4.7** : étapes 1 et 2 réécrites ; les « règles de la redirection du petit lot » deviennent
  les « règles du lot de rovers d'essai ». Les étapes 3 à 6 ne changent pas.
- **§ 4.4, § 4.5, § 4.8 (alerte « lot en échec »), § 7 (lot 11.6 et essais de pannes), § 8
  (question 8), § 9.1 (réglages), § 9.2 (ligne 9)** : mis en accord. Les lignes des § 9.4 et 9.5 qui décrivaient la redirection sont gardées comme
  trace, avec une marque.
- **Abandonné** : toute redirection d'un rover ; le jeton dans l'adresse (`?lot=…`) et sa liste
  passée par le hub ; la règle pour reconnaître un rover à sa reconnexion ; les cases « non
  reconnu », « arrivée probable », « redirection non suivie », « jamais reconnecté » ; le lot
  « non concluant » ; le retour en arrière guidé du lot (il n'y a plus rien à défaire) ; les
  réglages « code de redirection », « délai de 60 s », « taille du lot en pour cent », « seuil
  de 90 % », « arrivées réelles ». L'essai prévu « Retour, lot non concluant » est retiré avec
  ce qu'il essayait.
- **Gardé** : le nom propre de chaque nœud et le certificat qui couvre deux noms (les rovers
  d'essai et les sondes en ont besoin) ; le retrait levé avant le retour ; tout le reste de
  l'ordre du retour.

**Lecture de la décision** *(par défaut)* : « rovers d'essai de l'exploitant » est lu ici comme
des sessions de la sonde, lancées depuis les observateurs avec les comptes d'essai. Si le
propriétaire pensait à de vrais récepteurs d'essai posés chez l'exploitant, qu'il le dise : la
règle (au moins 5, tous servis) resterait la même.

Autres choix faits ici *(par défaut)*, à corriger si le propriétaire le veut : 5 rovers d'essai
au moins ; le lot réussit seulement si **tous** réussissent (c'était déjà la condition pour
« continuer sur la seule foi des rovers d'essai ») ; au moins un rover d'essai par observateur,
et 2 observateurs sur 3 ; seulement les points de montage sondés dont le flux est frais sur le
principal ; NTRIP 1 et Ntrip/2.0, avec et sans TLS quand le caster sert les deux ; aucune
dérogation si le lot échoue ; sessions d'essai hors des chiffres d'usage ; plafond de sessions
des comptes d'essai vérifié par l'assistant.

**Mesure pendant le drainage du retour** (accord du propriétaire du 06/12/2026, § 4.7,
étape 6) : 90 % des 20 dernières arrivées doivent recevoir une trame fraîche dans les 10 s ;
sessions de la sonde et des comptes d'essai exclues ; avant 20 arrivées, la règle porte sur
celles déjà comptées, dès 5, et les rovers sont ramenés un par un jusque-là ; l'information
va du principal au hub (API Protobuf, à chaque tour de sonde), puis du hub au secours (accord
de drainer renouvelé). Choix faits ici *(par défaut)* : 30 s d'attente au plus entre deux
rovers ramenés un par un ; accord de drainer valable 10 s ; mot de passe faux et base sans flux
frais hors de la mesure.

**Reste à écrire** (lot 11.6) : le canal par lequel le hub demande le lot aux observateurs et
reçoit leur résultat (le témoin ne fait aujourd'hui que voter).

**Limite, dite sans détour** : des rovers d'essai prouvent que le principal répond par son nom
propre et sert des flux frais, ce que la sonde avait déjà prouvé en grande partie ; ils ne
prouvent rien sur les vrais récepteurs ni sur la charge. Le retour **peu à peu** de
l'étape 6 **limite** les dégâts sans les empêcher : la mesure pendant le drainage (§ 4.7, étape
6, accord du propriétaire) arrête le drainage si les premiers vrais rovers ramenés ne reçoivent pas de
trames fraîches. Ce risque est aussi écrit au § 6.
