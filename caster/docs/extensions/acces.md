# Extension : contrôle d'accès (comptes des rovers, bannissement, plafond global)

**Extension de ce caster, absente de l'ancien caster**. État : étape 4,
28/11/2026, proposée au propriétaire (formats, noms de clés et valeurs par défaut à approuver).
Code : `src/acces/comptes.c`, `src/acces/bannissement.c`, `src/acces/sessions.c`,
`src/ntrip/acces.c` ; essais : `tests/test_comptes.c`, `tests/test_bannissement.c`,
`tests/service.py` (instances « accès » et « descripteurs »), `fuzz/fuzz_comptes.c` ;
mutations : `outils/mutations-acces.py`.

Objectifs servis (`docs/conception.md` § 2) : n° 1 (contrôle de chaque rover dans le caster,
avant le premier octet) et n° 3 (résistance aux abus).

**Compatibilité.** Sans les clés ci-dessous, ce caster sert les rovers comme l'ancien caster (sans
contrôle) : le banc (scénarios 01, 02, 04, 07, 08, 09) reste identique. Le bannissement est actif
par défaut mais ne se déclenche qu'au 5ᵉ mot de passe faux d'une même adresse en une minute
(le banc 04 en compte 4). L'ancien caster **refuse de démarrer** avec une clé qu'il ne connaît pas : un
`caster.yaml` qui utilise ces clés n'est plus lisible par l'ancien caster.

## 1. Clés de `caster.yaml`

| Clé | Défaut | Sens |
|---|---|---|
| `rover_auth_file` | absente : rovers sans contrôle | fichier des comptes des rovers (§ 2) ; chemin relatif au dossier de `caster.yaml` |
| `ban_failures` | 5 (0 : désactivé) | mots de passe faux d'une adresse avant son bannissement |
| `ban_window` | 60 s | fenêtre où ces échecs sont comptés |
| `ban_duration` | 60 s | premier bannissement, doublé à chaque nouveau |
| `ban_max_duration` | 3 600 s | plafond de la durée |
| `max_clients` | 0 : automatique | plafond global de connexions (§ 4) |

Bornes et messages : [`../contrats/caster-yaml.md`](../contrats/caster-yaml.md) (« Extensions »).

## 2. Comptes des rovers (`rover_auth_file`)

### 2.1 Format

Une ligne par entrée, champs séparés par `:` comme `source.auth` ; ligne vide et `#` en
colonne 1 ignorés ; fin de ligne `\n` ou `\r\n`.

```
# Groupes : group:NOM:POINT1,POINT2,…
group:nord:BASE1,BASE2,NEAR
# Comptes : user:NOM:EMPREINTE:SESSIONS:DROITS
user:alice:$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1:1:@nord
user:bob:$6$rounds=20000$selbob$XFPpVMoPBaB0hZISG3Yb2Fh3W7bdf9Vk2NEcvD2M641M.GFI3Wtd.PYWLFmw8ytVNOfJF7KWHNrrjicwum1Xo0:-1:BASE2,BASE3
user:carole:$5$selcarole$TKCGflhHftoooQyxKd5XCnfJ8GjTVjQRGM85X.8Bg.A:0:*
```

(mots de passe d'essai factices : `mdp-rover-alice`, `mdp-rover-bob`, `mdp-rover-carole` ;
exemple complet : `tests/donnees/rover.auth`.)

- **EMPREINTE** : `$6$` (SHA-512) ou `$5$` (SHA-256), avec ou sans `rounds=` (1 000 à 100 000),
  `$y$` (yescrypt, N ≤ 2^14) ou `$2b$` (bcrypt, coût 04 à 11), ces deux dernières par libxcrypt
  (accord du propriétaire du 28/11/2026), comme dans `source.auth` (`../contrats/auth.md` § 2).
  **Jamais de mot de passe en clair** : un clair est refusé, comme `$1$` (MD5), `$2a$`, `$2y$`.
  Une empreinte se fait par exemple avec `openssl passwd -6 'mot de passe'`,
  `mkpasswd -m yescrypt` ou `mkpasswd -m bcrypt` (`htpasswd -B` écrit des `$2y$`, refusés) ;
  le hub écrit des `$6$`.
- **SESSIONS** : sessions simultanées du compte au plus ; `-1` sans limite ; `0` compte
  désactivé (refusé même avec le bon mot de passe, sans le supprimer du fichier).
