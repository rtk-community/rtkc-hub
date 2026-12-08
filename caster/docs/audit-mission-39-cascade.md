# Mission 39 : choix de la source par rover, WebAssembly, MRTKLIB (audit en lecture seule)

Audit du 09/12/2026. **Aucun code n'a été écrit ni changé.** Rien n'a été lancé sur le serveur d'essai ni sur
la station d'essai, rien n'a été publié.

Code lu :
- le caster C, ce dépôt, commit `ba20fa0` ;
- le dépôt principal `rtk-community/rtkc-hub`, commit `a30a2f4` :
  - le **hub C** `c/rtkc-hub/` ;
  - la page du back-office `crates/hub/static/index.html` ;
  - les documents `docs/ppp-rtk/`, `docs/vbs/` (sans `vbs.md`) et `docs/evaluations/` ;
  - les fichiers de construction `deploy/docker/vbsd.Dockerfile` et `bench/mrtklib/Dockerfile`.

Le dépôt `rtk-community/Hub` est vide.

Non lus, comme demandé ou par la règle de salle blanche :
- les dossiers de l'ancien caster (`c_port/caster/` et ses copies du dépôt principal), `docs/variante/`,
  `docs/vbs.md`, `patches/vbsd*` ;
- le code source de PRIDE, de Ginan, de RTKLIB et de MRTKLIB.

Pour MRTKLIB, seuls ont été lus ses pages publiques (README, LICENSE, notices, notes de version,
documentation) et les noms de cibles et d'options de son `CMakeLists.txt`.

Les références de ce dépôt s'écrivent `src/…:ligne`. Celles du dépôt principal sont préfixées
`rtkc:`.

Repères pour la suite :
- **Prouvé** : lu dans le code, à la ligne citée.
- **Écrit seulement** : dit par un document, sans code.
- **Non prouvé** : supposé, ou non vérifié.

Aucun essai n'a été lancé pour cet audit. Les durées citées viennent des documents.

---

## 1. Choix de la source de corrections par rover

### 1.1 Réponse courte

- **Le hub C ne choisit rien.** C'est le **caster C** qui choisit, automatiquement, à partir des
  trames GGA du rover. Il ne choisit qu'entre **deux** sources : la **base la plus proche**
  (NEAR) et le **VBS**.
- **Le PPP-RTK n'est jamais choisi automatiquement.** Une base PPP-RTK est **écartée** du choix.
  Elle n'est servie qu'au rover qui la demande par son nom.
- La cascade « base proche → VBS → PPP-RTK → aucune source fiable » est **écrite seulement**.
  Ce texte est `rtkc:docs/ppp-rtk/conception-rovers-eloignes.md:34-37`, une note marquée
  « Aucun code » (`:3`).

### 1.2 Où est la logique (prouvé)

**Entrée et décision**
- Entrée : `near_gga()`, `src/ntrip/near.c:251-282`, à chaque GGA valide.
- Décision : `choisir()`, `src/ntrip/near.c:203-249`.
  - Recherche des deux bases candidates les plus proches : `near_chercher()`,
    `src/near/near.c:221-252`. Elle utilise un arbre k-d et une distance haversine
    (`src/near/near.c:45-64`).
  - Sur un point de montage `vbs_mountpoint` (`src/ntrip/vbs.c:387-398`), le caster essaie
    d'abord `vbs_choisir()` (`src/ntrip/vbs.c:676-749`).
  - Sinon, ou si le VBS ne convient pas, il applique la règle NEAR `near_decider()`
    (`src/near/near.c:262-273`).

**L'ordre réel des sources** (`src/ntrip/vbs.c:683-686`)
- La base la plus proche est à moins de `vbs_min_km` : le rover reçoit cette base.
- Elle est entre `vbs_min_km` et `vbs_max_km` : le rover reçoit le VBS.
- Elle est **au-delà de `vbs_max_km`** : le rover reçoit **de nouveau la base la plus proche**,
  si loin soit-elle. Il n'y a pas de troisième étage.

**Ce que reçoit chaque point de montage**
- Le point de montage `NEAR` ne passe jamais au VBS : seul un `vbs_mountpoint` est aiguillé
  vers lui (`src/ntrip/connexion.c:645-657`).

**Bases candidates** (`near_exclusion`, `src/ntrip/near.c:47-74`)

Une base n'est candidate que si :
- elle a une vraie ligne STR ;
- cette ligne n'a pas `no-near` ;
- son format ne contient pas « SSR » ;
- sa position est lisible ;
- elle n'est pas en arrêt d'urgence ;
- elle n'est pas dans `ppp_rtk_mountpoints`.

**Le PPP-RTK**
- `near_ppp_rtk()` (`src/ntrip/near.c:37-45`) écarte la base, avec la raison `ppp_rtk`.
- Une base PPP-RTK ne compte pas non plus pour la distance qui décide du VBS
  (`docs/contrats/ntrip.md` § 2.3).
