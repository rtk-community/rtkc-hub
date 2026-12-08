# Note de conception : anti-minage (flux republiés par un autre compte)

État : **proposition, 08/12/2026. Aucune ligne de code.** Quatre décisions du propriétaire sont
prises (08/12/2026, § 11 : décisions 1, 2, 3 et 6) ; les autres restent ouvertes. Les faits marqués
**« non vérifié »** sont cités de mémoire, sans contrôle à la source. Tout ce qu'elle propose serait écrit en C23 (caster C, hub C,
Station C), jamais en Rust, **éteint par défaut** et réglable dans le back-office (§ 9).

Mots employés :

- **minage** : un compte lit le flux d'une base qui n'est pas la sienne, puis le republie ailleurs
  comme s'il venait de sa propre base, sans que le propriétaire de la base ni l'exploitant du hub
  le sachent ;
- **original** : le flux de la vraie base ; **copie** : le flux republié ;
- **mineur** : le compte qui republie ; **marque** : un signe discret, différent pour chaque
  compte, glissé dans le flux qu'on lui sert.

## 1. Le besoin

1. **Savoir** quand un flux servi par le hub est republié, chez nous ou ailleurs.
2. **Prouver d'où vient un flux** : cette donnée a été produite par telle Station.
3. **Remonter au compte** qui a servi de source à une copie.
4. **Ne jamais accuser à tort** un compte honnête, et ne rien couper sans qu'une personne ait
   regardé.
5. Ne rien dégrader : même précision pour les rovers, même charge tenue par le caster, pas de
   donnée personnelle de plus que nécessaire.

Ce que la note ne cherche pas : rendre la copie impossible. Un flux RTCM est fait pour être lu ;
celui qui a le droit de le lire peut toujours le recopier. On peut seulement rendre la copie
**visible**, **attribuable** et **prouvable**, et donc risquée pour celui qui la fait.

## 2. Les menaces

### 2.1 Qui republie, et pour quel gain

| # | Qui | Ce qu'il fait | Son gain |
|---|---|---|---|
| M1 | un abonné ordinaire | déclare une « base » sur un réseau qui **rémunère les bases** (réseaux à jetons ; Onocoy et GEODNET fonctionneraient ainsi : **non vérifié**, cité de mémoire) et y pousse le flux d'une base du hub | des jetons ou de l'argent, sans antenne ni récepteur : c'est le sens premier de « minage » |
| M2 | un abonné ordinaire | pousse la copie **sur notre propre hub**, comme sa base à lui | le statut de contributeur et ce qui va avec (accès gratuit, quotas plus larges, place sur la carte) |
| M3 | un revendeur | sert la copie à ses propres clients par son caster | un service payant bâti sur les bases des autres |
| M4 | un « bon samaritain » | republie sur un caster communautaire pour « rendre service » | aucun gain en argent ; mais la base apparaît sous un autre nom, sans l'accord de son propriétaire |
| M5 | un compte volé ou prêté | quelqu'un d'autre que le titulaire fait l'une des choses ci-dessus | les mêmes ; le titulaire est honnête : **premier risque de faux positif** |

Ce qui **n'est pas** une menace et ne doit jamais être traité comme tel : le propriétaire d'une
base qui envoie **son propre flux** à plusieurs casters (le nôtre, Centipède, un autre). C'est son
droit, et c'est courant.

### 2.2 Comment il s'y prend (du plus simple au plus difficile à voir)

| Niveau | Méthode | Ce qui reste de l'original |
|---|---|---|
| N1 | relais tel quel : un client NTRIP d'un côté, un envoi NTRIP de l'autre | tout, à l'octet près, avec un retard d'une fraction de seconde à quelques secondes |
| N2 | relais avec retouches d'en-tête : numéro de station changé, position de la base (messages 1005/1006) décalée, description (1033) changée, messages retirés | toutes les mesures, mais plus les mêmes octets |
| N3 | décodage puis réencodage : MSM7 vers MSM4, une mesure sur cinq, constellations retirées | les mesures, arrondies et éclaircies |
| N4 | mesures retouchées : même décalage d'horloge ajouté à tous les satellites, léger bruit ajouté | les mesures, à un décalage commun près |
| N5 | fusion : la copie nourrit un calcul de réseau (base virtuelle) et c'est le résultat qui est publié | presque rien de reconnaissable |

La plupart des cas attendus sont N1 et N2 : ils ne demandent qu'un outil de relais courant et dix
minutes. N5 demande un vrai savoir-faire et ne se voit par aucune des trois idées ; il reste hors
de portée de cette note, et c'est écrit tel quel (§ 7).

### 2.3 Ce que le mineur ne peut pas faire

- Recevoir sa copie **avant** que l'original soit passé par le hub (sauf si la base publie aussi
  ailleurs et qu'il se sert là-bas : § 5.3).
- Produire des mesures qui ne ressemblent pas à l'original : deux récepteurs différents, même
  branchés sur la même antenne, ne donnent jamais les mêmes mesures (horloge et bruit propres à
  chacun). C'est ce qui rend la détection possible (§ 5).

## 3. Ce qui existe déjà

Relevé fait dans la documentation seulement pour le caster (dépôt `caster`, dossiers
`docs/contrats/` et `docs/extensions/`) ; le code du caster n'a pas été lu.

### 3.1 Dans le caster C