- **DROITS** : liste séparée par `,` de points de montage (casse comprise), de groupes `@NOM`,
  ou `*` (tous les points de montage). Liste vide : compte toujours refusé (avertissement).
- Un groupe peut être écrit avant ou après les comptes qui le nomment ; un groupe ne contient que
  des points de montage (pas de `@` ni de `*`).
- **Ligne `public:LISTE`** (au plus une ; ajoutée le 15/12/2026 pour les comptes gérés par le hub) :
  points de montage **servis sans compte**, exactement comme sans `rover_auth_file` (identifiants
  ignorés, ni vérifiés, ni comptés comme échec, ni plafond). LISTE a la syntaxe de DROITS, plus
  des **exceptions** `!POINT` ou `!@GROUPE` (ou `!*`), qui l'emportent toujours. Exemple : tout
  est public sauf deux bases réservées aux comptes :

  ```
  group:prives:BASE8,BASE9
  public:*,!BASE7,!@prives
  user:alice:$6$…:1:BASE7,@prives
  ```

  Sans ligne `public`, rien n'est public (comportement d'avant). Liste vide, `!` doublé (`!!X`),
  groupe inconnu, deux lignes `public` : fichier refusé. Liste sans aucun point public
  (seulement des exceptions) : avertissement. Un compte qui a droit à un point public n'y est pas
  compté : le point est servi comme à un anonyme. **NEAR public** : avec
  `near_respect_rights: true` (`../contrats/ntrip.md` § 2.3), le point virtuel ne choisit que parmi
  les bases ouvertes à tous, même si le rover envoie un compte. Clé absente ou `false` : il peut
  choisir n'importe quelle base vivante, réservée comprise ; pour qu'une base réservée ne soit pas
  servie par NEAR, la marquer `no-near` dans la sourcetable (le hub le fait pour ses bases réservées).