- Au rechargement, `near_regler_ppp()` (`src/ntrip/near.c:298-339`) fait deux choses : elle
  détache les rovers d'une base devenue PPP-RTK, puis elle refait leur choix.
- La clé `ppp_rtk_mountpoints` est vide par défaut (`src/config/schema.c:218-222`).
- Elle est refusée sur un `vbs_mountpoint` (`src/config/config.c:1607-1613`).

### 1.3 Seuils, réglage, back-office (prouvé)

| Seuil | Valeur par défaut | Réglable dans `caster.yaml` ? | Où |
|---|---|---|---|
| `hysteresis_m` (NEAR) | 500 m ; 0 vaut 500 | oui, de 0 à 10 000 km | `src/near/near.h:317`, `src/ntrip/near.c:229`, `src/config/config.c:1267` |
| `vbs.vbs_min_km`, `vbs.vbs_max_km` | **aucune** : clés obligatoires | oui, de 0 à 20 040 km, avec min ≤ max | `src/config/config.c:720-721`, `:735-736` |
| `vbs.hysteresis_m` (VBS) | 500 m ; ici 0 vaut vraiment 0 | oui | `src/config/config.c:722`, `:729`, `src/ntrip/vbs.c:681` |
| Fréquence du recalcul | toutes les 10 s **et** après un déplacement de plus de 10 m (1 s sans base servie) | **non** (constantes) | `src/near/near.h:314-316`, `src/near/near.c:275-287` |
| Qualité GGA admise | 1 à 8 | non | `src/near/near.h:318-319` |
| Pause du VBS après un échec | 5 min | **non** | `VBS_REPLI_MS`, `src/ntrip/vbs.c:43` |
| Coupure d'une base muette | 60 s | oui, `source_read_timeout` | `src/config/config.c:1351` |

**Le back-office du hub C n'expose aucun de ces seuils.**
- Aucune occurrence de `hysteresis_m`, `vbs_min_km`, `vbs_max_km` ni `ppp_rtk_mountpoints` dans
  `rtkc:c/rtkc-hub/src` ni dans `rtkc:crates/hub/static/index.html`.
- Le hub n'écrit pas `caster.yaml`. `castercfg.c` n'écrit que `sourcetable.dat`, `source.auth`
  et `blocklist` (`rtkc:c/rtkc-hub/src/castercfg.c:1-13`).
- Seule action indirecte possible : `mh_mark_no_near` (`castercfg.c:117-152`), qui retire une
  base du choix.

Les réglages `VBS_*` du hub (`rtkc:c/rtkc-hub/src/config.c:597-607`) ne sont pas ces
seuils : ils concernent les fichiers et la couverture de vbsd.

### 1.4 Marge de bascule (hystérésis) (prouvé)

- **NEAR** : le rover ne change de base que si une autre est plus proche de **plus de** h
  (`src/near/near.c:272`).
  - h vaut 500 m par défaut.
  - La marge ne joue pas quand la base courante n'est plus candidate (`src/near/near.c:269-270`).
- **VBS** :
  - Le rover entre dans la fenêtre bornes comprises (`src/near/vbs.c:17-21`).
  - Il n'en sort qu'au-delà de la fenêtre élargie de `vbs.hysteresis_m` de chaque côté
    (`src/near/vbs.c:23-27`, `src/ntrip/vbs.c:678-682`).
  - Sans aucune base candidate, il reste au VBS.
- Il n'y a pas de durée minimale de séjour sur une source.
- Il n'y a pas de marge pour le PPP-RTK, puisqu'il n'y a pas de zone PPP-RTK.
- La valeur de 500 m est marquée « provisoire » (`docs/contrats/caster-yaml.md:264`).

### 1.5 Repli quand une source tombe (prouvé)

**Base qui se tait**
- Le caster la coupe après `source_read_timeout`, 60 s par défaut
  (`src/ntrip/connexion.c:469`).
- Pendant ce temps, le rover ne reçoit **rien**, jusqu'à 60 s.
- Ensuite `base_retirer()` (`src/ntrip/diffusion.c:86-147`) appelle `near_base_partie()`
  (`src/ntrip/near.c:284-296`). Celle-ci refait aussitôt le choix depuis la dernière position du
  rover, avec la raison `base_ecartee`.
- S'il n'y a aucune autre candidate, le rover reste connecté sans flux, puis `idle_max_delay`
  (60 s) le coupe (`src/ntrip/connexion.c:349-358`).
- Un rover qui avait demandé la base **par son nom** est coupé
  (`src/ntrip/diffusion.c:119-124`).

**VBS indisponible**
- Cas couverts : refus HTTP, réponse illisible, connexion refusée, fin de flux, délai dépassé
  (`src/ntrip/vbs.c:497-506`, `:543-580`).
