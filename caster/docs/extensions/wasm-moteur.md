# Choix du moteur WebAssembly : banc et recommandation

État : **intégré** (étape 8, PR d'intégration, 05/12/2026). Le premier lot (04/12/2026) a
construit un banc hors du binaire (`banc/wasm/`), l'a joué sur x86 et proposé un moteur ; la
PR d'intégration met ce moteur dans le caster, **éteint par défaut** (§ 8). Règles de fond :
[`modules-externes.md`](modules-externes.md) § 1 et § 4 ; candidats :
[`../outils-retenus.md`](../outils-retenus.md) (WAMR en premier, wasm3 en repli). Clés et
contrat des modules : [`../contrats/caster-yaml.md`](../contrats/caster-yaml.md) § Modules
WebAssembly.

**Décision du propriétaire du 04/12/2026 : WAMR 2.4.6 retenu, interprète « rapide » (fast
interp), compteur d'instructions allumé**, construit à part avec la liste d'options du § 5. C'est le seul des deux qui arrête
un module qui boucle sans fin (§ 3) ; c'est aussi le moins gourmand en mémoire par instance
(20 Kio contre 152 Kio). wasm3 est plus rapide par appel (environ 1,6 fois) mais ne peut pas
borner le temps d'un module sans instrumenter le module nous-mêmes, ce que la note exclut.
Décisions du même jour au § 7.

## 1. Le banc

```sh
make banc-wasm          # environ 2 min ; résultat : build/banc-wasm/mesures.txt
```

Hors CI : il télécharge les sources des moteurs. Tout est dans `banc/wasm/` :

| Fichier | Rôle |
|---|---|
| `sources.sh` | récupère un moteur dans `build/banc-wasm/sources/` : étiquette clonée par git, commit vérifié, puis empreinte SHA-256 du contenu vérifiée (même méthode que `outils/nats.sh`) ; jamais versionné |
| `Makefile` | construit les moteurs (options du § 5), les modules, le banc de chaque moteur, et joue le tout |
| `modules/regle.c` | module type « règle d'accès » : compte, point de montage, adresse IP en entrée ; 1 (rien à redire) ou 0 (refus ajouté) en sortie |
| `modules/filtre.c` | module type « filtre de flux » : une trame RTCM 3 en entrée ; CRC-24Q vérifié, 1005/1006 réécrits (numéro de station), 1230 retiré ; trame en sortie |
| `modules/hostile.c`, `modules/evasion.c` | modules qui cherchent à sortir du bac à sable (§ 3) |
| `hote/moteur.h` | interface commune ; `moteur_wamr.c`, `moteur_wasm3.c`, `moteur_natif.c` (référence : modules compilés en natif, sans bac à sable) |
| `hote/banc.c` | mesures, essais du bac à sable (chacun dans un processus fils tué au bout de 10 s), fuzz léger |
| `hote/taille.c` | plus petit programme qui charge et appelle une règle : taille ajoutée au binaire |
| `normes_moteurs.py` | compile chaque source des moteurs avec nos options (§ 4) |

Les modules sont écrits en C23 et compilés pour wasm32 par clang-18 (sans libc, une page de
64 Kio au départ, aucun plafond écrit dans le module : c'est l'hôte qui borne). Bornes du banc
pour chaque instance : 2 pages (128 Kio) de mémoire au plus, 16 Kio de pile du moteur, plafond
de 1 000 000 d'instructions par appel (WAMR) ou de 10 000 appels de fonction (wasm3, § 3).

Le banc **échoue** (code de sortie non nul, `make banc-wasm` en échec) sur un plantage d'un
fils, ou sur un module non arrêté par un moteur qui promet de borner le temps (WAMR avec
compteur). Pour wasm3 et WAMR sans compteur, la boucle non arrêtée est le résultat attendu,
montré sans échec. Les sources des moteurs sont revérifiées (empreinte recalculée) à chaque
lancement.

Notre code du banc passe gcc-14 et clang-18 avec `NORMES`, `AVERT` et les options de
durcissement, sans un message (`normes-banc`) ; aucun binaire du banc n'a de pile exécutable
(`pile-non-executable`, voir § 5). valgrind (`--leak-check=full`, 2 000 appels, 200 mutations) :
0 erreur de mémoire et 0 fuite perdue pour WAMR et pour wasm3, fils du fuzz compris (les fils
sortent par `_exit` sans tout rendre : leur mémoire « encore atteignable » n'est pas comptée).

## 2. Mesures sur x86

Machine : Intel Xeon 2,3 GHz virtuel, 4 cœurs, Linux 6.18, gcc-14 -O2 durci. D'autres
travaux tournaient sur la machine : les **médianes** sont stables (trois passes, `PASSES=3` du
`Makefile` : écart de moins de 2 % sauf une passe de la règle sous WAMR classique), les p99 et
les maximums sont bruités. Temps par appel = copie de l'entrée dans la
mémoire du module, appel, relecture et vérification des bornes de la sortie (ce que fera le
caster) ; 200 000 appels ; le coût de la mesure elle-même est d'environ 25 ns.

### 2.1 Temps par appel (médiane ; p99 entre parenthèses)

| Moteur | Règle d'accès | Filtre, trame MSM7 de 486 octets | Filtre, trame 1005 de 25 octets réécrite |
|---|---|---|---|
| WAMR rapide, compteur d'instructions | 160 ns (200 ns) | 8,1 µs (22 µs) | 0,91 µs (1,0 µs) |
| WAMR rapide, sans compteur | 122 ns (170 ns) | 6,4 µs (8 à 11 µs) | 0,70 µs (1,0 µs) |
| WAMR classique, compteur | 250 ns (350 ns) | 15,3 µs (33 µs) | 1,7 µs (2,9 µs) |
| wasm3 | 105 ns (140 ns) | 4,9 µs (7 à 9 µs) | 0,58 µs (0,7 µs) |
| natif (sans bac à sable, référence) | 40 ns (65 ns) | 1,16 µs (1,2 µs) | 0,11 µs (0,12 µs) |

Le compteur d'instructions de WAMR coûte environ 26 % sur le filtre. Le filtre passe une fois
par trame **et par point de montage** (il change ce qui part vers les rovers, pas chaque
rover) : 10 000 trames par seconde (environ 2 000 bases, toutes filtrées) font 80 ms de calcul
par seconde avec WAMR, soit 8 % d'un cœur x86. La règle d'accès passe une fois par connexion :
négligeable.

### 2.2 Chargement, mémoire, taille

| Moteur | Chargement complet (lecture, validation, instance, fonctions) | Instance seule (module déjà lu) | Mémoire par instance du filtre | Ajout au binaire |
|---|---|---|---|---|
| WAMR rapide | 24 à 36 µs | 1,5 à 2,3 µs | 20 Kio résidents, 80 Kio réservés | 146 Kio |
| WAMR classique | 8 à 13 µs | 1,2 à 2,8 µs | 23 Kio résidents, 84 Kio réservés | 132 Kio |
| wasm3 | 21 à 28 µs | 18 à 29 µs (lit et compile le module à chaque instance) | 152 Kio résidents | 152 Kio |

Mémoire : écart de mémoire résidente du processus sur 256 instances du filtre, chacune appelée
une fois ; « réservés » : adresses retenues (WAMR réserve la mémoire linéaire par `mmap`, les
pages non touchées ne coûtent rien). Taille : programme `taille.c` dépouillé (`strip`,
`--gc-sections`), écart avec la variante native. Avec WAMR, un module lu une fois sert à toutes
ses instances ; avec wasm3, chaque instance relit et recompile le module.

## 3. Bac à sable

Chaque essai tourne dans un processus fils : un moteur qui ne s'arrête pas ou qui plante ne
fait pas tomber le banc ; le fils est tué au bout de 10 s.

| Essai | WAMR (rapide et classique, compteur) | wasm3 |
|---|---|---|
| Boucle sans fin, **sans** appel de fonction | arrêtée (« instruction limit exceeded ») en 1,3 à 2,3 ms | **non arrêtée** : fils tué au bout de 10 s |
| Boucle sans fin avec un appel par tour | arrêtée en 1,8 à 3,2 ms | arrêtée (plafond de 10 000 appels) en 0,2 ms |
| Récursion sans fin | arrêtée (« wasm operand stack overflow ») | arrêtée (« stack overflow ») |
| Lecture à l'adresse 0x7FFFFFF0 | arrêtée (« out of bounds memory access ») | arrêtée (même message) |
| `memory.grow` de 1 000 pages, plafond de 2 pages | 1 page obtenue, puis refus (`-1`) : conforme à la norme | **1 000 pages annoncées**, mémoire réelle plafonnée ; l'écriture au bout de la mémoire annoncée est arrêtée (hors bornes) |
| Fonction de l'hôte non donnée (`env.ouvrir`) | module **accepté** ; arrêté à l'appel (« failed to call unlinked import function ») | module **accepté** ; arrêté à l'appel (« function body is missing ») |
| Module tronqué | refusé à la lecture | refusé à la lecture |
| Fuzz léger : 2 000 modules `filtre.wasm` abîmés (1 à 4 octets, graine fixe) | 1 807 refusés à la lecture, 3 sans la fonction, 24 pièges, 166 appels finis ; **0 plantage, 0 sans fin** | 373 refusés à la lecture, **1 446 refusés seulement à la compilation de la fonction** (wasm3 valide le corps des fonctions au premier usage), 23 pièges, 158 appels finis ; **0 plantage, 0 sans fin** |
| WAMR construit **sans** compteur | les deux boucles ne sont **pas** arrêtées | — |

Ce que cela veut dire :

- **Temps borné** : WAMR compte les instructions dans ses deux interprètes, par appel
  (`wasm_runtime_set_instruction_count_limit`, remis avant chaque appel). wasm3 n'appelle son
  crochet `m3_Yield()` qu'aux appels de fonction, jamais dans une boucle : un module de quatre
  lignes immobilise le fil du caster pour toujours. Le seul remède serait d'instrumenter le
  module (réécrire son code pour y mettre un compteur), ce que la note exclut. C'est le critère
  « surtout » de la note (§ 4) : il élimine wasm3.
- **Réglage du plafond** : le filtre MSM7 du banc demande au moins 6 580 unités avec WAMR
  rapide et 12 209 avec WAMR classique (recherche par moitiés). L'unité n'est donc **pas** la
  même d'un interprète à l'autre (l'interprète rapide compte ses opérations internes,
  regroupées) : le plafond se règle pour l'interprète retenu. 1 000 000 laisse une marge de
  150 et coupe une boucle sans fin en 1,3 à 3,2 ms sur x86.
- **Imports** : aucun des deux moteurs ne refuse un module qui demande une fonction absente ; il
  n'échoue qu'à l'appel. Le caster devra donc **refuser au chargement tout module qui a un
  import** (les points d'accroche n'en donnent aucun) ; WAMR le permet par son interface
  publique (`wasm_runtime_get_import_count`), wasm3 seulement par ses structures internes.
- **Mémoire** : WAMR prend le plafond à l'instance (`InstantiationArgs.max_memory_pages`) et
  suit la norme. Chez wasm3, le plafond est un champ interne (`IM3Runtime->memoryLimit`, hors
  de `wasm3.h`) et `memory.grow` ment au module : borné, mais hors norme.
- **Aucun accès hors des fonctions données** : WASI, libc intégrée, fils et modules multiples
  sont éteints à la construction (§ 5) ; un module ne voit que sa mémoire linéaire et ses
  exportations. L'hôte relit la sortie par `wasm_runtime_validate_app_addr`.

## 4. Licence, entretien, compilation avec nos options

| | WAMR 2.4.6 | wasm3 0.9.0 |
|---|---|---|
| Licence | Apache-2.0 WITH LLVM-exception (compatible AGPL-3.0) | MIT |
| Version | 17/11/2026, commit `0fa42119…` | 24/08/2026, commit `0cd38327…` |
| Entretien (12 mois au 04/12/2026) | 283 commits, 44 auteurs, dernier le 01/12/2026 ; Bytecode Alliance ; marche à suivre écrite pour les failles (`doc/security_issue_runbook.md`) | 104 commits, 16 auteurs, dernier le 29/09/2026 : reparti en 2026 après quatre ans sans version (0.5.0 en 2021) |
| Nos options (C23, `-Werror`, `AVERT`, durci), gcc-14 | 35 fichiers sur 38 refusés (3 339 messages, surtout `-Wpedantic`) | 11 sur 11 refusés (1 536 messages) |
| Idem, clang-18 | 38 sur 38 refusés | 9 sur 11 refusés |
| C23 seul, sans avertissements | 1 fichier sur 38 refusé (`invokeNative_general.c` : déclarations `()` à l'ancienne) | 11 sur 11 acceptés |

Aucun des deux ne passe `make normes`. Le moteur retenu sera donc **isolé**, comme `nats.c` :
construit avec ses propres options (dialecte GNU C pour WAMR) et les options de durcissement,
ses en-têtes inclus en `-isystem` ; `make normes` ne s'applique qu'à notre code, qui l'appelle.
Notre adaptateur (`hote/moteur_wamr.c`) passe gcc-14 et clang-18 sans un message.

## 5. Options de construction retenues pour WAMR (et pourquoi)

Interprète seulement : ni AOT ni JIT (`WAMR_BUILD_AOT=0`, `JIT=0`, `FAST_JIT=0`) : pas de
mémoire exécutable. Compteur : `WAMR_BUILD_INSTRUCTION_METERING=1`. Rien vers l'extérieur :
`LIBC_BUILTIN=0`, `LIBC_WASI=0`, `THREAD_MGR=0`, `LIB_PTHREAD=0`, `LIB_WASI_THREADS=0`,
`SHARED_MEMORY=0`, `MULTI_MODULE=0`. Lecteur complet (`MINI_LOADER=0` : il valide le module).
`SIMD=0`, `REF_TYPES=0`, `BULK_MEMORY=1`. Et trois réglages trouvés au banc :

1. **`WAMR_DISABLE_HW_BOUND_CHECK=1`** : bornes vérifiées par logiciel. Sinon WAMR réserve
   8 Gio d'adresses par instance et pose un gestionnaire de `SIGSEGV` pour tout le processus.
2. **`WAMR_BUILD_INVOKE_NATIVE_GENERAL=1`** : sans lui, le fichier assembleur x86-64
   `invokeNative_em64.s` n'a pas de section `.note.GNU-stack`, et **tout le binaire** (le
   caster entier) reçoit une pile exécutable (`GNU_STACK RWE`, vu par `readelf`). Le banc le
   vérifie sur chaque binaire (`pile-non-executable`). La version C ne sert qu'à appeler des
   fonctions de l'hôte depuis le module (avec des limites sur certains arguments) ; le caster
   n'en donne aucune.
3. **`WAMR_DISABLE_WRITE_GS_BASE=1`** : sans lui, la construction essaie l'instruction
   `wrgsbase` sur la machine qui construit et, si elle marche, WAMR écrit le registre GS à
   chaque appel (utile à l'AOT seulement). Le binaire meurt alors (`SIGILL`) sur une machine ou
   sous un outil qui ne l'a pas : vu sous valgrind. Construction non reproductible : interdit.

**Opérations mémoire en bloc comptées (correctif `outils/wamr-compteur.patch`, 05/12/2026).**
Le propriétaire garde `BULK_MEMORY=1` (un clang récent les émet pour `memset` et `memcpy`).
Sans correctif, l'interprète rapide compte `memory.fill`, `memory.copy` et `memory.init` pour
**une** instruction chacune, quelle que soit la longueur : une boucle de `memory.fill` sur
4 pages (256 Kio par tour) tenait **2 185 ms** sous un plafond de 1 000 000 d'instructions,
au lieu de quelques millisecondes. Le correctif, appliqué par `outils/wamr.sh` sur une copie de
la source vérifiée, après vérification de sa propre empreinte SHA-256 (versionnée dans le
script), ajoute à ces trois opérations un coût de **1 instruction par 64 octets, arrondi
au-dessus** (0 octet : 0 de plus), retiré **avant** l'opération ; si le compteur ne suffit
pas, il est mis à 0 et l'appel s'arrête (« instruction limit exceeded ») sans rien écrire.
Avec lui, la même boucle s'arrête en **1,1 à 1,2 ms** (x86, `tests/test_wasm.c`, essai
`bloc`, trois passes : 1,09, 1,18 et 1,14 ms).

Pourquoi 64 octets : une instruction de l'interprète rapide coûte de 1,3 à 2,3 ns sur x86
(1 000 000 d'instructions en 1,3 à 2,3 ms, § 3) ; `memset` et `memcpy` traitent 64 octets
(une ligne de cache) en quelques nanosecondes. Une instruction par 64 octets garde donc le
temps d'un appel du même ordre que le plafond le dit, quelle que soit la part de copies en
bloc. Au pire, un appel peut toucher 64 Mio (1 000 000 × 64 octets) en plafond par défaut, de
l'ordre de la milliseconde sur x86 ; à remesurer sur Raspberry Pi (§ 6), où `memset` est
plus lent par rapport à l'interprète. Les opérations de table (`table.init`, `table.copy`,
`table.fill`) ne sont **pas** construites : elles n'existent dans WAMR qu'avec
`REF_TYPES=1` ou le ramasse-miettes, éteints ici ; le correctif n'a donc rien à y compter.

**Réservoir de mémoire du moteur (`WASM_RESERVOIR`, 64 Mio).** WAMR prend sa mémoire
(lecture, validation, instances) par l'allocateur que le caster lui donne
(`Alloc_With_Allocator`) : un réservoir compté qui refuse toute demande au-delà de 64 Mio au
total. Sans lui, un module de 42 octets qui annonce 2²⁶ éléments de table faisait réserver
1,5 Gio au lecteur (`InitializerExpression` par élément, mis à zéro) avant toute lecture ;
avec lui, il est refusé (« allocate memory failed ») sans que le pic de mémoire du processus
bouge (essai `reservoir`). Pourquoi 64 Mio : le filtre d'essai chargé en prend environ
20 Kio (instance comprise) ; 257 modules (une règle et 256 filtres, le maximum de
`caster.yaml`) en prennent environ 5 Mio, et un module de 1 Mio (le plus gros fichier lu,
`WASM_FICHIER_MAX`) quelques Mio de plus le temps de sa lecture. 64 Mio laisse dix fois cette
marge et reste petit devant la mémoire d'un Raspberry Pi 4 (1 à 8 Gio) ; un module qui
demande plus est refusé, le caster continue. La mémoire linéaire des modules n'est pas dans
ce réservoir (WAMR la réserve par `mmap`) : elle est bornée à part par `max_memory_pages`.

## 6. À refaire sur Raspberry Pi (étape 10, pas fait ici)

Aucun essai n'a été fait sur du vrai matériel (`AGENTS.md` § 4 : rien sur le Pi sans accord).
À mesurer, avec le même `make banc-wasm` construit sur le Pi (ou croisé pour aarch64) :

- temps par appel des deux modules (on attend 3 à 5 fois le x86, à vérifier) ; en déduire la
  part d'un cœur pour le nombre de points de montage filtrés visé ;
- temps d'arrêt d'une boucle sans fin avec le plafond de 1 000 000, pour choisir le plafond par
  défaut (cible : quelques millisecondes au plus sur Pi) ;
- mémoire par instance et ajout au binaire en aarch64 ;
- que WAMR se construit en aarch64 avec les mêmes options, **sans** assembleur (option 2 du
  § 5 : `invokeNative_aarch64.s` est aussi remplacé par la version C), pile non exécutable, et
  que le compteur arrête les mêmes boucles ;
- le banc sous valgrind sur le Pi.

## 7. Décisions du propriétaire (04/12/2026)

1. **Moteur : WAMR 2.4.6 retenu** pour l'étape 8, interprète rapide avec compteur
   d'instructions, options du § 5. Ligne dans `THIRD_PARTY.md` et construction à version
   figée (empreinte vérifiée) par la PR d'intégration de l'étape 8, comme pour `nats.c`.
2. **Règle d'accès en erreur** (plantage, plafond atteint, module absent) : le caster **garde
   la décision de son cœur**, sans le module ; une panne de module n'arrête jamais le service.
   Conséquence : un client qui pousse le module à son plafond fait sauter le refus que la règle
   aurait ajouté. Parade : événement et métrique à chaque erreur, alerte si les erreurs se
   répètent (`modules-externes.md` § 4).
3. **Plafonds par défaut provisoires**, à confirmer sur Raspberry Pi (§ 6) : 1 000 000
   d'instructions par appel, quelques pages de 64 Kio de mémoire par module, réglables dans
   `caster.yaml`.

Pour l'intégration (pas dans ce lot) : refus au chargement de tout module avec import (§ 3),
plafond remis avant chaque appel, mémoire plafonnée à l'instance, sortie relue dans les bornes
et revérifiée (trame RTCM : longueur, CRC-24Q), libFuzzer sur le chargement et l'appel
(`modules-externes.md` § 1 règle 8), choix des options de clang pour compiler les modules
(clang 19 et suivants allument par défaut des extensions, `reference-types` par exemple, que
la construction ci-dessus, `REF_TYPES=0`, peut refuser : soit `-mcpu=mvp` pour les modules,
soit `REF_TYPES=1`, à décider à ce moment-là).

## 8. Intégration (étape 8, 05/12/2026)

Ce qui a été fait des points ci-dessus :

- **Construction** : `outils/wamr.sh`, appelé par le `Makefile`, construit `libiwasm.a` dans
  `build/tiers/wamr-<variante>/` depuis la source récupérée et vérifiée par
  `banc/wasm/sources.sh` (étiquette `WAMR-2.4.6`, commit et empreinte SHA-256 du contenu
  vérifiés, puis empreinte recalculée avant chaque construction). Options du § 5, toutes
  données, plus **une** : `WAMR_DISABLE_WAKEUP_BLOCKING_OP=1`, sans quoi
  `wasm_runtime_full_init` pose un gestionnaire de `SIGUSR1` pour tout le processus (même
  raison que le réglage 1 : le moteur ne touche pas aux signaux du caster). À confirmer par le
  propriétaire.
- **Pile non exécutable** : `make test` et la CI (`readelf -lW`) refusent tout binaire du
  caster dont `GNU_STACK` n'est pas `RW`.
- **Trois variantes de la bibliothèque** : `prod` (gcc-14, options durcies du caster : binaire
  de production, essais, valgrind), `asan` (clang-18, ASan et UBSan) et `fuzz` (clang-18,
  libFuzzer). Pour ces deux dernières, deux contrôles des outils sont éteints **dans WAMR
  seulement** (le code du caster les garde) : `-fno-sanitize=alignment` (l'interprète rapide
  écrit volontairement à des adresses non alignées, ce qu'UBSan signale à chaque appel) et
  `-fsanitize-address-use-after-return=never` (sinon les variables locales vont sur une pile
  à part, et le contrôle de pile native de WAMR croit la pile débordée : « native stack
  overflow » au premier appel).
- **Chargement** (`src/wasm/moteur.c`) : un examen des sections avant le moteur refuse tout
  import, toute fonction de démarrage, tout export hors d'une **liste fermée** (fonctions
  `regle_tampon`, `acces`, `filtre_tampon`, `filtre` ; mémoire `memory` : WAMR appelle de
  lui-même `__wasm_call_ctors`, `__post_instantiate` et `_initialize` à l'instanciation, sans
  compteur d'instructions, donc sans fin pour un module qui boucle), plus d'une mémoire, une mémoire partagée, une mémoire
  de départ de 0 page ou de plus de `max_memory_pages`, une table de plus de 1 024 éléments,
  un nombre d'éléments de section plus grand que la section, une fonction de plus de 10 000
  variables locales. Les trois derniers viennent du fuzz : le lecteur de WAMR réserve la
  mémoire d'après les nombres annoncés, avant de lire les éléments (un fichier de quelques
  octets demandait des Gio) ; une mémoire de 0 page fait faire à WAMR une opération sur un
  pointeur nul (UBSan). Puis le lecteur complet du moteur valide le module, et l'instance est
  faite avec une mémoire plafonnée (`max_memory_pages`, croissance comprise) et une pile de
  16 Kio.
- **Appel** : plafond d'instructions remis avant chaque appel ; sortie relue dans les bornes
  du tampon ; trame rendue par un filtre revérifiée (une trame, longueur, bits réservés,
  CRC-24Q). Après un piège ou un plafond atteint, l'instance est refaite avant l'appel suivant.
  Opérations mémoire en bloc comptées à leur longueur, mémoire du moteur dans un réservoir de
  64 Mio (§ 5).
- **Module mis de côté** (décision Q8 du propriétaire, 05/12/2026) : après
  `wasm_disable_after_errors` erreurs de suite d'un même module (20 par défaut ; un appel
  réussi remet le compte à zéro), il n'est plus appelé jusqu'au prochain rechargement ; le
  cœur décide seul. 20 : un filtre voit environ une trame par seconde et par type de message,
  une règle une connexion ; 20 erreurs **de suite** ne viennent pas d'un cas rare, mais d'un
  module cassé ou poussé à son plafond par des clients, et coupent ce coût en quelques
  secondes au plus, tout en laissant passer les erreurs isolées. Événement `mis_de_cote`,
  alerte `wasm_mis_de_cote`.
- **Modules d'essai** (`tests/wasm/`) : compilés par clang-18 avec **`-mcpu=mvp`** (choix du
  § 7, dernier point) : seul le jeu d'instructions de base, celui que la construction ci-dessus
  accepte (`REF_TYPES=0`, `SIMD=0`) ; un clang plus récent allumerait `reference-types` ou
  d'autres extensions par défaut, et un module construit ailleurs serait refusé sans qu'on
  sache pourquoi. `REF_TYPES=1` aurait élargi ce que le lecteur admet sans besoin. Lien par
  `wasm-ld` (`lld-18`, ajouté aux paquets de la CI).
- **Essais** : `tests/test_wasm.c` (examen, refus, règle, filtre, trames, sous valgrind et
  ASan), `tests/wasm.py` (caster entier : modules hostiles arrêtés, import refusé, sortie
  fausse rejetée, module abîmé au rechargement, événements et métriques, rien par défaut),
  fuzz `fuzz_wasm_charger` et `fuzz_wasm_appel`.

Pas fait : tout le § 6 (Raspberry Pi, étape 10).