- **Refus de tout le fichier** (au démarrage : le caster ne démarre pas ; au rechargement :
  l'ancien est gardé), avec la ligne et la règle, jamais le contenu : type de ligne inconnu,
  nombre de champs faux (5 pour `user`, 3 pour `group`, 2 pour `public`), espace ou caractère de contrôle,
  empreinte refusée, SESSIONS hors de -1 à 1 000 000 (zéro en tête, `+` refusés), élément de
  liste vide, groupe inconnu, nom en double (compte ou groupe), nom vide ou de plus de 128
  octets, point de montage de plus de 100 octets, ligne de plus de 8 192 octets, fichier de plus
  de 4 Mio, plus de 100 000 comptes ou 10 000 groupes.

### 2.2 Ce que fait le caster

Quand `rover_auth_file` est présent :

1. `GET /` (la sourcetable) reste **publique** : elle ne dit que ce que la norme NTRIP publie.
2. Tout autre `GET /POINT` exige `Authorization: Basic` (NTRIP 1 comme NTRIP 2) d'un compte qui
   a droit à `POINT`, **avant tout octet du flux**, sauf si `POINT` est public (ligne `public`,
   § 2.1) : servi alors sans contrôle. Le point de montage virtuel (`NEAR`) se règle
   comme les autres : le droit sur `NEAR` donne la base qu'il choisira, quelle qu'elle soit ; avec
   `near_respect_rights: true` (`../contrats/ntrip.md` § 2.3), seulement parmi les bases que le
   rover pourrait demander par leur nom. Un compte limité doit alors avoir `NEAR` **et** ses bases.
3. Refus (aucun octet du flux, puis fermeture) :

   | Cas | Réponse | Journal (niveau INFO) |
   |---|---|---|
   | sans `Authorization` (aussi en NTRIP 1 : plus de sourcetable à la place) | `401` | `rover without credentials for BASE1, refused` |
   | `Authorization` non décodable | `401` | `Can't decode Authorization` |
   | nom inconnu ou mot de passe faux (indiscernables) | `401` | `rover authentication failed for BASE1` (le nom n'est pas écrit : ce pourrait être un mot de passe tapé au mauvais endroit) |
   | compte désactivé (compté comme un échec, § 3) | `401` | `rover account carole is disabled, refused` |
   | pas de droit sur ce point de montage (compté comme un échec, § 3) | `401` | `rover account alice has no right on BASE2, refused` |
   | plafond de sessions atteint | `403 Forbidden` | `rover account alice: session limit reached (1), refused` |
   | session impossible à compter (mémoire épuisée) | `503 Service Unavailable` | `out of memory` |

   Le `401` porte `WWW-Authenticate: Basic realm="NTRIP"` (RFC 7235), en plus des en-têtes
   habituels (`Server`, `Date`, `Ntrip-Version`, `Connection: close`). Tous ces refus ont la même
   forme pour un rover NTRIP 1 et NTRIP 2 : une réponse HTTP, comme les autres erreurs de
   l'ancien caster envoyées à un client NTRIP 1 (`400`, `413`… : `ntrip.md` § 4) ; seul un flux accepté
   prend la forme NTRIP 1 (`ICY 200 OK`).
4. Accepté : `rover account alice accepted for BASE1`, puis la suite habituelle (flux, `404` si
   le point de montage n'a pas de source, sourcetable en NTRIP 1). La session compte dans le
   plafond du compte tant que le flux est ouvert ; elle est rendue à la fermeture.
5. **Aucun indice sur l'existence d'un nom** : pour un nom inconnu, le caster calcule quand même
   une empreinte, avec l'algorithme et les tours **les plus répandus** du fichier ; la réponse
   prend donc le même temps que pour un compte existant aux réglages courants. Le coût d'une
   tentative reste borné par la limite de 100 000 tours (`../contrats/auth.md` § 2). Les
   comparaisons sont en temps constant (`CRYPTO_memcmp`). Mot de passe de plus de 511 octets :
   refusé sans calcul, nom connu ou non.
6. Le mot de passe reçu est effacé de la mémoire après usage (essai de la mémoire,
   `tests/service.py`) et n'apparaît dans aucun journal.

### 2.3 Rechargement (SIGHUP)

- Fichier invalide : l'ancien est gardé (« Can't read or parse rover accounts, keeping the
  previous ones (line N: raison) »), comme pour `source.auth`. Cas particulier : si le contrôle
  était **désactivé** et que la clé est ajoutée avec un fichier invalide, il reste désactivé
  (l'ancien état est gardé) ; la ligne d'erreur le signale.
- Fichier valide : chaque session de rover ouverte est **revue** ; elle est fermée (« rover
  session no longer allowed after reload, dropping ») si son compte a disparu, si son empreinte a
  changé (mot de passe changé), s'il est désactivé ou s'il n'a plus droit au point de montage.
  Une session sur un point de montage **resté public** est gardée, avec ou sans compte ; une
  session sans compte sur un point qui n'est plus public est fermée.
  Avec `near_respect_rights`, une session NEAR gardée quitte aussitôt une base à laquelle elle n'a
  plus droit : autre base permise, ou plus rien jusqu'à ce qu'il y en ait une.
  Un plafond de sessions abaissé ne ferme rien : il s'applique aux nouvelles sessions.
- Clé retirée : contrôle désactivé, toutes les sessions restent. Clé ajoutée (fichier valide) :
  les sessions **sans compte** ouvertes avant sont fermées, sauf celles d'un point de montage
  public (`public:*` met le contrôle en service sans couper personne).

## 3. Bannissement progressif

- **Échec compté** : un mot de passe faux présenté par une source (`SOURCE` : « ERROR - Bad
  Password », point de montage absent de `source.auth` compris ; `POST` : 401) ou par un rover
  (nom inconnu, mot de passe faux, et aussi **bon mot de passe d'un compte sans droit sur ce
  point de montage ou désactivé** : sinon le compteur dirait à qui essaie des mots de passe en
  lot si le lot contenait le bon). **Pas compté** : une requête sans identifiants, un
  `Authorization` non décodable (rien à deviner), un compte juste à son plafond de sessions
  (`403`).
- `ban_failures` échecs (5) en `ban_window` secondes (60) : l'adresse est bannie `ban_duration`
  secondes (60) ; chaque nouveau bannissement **double** la durée (60, 120, 240… s) jusqu'à
  `ban_max_duration` (3 600 s) ; après **24 h sans échec** (et 24 h après la fin du dernier
  bannissement), la durée revient à la première. Durées et fenêtre sont mesurées à la
  milliseconde sur une horloge monotone : un bannissement dure au moins sa durée. Journal (WARNING) :
  `127.0.0.1:41234 12 banned for 60 seconds after 5 failed authentications`.
- **Adresse** : celle du client **après** la ligne PROXY ou le `X-Forwarded-For` d'un
  `trusted_http_proxy`, exactement comme les quotas de la blocklist. Un `X-Forwarded-For` venu
  d'un pair qui n'est pas de confiance est ignoré : ses échecs comptent pour le pair lui-même,
  il ne peut pas faire bannir une autre adresse. Un mandataire de confiance n'est pas jugé à
  l'ouverture (l'adresse qu'il annonce l'est) ; s'il n'annonce rien, c'est lui le client.
- Une adresse IPv6 compte pour son **préfixe /64** (une machine en a des milliards) ; une IPv4
  vue en IPv6 (`::ffff:a.b.c.d`) compte comme l'IPv4. Depuis le 02/12/2026, le quota de la
  blocklist compte de même (`../contrats/auth.md` § 4). Conséquence à connaître : derrière une
  passerelle NAT64 ou un opérateur qui partage un /64 entre clients, tous ces clients comptent
  comme une seule adresse (un client qui se trompe peut faire bannir les autres).
- **Connexion d'une adresse bannie** : acceptée puis **gardée sans réponse 10 s**, puis fermée
  (une seule gardée par adresse — par /64 en IPv6 —, la plus récente : la précédente est fermée
  et sa place rendue ; **32 au plus en tout**, moins pour une limite de descripteurs basse (un huitième de la place),
  § 4 ; au-delà fermée aussitôt). Ces gardes ont leur **budget à part** : elles ne comptent pas
  dans `max_clients` (une adresse bannie qui boucle ne prive personne de place). À l'arrêt, le
  caster les ferme (« Closing N held connection(s) of banned addresses »).
  Un client qui se reconnecte en boucle est ainsi ralenti à une tentative par 10 s environ, au
  lieu de tourner aussi vite que le réseau le permet. Aucune ligne de journal par connexion
  refusée (un attaquant remplirait le disque). Derrière un mandataire, la connexion est fermée
  dès que l'adresse annoncée est lue, sans un octet.
- **Connexion ouverte avant le bannissement** : une adresse est jugée à l'ouverture de sa
  connexion, et **de nouveau quand sa requête est complète**, avant tout contrôle
  d'identifiants. Une connexion ouverte avant que son adresse soit bannie (ou dont la requête
  était en cours) est donc fermée sans un octet, sans ligne de journal et sans calcul
  d'empreinte, bon mot de passe ou non, comme une connexion nouvelle derrière un mandataire.
  Sans ce second contrôle (défaut relevé à la relecture du 02/12/2026), une adresse qui ouvrait
  ses connexions d'avance gardait un essai de mot de passe par connexion ouverte, chacun au
  prix d'un calcul d'empreinte (mesuré : 40 requêtes d'une adresse bannie, 370 ms de processeur,
  contre 40 ms pour les 5 échecs qui l'avaient fait bannir), et restait servie pendant son
  bannissement avec un bon mot de passe. Les sessions déjà établies (source ou rover en cours
  de flux) ne sont pas fermées par un bannissement : derrière une adresse partagée, un voisin
  qui se trompe ne coupe pas les rovers déjà servis. Essai : instance « ouvertes-avant » de
  `tests/service.py`.
- 65 536 adresses suivies au plus. Table pleine : les adresses sans rien à retenir sont retirées
  (une fois par seconde au plus) ; sinon l'adresse **la moins récemment active** est oubliée
  (dernier échec ; une adresse bannie compte comme active tant qu'elle l'est et n'est jamais
  oubliée) et la nouvelle est suivie. Un attaquant qui remplit la table d'adresses bannies une
  fois ne peut donc plus faire oublier ses propres adresses en alternant (relevé en relecture :
  0 bannissement en 80 000 essais avec l'ancienne règle). Si l'adresse oubliée avait des échecs
  dans sa fenêtre, une ligne WARNING le dit (une par minute au plus : « ban table full (65536
  addresses): an address with recent failures was forgotten »). Seulement si les adresses vues
  (64 au plus) sont toutes bannies, un nouvel échec n'est pas suivi (« ban table full … failure
  not tracked », une ligne par minute au plus) ; les bannies vues repassent en fin de liste, le
  suivant trouvera une adresse à oublier.
  Coût borné : 64 adresses vues au plus par oubli. Les adresses sans rien à retenir sont aussi
  retirées chaque minute.
- Au rechargement : nouveaux réglages ; les bannissements en cours gardent leur fin ;
  `ban_failures: 0` oublie tout.

L'ancien caster ne bannit pas (sonde p24 : 20 `SOURCE` faux puis le bon : accepté ; 10 `POST` faux : 401
à chaque fois).

## 4. Plafond global de connexions

- `max_clients` : nombre maximal de connexions ouvertes (sources, rovers, requêtes en cours ;
  les connexions gardées du § 3 ont leur budget à part, 32 au plus). Au-delà, une nouvelle connexion est **fermée sans un octet**, avant
  toute lecture ; journal (WARNING) au plus une fois par seconde : `too many connections (max
  4), 12 connection(s) dropped`.
- `0` (défaut) : automatique. La limite de descripteurs du processus est partagée entre le
  caster lui-même, les gardes du § 3 et les clients. La part du caster est **mesurée** au
  démarrage (après l'ouverture des écoutes et des signaux) et à chaque rechargement : les
  descripteurs ouverts à ce moment, hors clients et gardes (sortie standard, journaux, écoutes,
  libevent), plus une marge de 6 (ce que le caster ouvre en passant : un fichier relu à la fois
  au rechargement, la résolution du nom d'un hôte VBS, 2 ; la place de l'`accept()` qui refuse
  une connexion au plafond ; 2 de sûreté ; les journaux, eux, ne sont ouverts qu'au démarrage). Le reste va pour un huitième aux gardes (32 au plus), le reste aux clients.
  Exemple : limite 48 et 5 écoutes : 12 mesurés + 6, 3 gardes, 27 clients, 42 descripteurs au
  plus. Si la limite est trop basse pour servir, une ligne WARNING le dit. Au-delà d'une
  limite de 65 536, la part n'est pas comptée (64 + une par écoute : la place ne manque pas).
- **Écoutes ajoutées au rechargement** : une écoute nouvelle n'est ouverte que s'il reste, en
  plus, la marge entière ; sinon elle ne l'est pas, avec une ligne ERR (« Listener 127.0.0.1 port
  23101 not opened: file descriptor limit reached ») : un caster à son plafond ne se met plus à
  court de descripteurs (EMFILE, écoute suspendue) parce qu'un rechargement ajoute des écoutes.
  Un rechargement suivant, quand des clients sont partis, l'ouvrira.
- **Écoutes remplacées au rechargement** (une adresse ou un port change) : les écoutes retirées
  ne libèrent leur place qu'une fois fermées. Le caster ouvre d'abord les écoutes nouvelles qui
  tiennent dans la marge, puis ferme les écoutes retirées une à une pour faire la place des
  suivantes : si la marge est intacte au moment du rechargement (le cas normal : le plafond
  automatique la garde), toutes les écoutes remplacées sont rouvertes, sans EMFILE, même
  au-delà de 6. Si elle est déjà entamée (par exemple un `max_clients` donné au-delà de la
  place), le rechargement ferme des écoutes retirées pour la refaire : moins d'écoutes nouvelles
  sont ouvertes que d'anciennes fermées (les autres : une ligne ERR), mais jamais d'EMFILE.
  Une écoute retirée n'est fermée qu'une fois une écoute de la nouvelle configuration ouverte ;
  jusque-là, la première écoute nouvelle peut prendre un descripteur de la marge, un instant
  (le rechargement ne laisse passer aucun accept), rendu dès qu'une écoute retirée est fermée.
  Jamais au démarrage, où rien ne serait fermé ensuite : sous une limite trop basse pour garder
  la marge, le caster refuse de démarrer (« écoute impossible », code 1). Si aucune écoute nouvelle ne s'ouvre, les
  anciennes restent ouvertes (« No new listener could be opened, keeping the previous
  listeners »). Les adresses sont comparées une fois lues : `::1` réécrit `0:0::1` garde son
  écoute. Essais : instances « remplacement » (40 écoutes, 21 à 34 remplacées selon la
  machine) et « descripteurs-auto » de `tests/service.py`.
- **Ce que cela garantit, et sous quelles hypothèses** : tant que le caster n'ouvre pas, entre
  deux réglages, d'autres descripteurs durables que ceux de la marge, il ne dépasse jamais sa
  limite : pas d'EMFILE, pas d'écoute suspendue. Les connexions sortantes vers un caster VBS
  (étape 6) comptent comme des clients : aucune n'est ouverte quand le plafond est atteint (le
  rover est alors servi par la base la plus proche) ; celles du proxy amont (étape 9) devront
  l'être aussi. Avec un `max_clients` donné, c'est la
  valeur donnée qui compte (avertissement si elle dépasse la place). Essai : instance
  « descripteurs-auto » de `tests/service.py` (limite 48, 5 écoutes, 32 adresses bannies, 31
  clients : le plafond est respecté, une place reste libre, jamais d'écoute suspendue). Un `max_clients` donné au-delà de ce que permet la
  limite est signalé au journal (WARNING). Au démarrage, le caster porte sa limite de descripteurs au maximum permis
  par le système (`setrlimit`, 1 048 576 au plus). Le banc (150 clients) et la charge (1 000
  rovers) restent loin de ce plafond.
- Si le système refuse quand même un descripteur (EMFILE, ENFILE, ENOBUFS, ENOMEM), l'écoute est
  **suspendue une seconde** (« Listener … paused for 1 second ») au lieu de tourner à vide : sans
  cela, libevent la signale prête sans fin (processeur à 100 %, une ligne de journal par tour).
  Essai : instance « descripteurs » de `tests/service.py` (limite de 48 descripteurs).

## 5. Pas de relais ouvert

Le caster ne se connecte jamais vers une adresse donnée par un client : `CONNECT` répond `501`,
une URL absolue (`GET http://hôte:port/…`) `400`, et l'en-tête `Host` n'a aucun effet. Essai :
`tests/service.py` (un port d'écoute piège ne reçoit aucune connexion). Les seules connexions
sortantes prévues sont celles de la configuration (VBS : étape 6, vers l'adresse de `vbs.host`
résolue au chargement ; proxys amont : étape 9).

## 6. Mesures

Boucle de reconnexion folle (`tests/boucle.py`, hors CI, une adresse 127.0.0.77, `source.auth`
en `$6$` à 5 000 tours comme l'écrit le hub, binaire durci `build/caster`, machine d'essai à 4
cœurs, 20 s par cas, 28/11/2026) :

| Cas | Tentatives en 20 s | Processeur du caster |
|---|---|---|
| A. client « fou » (SOURCE faux, attend la réponse 5 s au plus, recommence), bannissement par défaut | 9 | **0,05 %** d'un cœur |
| B. le même sans bannissement (`ban_failures: 0`) | 8 074 | 96 % d'un cœur |
| C. inondation (ouvrir-fermer sans rien attendre) depuis une adresse bannie | 21 830 | 2,4 % d'un cœur |

Objectif 3 (« une boucle de reconnexion folle coûte ≤ 1 % de processeur ») : **atteint** pour un
client mal réglé (A). Sans bannissement, chaque tentative coûte un calcul d'empreinte (B). Une
inondation volontaire (C : 1 100 connexions par seconde, limitées par le client d'essai) coûte
encore 2,4 % : chaque connexion est acceptée puis fermée par le noyau et le caster ; seul un
pare-feu devant le caster ferait mieux. Limite connue : une boucle avec le **bon** mot de passe
n'est pas bannie et coûte un calcul d'empreinte par connexion (2,2 ms à 5 000 tours).

## 7. À décider par le propriétaire

- Noms des clés, format du fichier (`group:` / `user:`, champs séparés par `:`), valeurs par
  défaut du bannissement (5 échecs en 60 s, 60 s doublées jusqu'à 3 600 s, oubli après 24 h,
  garde de 10 s), plafond global automatique.
- Réponses : `401` pour tout refus d'identifiants ou de droit, `403` pour le plafond de sessions.
- Fermeture des sessions au rechargement (mot de passe changé, droit retiré, contrôle activé).
- Sourcetable publique même avec le contrôle des rovers.
- Échecs comptés pour un compte sans droit ou désactivé (§ 3) : un rover **mal réglé** (bon mot
  de passe, point de montage auquel il n'a pas droit) qui se reconnecte en boucle est banni ; s'il
  partage son adresse avec d'autres (NAT, CGNAT d'un opérateur mobile, /64 IPv6), ses voisins
  sont bannis avec lui. C'est le prix d'un compteur qui ne dit rien sur le mot de passe.