- Dans tous ces cas, `vbs_repli()` remet le rover sur la base la plus proche, avec la raison
  `vbs_repli`, et interdit le VBS pendant 5 min (`src/ntrip/vbs.c:800-806`,
  `src/ntrip/near.c:288-291`).
- Un refus est presque immédiat. Un VBS muet peut laisser le rover **jusqu'à 60 s** sans données.

**Source PPP-RTK qui tombe**
- Aucun repli, puisqu'elle n'est pas choisie.
- Le repli « code seul » est **écrit seulement** (`conception-rovers-eloignes.md` § 10 et § 12).

### 1.6 Journal des changements de source (prouvé)

Mis à jour le 10/12/2026, après la fusion de la mission 51 (caster#129) : le caster est relu au
commit `bf42080` de main, la page du hub au commit `3808de8` de main du dépôt principal.

**Lignes de journal du caster**
- `dist_table from (lat, lon) …` (`src/ntrip/near.c:213-217`).
- `Switching virtual source from A to B` (`src/ntrip/near.c:244-245`,
  `src/ntrip/vbs.c:744-745`).
- `VBS: attached at …` (`src/ntrip/vbs.c:751-752`).
- `VBS: leaving (upstream refused or failed; …)` (`src/ntrip/vbs.c:813`).
- `VBS: leaving (nearest base … km, out of window)`, à la sortie de la fenêtre du VBS
  (`src/ntrip/near.c:239-242` ; mission 51, `docs/contrats/journaux.md:177`).

**Événement `rover.bascule`** (`src/ntrip/evenements.c:708-727`)
- Raisons possibles : `base_plus_proche`, `base_ecartee`, `vbs`, `vbs_repli`, `vbs_sortie`
  (`src/evt/evt.c:63`).
- L'événement ne contient ni la base ni la position (`docs/contrats/evenements.md:183-189`).

**Métrique et API**
- Métrique `caster_near_switches_total{reason}`, avec la raison `vbs_sortie`
  (`src/admin/metriques.c:45-46`).
- `GET /adm/api/v1/virtual` donne, par rover, `served_by`, `base`, `distance_km`,
  `switches` et `last_reason` (`src/admin/virtuels.c:183-227`).

**Ce que fait le hub C**
- Il ne lit ni l'événement ni la métrique.
- Il relève `/adm/api/v1/virtual` toutes les 5 s (`rtkc:c/rtkc-hub/src/virtuels.h:6-9`)
  et le sert à sa page (`routes_caster.c:91-96`).
- La page affiche le nombre de bascules et la dernière raison
  (`rtkc:crates/hub/static/index.html:6958-6961`).

**Deux défauts relevés par cet audit**
1. **Corrigé dans le caster par la mission 51 (caster#129, fusionnée).** Un rover qui sort du VBS
   parce qu'il a quitté la fenêtre recevait la raison `base_ecartee`. Il reçoit maintenant
   `vbs_sortie`, avec sa ligne de journal (`src/ntrip/near.c:221-226`, `:239-242`, `:252-254`).
   La raison est la même dans l'événement, la métrique et `last_reason`
   (`docs/contrats/evenements.md:197`, `docs/contrats/admin-api.md:378`).
   **La page du hub ne la traduit pas encore** : sa table des raisons ne connaît que
   `base_plus_proche`, `base_ecartee`, `vbs` et `vbs_repli`
   (`rtkc:crates/hub/static/index.html:6897`). La page affiche donc `vbs_sortie` tel quel
   (`:6965`). C'est lisible, mais non traduit.
2. **Non corrigé.** La page ne traduit pas les exclusions `ppp_rtk` et `emergency_stop` : ces mots
   s'affichent bruts (`rtkc:crates/hub/static/index.html:6898`, `:6970`).

Ces deux points de la page sont l'étape 3 du plan (§ 4.2). Aucun essai n'a été lancé pour cette
mise à jour : elle ne fait que relire le code.

### 1.7 Ce que vit le rover au changement

**Prouvé**
- **La connexion TCP et NTRIP reste ouverte.** Le changement se fait en place : désabonnement
  puis abonnement (`src/ntrip/near.c:237-241`). Il n'y a pas de nouvelle réponse HTTP.
- **Vers une base** : la dernière trame **1005 ou 1006** gardée de la nouvelle base part en
  premier (`src/ntrip/near.c:152-177`).
  - Exception : rien ne part si la base n'en a jamais envoyé, ou si la trame a été gardée sous
    un autre état des filtres WebAssembly. La position arrive alors avec la 1005 suivante du flux.
- **Vers le VBS** : aucune trame gardée n'est envoyée (`src/ntrip/vbs.c:737`). Le flux du VBS
  arrive après sa connexion.

**Non prouvé**
- **Le trou dans le flux.** Il n'a jamais été mesuré : au moins jusqu'à l'époque suivante de la
  nouvelle base, et jusqu'à 60 s dans les cas de panne.
- **La remise à zéro des ambiguïtés côté rover.** Elle est très probable, puisque la position de
  référence change, mais elle n'est **pas prouvée sur du vrai matériel**. Elle est dite mesurée
  en simulation seulement dans `rtkc:docs/vbs/vbs-rtkc.md:422`.
- **L'absence de trame RTCM coupée au moment du changement.** Elle n'a pas été vérifiée.

**Décision du propriétaire du 7/12/2026**
- Pour le PPP-RTK : **pas de changement de source en cours de connexion**. Le rover change de
  source seulement à sa reconnexion (`conception-rovers-eloignes.md:471-476`).

### 1.8 Le hub C : rien ne choisit une source

- `bascule.c` et `routes_bascule.c` règlent la **bascule de serveur**, c'est-à-dire
  l'exploitation et la migration. Ils ne concernent pas les rovers
  (`rtkc:c/rtkc-hub/src/bascule.h:4-21`).
- `advice.c:21` (`SWITCHES_PER_HOUR_MAX 3`) compte les changements entre récepteur principal et
  récepteur de secours **d'une station**.
- **Seul objet proche d'un choix** : `advise_point()`
  (`rtkc:c/rtkc-hub/src/routes_rover_public.c:313-375`). C'est un **conseil** affiché à
  l'utilisateur :
  - il recommande `NEAR` ;
  - il signale si le VBS est disponible ;
  - il avertit au-delà de 50 km (`out_of_coverage`) ou de 20 km (`long_baseline`).

  Il n'y a là aucun PPP-RTK, et le caster ne reçoit rien de ce conseil.

---

## 2. WebAssembly dans le hub

### 2.1 Le hub C : aucun module WebAssembly (prouvé)

- Aucun moteur (WAMR, wasm3, wasmtime, wasmer) dans son code ni dans ses liens
  (`rtkc:c/rtkc-hub/Makefile:57-58` : argon2, jansson, crypto, libevent, pq, z).
- Seul lien avec WebAssembly : un profil de sécurité de page, `MH_CSP_PAGE_WASM`.
  - Il est **réservé et servi par aucune route** (`rtkc:c/rtkc-hub/src/csp.h:38-40`,
    `csp.c:285-288`).
  - Il est prévu pour une future page qui ferait le calcul **dans le navigateur** du visiteur,
    et non dans le hub (`rtkc:docs/evaluations/mrtklib-webassembly.md:235-241`).
- Le hub Rust ne charge rien non plus. Les paquets `wasm-bindgen` de `Cargo.lock` y viennent
  par d'autres dépendances et ne savent pas exécuter un module.
  - **Non prouvé** : qu'ils ne sont pas compilés sous Linux.

### 2.2 Le caster C : un moteur WAMR, éteint par défaut (prouvé)

**Le moteur**
- WAMR 2.4.6, épinglé par commit et par empreinte (`banc/wasm/sources.sh:27-30`,
  `THIRD_PARTY.md:47`).
- Il est construit en interpréteur seulement, avec compteur d'instructions
  (`outils/wamr.sh:78-84`). Il n'a ni AOT, ni JIT, ni WASI, ni libc intégrée, ni fils
  d'exécution, ni SIMD.
- Il ne démarre que si une clé `wasm_*` est présente (`src/ntrip/wasm.c:172-175`).

**Deux sortes de modules seulement** (`src/wasm/moteur.h:49-53`)
1. Une **règle d'accès** (`wasm_access_rule_file`). Elle ne peut qu'ajouter un refus.
2. Un **filtre RTCM** par point de montage (`wasm_rtcm_filter`).

**Interface attendue d'un module**
- **Aucun import** n'est admis (`src/wasm/moteur.c:323-327`, `:573-577`).
- Les exports forment une liste fermée : `regle_tampon`, `acces`, `filtre_tampon`, `filtre` et
  `memory` (`src/wasm/moteur.c:253`).
- Pas de fonction de démarrage (`src/wasm/moteur.c:371-373`).
- Les échanges passent par un tampon de 2 048 octets (`src/wasm/moteur.h:38`).

**Limites**

| Limite | Valeur | Où |
|---|---|---|
| Taille du fichier | 1 Mio au plus | `src/wasm/moteur.h:37` |
| Mémoire du module | 4 pages (256 Kio) par défaut, 256 pages (16 Mio) au plus | `src/config/config.h:135-136` |
| Pile | 16 Kio | `src/wasm/moteur.h:39` |
| Mémoire du moteur, tous modules ensemble | 64 Mio | `src/wasm/moteur.h:47` |
| Temps par appel | 1 000 000 d'instructions par défaut, 10 000 000 au plus | `src/config/config.h:132-134` |
| Délai en secondes | aucun | — |
| Fichiers et réseau | aucun accès | — |

- Les plafonds sont « provisoires, à confirmer sur Raspberry Pi »
  (`docs/contrats/caster-yaml.md:139-140`). Ils n'ont **pas été mesurés sur le Pi**.

**Contrôle du module**
- L'empreinte SHA-256 est obligatoire et vérifiée avant le chargement
  (`src/ntrip/wasm.c:62-77`, `src/config/config.c:1444-1449`).

**En cas de piège ou de plafond atteint**
- L'instance est détruite, puis refaite avec un état neuf (`src/wasm/moteur.c:462-468`,
  `:597-605`).
- Le module perd seulement son avis : la trame d'origine part, ou le cœur garde sa décision
  (`src/ntrip/wasm.c:378-381`, `:433-437`).
- Après 20 erreurs de suite, le module est mis de côté (`src/ntrip/wasm.c:118-136`).

### 2.3 Brancher MRTKLIB en WebAssembly ici ? Non, en l'état (prouvé)

**Bloquants**

| Point | Ce que permet le caster | Besoin de MRTKLIB en WebAssembly (d'après `rtkc:docs/evaluations/`) |
|---|---|---|
| Taille du fichier | 1 Mio | `mrtk.wasm` fait 1 737 233 octets : refusé dès la lecture |
| Mémoire | 16 Mio au plus | 128 Mio au départ, 293 Mio pour un jour de calcul |
| Imports | aucun | 33 fonctions importées, fournies par `mrtk.js` (Emscripten) |
| Exports | 4 fonctions fixées | une fabrique `createMrtk`, `callMain`, un système de fichiers `FS` |
| Fichiers (éphémérides, ANTEX, produits) | aucun accès | indispensables |
| Temps | quelques millisecondes par appel, sur le fil qui sert tous les flux NTRIP (`src/wasm/moteur.c:42`) | 27 s pour un jour de calcul |
| Sortie | une seule trame RTCM valide | un fichier de positions |

- Le but écrit des modules est « petits modules dans un bac à sable »
  (`docs/extensions/modules-externes.md:194-196`).
- Les points d'accroche y sont listés « et seulement ceux-là » (`:210`).
- Le chemin déjà étudié pour MRTKLIB en WebAssembly est **le navigateur**, servi par le hub C.
  - Il a été évalué le 8/12/2026 et ne contient aucun code.
  - Sa recommandation : **« pas maintenant »**
    (`rtkc:docs/evaluations/mrtklib-webassembly.md:23-28`).
- Pour un moteur PPP-RTK côté serveur, le cadre sûr est un **programme séparé**, comme vbsd
  aujourd'hui, et non un module WebAssembly du caster.

---

## 3. MRTKLIB en WebAssembly

### 3.1 Ce que produit la compilation WebAssembly

**Prouvé : pages publiques lues le 09/12/2026**
- Source des noms de cibles et d'options : le `CMakeLists.txt` de
  <https://github.com/h-shiono/MRTKLIB>.
- Le module officiel est construit par **Emscripten, pas WASI**. La cible `mrtk_web` produit
  `mrtk.js` et `mrtk.wasm`.
  - Options : `-sENVIRONMENT=worker -sMODULARIZE=1 -sEXPORT_NAME=createMrtk -sINVOKE_RUN=0`.
  - Méthodes exportées : `callMain`, `FS`, `WORKERFS`.
  - Mémoire : 128 Mio au départ, 4 Gio au plus, pile de 8 Mio.
  - Pas de fils d'exécution.
- **Il n'y a pas d'API de bibliothèque.** On reçoit la **ligne de commande `mrtk` enfermée dans
  un module**, appelée par `callMain(argv)` sur des fichiers placés dans un système de fichiers
  virtuel.
- Il tourne dans un Web Worker, derrière un serveur HTTP (`packaging/wasm/README.txt`, amont).
- Seule la commande `post` (post-traitement) est validée. `run`, `relay` et `cssr2rtcm3` ne
  marchent pas : il n'y a ni réseau, ni port série, ni fils. Les fichiers compressés ne sont pas
  lus.
- Dernière version : **v0.7.20 du 07/12/2026**. L'archive WebAssembly y est marquée
  « experimental » (page des versions, amont).

**Écrit seulement : mesures faites chez nous, hors dépôt, le 08/12/2026**
- `rtkc:docs/evaluations/mrtklib-binaires.md:52-61`, `:118-124` :
  - archive de 809 096 octets ;
  - `mrtk.wasm` de 1 737 233 octets ;
  - `mrtk.js` de 82 227 octets ;
  - 33 imports et 11 exports ;
  - le code de prises réseau WebSocket est présent dans `mrtk.js`.
- `rtkc:docs/evaluations/mrtklib-webassembly.md` :
  - positions **identiques octet pour octet** à notre compilation native ;
  - 26 à 28 s et 293 Mio pour un jour de calcul ;
  - aucune requête réseau ;
  - **positions fausses sans aucun message** quand un fichier de produits est abîmé : jusqu'à
    2,27 m (`:118-136`).
- Décision du propriétaire du 08/12/2026 : pas de binaire officiel ni de WebAssembly dans le
  banc (`mrtklib-binaires.md:9-11`).

### 3.2 Licence et conditions pour l'embarquer

**Prouvé : fichier `LICENSE` amont**
- Licence **BSD 2-Clause**.
- Titulaires des droits : H. Shiono, le Cabinet Office du Japon, la JAXA, le GSI, T. Takasu,
  T. Everett, et d'autres.
- Code d'origine : RTKLIB, demo5, MALIB, MADOCALIB, CLASLIB.

**Prouvé : `packaging/wasm/THIRD_PARTY_NOTICES.txt` amont**

Le module WebAssembly contient aussi :
- tomlc99 (MIT) ;
- le support d'exécution Emscripten (MIT ou NCSA) ;
- musl (MIT) ;
- compiler-rt (Apache-2.0 avec les exceptions LLVM) ;
- dlmalloc (CC0).

**Compatibilité avec l'AGPL-3.0-or-later**

Lecture technique, pas un avis juridique : toutes ces licences sont compatibles avec la GPLv3,
donc avec l'AGPLv3.

Conditions à remplir :
- garder la `LICENSE` de MRTKLIB et les `THIRD_PARTY_NOTICES.txt` à côté des fichiers ;
- ajouter une ligne par composant dans `THIRD_PARTY.md` ;
- ne pas laisser croire que l'amont approuve notre produit.

**Aujourd'hui, aucune ligne MRTKLIB n'existe dans `THIRD_PARTY.md`, ni ici ni dans le dépôt
principal.** Pourtant vbsd compile déjà MRTKLIB v0.7.19 dans son image Docker
(`rtkc:deploy/docker/vbsd.Dockerfile:6-8`), et le banc compile la v0.7.17
(`rtkc:bench/mrtklib/Dockerfile:7`). C'est un écart à régulariser, et ces deux versions
diffèrent.

**Règles propres à ce dépôt**
- MRTKLIB descend de RTKLIB, dont la salle blanche du caster interdit de **lire** le code
  (`AGENTS.md` § 1).
- Le lancer comme programme séparé ne demande pas de le lire.
- Le mettre dans le caster demanderait :
  - l'accord du propriétaire ;
  - une ligne dans `THIRD_PARTY.md`.

  Tout débogage obligerait de plus à lire son code. **Ce document ne le recommande pas.**

**Non prouvé**
- Que le module ne contient que ce que dit la notice. Rien n'a été recompilé pour comparer.
- La provenance : l'étiquette v0.7.20 n'est pas signée et aucune attestation n'accompagne les
  fichiers (`mrtklib-binaires.md:34`, `:63-68`).

### 3.3 Quelles fonctions du PPP-RTK pourrait-il remplir ?

**Selon la documentation amont (`docs/reference/correction-services.md`)**

| Service de corrections | Ce que fait MRTKLIB |
|---|---|
| CLAS (Japon seulement) | **PPP-RTK**, et VRS-RTK |
| MADOCA-PPP (Asie et Océanie) | PPP-AR |
| Galileo HAS, PPP-B2b, SouthPAN, IGS-RTS | PPP **flottant** |
| Produits IGS | PPP-AR, **en post-traitement seulement** |

**Pour un réseau en France** (correction du 10/12/2026, demandée par le propriétaire)

Source : le README public de MRTKLIB, **étiquette v0.7.20**, lu le 10/12/2026
(<https://github.com/h-shiono/MRTKLIB/blob/v0.7.20/README.md>) : tableau des services, lignes
27-33, et ligne « Next », ligne 74. Seuls le README et la documentation publics ont été lus,
jamais le code.

- **Déjà livré (v0.7.20), avec des services mondiaux, donc valables en France :**
  - avec les **produits IGS** (fichiers SP3, CLK et Bias-SINEX) : PPP flottant **et PPP à
    ambiguïtés fixées** (PPP-AR, biais de phase OSB), **en différé seulement** (`mrtk post`) ;
  - avec le flux **IGS-RTS** (SSR RTCM par NTRIP) : PPP flottant, en différé et en temps réel.
- **Annoncé, non livré :** le PPP à ambiguïtés fixées **en temps réel** sur IGS-RTS, avec les
  **biais de phase du CNES**. C'est le point
  [#151](https://github.com/h-shiono/MRTKLIB/issues/151) du mainteneur, prévu pour la v0.7.21
  (README v0.7.20, ligne 74, rubrique « Next »). La dernière version publiée est la v0.7.20 :
  c'est une **annonce**, ni livrée ni essayée chez nous.
- Le README réserve le nom « PPP-RTK » au CLAS, qui ne couvre que le Japon. Le PPP-AR n'apporte
  pas, à lui seul, les corrections régionales de l'ionosphère et de la troposphère. Il n'est donc
  pas du PPP-RTK au sens strict, mais il fixe déjà les ambiguïtés en France, en différé.

**Ce qu'il peut apporter**
- *Plausible, non essayé :*
  - un **contrôle indépendant** de la position d'une base, ou d'un PPP-AR, en post-traitement.
    C'est déjà le rôle du banc, en natif ;
  - une **surveillance de la qualité d'un flux SSR**, en PPP flottant sur une base connue, puis
    en PPP à ambiguïtés fixées si la v0.7.21 livre ce qu'elle annonce. Ce serait par `run`, donc
    en natif et non en WebAssembly ;
  - une **page « calculer ma base dans mon navigateur »**, sans rien téléverser. C'est le seul
    usage où le WebAssembly sert. Il est évalué, avec la recommandation « pas maintenant ».
- *Écrit chez nous :* il **ne produit pas** de corrections SSR, c'est un consommateur
  (`rtkc:docs/ginan-ppp-ssr-regional.md:41-58`).
- *Prouvé par la documentation amont :* il **ne fait pas** de VRS à partir de SSR RTCM.
  `cssr2rtcm3` ne prend que du CLAS, et seulement par SBF.

**Conséquence pour la mission.** Comme moteur PPP-RTK de la cascade, en France, MRTKLIB ne
servirait qu'à **contrôler côté serveur** les corrections produites par d'autres. Ce contrôle
peut se faire en PPP flottant, ou en PPP à ambiguïtés fixées, en différé aujourd'hui et en temps
réel seulement si l'annonce de la v0.7.21 est tenue. Il ne peut pas produire de corrections pour
les rovers. C'est une limite de fond, pas une question de
WebAssembly.

---

## 4. Ce qui manque pour une cascade entière (base proche, VBS, PPP-RTK)

### 4.1 Décisions du propriétaire (09/12/2026)

Ces décisions remplacent les deux questions que la première version de ce paragraphe laissait
ouvertes. Elles sont aussi écrites dans le document du dépôt principal
(`rtkc:docs/conception/audit-cascade-sources-mission-39.md` § 4.0, PR rtk-community/rtkc-hub#297).

1. **Le hub fixe les règles, le caster les applique.**
   - Le hub règle dans le back-office les seuils, la marge de bascule, le repli et le journal, et
     les écrit pour le caster (`caster.yaml`, par la révision du hub) : étape 4.
   - Le caster fait l'aiguillage, parce que les rovers NTRIP ordinaires lui parlent directement,
     et pas au hub (§ 1.2). La note du 7/12 (« décidé dans le caster seul, réglable dans le
     back-office », `conception-rovers-eloignes.md:34-37`) reste valable : le caster décide
     toujours, selon des règles que le hub lui donne.
2. **Le rover change de source à la reconnexion.** Il n'y a pas de changement en cours de
   connexion dans la première version.
   - Hors de sa source, le rover voit sa session finir proprement, avec une ligne de journal, et
     il est invité à se reconnecter (`conception-rovers-eloignes.md:323-333`, `:471-476`) :
     étape 7.
   - Un changement sans coupure serait une étape à part, plus tard, après la mesure de l'étape 6.
     Il n'est pas dans le plan.
   - **À savoir** : le caster bascule déjà en place, aujourd'hui, entre la base proche et le VBS
     (§ 1.7). Ce plan ne retire pas ce comportement. Il fait jouer la décision sur les étages
     qu'il ajoute.
3. **MRTKLIB reste un programme séparé, désactivé par défaut.**
   - C'est un programme natif, comme vbsd, et non un module WebAssembly : étape 12.
   - L'étape 14 (un moteur WebAssembly de calcul dans le caster) n'est pas retenue.

### 4.2 Étapes, une PR chacune

Toutes sont **éteintes par défaut**. Les étapes 1 à 3 corrigent ou complètent l'existant ; les
suivantes ajoutent la zone PPP-RTK.

| N° | Dépôt | Étape | Preuve attendue |
|---|---|---|---|
| 1 | caster | **Faite** (mission 51, caster#129, fusionnée) : raison propre `vbs_sortie` quand un rover quitte le VBS en sortant de la fenêtre (avant : `base_ecartee`, § 1.6), dans les métriques, les événements et le contrat | essais du service, `tests/virtuels.py` (dans caster#129) |
| 2 | caster | Événement `rover.bascule` complété : source quittée, source prise, distance arrondie (selon la règle de vie privée en vigueur) | `tests/test_evt*`, contrat `evenements.md` |
| 3 | hub C | Traduire `ppp_rtk`, `emergency_stop` et la nouvelle raison dans la page ; lire `rover.bascule` (NATS) en plus du relevé de 5 s | essais du hub |
| 4 | hub C | **Back-office des seuils** : écrire et relire `hysteresis_m`, `vbs.vbs_min_km`, `vbs.vbs_max_km`, `vbs.hysteresis_m` et `ppp_rtk_mountpoints` par la révision du hub (`revision_hub`, déjà en place côté caster), avec bouton « choix recommandés » qui ne vide jamais `ppp_rtk_mountpoints` (`caster-yaml.md:428`) | essais du hub + `tests/admin_pb.py` |
| 5 | caster | Rendre réglables les constantes aujourd'hui fixes : pause du VBS après échec (5 min), rythme du recalcul (10 s et 10 m) | `tests/test_config.c`, `tests/test_schema.c` |
| 6 | caster | **Mesure** du trou au changement de source et du temps de repli, sur 127.0.0.1, au banc | rapport chiffré ; la remise à zéro des ambiguïtés sur vrai matériel reste à faire, avec l'accord du propriétaire |
| 7 | caster | Troisième étage, **éteint par défaut** : clé `ppp_rtk.min_km` (au-delà de `vbs_max_km`) ; un rover d'un point de montage aiguillé qui dépasse ce seuil ne change pas de flux. Ligne de journal, événement, puis fin de session propre avec invitation à se reconnecter, suivant la décision du 7/12 | `tests/service.py` (nouvelle instance) |
| 8 | caster | Point de montage `LOIN` (ou nom à choisir) servant une base de `ppp_rtk_mountpoints` à la connexion, d'après la première GGA ; contrôle de distance à la demande directe ; zone « aucune source fiable » au-delà d'un dernier seuil (réponse claire, jamais de silence) | `tests/service.py`, contrat `ntrip.md` |
| 9 | caster | Marge de bascule pour la frontière VBS / PPP-RTK, valeur mesurée au banc et non devinée (« à déterminer au banc », `conception-rovers-eloignes.md:220`) | banc |
| 10 | hub C | Onglet « Rovers éloignés (PPP-RTK) » : seuils, état par rover, journal des changements | essais du hub |
| 11 | dépôt principal | Régulariser MRTKLIB : lignes dans `THIRD_PARTY.md` (MRTKLIB et ses composants), une seule version pour vbsd et pour le banc | CI de la veille |
| 12 | dépôt principal | **Moteur MRTKLIB optionnel, désactivé par défaut**, en **programme séparé** (conteneur comme vbsd, natif et non WebAssembly) : contrôle côté serveur, en PPP flottant (à ambiguïtés fixées en temps réel seulement si la v0.7.21 livre ce qu'elle annonce), d'un flux PPP-RTK ou SSR sur une base connue ; le résultat est un **avis de santé** que le hub lit pour mettre une source PPP-RTK hors service | essai sur données publiques IGS ; refus net des fichiers abîmés (défaut mesuré : positions fausses sans message) |
| 13 | hub C | Brancher cet avis de santé : le hub retire ou rend une base de `ppp_rtk_mountpoints` (étape 4), donc le caster cesse de la proposer | essais du hub + `tests/admin_pb.py` |
| 14 | caster | **Non retenue** (décision du propriétaire du 09/12/2026, § 4.1) : un moteur WebAssembly d'une autre sorte (« calcul », hors du fil NTRIP, imports en lecture seule, plafonds en Mio et en secondes) ; il contredirait `modules-externes.md` | — |

**Ce qui n'est dans aucune étape et doit le rester tant que le propriétaire ne l'a pas dit**
- La production même des corrections PPP-RTK. Aucun outil de ce dépôt ne la fait, et MRTKLIB ne
  la fait pas.
- Tout essai sur le serveur d'essai ou la station d'essai.

---

## 5. Ce qui n'est pas prouvé (récapitulatif)

- La durée du trou au changement de source : jamais mesurée.
- La remise à zéro des ambiguïtés côté rover : simulation seulement.
- Les plafonds WebAssembly sur Raspberry Pi : jamais mesurés.
- Les imports exacts de `mrtk.wasm` : seul leur nombre (33) est écrit chez nous ; ce document ne
  les a pas examinés.
- La provenance du module WebAssembly de MRTKLIB : non vérifiée.
- La liste des messages SSR que MRTKLIB accepte : absente de sa documentation lue.
- Que les paquets `wasm-bindgen` ne sont pas compilés dans le hub Rust : non vérifié.

**Note.** Deux documents du dépôt principal indiquent qu'on y a déjà lu du code MRTKLIB :
- `mrtklib-binaires.md:140` ;
- `docs/feuille-de-route-precision.md:89`.

Les règles de ce dépôt-là peuvent le permettre. Pour le caster, cette lecture reste interdite.