| Ce qui existe | Où c'est décrit | Ce que ça apporte ici | Ce qui manque |
|---|---|---|---|
| Comptes des rovers, droits par point de montage ou groupe, **plafond de sessions par compte** | `docs/extensions/acces.md` § 2 | un compte ne peut pas ouvrir plus de sessions que prévu ; on sait quel compte lit quelle base | rien n'empêche une session légitime d'être recopiée |
| Historique des connexions (CSV : début, fin, rôle, point de montage, base servie, compte, adresse, octets) | `docs/extensions/historique-gelf.md` § 1 | retrouver après coup qui lisait une base à une heure donnée | compte et adresse y sont **en clair** : à ne pas recopier dans les constats (§ 8) |
| Événements `source.up`, `rover.connect`…, compte et adresse en **empreinte à clé** (HMAC-SHA-256), clé changée tous les 182 jours, empreinte de preuve | `docs/contrats/evenements.md` § 4 et § 5 | le modèle à reprendre pour désigner un compte sans l'écrire | aucun événement ne parle du contenu d'un flux |
| Conservation 6 mois (182 jours) à borne stricte, support par support | `docs/contrats/journaux.md` § 6 et § 6.1 | la règle de purge à reprendre telle quelle | — |
| Filtres RTCM par point de montage (`rtcm_filter`, MSM7 vers MSM4) et filtres en module WebAssembly (réécriture de 1005/1006 au banc) | `docs/contrats/rtcm-filtre.md`, `docs/extensions/wasm-moteur.md` | le caster sait déjà changer une trame et recalculer son CRC | le filtre vaut **par point de montage**, pas par rover : une marque par compte demande un nouveau point d'accroche |
| Relais amont (une base tirée d'un autre caster), avec garde contre les boucles | `docs/extensions/relais-amont.md` | un **doublon voulu** par l'exploitant : à mettre dans la liste des doublons permis (§ 6) | — |
| TLS des écoutes | `docs/contrats/caster-yaml.md` § TLS | personne n'écoute le flux en route | TLS ne dit rien de ce que fait le destinataire une fois le flux reçu |

Constat : le caster sait **qui** lit **quoi** et **quand**, mais ne regarde pas **ce qui est dit**
dans les flux. Il ne peut donc pas voir qu'une source entrante est la copie d'une autre.

### 3.2 Dans le hub et la Station

Relevé fait dans `docs/` et dans le code du hub et de la Station, qui sont à nous
(`crates/hub`, `crates/station-core`, `c/rtkc-hub`). Les dossiers de la salle blanche n'ont
pas été ouverts.

**Origine de ce tableau : un sous-agent.** L'auteur de la note n'a recontrôlé à la main que les
lignes principales : le repérage des flux en double (constantes et alerte `qc:duplicate` dans
`sky.rs`, `gnss_qc.rs`, `qc_main.c`), les rovers anonymes par défaut (`R02-identite-acces.md`) et
les durées par défaut (`RETENTION_DAYS`, `HUB_ARCHIVE_DAYS`, plafond de sessions par adresse, dans
`config.rs`). **Toutes les autres lignes sont à relire avant de s'appuyer dessus.**

| Ce qui existe | Où | Ce que ça apporte ici | Ce qui manque |
|---|---|---|---|
| **Repérage des flux en double par le contrôle qualité** : la force du signal (C/N0) est comparée, satellite par satellite et signal par signal, entre les points de montage ; au moins 30 signaux communs, 80 % égaux au dixième de dB, trois fenêtres de suite ; alerte `qc:duplicate:<point de montage>` (« même récepteur derrière deux mountpoints ? ») | `crates/hub/src/sky.rs` (`DuplicateWatch`), `crates/hub/src/bin/gnss_qc.rs` ; hub C : `c/rtkc-hub/src/sky.c`, `qc_main.c` | **l'idée b existe déjà en partie** : une copie N1 ou N2 poussée chez nous lève déjà cette alerte | pensé pour une erreur de câblage, pas pour un mineur : ne dit pas lequel est l'original, ne fait aucun lien avec un compte, n'a pas de liste de doublons permis, et se trompe dès que le C/N0 est arrondi (MSM4 : pas de 1 dB) ou retouché ; ses seuils n'ont pas été mesurés contre des copies |
| Contrôle croisé de la Station (`same_receiver`), remonté au hub | `crates/station-core/src/crosscheck.rs` | même principe, entre les récepteurs d'une Station | local à une Station |
| Contrôle de la position déclarée (1005/1006) contre la référence | `crates/hub/src/qc.rs`, `watch.rs` | une copie dont la position a été décalée (N2) peut lever une alerte de position | ne compare pas deux flux |
| **Relais transformateur** du hub (`gnss_transform`) : lit un point de montage, réécrit la 1005, filtre ou espace des messages, republie sous un autre nom | `crates/hub/src/transform.rs`, `docs/rtcm-transformation.md` | c'est un **doublon voulu**, fait par nous : à exclure d'office (§ 7) ; le hub sait déjà réécrire une trame | il travaille par point de montage, pas par compte |
| Archive RTCM brute des bases, un fichier par heure, **éteinte par défaut** (`HUB_ARCHIVE_DAYS` = 0) | `crates/hub/src/archive.rs` | l'original à mettre en face d'une capture apportée après coup (§ 5.4) | éteinte par défaut : sans elle, seule la comparaison en direct est possible |
| Comptes des rovers : **anonymes par défaut** ; compte « appareil » (identifiants NTRIP propres, gardés en empreinte) ; le caster en service ne contrôle pas les rovers | `docs/contrat-api-rover/R02-identite-acces.md` | — | **sans compte vérifié par le caster, aucune marque par compte n'a de sens** : l'idée c suppose le contrôle des rovers du caster C (§ 3.1) allumé |
| Signalements par adresse : plus de 10 sessions d'une même adresse (« identifiants partagés »), plus de 30 connexions en 10 min ; informatifs, ne coupent rien | `crates/hub/src/rover_watch.rs` ; hub C : `poller.c` | un indice d'appoint (D4) | l'adresse n'est pas un critère d'accusation (§ 7) |
| Blocage par préfixe d'adresse, avec journal de modération | table `ip_blocks`, `moderation_log` | le moyen d'agir **après** une décision humaine | — |
| Table des sessions (point de montage, adresse, durée, octets, empreinte de l'utilisateur) | migrations `0001`, `0020` | savoir quel appareil lisait quelle base | gardée **30 jours** aujourd'hui (`RETENTION_DAYS`), pas 6 mois |
| Signature **Ed25519** des mises à jour de la Station, avec changement de clé à double signature | `docs/contrat-api/17-mises-a-jour.md` | le savoir-faire (schéma, rotation) existe et peut être repris | c'est le **hub** qui signe, pas la Station |
| Appairage Station ↔ hub : clés Ed25519 **jetables** le temps de la demande, puis jeton `st1` ; la Station épingle l'autorité de certification du hub ; pas de certificat client | `docs/contrat-api/20-appairage.md`, `02-authentification.md`, `13-transport.md` | le moment naturel pour enregistrer une clé publique durable de la Station | **la Station n'a aujourd'hui aucune clé de signature durable**, et ne signe aucune trame |
| Conditions d'usage | maquette `docs/maquettes/hub/textes-legaux.html` (titres sans texte) | — | **aucun texte n'interdit aujourd'hui de republier un flux** |
| Convention des réglages (onglets, aide, choix recommandé, « Prendre les choix recommandés ») | maquettes du back-office (`docs/maquettes/hub/`) | la forme à suivre pour l'onglet du § 9 | — |

Constats :

1. L'idée b n'est pas à inventer : il faut **mesurer et durcir** le repérage qui existe (seuils,
   original ou copie, doublons permis, lien avec un compte), puis lui ajouter la comparaison des
   mesures pour les copies réencodées.
2. Les idées a et c n'ont **aucun début** : pas de clé durable sur la Station, pas de flux propre à
   un compte, et par défaut pas de compte du tout pour les rovers.
3. Les durées de conservation du hub (30 jours pour les sessions, 24 heures pour les positions) sont
   aujourd'hui **plus courtes** que les 6 mois : un constat anti-minage ne doit pas servir à garder
   plus longtemps ce que le hub efface déjà (§ 8).

## 4. Idée a : le flux signé par la Station

### 4.1 Le principe, et ce qu'il prouve vraiment

La Station (le programme qui lit le récepteur, sur le Raspberry Pi) ajoute à ce qu'elle envoie une
**signature** faite avec une clé privée qui ne quitte pas la Station. Qui connaît la clé publique
peut vérifier que la donnée vient bien de cette Station et n'a pas été changée.

Remarque : le récepteur GNSS lui-même ne signe pas ses messages RTCM (aucun des récepteurs utilisés ne le
proposerait : **non vérifié**, à contrôler modèle par modèle). C'est donc la Station qui
signe, juste après le récepteur.

| La signature prouve | La signature ne prouve pas, n'empêche pas |
|---|---|
| l'origine : « ces mesures sortent de la Station X » | **la copie** : le mineur peut recopier la signature avec le flux |
| l'intégrité : rien n'a été changé en route | **qui a copié** : la signature est la même pour tous les lecteurs |
| qu'une source qui pousse chez nous un flux signé par une **autre** Station n'en est pas l'auteur (M2, N1) | rien, si le mineur **retire** la signature : il reste un flux non signé, comme il en existe beaucoup |
| devant un tiers, qu'une copie trouvée ailleurs **avec** sa signature vient de notre Station | l'heure d'émission, si la signature ne couvre pas l'heure GNSS |

La signature est donc surtout une **preuve d'origine** et un moyen de **départager** deux flux
semblables (lequel est l'original). Seule, elle n'arrête pas le minage.

### 4.2 Options

Aucun algorithme n'est inventé ici : uniquement des schémas normalisés, disponibles dans
OpenSSL 3 (bibliothèque déjà admise, donc aucune bibliothèque de plus).

**Quel schéma**

| Option | Référence | Pour | Contre |
|---|---|---|---|
| S1. Signature **Ed25519** | RFC 8032 ; FIPS 186-5 | 64 octets par signature ; rapide sur Raspberry Pi ; n'importe qui vérifie avec la clé publique | une clé privée à garder sur chaque Station |
| S2. Signature **ECDSA P-256** | FIPS 186-5 | même service ; mieux connue des puces de sécurité (élément sécurisé, TPM) | plus lente, plus délicate à bien employer (aléa de signature) |
| S3. Sceau à clé partagée **HMAC-SHA-256** | RFC 2104, FIPS 198-1 | le plus simple ; la Station et le hub partagent déjà un secret d'appairage | seul le hub peut vérifier ; ne prouve rien à un tiers (le hub pourrait avoir fait le sceau lui-même) |
| S4. Authentification de diffusion **TESLA** | RFC 4082 (le principe employé par Galileo OSNMA) | très peu d'octets par message, vérifiable par les rovers | demande une horloge commune et une clé révélée avec retard : complexe ; à ne regarder que si les rovers doivent vérifier eux-mêmes |

**Ce qui est signé.** Signer chaque trame coûterait 64 octets par trame. L'option raisonnable :
une signature **par seconde de mesures** (par époque), sur l'empreinte SHA-256 de toutes les
trames de l'époque, plus l'identité de la Station et l'heure GNSS de l'époque. Ordre de grandeur :
moins de 100 octets par seconde et par flux, une signature par seconde (négligeable pour un
Raspberry Pi ; à mesurer, § 10).

**Où voyage la signature**

| Option | Pour | Contre |
|---|---|---|
| V1. **À côté du flux**, sur la liaison Station → hub qui existe déjà | ne change pas un octet du flux RTCM : aucun risque pour les rovers ni pour les autres casters | la preuve ne va pas plus loin que le hub |
| V2. **Dans le flux**, dans un message RTCM propriétaire | la preuve voyage avec le flux, jusque chez un tiers | les numéros de messages propriétaires (4001 à 4095) seraient **attribués par RTCM** à des organismes (**non vérifié**, cité de mémoire) : nous n'en avons pas, et on n'en emprunte pas ; un rover ou un caster peut mal réagir à un message inconnu (à essayer sur du vrai matériel) ; la marque par compte (§ 6) casse la signature si elle touche aux trames signées |
| V3. **Un second point de montage** qui ne porte que les signatures (`BASE1` et sa jumelle de signatures) | le flux RTCM reste intact ; un tiers peut vérifier s'il lit les deux | deux flux à tenir synchronisés ; le mineur ne recopie évidemment pas le second |

**Où est gardée la clé privée de la Station**

| Option | Pour | Contre |
|---|---|---|
| K1. Fichier lisible par le seul compte de la Station (droits 0600), jamais dans Git ni dans une sauvegarde envoyée au hub | simple, aucun matériel | qui vole la carte SD vole la clé |
| K2. Puce de sécurité (élément sécurisé ou TPM) sur le Raspberry Pi | la clé ne peut pas être extraite | matériel en plus sur chaque Station, P-256 plutôt qu'Ed25519 |

La clé publique de chaque Station serait enregistrée par le hub à l'appairage, et remplaçable
(Station changée, carte SD refaite) par une action de l'administrateur, journalisée.

### 4.3 Coûts et limites

- Coût : Station C (signer), hub C ou caster C (vérifier), un écran de réglage, la gestion du
  changement de clé. Aucun coût pour les rovers avec V1.
- Les bases qui n'ont pas notre Station (RTKBase, récepteur seul, autre logiciel) **ne signent
  pas** : la signature ne peut donc jamais être exigée de tous sans exclure ces bases. Elle
  resterait un « plus » : « flux d'origine prouvée ».
- Une Station compromise signe ce qu'on lui fait signer.
- Limite de fond, répétée : la signature ne dit pas **qui** a copié et se retire en une ligne de
  programme.

## 5. Idée b : repérer les flux déjà vus

### 5.1 Le principe

Le hub (ou le caster) compare les flux **entrants** entre eux. Si deux sources envoient les mêmes
mesures, l'une est la copie de l'autre, ou les deux viennent du même récepteur. Cela ne change
rien aux flux, ne demande rien aux Stations ni aux rovers, et peut tourner en **simple
observation**.

Le contrôle qualité du hub le fait déjà en partie (§ 3.2) : il compare la force du signal entre
points de montage. Les options ci-dessous partent de là : D0 est ce qui existe.

Ce que cette idée voit : M2 (copie poussée chez nous), et le cas « copie trouvée ailleurs » quand
une personne apporte une capture (§ 5.4). Elle ne voit pas, seule, ce qui se passe sur un caster
extérieur.

### 5.2 Options de comparaison

| Option | Ce qui est comparé | Voit | Ne voit pas | Coût |
|---|---|---|---|---|
| D0. **Force du signal égale** (ce qui existe : alerte `qc:duplicate`) | le C/N0 de chaque signal, au dixième de dB, par fenêtres | N1, N2 | N3 (le MSM4 arrondirait le C/N0 au dB, **non vérifié** : deux vrais récepteurs peuvent alors paraître égaux, et une copie paraître différente), N4 | nul : déjà en service |
| D1. **Empreinte des trames** | SHA-256 (tronqué) de chaque trame de mesures, gardée quelques dizaines de secondes en mémoire, par base | N1 | N2 et au-delà (un seul champ changé change l'empreinte) | très faible : un calcul d'empreinte par trame, une petite table en mémoire |
| D2. **Empreinte des mesures** | la trame est décodée ; on compare, satellite par satellite et pour la même époque, la pseudo-distance et la phase, sans regarder le numéro de station ni la position de la base | N1, N2, N3 (aux arrondis du MSM4 près, sur les époques communes) | N4, N5 | moyen : décodage MSM de chaque source (le hub sait déjà décoder le RTCM pour son contrôle qualité : voir § 3.2) |
| D3. **Différences entre deux flux** | pour deux flux candidats, la différence des mesures satellite par satellite : entre un original et sa copie décalée, elle est **la même pour tous les satellites**, au millimètre ; entre deux vrais récepteurs, elle varie d'un satellite à l'autre (bruit, trajets multiples) | N1 à N4 | N5 | plus élevé : à ne lancer que sur les paires déjà suspectes (même zone, même liste de satellites), jamais sur toutes les paires |
| D4. **Indices de comportement** d'un compte lecteur | session ouverte jour et nuit sur une seule base, sans position ou avec une position qui ne bouge jamais, lecture depuis un hébergeur | rien avec certitude | — | faible, mais **beaucoup de comptes honnêtes** se comportent ainsi (§ 7) |

D0 reste tel quel tant qu'il n'est pas mesuré. D1, D2 et D3 s'emboîtent : D1 partout, D2 sur les
bases proches l'une de l'autre, D3 sur les seules paires que D2 désigne. D4 n'est qu'un **indice
d'appoint** : jamais une alerte à lui seul.

### 5.3 Lequel des deux est l'original

- **L'ordre d'arrivée** : la copie arrive au hub après l'original, puisqu'elle en sort. C'est un
  indice fort, pas une preuve : si la base publie aussi sur un autre caster et que le mineur se
  sert là-bas, la copie peut arriver chez nous par un chemin plus court que l'original.
- **Le chemin** : l'un des deux flux arrive par une Station appairée, l'autre par un simple envoi
  NTRIP.
- **Le lecteur** : au moment des faits, un compte lisait l'original (historique du caster) ; si ce
  compte est aussi celui qui pousse l'autre flux, le lien est fait.
- **La signature** (idée a), quand elle existe : elle tranche.

### 5.4 Copie trouvée ailleurs

Le hub ne va pas chercher lui-même sur d'autres casters : la règle du projet est de ne jamais se
connecter à un caster extérieur (crtk.net en lecture seule, 8 flux au plus, sous conditions). La
seule voie prévue ici : **une personne** (le propriétaire, ou le propriétaire d'une base qui a un
doute) fournit une **capture** du flux suspect, obtenue de son côté dans le respect des conditions
du caster concerné ; un outil hors ligne la compare aux mesures de la base pour la même période
(D2, D3) et, si une marque est en place, cherche à quel compte elle correspond (§ 6).

Cela demande d'avoir encore les mesures de la base pour cette période (§ 3.2 : enregistrements
RINEX quand ils existent). Sans elles, seule la comparaison **en direct** est possible.

### 5.5 Coûts et limites

- Mémoire : une fenêtre glissante de quelques dizaines de secondes d'empreintes par base. Rien
  n'est écrit sur disque tant qu'il n'y a pas de constat.
- Calcul : à mesurer (§ 10) ; D3 borné par un nombre maximal de paires étudiées à la fois.
- Ne voit pas N5, ni un mineur qui republie seulement à l'extérieur (sauf capture apportée).
- Les points de montage virtuels (NEAR, VBS) sont fabriqués par nous : ils sont exclus de la
  comparaison comme « sources », mais restent des cibles possibles de minage (un flux virtuel
  recopié ne ressemble à aucune base réelle : seule la marque peut le suivre).

## 6. Idée c : une marque propre à chaque compte

### 6.1 Le principe

Le flux servi à chaque compte porte une **petite différence** que seul le hub sait lire. Si une
copie est retrouvée, la différence dit de quel compte elle vient. C'est la seule des trois idées
qui répond à « **qui** a copié ? ».

Règle de construction commune à toutes les options : la marque d'un compte à un instant donné est
**calculée**, jamais tirée au hasard ni stockée : `marque = HMAC-SHA-256(clé de marque, pseudonyme
du compte, base, tranche de temps)` (RFC 2104 ; dérivation de clés possible par HKDF, RFC 5869).
Conséquences : rien à journaliser à chaque session, aucune table « compte → marque » à protéger,
et l'effacement de la clé rend les anciennes marques illisibles pour tout le monde (§ 8).

### 6.2 Options

| Option | Où est la marque | Effet sur le rover | Résiste à | S'efface par | Coût pour le caster |
|---|---|---|---|---|---|
| C1. **Champs d'en-tête** | numéro de station (12 bits) des trames, champs de description (1033), texte (1029) | aucun sur le calcul (ce ne sont pas des mesures) ; à vérifier : certains rovers suivent le numéro de station et se réinitialisent s'il change en cours de session, donc **fixe pendant une session** | N1 | N2 (réécrire le numéro de station suffit) | une réécriture de quelques bits et un CRC-24Q par trame et par rover |
| C2. **Rythme des messages lents** | l'instant où partent les messages peu fréquents (1005/1006, 1033, éphémérides), décalé selon le compte | aucun (les messages arrivent tous, un peu plus tôt ou plus tard) | N1, N2 | N3 (un réencodeur refait son propre rythme) | faible ; mais il faut observer longtemps (dizaines de minutes) pour lire la marque |
| C3. **Bits faibles de champs qui ne servent pas au positionnement** | force du signal (C/N0, pas de 1/16 dB-Hz en MSM7, **non vérifié**) ou vitesse de phase (Doppler, pas de 0,1 mm/s, **non vérifié**) | très faible en principe : la force du signal sert parfois à pondérer les mesures, jamais directement à la position ; **à prouver par la mesure** | N1, N2 | N3 (le MSM4 n'aurait ni Doppler ni C/N0 fin, **non vérifié**) | réécriture de champs au milieu de la trame, par rover : plus lourd que C1 |
| C4. **Bits faibles des mesures** | pseudo-distance (un pas de MSM4 vaudrait environ 1,8 cm, **non vérifié**, très en dessous du bruit de code) ; **jamais la phase** | à prouver par la mesure (protocole du § 4 ter d'`AGENTS.md`) ; c'est **changer les données** servies aux abonnés | N1, N2, N3 | N4 (bruit ajouté) et N5 ; l'entente de deux comptes qui comparent leurs flux | le plus lourd ; touche à la qualité du service |

(**Non vérifié** : tous les pas de quantification de ce tableau et le contenu des messages MSM4 et
MSM7 sont cités de mémoire. Ils sont à contrôler dans la norme RTCM 3 avant toute étude.)

**Entente entre comptes.** Deux comptes qui comparent ce qu'ils reçoivent voient où les flux
diffèrent et peuvent effacer la marque à ces endroits. Il existe des codes faits pour y résister
(Boneh et Shaw, 1998 ; Tardos, 2003), mais leur longueur grandit vite avec le nombre de complices
prévus. À citer comme piste, pas à construire au départ : le mineur attendu est seul.

**Lecture de la marque.** La plus sûre est la lecture **par comparaison** : on met la copie en
face de l'original (en direct, ou sur enregistrement), on relève les différences, et on calcule
pour chaque compte qui lisait la base à ce moment-là la marque qu'il aurait dû recevoir. Le
résultat est un **score par compte**, avec une probabilité d'erreur calculable (§ 7).

### 6.3 Coûts et limites

- **Il faut d'abord des comptes.** Les rovers sont anonymes par défaut et le caster en service ne
  les contrôle pas (§ 3.2). La marque suppose le caster C avec son contrôle des rovers allumé, et
  ne vaut que pour les comptes ainsi vérifiés : un flux servi sans compte ne peut pas être marqué.
- **Le flux n'est plus le même pour tous.** Aujourd'hui le caster envoie les mêmes octets à tous
  les rovers d'une base ; avec une marque, chaque rover marqué a ses propres trames (réécriture et
  CRC par rover). L'objectif « 10 000 rovers sur Raspberry Pi » du caster doit être **remesuré**
  avec la marque allumée (§ 10) ; il faut un point d'accroche **par session** que les filtres
  actuels (par point de montage) n'offrent pas.
- **Signature et marque se gênent** : une trame marquée n'est plus la trame signée par la Station.
  D'où la recommandation de garder la signature **à côté du flux** (V1), au moins au départ.
- **Données personnelles : mêmes règles que le reste, rappelées ici.** La marque désigne un
  compte : c'est une donnée personnelle. Tout ce qu'elle fait garder (constats, résultats d'une
  lecture de marque, captures étudiées) est conservé **6 mois au plus (182 jours)**, avec une
  **purge à borne stricte** : rien ne vit plus longtemps que la durée réglée, et la clé de marque
  est changée puis effacée au même rythme. **Aucun identifiant dans les journaux** : ni nom de
  compte, ni adresse IP, ni position, ni la marque elle-même ; un compte n'y figure que sous son
  pseudonyme à clé. Détail au § 8.
- **Transparence** : une marque liée à un compte est une donnée personnelle (§ 8) ; elle doit être
  annoncée dans les conditions d'usage et la politique de confidentialité. L'annoncer a aussi un
  effet dissuasif.
- C1 et C2 n'arrêtent qu'un mineur qui ne se méfie pas. C'est pourtant le cas le plus probable
  (N1), et ces deux options ne touchent à aucune mesure.
- Aucune marque ne survit à N5.

## 7. Faux positifs : un compte honnête accusé à tort

C'est le risque principal de tout le sujet. Une accusation fausse coûte plus cher qu'un minage
manqué.

### 7.1 Les cas honnêtes qui ressemblent à du minage

| Cas honnête | Ce qu'on verrait | Comment l'éviter |
|---|---|---|
| La même Station publie sur deux points de montage (entrée de secours, changement de nom, essai) | deux flux identiques | même propriétaire des deux bases : jamais un constat ; liste des doublons permis |
| Un relais amont du caster ou un relais transformateur du hub, réglés par l'exploitant | deux flux identiques ou presque | les relais de la configuration sont exclus d'office |
| Une Station en mode pro : plusieurs récepteurs sur **la même antenne** | flux très proches (mêmes satellites, même position) | ce ne sont **pas** les mêmes mesures (horloge et bruit différents) : le critère doit être l'égalité, pas la ressemblance ; cas à mettre dans le jeu d'épreuve (§ 10) |
| Deux bases voisines, ou sur le même toit | mêmes satellites, positions proches | idem : mesures différentes |
| Le propriétaire d'une base a aussi un compte rover et lit sa propre base | le « lecteur » et la « source » sont liés | même propriétaire : jamais un constat |
| Un rover fixe (surveillance d'ouvrage, station météo, essai d'endurance) lit une base jour et nuit depuis un hébergeur | l'indice D4 | D4 n'est jamais un constat à lui seul |
| La base publie aussi ailleurs, et quelqu'un la republie chez nous depuis cet autre caster | une vraie copie, mais **aucun de nos comptes** n'en est la source | ne jamais conclure « le lecteur présent est le mineur » sans le lien du § 5.3 ou une marque lue |
| Compte volé ou prêté (M5) | la marque désigne le compte, pas la personne | le constat dit « ce compte a servi de source », jamais « cette personne a copié » |
| Plusieurs comptes derrière la même adresse (entreprise, opérateur mobile) | même adresse que le mineur | l'adresse n'est jamais un critère d'accusation |

### 7.2 Règles proposées

1. **Égalité, pas ressemblance.** Un constat demande des mesures égales (au pas de quantification
   près, ou à un décalage commun à tous les satellites près), tenues pendant une durée minimale
   (proposition : 10 minutes), pas un simple air de famille.
2. **Deux preuves indépendantes** avant toute alerte « mineur probable » : par exemple contenu
   égal (D2/D3) **et** lien avec un compte (marque lue, ou même titulaire des deux côtés).
3. **Seuil chiffré pour la marque**, écrit avant la mesure : la probabilité qu'un compte innocent
   atteigne le score d'alerte, tous comptes confondus, doit rester sous une borne fixée d'avance
   (proposition : moins d'une chance sur un milliard par lecture). C'est un calcul classique
   (loi binomiale) : il fixe le nombre de bits de marque à observer, donc la durée de capture
   nécessaire.
4. **Aucune sanction automatique.** Le système produit des constats ; une personne décide. Pas de
   coupure, pas de bannissement, pas de message au compte sans action de l'administrateur.
5. **Mode observation d'abord** : pendant toute la mise au point, les constats ne sont visibles
   que de l'administrateur et ne déclenchent rien.
6. **Liste des doublons permis**, tenue dans le back-office (paires de bases, relais, bases d'un
   même propriétaire), chaque ajout journalisé.
7. **Vocabulaire des écrans et des journaux** : « flux en double », « compte source probable »,
   avec le score et ce qui l'explique ; jamais « fraude » ni « voleur ».
8. **Droit de réponse** : avant toute décision, le titulaire du compte est entendu (le compte a pu
   être volé).

## 8. Données personnelles

| Donnée | Personnelle ? | Proposition |
|---|---|---|
| Empreintes de trames et de mesures (D1, D2) | non (ce sont des mesures de satellites) | en mémoire seulement, fenêtre de quelques dizaines de secondes, jamais sur disque |
| Constat « flux en double » | oui dès qu'il nomme une base d'un particulier ou un compte | une ligne : heure, les deux points de montage, durée, score, méthode ; le compte sous **pseudonyme à clé** (même principe que les événements du caster) ; **ni adresse IP, ni position, ni nom, ni mot de passe**, ni dans le constat ni dans les journaux |
| Marque d'un compte | oui (elle désigne un compte) | jamais stockée : recalculée à la demande à partir de la clé de marque |
| Clé de marque, clé des pseudonymes | secrets | hors de Git, hors des journaux, hors des sauvegardes ; fichier aux droits 0600 ; effacées de la mémoire après usage ; changées tous les 182 jours |
| Clé privée de signature d'une Station | secret (pas une donnée personnelle) | reste sur la Station (§ 4.2) |
| Capture d'un flux suspect apportée par une personne | peut l'être (elle porte une marque) | gardée le temps de l'étude, 182 jours au plus, jamais commitée |

**Conservation : 6 mois, purge à borne stricte.** Même règle que le caster : 182 jours, et aucune
ligne ne vit plus longtemps que la valeur réglée (un constat est daté à la seconde et purgé sur son
âge réel, pas sur le jour de son fichier). La durée est réglable **vers le bas seulement** depuis
le back-office. Les limites connues sont les mêmes que pour le caster et doivent être écrites :
machine arrêtée (la purge attend le redémarrage), copies dans les sauvegardes et dans les
collecteurs extérieurs, qui ont leur propre durée à régler.

**Pas de conservation par la bande.** Le hub efface aujourd'hui les sessions après 30 jours et
les positions après 24 heures (§ 3.2). Un constat ne recopie donc ni adresse ni position, et ne
garde que le pseudonyme du compte : il ne doit pas devenir un moyen de garder six mois ce que le
hub efface en un. L'archive RTCM des bases (éteinte par défaut) ne contient que des mesures de
satellites ; l'allumer pour pouvoir étudier une capture après coup reste un réglage à part.

**Lien entre purge et preuve.** Quand la clé de marque est changée et l'ancienne effacée, plus
personne ne peut relier une ancienne capture à un compte. C'est voulu : cela borne dans le temps
ce que le système permet de savoir sur quelqu'un. Un dossier ouvert (constat que l'administrateur
a décidé d'instruire) est une décision humaine, tracée, qui sort de la purge automatique : à
encadrer par le propriétaire (§ 11, décision 9).

**Information des utilisateurs** : conditions d'usage et politique de confidentialité disent que
les flux peuvent être comparés entre eux et porter une marque propre au compte, pourquoi, et
combien de temps les constats sont gardés. Le réglage rappelle à l'administrateur de le faire,
comme pour les autres conservations (règle du 10/11/2026).

## 9. Réglages dans le back-office

Tout est **éteint par défaut**. Proposition : un onglet « Anti-minage » (dans la partie sécurité
ou modération du back-office), dans la forme des maquettes du hub : pour chaque réglage une aide
en une phrase et le choix recommandé marqué avec sa raison. Servi par le hub C seulement (aucune
fonction nouvelle en Rust).

| Réglage | Choix | Défaut | Recommandé, et pourquoi |
|---|---|---|---|
| Repérage des flux en double | éteint / observation / alerte | éteint | **observation** : ne change aucun flux, n'accuse personne, et dit d'abord si le problème existe |
| Méthode de comparaison | trames (D1) / mesures (D2) / mesures et différences (D3) | — | **mesures (D2)** : voit aussi les copies retouchées ; D3 seulement sur les paires désignées |
| Durée minimale avant un constat | 1 à 60 min | — | **10 min** : écarte les coïncidences et les essais de courte durée |
| Doublons permis | liste de paires de bases, relais, « bases du même propriétaire » | relais et même propriétaire : permis | **garder ces deux exclusions** : ce sont les faux positifs les plus sûrs |
| Indices de comportement (D4) | éteint / affiché à côté d'un constat | éteint | **éteint** tant que D1 à D3 ne sont pas mesurés : trop de comptes honnêtes y ressemblent |
| Signature de la Station | éteinte / vérifiée, sans refus / exigée pour les Stations appairées | éteinte | **vérifiée, sans refus** : on apprend sans rien casser ; « exigée » seulement après un mois sans erreur |
| Archive des flux des bases, pour étudier une capture après coup | éteinte / 1 à 182 jours (réglage `HUB_ARCHIVE_DAYS` qui existe) | éteinte | **éteinte** au départ : la comparaison en direct suffit à l'étape 1 ; à allumer (quelques jours) seulement si l'étape 5 est décidée, car elle coûte du disque |
| Marque par compte | éteinte / en-tête (C1) ; seul choix proposé (décision du 08/12/2026 : C2, C3 et C4 écartées) | éteinte | **en-tête (C1)**, après l'étape 1 : ne touche à aucune mesure |
| Comptes ou groupes marqués | tous / liste | — | **tous** : une marque qui ne vise que certains comptes les désigne déjà comme suspects |
| Action automatique sur un constat | aucune (seul choix proposé au départ) | aucune | **aucune** : une personne décide (§ 7.2) |
| Qui est prévenu d'un constat | administrateurs choisis | personne | **un seul administrateur** : un constat est une donnée sensible |
| Conservation des constats | 1 à 182 jours | 182 | **182** : la règle commune des 6 mois ; jamais plus |
| Changement des clés (marque, pseudonymes) | automatique tous les 182 jours ; bouton « changer maintenant » | automatique | **automatique** : c'est ce qui borne la conservation |

Chaque changement de réglage est journalisé (qui, quand, ancienne et nouvelle valeur). Éteindre
une fonction efface ce qu'elle avait gardé (constats, clés), après confirmation.

## 10. Plan en étapes, avec les critères écrits avant la mesure

Chaque étape est une PR (ou une courte suite de PR), éteinte par défaut, et suit le § 4 ter
d'`AGENTS.md` : **le protocole et les seuils sont commités seuls, avant la première mesure
d'épreuve** ; les seuils sont gelés ; l'épreuve est lancée une seule fois sur des données jamais vues. Tous les
essais se font sur 127.0.0.1, avec des comptes et des clés d'essai visiblement factices.

**Seuils : à fixer après l'observation de l'étape 1** (décision du propriétaire du 08/12/2026).
Aucun seuil n'est confirmé aujourd'hui. Les chiffres des tableaux ci-dessous sont de simples
**pistes**, gardées pour montrer la forme des critères ; ils ne valent pas engagement. L'ordre
est donc : observer d'abord (étape 1, sans seuil ni alerte), fixer ensuite les seuils au vu de
ce qui a été observé, les geler par un commit « gel : », et seulement alors lancer l'épreuve.

**Étape 0 — décisions et texte (aucun code).** Décisions du § 11 ; clause des conditions d'usage
qui interdit de republier un flux sans l'accord du propriétaire de la base ; paragraphe de la
politique de confidentialité. Critère : texte approuvé par le propriétaire.

**Étape 1 — repérage des flux en double, en observation (idée b : D0 mesuré, puis D1, D2, D3).**
On commence par passer le repérage **qui existe** (D0) au même jeu d'épreuve, sans le changer :
ses résultats sont la ligne de départ, écrite telle quelle, bonne ou mauvaise.

| Critère | Piste (non confirmée : à fixer après l'observation de l'étape 1) |
|---|---|
| Copie telle quelle (N1), retard de 0 à 10 s | repérée dans 100 % des cas, en moins de 60 s |
| Copie retouchée (N2 : numéro de station, 1005/1006, 1033) | repérée dans 100 % des cas, en moins de 2 min |
| Copie réencodée (N3 : MSM7 vers MSM4, une époque sur cinq) | repérée dans au moins 95 % des cas, en moins de 10 min |
| Copie décalée (N4 : décalage d'horloge commun) | repérée dans au moins 90 % des cas, en moins de 10 min |
| Faux constats sur des paires de **vrais récepteurs différents** (dont au moins un cas « même antenne » et un cas « bases à moins de 1 km »), sur au moins 1 000 heures-paires de données publiques | **0**, et la borne haute de l'intervalle de confiance à 95 % est écrite (avec 0 sur 1 000 : moins de 0,3 %) ; résultat donné par paire, sans moyenne qui cache un mauvais cas |
| Doublons permis (relais, même propriétaire) | 0 constat |
| Coût au hub, 2 000 bases à 1 Hz | moins de 5 % d'un cœur, moins de 64 Kio de mémoire par base |
| Journaux et constats | 0 adresse IP, 0 position, 0 nom de compte en clair (essai automatique qui les cherche) |
| Purge | aucun constat de plus de la durée réglée après le passage de la purge (essai à l'horloge simulée, bornes N − 1, N, N + 1) |

**Étape 2 — signature de la Station, vérifiée sans refus (idée a : S1, V1, K1).**

| Critère | Piste (non confirmée : à fixer après l'observation de l'étape 1) |
|---|---|
| Époque altérée (un bit changé, trame retirée, trame ajoutée, époque rejouée) | refusée dans 100 % des cas d'essai |
| Époque intacte | 0 refus sur 24 h de flux en boucle |
| Octets ajoutés à la liaison Station → hub | moins de 100 octets par seconde et par flux |
| Calcul sur Raspberry Pi 4 | moins de 1 % d'un cœur par flux à 1 Hz |
| Retard ajouté au flux | 0 (la signature voyage à côté ; le flux n'attend pas) |
| Flux RTCM vu par les rovers | identique à l'octet, signature allumée ou éteinte |
| Clé privée | absente de tout journal, de toute sauvegarde envoyée au hub, de la mémoire après usage (essai de la mémoire) |

Non prouvable sans vrai matériel : la tenue sur une Station réelle pendant plusieurs semaines.

**Étape 3 — marque d'en-tête (idée c : C1 seulement).** Jamais avant l'étape 1. Lancée seulement si l'étape 1 a
montré que le minage existe, ou sur décision du propriétaire.

| Critère | Piste (non confirmée : à fixer après l'observation de l'étape 1) |
|---|---|
| Position calculée par les rovers d'essai (au moins trois moteurs de calcul différents) | identique, marque allumée ou éteinte (les mesures ne sont pas touchées) |
| Lecture de la marque sur une copie N1 | bon compte désigné dans 100 % des essais, en moins de 10 min de capture |
| Compte innocent désigné | probabilité calculée inférieure à une sur un milliard par lecture, et 0 cas sur le jeu d'épreuve |
| Charge du caster, marque allumée pour tous | objectif « 10 000 rovers » du caster tenu sur la même machine ; surcoût écrit |
| Rien de stocké par session | 0 ligne de journal ou de base créée par la marque |

Non prouvable sans vrai matériel : la réaction de chaque modèle de rover à un numéro de station
propre au compte.

**Étape 4 — marque dans les champs secondaires ou les mesures (C3, C4).** **Écartée par la
décision du 08/12/2026** (marque dans les champs d'en-tête seulement) ; gardée ici pour mémoire,
au cas où le propriétaire rouvrirait la question. Protocole complet du § 4 ter : jours de réglage et jours d'épreuve séparés, taux de
fixation, temps de première fixation et écart de position comparés avec et sans marque, fausses
fixations comptées par épisode avec intervalle de confiance, par tranche de distance. Piste
(non confirmée, à fixer après l'observation de l'étape 1) : aucune différence mesurable (écart de position inférieur à 1 mm en moyenne quadratique,
taux de fixation dans l'intervalle de confiance du cas sans marque, aucune fausse fixation de
plus).

**Étape 5 — outil hors ligne pour une capture apportée (§ 5.4).** Critères : ceux des étapes 1 et
3, sur fichier.

## 11. Décisions du propriétaire

Décisions 1, 2, 3 et 6 : **prises le 08/12/2026**. Les autres sont attendues ; la colonne donne
alors la recommandation de la note.

| # | Décision | Recommandation |
|---|---|---|
| 1 | Par quoi commencer | **Décidé (08/12/2026) : oui, l'idée b en observation d'abord** (étape 1). Elle ne change aucun flux, ne demande rien aux Stations ni aux rovers, et dit d'abord si le minage existe et combien. |
| 2 | Interdire la republication dans les conditions d'usage | **Décidé (08/12/2026) : oui, avec relecture par un juriste avant toute publication** (étape 0). Rien n'est publié avant cette relecture. |
| 3 | Sanction automatique | **Décidé (08/12/2026) : jamais.** Le système constate, une personne décide, le titulaire est entendu. |
| 4 | Signature : quel schéma, par où, clé gardée où | **Ed25519 (RFC 8032) par OpenSSL 3, à côté du flux (V1), clé en fichier protégé (K1).** Rien dans le flux RTCM tant qu'on n'a pas de numéro de message attribué. Puce de sécurité : plus tard, si le besoin est prouvé. |
| 5 | Signature exigée ou non | **Vérifiée sans refus.** L'exiger exclurait les bases qui n'ont pas notre Station. |
| 6 | Marque : jusqu'où | **Décidé (08/12/2026) : dans les champs d'en-tête seulement (C1), après l'étape 1.** Pas de marque dans le rythme, les champs secondaires ni les mesures (C2, C3, C4 écartées). |
| 7 | Dire aux utilisateurs que la marque et le repérage existent | **Oui.** C'est dû au titre des données personnelles, et c'est dissuasif. |
| 8 | Chercher des copies sur d'autres casters ou réseaux | **Non, pas par le hub.** Seulement une capture apportée par une personne, étudiée hors ligne. Toute autre recherche demande un accord explicite, au cas par cas. |
| 9 | Dossier ouvert sur un constat : gardé combien de temps au-delà des 6 mois | **À décider** ; proposition : le temps de l'instruction, avec une date de fin écrite à l'ouverture, et effacement à cette date. |
| 10 | Où vit le repérage : caster C ou hub C | **Dans le contrôle qualité du hub C**, là où vit déjà l'alerte `qc:duplicate` : c'est lui qui décode les flux. Le caster n'a rien à apprendre pour l'étape 1. |
| 11 | Seuils du § 10 | **À fixer après l'observation de l'étape 1** (demande du propriétaire du 08/12/2026). Aucun seuil n'est confirmé aujourd'hui. |
| 12 | Comptes des rovers | La marque (idée c) demande que chaque rover ait un compte vérifié par le caster. **À ne décider qu'avec l'étape 3** : c'est un changement visible pour tous les utilisateurs, bien plus lourd que la marque elle-même. |

## 12. Ce que cette note ne prouve pas

- Aucune mesure n'a été faite : tous les coûts sont des ordres de grandeur, tous les seuils des
  propositions.
- Le repérage qui existe (alerte `qc:duplicate`) n'a jamais été essayé contre une copie faite
  exprès : on ne sait pas ce qu'il voit ni ce qu'il manque.
- Le minage n'a pas été observé sur le hub : son existence et son ampleur sont inconnues (c'est
  l'objet de l'étape 1).
- **Non vérifié** : le fonctionnement des réseaux qui rémunèrent les bases (Onocoy, GEODNET), cité
  de mémoire.
- **Non vérifié** : les pas de quantification RTCM (MSM4, MSM7), le contenu de ces messages et la
  règle d'attribution des messages propriétaires 4001 à 4095, cités de mémoire.
- Le tableau du § 3.2 (hub et Station) vient d'un sous-agent ; seules ses lignes principales ont
  été recontrôlées à la main.
- La réaction des rovers à une marque d'en-tête, et celle des récepteurs à un message inconnu,
  ne se prouvent que sur du vrai matériel.
- La partie juridique (clause, valeur d'un constat comme preuve, durée d'un dossier ouvert) demande
  l'avis d'un juriste.
